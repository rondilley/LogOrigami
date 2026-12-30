# Builds for development: sanitizers, fuzz programs, valgrind, gprof. To install, use ./configure and make.
# usage: make -f maint.mk [all | check-full | search-check | gui-check (Windows) | gtk-check | mac-check | valgrind | gprof | fuzz | clean]
CC ?= cc
CLANG ?= clang
CFLAGS ?= -O3 -g
LTO ?= -flto=auto
WARN = -Wall -Wextra -Wshadow -Wstrict-prototypes -Wpointer-arith
VERSION := $(shell sed -n 's/.*\[\([0-9.]*\)\].*/\1/p' m4/version.m4)
STD = -std=gnu11 -pthread -D_GNU_SOURCE -DPACKAGE_VERSION='"$(VERSION)"'
B := build/$(shell sh tests/system.sh)# one directory for each system
export B
Z = third_party/zstd
# zstd: the source in third_party/zstd, or the library of the system
ifneq (,$(wildcard $(Z)/zstd.h))
STD += -I$(Z)
else
STD += $(shell pkg-config --cflags libzstd 2>/dev/null)
ZLIB := $(shell pkg-config --libs libzstd 2>/dev/null || echo -lzstd)
endif
SRC = util lgtime tset lex enc dec file index part search win
# Windows with MinGW-w64: one program file without DLLs, and the manifest
ifneq (,$(findstring mingw,$(shell $(CC) -dumpmachine 2>/dev/null)))
WINDRES ?= windres
LDFLAGS += -static
RES = $(B)/logami-res.o
EXE = .exe
GUI = $(B)/logami-gui.exe
else ifeq (Darwin,$(shell uname -s))
GUI = $(B)/logami.app
else ifeq (yes,$(shell command -v glib-compile-resources >/dev/null 2>&1 && pkg-config --exists 'gtk4 >= 4.12' 2>/dev/null && echo yes))
GUI = $(B)/logami-gui
endif
ZSRC = $(wildcard $(Z)/common/*.c $(Z)/compress/*.c $(Z)/decompress/*.c) $(wildcard $(Z)/decompress/*.S)
ZOBJ = $(patsubst $(Z)/%,$(B)/zstd/%.o,$(ZSRC))
OBJ = $(SRC:%=$(B)/%.o)
TSAN = -O2 -g -fsanitize=thread
SAN = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer

all: $(B)/logami$(EXE) $(GUI)
$(B)/logami$(EXE): $(OBJ) $(B)/main.o $(ZOBJ) $(RES)
	$(CC) -pthread $(CFLAGS) $(LTO) $(LDFLAGS) -o $@ $^ $(ZLIB)
$(B)/%.o: src/%.c src/lgm.h src/win.h maint.mk m4/version.m4
	@mkdir -p $(B)
	$(CC) $(STD) $(WARN) $(CFLAGS) $(LTO) -c -o $@ $<
$(B)/zstd/%.o: $(Z)/%
	@mkdir -p $(@D)
	$(CC) -O3 -g -DXXH_NAMESPACE=ZSTD_ -c -o $@ $<

$(B)/logami-res.o: src/logami.rc src/logami.manifest src/gui/logami.ico
	@mkdir -p $(B)
	$(WINDRES) -I src -o $@ $<

# The graphical program for Windows. It contains the command line program (src/gui/worker.c).
GUI_OBJ = $(patsubst src/gui/%.c,$(B)/gui/%.o,$(wildcard src/gui/*.c)) $(B)/gui/res.o
GUI_LIBS = -lcomctl32 -lole32 -lwindowscodecs -luuid -lshell32 -lshlwapi -luxtheme -lgdi32
$(B)/logami-gui.exe: $(OBJ) $(GUI_OBJ) $(ZOBJ)
	$(CC) -pthread -mwindows $(CFLAGS) $(LTO) $(LDFLAGS) -o $@ $^ $(ZLIB) $(GUI_LIBS)
$(B)/gui/%.o: src/gui/%.c src/gui/job.h src/gui/win32.h src/gui/res.h src/main.c src/lgm.h src/win.h maint.mk m4/version.m4
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARN) $(CFLAGS) $(LTO) -c -o $@ $<
$(B)/gui/res.o: src/gui/logami-gui.rc src/gui/logami-gui.manifest src/gui/logami.ico src/gui/res.h docs/images/LogOrigami_Logo_BW.jpeg
	@mkdir -p $(@D)
	$(WINDRES) -I src/gui -o $@ $<

# The graphical program for Linux and FreeBSD, with GTK 4
GTK_CFLAGS = $(shell pkg-config --cflags gtk4)
GTK_LIBS = $(shell pkg-config --libs gtk4)
GTK_OBJ = $(patsubst src/gui/%.c,$(B)/gui/%.o,$(filter-out %/resources.c,$(wildcard src/gui/gtk/*.c)) src/gui/job.c src/gui/worker.c) $(B)/gui/resources.o
$(B)/logami-gui: $(OBJ) $(GTK_OBJ) $(ZOBJ)
	$(CC) -pthread $(CFLAGS) $(LTO) $(LDFLAGS) -o $@ $^ $(ZLIB) $(GTK_LIBS)
$(B)/gui/gtk/%.o: src/gui/gtk/%.c src/gui/gtk/gtk.h src/gui/job.h maint.mk m4/version.m4
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARN) $(CFLAGS) $(LTO) $(GTK_CFLAGS) -c -o $@ $<
$(B)/gui/resources.o: src/gui/gtk/logami-gui.gresource.xml src/gui/logami.png docs/images/LogOrigami_Logo_BW.jpeg
	@mkdir -p $(@D)
	glib-compile-resources --generate-source --sourcedir=. --target=$(B)/gui/resources.c $<
	$(CC) $(CFLAGS) $(GTK_CFLAGS) -c -o $@ $(B)/gui/resources.c

# The test of the GTK program. Each run uses a new folder in build/ and deletes only the large log that it made there.
$(B)/gtk-test: tests/gui/gtk.c $(OBJ) $(filter-out %/main_gtk.o,$(GTK_OBJ)) $(ZOBJ)
	$(CC) $(STD) $(WARN) -pthread $(CFLAGS) $(LTO) $(LDFLAGS) $(GTK_CFLAGS) -o $@ $^ $(ZLIB) $(GTK_LIBS)
gtk-check: $(B)/logami $(B)/logami-gui $(B)/gtk-test
	sh tests/gui/gtk.sh $(B)/gtk-test $(B)/logami-gui $(B)/logami $(B)/gtk-check-$$(date +%Y%m%d-%H%M%S)

# The graphical program for macOS, with Cocoa: logami.app. The logo is in the program file.
MAC_LINK = -framework Cocoa -framework UniformTypeIdentifiers -Wl,-sectcreate,__DATA,__logo,docs/images/LogOrigami_Logo_BW.jpeg
MAC_OBJ = $(patsubst src/gui/%,$(B)/gui/%.o,$(wildcard src/gui/mac/*.m) src/gui/mac/child.c src/gui/job.c src/gui/worker.c)
$(B)/logami.app: $(OBJ) $(MAC_OBJ) $(ZOBJ) src/gui/mac/bundle.sh src/gui/mac/Info.plist src/gui/logami.icns docs/images/LogOrigami_Logo_BW.jpeg
	$(CC) -pthread $(CFLAGS) $(LTO) $(LDFLAGS) -o $(B)/logami-gui $(OBJ) $(MAC_OBJ) $(ZOBJ) $(ZLIB) $(MAC_LINK)
	sh src/gui/mac/bundle.sh $(B)/logami-gui $@ $(VERSION) src/gui
$(B)/gui/mac/%.o: src/gui/mac/% src/gui/mac/mac.h src/gui/job.h maint.mk m4/version.m4
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARN) $(CFLAGS) $(LTO) $(if $(filter %.m,$<),-fobjc-arc) -c -o $@ $<
$(B)/gui/%.c.o: src/gui/%.c src/gui/job.h src/main.c src/lgm.h src/win.h maint.mk m4/version.m4
	@mkdir -p $(@D)
	$(CC) $(STD) $(WARN) $(CFLAGS) $(LTO) -c -o $@ $<

# The test of the Cocoa program. The windows open on the screen. Each run uses a new folder in build/ and deletes nothing: it keeps a log of 500 MB.
$(B)/mac-test: tests/gui/mac.m $(OBJ) $(filter-out %/main_mac.m.o,$(MAC_OBJ)) $(ZOBJ)
	$(CC) $(STD) $(WARN) -fobjc-arc -pthread $(CFLAGS) $(LTO) $(LDFLAGS) -o $@ $^ $(ZLIB) $(MAC_LINK)
mac-check: $(B)/logami $(B)/logami.app $(B)/mac-test
	sh tests/gui/mac.sh $(B)/mac-test $(B)/logami.app $(B)/logami $(B)/mac-check-$$(date +%Y%m%d-%H%M%S)

# The two tests of the graphical program for Windows, at the same time. Each run uses a new folder in build/ and deletes nothing.
$(B)/explorer-test.exe: tests/gui/explorer.c $(OBJ) $(filter-out %/main_win.o,$(GUI_OBJ)) $(ZOBJ)
	$(CC) $(STD) $(WARN) -pthread $(CFLAGS) $(LTO) $(LDFLAGS) -o $@ $^ $(ZLIB) $(GUI_LIBS)
gui-check: $(B)/logami$(EXE) $(GUI) $(B)/explorer-test.exe
	@d=$(B)/gui-check-$$(date +%Y%m%d-%H%M%S); mkdir $$d || exit 1; \
	$(B)/explorer-test.exe $$d/registry.dat > $$d/explorer.log 2>&1 & e=$$!; \
	"$(PYTHON)" tests/gui/win32.py $(GUI) $(B)/logami$(EXE) $$d/windows; w=$$?; \
	wait $$e; e=$$?; grep -E '^(ok|BAD) ' $$d/explorer.log; echo "windows: exit $$w, Explorer menu: exit $$e"; test $$w = 0 && test $$e = 0

# Sanitizer build and fuzz programs
$(B)/logami-san: $(SRC:%=src/%.c) src/main.c src/lgm.h $(ZOBJ)
	$(CLANG) $(STD) $(WARN) $(SAN) -o $@ $(SRC:%=src/%.c) src/main.c $(ZOBJ) $(ZLIB)
$(B)/logami-tsan: $(SRC:%=src/%.c) src/main.c src/lgm.h $(ZOBJ)
	$(CLANG) $(STD) $(WARN) $(TSAN) -o $@ $(SRC:%=src/%.c) src/main.c $(ZOBJ) $(ZLIB)
$(B)/fuzz-%: tests/fuzz/%.c $(SRC:%=src/%.c) src/lgm.h $(ZOBJ)
	$(CLANG) $(STD) $(WARN) $(SAN) -fsanitize=fuzzer -o $@ $< $(SRC:%=src/%.c) $(ZOBJ) $(ZLIB)

# Analysis. make valgrind: memory errors and leaks. make gprof: time and calls for each function.
VALGRIND ?= valgrind
PROF_FILES ?= $(wildcard samples/private/daemon.log samples/private/tacacs.log samples/private/firewall.log samples/public/openssh.log)
$(B)/logami-prof: $(SRC:%=src/%.c) src/main.c src/lgm.h $(ZOBJ)
	$(CC) $(STD) -O3 -g -pg -no-pie -fno-inline-functions-called-once -o $@ $(SRC:%=src/%.c) src/main.c $(ZOBJ) $(ZLIB)
valgrind: $(B)/logami$(EXE)
	VALGRIND="$(VALGRIND)" sh tests/valgrind.sh
gprof: $(B)/logami-prof
	sh tests/gprof.sh $(PROF_FILES)

check-full: $(B)/logami$(EXE) $(B)/logami-san $(B)/logami-tsan
	sh tests/check.sh
FUZZ_TIME ?= 60
fuzz: $(B)/fuzz-roundtrip $(B)/fuzz-decode $(B)/fuzz-index $(B)/seeds
	mkdir -p $(B)/corpus-roundtrip $(B)/corpus-decode $(B)/corpus-index $(B)/start
	$(B)/seeds $(B)/start > /dev/null
	$(B)/fuzz-roundtrip -max_total_time=$(FUZZ_TIME) -max_len=6000 -artifact_prefix=$(B)/crash-roundtrip- $(B)/corpus-roundtrip $(B)/start
	$(B)/fuzz-decode -max_total_time=$(FUZZ_TIME) -max_len=9000 -artifact_prefix=$(B)/crash-decode- $(B)/corpus-decode $(B)/start
	$(B)/fuzz-index -max_total_time=$(FUZZ_TIME) -max_len=250 -artifact_prefix=$(B)/crash-index- $(B)/corpus-index
$(B)/seeds: tests/fuzz/seeds.c $(OBJ) $(ZOBJ)
	$(CC) $(STD) $(WARN) $(CFLAGS) $(LTO) $(LDFLAGS) -o $@ $^ $(ZLIB)

# The search and the index with sanitizers: random logs, a hostile index, damaged files, and data races.
# It must have a clang, but not libFuzzer. It uses only synthetic data, and it does not delete files.
PYTHON ?= python3
CHECK_TIME ?= 60
CHECK_SRC = tests/search/random_search.c tests/fuzz/decode.c $(patsubst %,src/%.c,$(filter-out search,$(SRC)))
$(B)/search-san: $(CHECK_SRC) src/search.c src/lgm.h $(ZOBJ)
	$(CLANG) $(STD) $(SAN) -o $@ $(CHECK_SRC) $(ZOBJ) $(ZLIB)
$(B)/search-tsan: $(CHECK_SRC) src/search.c src/lgm.h $(ZOBJ)
	$(CLANG) $(STD) $(TSAN) -o $@ $(CHECK_SRC) $(ZOBJ) $(ZLIB)
$(B)/cover_fuzz.o: tests/fuzz/cover_fuzz.c maint.mk
	$(CLANG) $(STD) $(WARN) -O2 $(COVER_FLAGS) -c -o $@ $<
$(B)/cover-%: tests/fuzz/%.c $(B)/cover_fuzz.o $(SRC:%=src/%.c) src/lgm.h $(ZOBJ)
	$(CLANG) $(STD) $(WARN) $(SAN) -fsanitize-coverage=trace-pc -o $@ $< $(B)/cover_fuzz.o $(SRC:%=src/%.c) $(ZOBJ) $(ZLIB)
COVER_FLAGS ?= -DSANITIZER
search-check: $(B)/logami$(EXE) $(B)/search-san $(B)/search-tsan $(B)/cover-index $(B)/cover-decode $(B)/seeds
	PYTHON="$(PYTHON)" CHECK_TIME=$(CHECK_TIME) sh tests/search/check.sh

clean:
	rm -rf $(B)/logami$(EXE) $(B)/logami-san $(B)/logami-tsan $(B)/logami-prof $(B)/fuzz-* $(B)/zstd $(B)/*.o
.PHONY: all check-full search-check gui-check gtk-check mac-check clean valgrind gprof fuzz

$(B)/stages: tests/bench/stages.c $(SRC:%=src/%.c) src/lgm.h $(ZOBJ)
	$(CC) $(STD) $(CFLAGS) -o $@ $< $(filter-out src/enc.c,$(SRC:%=src/%.c)) $(ZOBJ) $(ZLIB)

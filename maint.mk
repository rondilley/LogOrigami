# Builds for development: sanitizers, fuzz programs, valgrind, gprof. To install, use ./configure and make.
# usage: make -f maint.mk [all | check-full | valgrind | gprof | fuzz | clean]
CC ?= cc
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
SRC = util lgtime tset lex enc dec file win
# Windows with MinGW-w64: one program file without DLLs, and the manifest
ifneq (,$(findstring mingw,$(shell $(CC) -dumpmachine 2>/dev/null)))
WINDRES ?= windres
LDFLAGS += -static
RES = $(B)/logami-res.o
EXE = .exe
endif
ZSRC = $(wildcard $(Z)/common/*.c $(Z)/compress/*.c $(Z)/decompress/*.c) $(wildcard $(Z)/decompress/*.S)
ZOBJ = $(patsubst $(Z)/%,$(B)/zstd/%.o,$(ZSRC))
OBJ = $(SRC:%=$(B)/%.o)
SAN = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer

all: $(B)/logami$(EXE)
$(B)/logami$(EXE): $(OBJ) $(B)/main.o $(ZOBJ) $(RES)
	$(CC) -pthread $(CFLAGS) $(LTO) $(LDFLAGS) -o $@ $^ $(ZLIB)
$(B)/%.o: src/%.c src/lgm.h src/win.h maint.mk m4/version.m4
	@mkdir -p $(B)
	$(CC) $(STD) $(WARN) $(CFLAGS) $(LTO) -c -o $@ $<
$(B)/zstd/%.o: $(Z)/%
	@mkdir -p $(@D)
	$(CC) -O3 -g -DXXH_NAMESPACE=ZSTD_ -c -o $@ $<

$(B)/logami-res.o: src/logami.rc src/logami.manifest
	@mkdir -p $(B)
	$(WINDRES) -I src -o $@ $<

# Sanitizer build and fuzz programs
$(B)/logami-san: $(SRC:%=src/%.c) src/main.c src/lgm.h $(ZOBJ)
	clang $(STD) $(WARN) $(SAN) -o $@ $(SRC:%=src/%.c) src/main.c $(ZOBJ) $(ZLIB)
$(B)/logami-tsan: $(SRC:%=src/%.c) src/main.c src/lgm.h $(ZOBJ)
	clang $(STD) $(WARN) -O2 -g -fsanitize=thread -o $@ $(SRC:%=src/%.c) src/main.c $(ZOBJ) $(ZLIB)
$(B)/fuzz-%: tests/fuzz/%.c $(SRC:%=src/%.c) src/lgm.h $(ZOBJ)
	clang $(STD) $(WARN) $(SAN) -fsanitize=fuzzer -o $@ $< $(SRC:%=src/%.c) $(ZOBJ) $(ZLIB)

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
fuzz: $(B)/fuzz-roundtrip $(B)/fuzz-decode
	mkdir -p $(B)/corpus-roundtrip $(B)/corpus-decode
	$(B)/fuzz-roundtrip -max_total_time=$(FUZZ_TIME) -max_len=6000 -artifact_prefix=$(B)/crash-roundtrip- $(B)/corpus-roundtrip
	$(B)/fuzz-decode -max_total_time=$(FUZZ_TIME) -max_len=8000 -artifact_prefix=$(B)/crash-decode- $(B)/corpus-decode

clean:
	rm -rf $(B)/logami$(EXE) $(B)/logami-san $(B)/logami-tsan $(B)/logami-prof $(B)/fuzz-* $(B)/zstd $(B)/*.o
.PHONY: all check-full clean valgrind gprof fuzz

$(B)/stages: tests/bench/stages.c $(SRC:%=src/%.c) src/lgm.h $(ZOBJ)
	$(CC) $(STD) $(CFLAGS) -o $@ $< $(filter-out src/enc.c,$(SRC:%=src/%.c)) $(ZOBJ) $(ZLIB)

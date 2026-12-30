ACLOCAL_AMFLAGS = -I m4
bin_PROGRAMS = logami
man_MANS = logami.1
bashcompdir = $(datadir)/bash-completion/completions
dist_bashcomp_DATA = completions/logami
dist_doc_DATA = README.md docs/FORMAT.md docs/HOW-IT-WORKS.md docs/GUI.md

AM_CFLAGS = -std=gnu11 -pthread $(EXTRA_CFLAGS)
WARN = -Wall -Wextra -Wshadow -Wstrict-prototypes -Wpointer-arith

logami_SOURCES = src/main.c src/enc.c src/dec.c src/file.c src/index.c src/part.c src/search.c src/lex.c src/lgtime.c src/tset.c src/util.c src/lgm.h src/win.c src/win.h
logami_CPPFLAGS = $(ZSTD_CPPFLAGS)
logami_CFLAGS = $(AM_CFLAGS) $(WARN) $(LTO_CFLAGS)
logami_LDFLAGS = $(HARDEN_LDFLAGS)
# zstd: the source in third_party/zstd, or the library of the system. See bootstrap and configure.ac.
logami_LDADD =
logami_DEPENDENCIES =
if BUNDLED_ZSTD
noinst_LIBRARIES = libzstd.a
ZSTD_LINK = libzstd.a
logami_LDADD += libzstd.a
logami_DEPENDENCIES += libzstd.a
else
ZSTD_LINK =
logami_LDADD += $(ZSTD_LIBS)
# These files are necessary only for a release archive.
$(libzstd_a_SOURCES) third_party/zstd/LICENSE third_party/zstd/ORIGIN:
	@echo "A release archive must contain third_party/zstd. Run ./bootstrap --bundled-zstd and ./configure first." >&2; exit 1
endif
if WINDOWS
# One program file without DLLs of the compiler. The manifest selects UTF-8 for file names.
logami_LDFLAGS += -static
logami_LDADD += src/logami-res.o
logami_DEPENDENCIES += src/logami-res.o
endif
# The graphical program. It contains the command line program (src/gui/worker.c).
logami_gui_CPPFLAGS = $(ZSTD_CPPFLAGS)
if WINDOWS
bin_PROGRAMS += logami-gui
logami_gui_SOURCES = src/gui/dialogs.c src/gui/explorer.c src/gui/find.c src/gui/job.c src/gui/main_win.c src/gui/main_window.c src/gui/progress.c src/gui/util.c src/gui/view.c src/gui/worker.c \
  src/gui/job.h src/gui/res.h src/gui/win32.h src/enc.c src/dec.c src/file.c src/index.c src/part.c src/search.c src/lex.c src/lgtime.c src/tset.c src/util.c src/lgm.h src/win.c src/win.h
logami_gui_CFLAGS = $(AM_CFLAGS) $(WARN) $(LTO_CFLAGS)
logami_gui_LDFLAGS = $(HARDEN_LDFLAGS) -static -mwindows
logami_gui_LDADD = src/gui/res.o $(ZSTD_LINK) $(ZSTD_LIBS) -lcomctl32 -lole32 -lwindowscodecs -luuid -lshell32 -lshlwapi -luxtheme -lgdi32
logami_gui_DEPENDENCIES = src/gui/res.o $(ZSTD_LINK)
endif
if GTK
bin_PROGRAMS += logami-gui
logami_gui_SOURCES = src/gui/gtk/child.c src/gui/gtk/dialogs.c src/gui/gtk/find.c src/gui/gtk/main_gtk.c src/gui/gtk/main_window.c src/gui/gtk/progress.c src/gui/gtk/util.c src/gui/gtk/view.c src/gui/job.c src/gui/worker.c \
  src/gui/job.h src/gui/gtk/gtk.h src/enc.c src/dec.c src/file.c src/index.c src/part.c src/search.c src/lex.c src/lgtime.c src/tset.c src/util.c src/lgm.h src/win.c src/win.h
nodist_logami_gui_SOURCES = src/gui/gtk/resources.c
logami_gui_CFLAGS = $(AM_CFLAGS) $(WARN) $(LTO_CFLAGS) $(GTK_CFLAGS)
logami_gui_LDFLAGS = $(HARDEN_LDFLAGS)
logami_gui_LDADD = $(ZSTD_LINK) $(ZSTD_LIBS) $(GTK_LIBS)
logami_gui_DEPENDENCIES = $(ZSTD_LINK)
desktopdir = $(datadir)/applications
desktop_DATA = src/gui/gtk/com.rondilley.logami.desktop
mimedir = $(datadir)/mime/packages
mime_DATA = src/gui/gtk/com.rondilley.logami.xml
icondir = $(datadir)/icons/hicolor/256x256/apps
icon_DATA = src/gui/gtk/com.rondilley.logami.png
endif
if MACOS
# macOS: automake compiles the C files, and the rule .m.o compiles the Objective-C files. "make install appsdir=/Applications" is also possible.
noinst_PROGRAMS = logami-gui
logami_gui_SOURCES = src/gui/mac/child.c src/gui/job.c src/gui/worker.c \
  src/gui/job.h src/gui/mac/mac.h src/enc.c src/dec.c src/file.c src/index.c src/part.c src/search.c src/lex.c src/lgtime.c src/tset.c src/util.c src/lgm.h src/win.c src/win.h
logami_gui_CFLAGS = $(AM_CFLAGS) $(WARN) $(LTO_CFLAGS)
logami_gui_LDFLAGS = $(HARDEN_LDFLAGS) -framework Cocoa -framework UniformTypeIdentifiers -Wl,-sectcreate,__DATA,__logo,$(srcdir)/docs/images/LogOrigami_Logo_BW.jpeg
MAC_OBJ = src/gui/mac/app.o src/gui/mac/dialogs.o src/gui/mac/find.o src/gui/mac/main_mac.o src/gui/mac/main_window.o src/gui/mac/progress.o src/gui/mac/util.o src/gui/mac/view.o
logami_gui_LDADD = $(MAC_OBJ) $(ZSTD_LINK) $(ZSTD_LIBS)
logami_gui_DEPENDENCIES = $(MAC_OBJ) $(ZSTD_LINK) docs/images/LogOrigami_Logo_BW.jpeg
$(MAC_OBJ): src/gui/mac/mac.h src/gui/job.h config.status
MAC_BUNDLE = sh $(srcdir)/src/gui/mac/bundle.sh logami-gui
all-local: logami.app
logami.app: logami-gui src/gui/mac/bundle.sh src/gui/mac/Info.plist src/gui/logami.icns
	$(AM_V_GEN)$(MAC_BUNDLE) $@ $(VERSION) $(srcdir)/src/gui
appsdir = $(prefix)/Applications
install-exec-local: logami.app
	$(MKDIR_P) "$(DESTDIR)$(appsdir)" "$(DESTDIR)$(bindir)"
	$(MAC_BUNDLE) "$(DESTDIR)$(appsdir)/logami.app" $(VERSION) $(srcdir)/src/gui
	ln -sfn "$(appsdir)/logami.app/Contents/MacOS/logami-gui" "$(DESTDIR)$(bindir)/logami-gui"
# Only files with a known name, below the current folder
MAC_REMOVE = rm -f logami.app/Contents/MacOS/logami-gui logami.app/Contents/Resources/logami.icns logami.app/Contents/_CodeSignature/CodeResources logami.app/Contents/Info.plist && \
  { test ! -d logami.app || rmdir logami.app/Contents/MacOS logami.app/Contents/Resources logami.app/Contents/_CodeSignature logami.app/Contents logami.app; }
uninstall-local:
	if cd "$(DESTDIR)$(appsdir)"; then $(MAC_REMOVE); fi
	if cd "$(DESTDIR)$(bindir)"; then rm -f logami-gui; fi
clean-local:
	$(MAC_REMOVE)
	rm -f src/gui/mac/app.o src/gui/mac/dialogs.o src/gui/mac/find.o src/gui/mac/main_mac.o src/gui/mac/main_window.o src/gui/mac/progress.o src/gui/mac/util.o src/gui/mac/view.o
endif
SUFFIXES = .m
.m.o:
	$(AM_V_CC)$(MKDIR_P) $(@D) && $(CC) $(DEFS) $(CPPFLAGS) $(AM_CFLAGS) $(WARN) $(LTO_CFLAGS) $(CFLAGS) -fobjc-arc -c -o $@ $<
src/gui/gtk/resources.c: src/gui/gtk/logami-gui.gresource.xml src/gui/logami.png docs/images/LogOrigami_Logo_BW.jpeg
	$(AM_V_GEN)$(MKDIR_P) src/gui/gtk && $(GLIB_COMPILE_RESOURCES) --generate-source --sourcedir=$(srcdir) --target=$@ $(srcdir)/src/gui/gtk/logami-gui.gresource.xml
src/gui/gtk/com.rondilley.logami.png: src/gui/logami.png
	$(AM_V_GEN)$(MKDIR_P) src/gui/gtk && cp $(srcdir)/src/gui/logami.png $@
src/gui/res.o: src/gui/logami-gui.rc src/gui/logami-gui.manifest src/gui/logami.ico src/gui/res.h docs/images/LogOrigami_Logo_BW.jpeg
	$(AM_V_GEN)$(MKDIR_P) src/gui && $(WINDRES) -I $(srcdir)/src/gui -o $@ $(srcdir)/src/gui/logami-gui.rc
src/logami-res.o: src/logami.rc src/logami.manifest src/gui/logami.ico
	$(AM_V_GEN)$(MKDIR_P) src && $(WINDRES) -I $(srcdir)/src -o $@ $(srcdir)/src/logami.rc
CLEANFILES = src/logami-res.o src/gui/res.o src/gui/gtk/resources.c src/gui/gtk/com.rondilley.logami.png

libzstd_a_CPPFLAGS = -DXXH_NAMESPACE=ZSTD_
libzstd_a_CFLAGS = $(AM_CFLAGS)
libzstd_a_SOURCES = \
  third_party/zstd/common/allocations.h \
  third_party/zstd/common/bits.h \
  third_party/zstd/common/bitstream.h \
  third_party/zstd/common/compiler.h \
  third_party/zstd/common/cpu.h \
  third_party/zstd/common/debug.c \
  third_party/zstd/common/debug.h \
  third_party/zstd/common/entropy_common.c \
  third_party/zstd/common/error_private.c \
  third_party/zstd/common/error_private.h \
  third_party/zstd/common/fse_decompress.c \
  third_party/zstd/common/fse.h \
  third_party/zstd/common/huf.h \
  third_party/zstd/common/mem.h \
  third_party/zstd/common/pool.c \
  third_party/zstd/common/pool.h \
  third_party/zstd/common/portability_macros.h \
  third_party/zstd/common/threading.c \
  third_party/zstd/common/threading.h \
  third_party/zstd/common/xxhash.c \
  third_party/zstd/common/xxhash.h \
  third_party/zstd/common/zstd_common.c \
  third_party/zstd/common/zstd_deps.h \
  third_party/zstd/common/zstd_internal.h \
  third_party/zstd/common/zstd_trace.h \
  third_party/zstd/compress/clevels.h \
  third_party/zstd/compress/fse_compress.c \
  third_party/zstd/compress/hist.c \
  third_party/zstd/compress/hist.h \
  third_party/zstd/compress/huf_compress.c \
  third_party/zstd/compress/zstd_compress.c \
  third_party/zstd/compress/zstd_compress_internal.h \
  third_party/zstd/compress/zstd_compress_literals.c \
  third_party/zstd/compress/zstd_compress_literals.h \
  third_party/zstd/compress/zstd_compress_sequences.c \
  third_party/zstd/compress/zstd_compress_sequences.h \
  third_party/zstd/compress/zstd_compress_superblock.c \
  third_party/zstd/compress/zstd_compress_superblock.h \
  third_party/zstd/compress/zstd_cwksp.h \
  third_party/zstd/compress/zstd_double_fast.c \
  third_party/zstd/compress/zstd_double_fast.h \
  third_party/zstd/compress/zstd_fast.c \
  third_party/zstd/compress/zstd_fast.h \
  third_party/zstd/compress/zstd_lazy.c \
  third_party/zstd/compress/zstd_lazy.h \
  third_party/zstd/compress/zstd_ldm.c \
  third_party/zstd/compress/zstd_ldm_geartab.h \
  third_party/zstd/compress/zstd_ldm.h \
  third_party/zstd/compress/zstdmt_compress.c \
  third_party/zstd/compress/zstdmt_compress.h \
  third_party/zstd/compress/zstd_opt.c \
  third_party/zstd/compress/zstd_opt.h \
  third_party/zstd/compress/zstd_preSplit.c \
  third_party/zstd/compress/zstd_preSplit.h \
  third_party/zstd/decompress/huf_decompress_amd64.S \
  third_party/zstd/decompress/huf_decompress.c \
  third_party/zstd/decompress/zstd_ddict.c \
  third_party/zstd/decompress/zstd_ddict.h \
  third_party/zstd/decompress/zstd_decompress_block.c \
  third_party/zstd/decompress/zstd_decompress_block.h \
  third_party/zstd/decompress/zstd_decompress.c \
  third_party/zstd/decompress/zstd_decompress_internal.h \
  third_party/zstd/zstd_errors.h \
  third_party/zstd/zstd.h

TESTS = tests/cli.sh
# A copy from Windows has no execute permissions, so start the test with sh.
TEST_EXTENSIONS = .sh
SH_LOG_COMPILER = sh
AM_TESTS_ENVIRONMENT = LOGAMI='$(abs_builddir)/logami$(EXEEXT)'; export LOGAMI;
FORMAT1 = tests/format1/related_columns.lgm tests/format1/related_ipv6.lgm tests/format1/level1.lgm tests/format1/plain.lgm \
  tests/format1/encodings1.lgm tests/format1/encodings2.lgm tests/format1/encodings3.lgm tests/format1/two_files.lgm \
  tests/format1/times.lgm tests/format1/sizes.lgm tests/format1/fractions.lgm tests/format1/sequence.lgm tests/format1/uuids.lgm
EXTRA_DIST = bootstrap m4/version.m4 LICENSE README.md docs/images/LogOrigami_Logo_BW.jpeg docs/images/LogOrigami_Logo_Text.jpeg TODO maint.mk logami.1.in src/logami.rc src/logami.manifest \
  src/gui/logami-gui.rc src/gui/logami-gui.manifest src/gui/logami.ico src/gui/icon.py src/gui/logami.png tests/gui/win32.py tests/gui/explorer.c tests/gui/gtk.c tests/gui/gtk.sh \
  src/gui/logami.icns src/gui/mac/mac.h src/gui/mac/app.m src/gui/mac/dialogs.m src/gui/mac/find.m src/gui/mac/main_mac.m src/gui/mac/main_window.m src/gui/mac/progress.m src/gui/mac/util.m src/gui/mac/view.m src/gui/mac/Info.plist src/gui/mac/bundle.sh tests/gui/mac.m tests/gui/mac.sh \
  src/gui/gtk/logami-gui.gresource.xml src/gui/gtk/com.rondilley.logami.desktop src/gui/gtk/com.rondilley.logami.xml \
  third_party/zstd/LICENSE third_party/zstd/ORIGIN tests/system.sh tests/cli.sh tests/check.sh tests/valgrind.sh tests/gprof.sh \
  tests/fuzz/roundtrip.c tests/fuzz/decode.c tests/fuzz/index.c tests/fuzz/seeds.c tests/fuzz/cover_fuzz.c tests/search/README.md tests/search/random_search.c tests/search/check.sh tests/search/reference.py tests/search/examples.py tests/search/examples.txt tests/bench/bench.py tests/bench/compare.py tests/bench/compare_setup.sh docs/COMPARISON.md tests/bench/stages.c tests/bench/system_bench.sh tests/bench/bench_tool.c docs/benchmarks/README.md \
  tests/format1/cksum $(FORMAT1) \
  tests/corpus/make_corpus.sh tests/corpus/edge_cases.py

# The tree can move to a different system, for example in a copy or on a network disk. Then configure starts
# again, with the same options. The targets below and "make all" continue in a new make with the new Makefile.
BUILT_SOURCES = check-system
DISTCLEANFILES = config.system
check-system:
	@now=`sh $(srcdir)/tests/system.sh`; if test "$$now" != "$(BUILD_SYSTEM)"; then \
	  echo "This tree was configured for $(BUILD_SYSTEM). It is now configured for $$now."; \
	  args=`sh ./config.status --config` && eval "sh $(srcdir)/configure $$args"; fi

# Measures logami on this computer. Example: make benchmark BENCH_ARGS='-m "laptop on battery"'
BENCH_DIR = docs/benchmarks
benchmark: check-system
	@$(MAKE) $(AM_MAKEFLAGS) benchmark-run
benchmark-run: logami$(EXEEXT)
	$(MKDIR_P) $(BENCH_DIR)
	CC='$(CC)' sh $(srcdir)/tests/bench/system_bench.sh -l $(abs_builddir)/logami$(EXEEXT) -o $(BENCH_DIR) $(BENCH_ARGS)

# Analysis builds. They use build/SYSTEM in the source tree. See maint.mk.
check-full search-check valgrind gprof fuzz: check-system
	cd $(srcdir) && $(GMAKE) -f maint.mk $@
.PHONY: benchmark benchmark-run check-system check-full search-check valgrind gprof fuzz

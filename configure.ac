dnl Process this file with autoconf to produce a configure script
m4_include([m4/version.m4])
AC_PREREQ([2.69])
AC_INIT([logami], VERSION_NUMBER, [ron@rondilley.com], [logami])
AC_CONFIG_SRCDIR([src/lgm.h])
AC_CONFIG_AUX_DIR([config])
AC_CONFIG_MACRO_DIR([m4])
dnl This must be before the first macro that looks for the compiler: that macro sets "-g -O2" if CFLAGS is not set.
: ${CFLAGS="-O3 -g"}
AC_USE_SYSTEM_EXTENSIONS
AM_INIT_AUTOMAKE([1.14 gnu subdir-objects dist-bzip2])
AM_SILENT_RULES([yes])

dnl The system of this build. If the tree has compiled files from a different system, config.status removes them.
AC_MSG_CHECKING([for the name of the system])
BUILD_SYSTEM=`sh "$srcdir/tests/system.sh"`
AC_MSG_RESULT([$BUILD_SYSTEM])
AC_SUBST([BUILD_SYSTEM])
AC_CONFIG_COMMANDS([config.system], [
    old=`cat config.system 2>/dev/null`
    if test "x$old" != "x$build_system" && { test -f libzstd.a || test -f src/logami-main.o || test -f src/logami-main.obj; }; then
        AC_MSG_NOTICE([removing the compiled files of a different system or zstd])
        rm -f src/*.o src/*.obj src/gui/*.o src/gui/*.obj third_party/zstd/*/*.o third_party/zstd/*/*.obj libzstd.a "logami$exeext" "logami-gui$exeext" src/gui/gtk/*.o src/gui/gtk/resources.c src/gui/mac/logami_gui-child.o
        # The lists of header files have paths of the previous system. make must read them, so keep empty files.
        for f in src/.deps/*.Po src/gui/.deps/*.Po src/gui/gtk/.deps/*.Po src/gui/mac/.deps/*.Po third_party/zstd/*/.deps/*.Po; do
            if test -f "$f"; then echo '# dummy' > "$f"; fi
        done
    fi
    echo "$build_system" > config.system
], [build_system='$BUILD_SYSTEM $zstd' exeext='$EXEEXT'])
AC_PROG_CC
AM_PROG_AS
AM_PROG_AR
AC_PROG_RANLIB
dnl maint.mk needs GNU make. On BSD, its name is gmake.
AC_CHECK_PROGS([GMAKE], [gmake make], [make])
AC_SYS_LARGEFILE

AC_SEARCH_LIBS([pthread_create], [pthread], [], [AC_MSG_ERROR([POSIX threads are necessary])])
AC_CHECK_HEADERS([sys/random.h])
AC_CHECK_FUNCS([getopt_long], [], [AC_MSG_ERROR([a necessary C library function is missing])])

dnl Windows without a POSIX layer (MinGW-w64). src/win.c has the missing functions.
AC_MSG_CHECKING([for native Windows])
AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#ifndef _WIN32
#error not Windows
#endif]], [])], [windows=yes], [windows=no])
AC_MSG_RESULT([$windows])
AM_CONDITIONAL([WINDOWS], [test "x$windows" = xyes])
AS_IF([test "x$windows" = xyes], [
    AC_CHECK_TOOL([WINDRES], [windres], [no])
    AS_IF([test "x$WINDRES" = xno], [AC_MSG_ERROR([windres is necessary on Windows])])
], [
    AC_CHECK_FUNCS([getentropy], [], [AC_MSG_ERROR([a necessary C library function is missing])])
])

dnl zstd: the source in third_party/zstd, or the library of the system. bootstrap has the same test.
AC_ARG_VAR([ZSTD_CPPFLAGS], [preprocessor flags for the zstd library of the system])
AC_ARG_VAR([ZSTD_LIBS], [linker flags for the zstd library of the system])
AC_ARG_WITH([system-zstd], [AS_HELP_STRING([--with-system-zstd],
    [use the zstd library of the system (default: only if third_party/zstd is not there)])], [], [with_system_zstd=auto])
AS_IF([test "x$with_system_zstd" = xauto],
    [AS_IF([test -f "$srcdir/third_party/zstd/zstd.h"], [with_system_zstd=no], [with_system_zstd=yes])])
AS_IF([test "x$with_system_zstd" = xno], [
    AS_IF([test ! -f "$srcdir/third_party/zstd/zstd.h"],
        [AC_MSG_ERROR([third_party/zstd is not there. Run ./bootstrap --bundled-zstd])])
    zstd=bundled
    ZSTD_CPPFLAGS='-I$(srcdir)/third_party/zstd'
    ZSTD_LIBS=
], [
    zstd=system
    AS_IF([test -z "${ZSTD_CPPFLAGS+x}"], [ZSTD_CPPFLAGS=`pkg-config --cflags libzstd 2>/dev/null`])
    AS_IF([test -z "${ZSTD_LIBS+x}"], [ZSTD_LIBS=`pkg-config --libs libzstd 2>/dev/null || echo -lzstd`])
    save_CPPFLAGS=$CPPFLAGS save_LIBS=$LIBS
    CPPFLAGS="$CPPFLAGS $ZSTD_CPPFLAGS" LIBS="$ZSTD_LIBS $LIBS"
    AC_MSG_CHECKING([for the zstd library, version 1.4.0 or later])
    AC_LINK_IFELSE([AC_LANG_PROGRAM([[#include <zstd.h>
#include <zstd_errors.h>
#if ZSTD_VERSION_NUMBER < 10400
#error too old
#endif]], [[return ZSTD_findFrameCompressedSize("", 0) == 0;]])], [AC_MSG_RESULT([yes])], [
        AC_MSG_RESULT([no])
        AC_MSG_ERROR([zstd is not available. Install the zstd library with its header files, or run ./bootstrap --bundled-zstd])])
    AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <zstd.h>
#if ZSTD_VERSION_NUMBER != 10507
#error different
#endif]], [])], [], [
        AC_MSG_WARN([the zstd library is not version 1.5.7. The .lgm files are correct, but their bytes can be different from those of other builds])])
    CPPFLAGS=$save_CPPFLAGS LIBS=$save_LIBS
])
AM_CONDITIONAL([BUNDLED_ZSTD], [test "x$zstd" = xbundled])

dnl The graphical program: Cocoa on macOS, and GTK 4 on other UNIX systems. Without them, the build makes only the command line program.
AC_ARG_VAR([GTK_CFLAGS], [compiler flags for GTK 4])
AC_ARG_VAR([GTK_LIBS], [linker flags for GTK 4])
AC_ARG_WITH([gui], [AS_HELP_STRING([--without-gui], [do not build logami-gui (default: build it on macOS, and if GTK 4.12 or later is there)])], [], [with_gui=auto])
gtk=no macos=no
AS_CASE([$BUILD_SYSTEM], [darwin-*], [AS_IF([test "x$with_gui" != xno], [
    dnl GCC does not have ARC, so this test can fail with it.
    AC_MSG_CHECKING([for Cocoa])
    cat > conftest.m <<'EOF'
#import <Cocoa/Cocoa.h>
int main(void) { void (^f)(void) = ^{ [[NSApplication sharedApplication]]; }; f(); return 0; }
EOF
    AS_IF([$CC $CFLAGS -fobjc-arc -o conftest conftest.m -framework Cocoa >&AS_MESSAGE_LOG_FD 2>&1], [macos=yes])
    AC_MSG_RESULT([$macos])
    AS_IF([test "x$macos" = xno && test "x$with_gui" = xyes], [AC_MSG_ERROR([Cocoa is not available. Use the compiler from Apple])])
])], [AS_IF([test "x$windows" = xno && test "x$with_gui" != xno], [
    AC_CHECK_PROGS([GLIB_COMPILE_RESOURCES], [glib-compile-resources], [no])
    AC_MSG_CHECKING([for GTK, version 4.12 or later])
    AS_IF([test "x$GLIB_COMPILE_RESOURCES" != xno && pkg-config --exists 'gtk4 >= 4.12' 2>/dev/null], [
        gtk=yes
        AS_IF([test -z "${GTK_CFLAGS+x}"], [GTK_CFLAGS=`pkg-config --cflags gtk4`])
        AS_IF([test -z "${GTK_LIBS+x}"], [GTK_LIBS=`pkg-config --libs gtk4`])
    ])
    AC_MSG_RESULT([$gtk])
    AS_IF([test "x$gtk" = xno && test "x$with_gui" = xyes], [AC_MSG_ERROR([GTK 4.12 or later is not available. Install it with its header files])])
])])
AM_CONDITIONAL([MACOS], [test "x$macos" = xyes])
AM_CONDITIONAL([GTK], [test "x$gtk" = xyes])

dnl TRY_CFLAG(FLAG, VARIABLE): adds the flag to the variable if the compiler and the linker accept it.
AC_DEFUN([TRY_CFLAG], [
    save_CFLAGS=$CFLAGS
    CFLAGS="$CFLAGS -Werror $1"
    AC_MSG_CHECKING([for the compiler flag $1])
    AC_LINK_IFELSE([AC_LANG_PROGRAM([], [])], [AC_MSG_RESULT([yes]); $2="$$2 $1"], [AC_MSG_RESULT([no])])
    CFLAGS=$save_CFLAGS
])

AC_ARG_ENABLE([lto], [AS_HELP_STRING([--disable-lto], [no link-time optimization])], [], [enable_lto=yes])
AS_IF([test "x$enable_lto" = xyes], [TRY_CFLAG([-flto=auto], [LTO_CFLAGS])
    AS_IF([test -z "$LTO_CFLAGS"], [TRY_CFLAG([-flto], [LTO_CFLAGS])])])

AC_ARG_ENABLE([hardening], [AS_HELP_STRING([--enable-hardening], [compiler and linker security options])], [], [enable_hardening=no])
AS_IF([test "x$enable_hardening" = xyes], [
    TRY_CFLAG([-fstack-protector-strong], [EXTRA_CFLAGS])
    TRY_CFLAG([-fstack-clash-protection], [EXTRA_CFLAGS])
    TRY_CFLAG([-fcf-protection], [EXTRA_CFLAGS])
    TRY_CFLAG([-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2], [EXTRA_CFLAGS])
    TRY_CFLAG([-fPIE -pie], [EXTRA_CFLAGS])
    TRY_CFLAG([-Wl,-z,relro,-z,now], [HARDEN_LDFLAGS])
])
AC_SUBST([LTO_CFLAGS])
AC_SUBST([EXTRA_CFLAGS])
AC_SUBST([HARDEN_LDFLAGS])

AC_CONFIG_FILES([Makefile logami.1])
AC_OUTPUT

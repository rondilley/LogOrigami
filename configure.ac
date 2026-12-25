dnl Process this file with autoconf to produce a configure script
m4_include([m4/version.m4])
AC_PREREQ([2.69])
AC_INIT([logami], VERSION_NUMBER, [ron.dilley@uberadmin.com], [logami])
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
    if test "x$old" != "x$build_system" && test -f libzstd.a; then
        AC_MSG_NOTICE([removing the compiled files of a different system])
        rm -f src/*.o src/*.obj third_party/zstd/*/*.o third_party/zstd/*/*.obj libzstd.a "logami$exeext"
        # The lists of header files have paths of the previous system. make must read them, so keep empty files.
        for f in src/.deps/*.Po third_party/zstd/*/.deps/*.Po; do
            if test -f "$f"; then echo '# dummy' > "$f"; fi
        done
    fi
    echo "$build_system" > config.system
], [build_system='$BUILD_SYSTEM' exeext='$EXEEXT'])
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

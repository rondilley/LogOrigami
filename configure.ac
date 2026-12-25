dnl Process this file with autoconf to produce a configure script
m4_include([m4/version.m4])
AC_PREREQ([2.69])
AC_INIT([logami], VERSION_NUMBER, [ron.dilley@uberadmin.com], [logami])
AC_CONFIG_SRCDIR([src/lgm.h])
AC_CONFIG_AUX_DIR([config])
AC_CONFIG_MACRO_DIR([m4])
AC_USE_SYSTEM_EXTENSIONS
AM_INIT_AUTOMAKE([1.14 gnu subdir-objects dist-bzip2])
AM_SILENT_RULES([yes])

: ${CFLAGS="-O3 -g"}
AC_PROG_CC
AM_PROG_AS
AM_PROG_AR
AC_PROG_RANLIB
AC_SYS_LARGEFILE

AC_SEARCH_LIBS([pthread_create], [pthread], [], [AC_MSG_ERROR([POSIX threads are necessary])])
AC_CHECK_HEADERS([sys/random.h])
AC_CHECK_FUNCS([getopt_long getentropy], [], [AC_MSG_ERROR([a necessary C library function is missing])])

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

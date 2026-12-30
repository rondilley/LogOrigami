/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The command line program inside the graphical program. The work runs in a second process of the same program: Cancel
   can stop it at each time, and a file with damage cannot stop the windows. */
#define main logami_main
#include "../main.c"

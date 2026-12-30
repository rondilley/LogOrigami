/* logami: a lossless compressor for logs.
   Copyright (c) 2026, Ron Dilley
   SPDX-License-Identifier: GPL-3.0-or-later. See the file COPYING. */

/* The start of the Cocoa program. The command line is the same as that of the Windows program.
     logami-gui [FOLDER | FILE.lgm ...]              the main window, or the search window with the files
     logami-gui --add | --add-here | --extract | --extract-here | --recover | --test | --index | --search | --open PATH...
     logami-gui --worker ...                         the command line program, without a window */
#import "mac.h"
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <sys/stat.h>
#include <unistd.h>

int logami_main(int argc, char **argv);

int main(int argc, char **argv) {
    static const char *const verb[] = { "--add", "--add-here", "--extract", "--extract-here", "--recover", "--test", "--index", "--search", "--open" };
    if (argc > 1 && !strcmp(argv[1], "--worker")) { child_follow(); argv[1] = (char *)"logami"; return logami_main(argc - 1, argv + 1); }
    for (int fd; (fd = open("/dev/null", O_RDWR)) >= 0;) if (fd > 2) { close(fd); break; }       /* the pipes must not be 0, 1, or 2 */
    /* bin/logami-gui is a link to the program in logami.app. The system finds the menu name and the icon only with the true path. */
    char own[4096], *real; uint32_t n = sizeof own;
    if (!_NSGetExecutablePath(own, &n) && (real = realpath(own, NULL))) { struct stat s; if (!lstat(own, &s) && S_ISLNK(s.st_mode)) execv(real, argv); free(real); }
    @autoreleasepool {
        NSMutableArray *l = [NSMutableArray new]; NSString *here = NSFileManager.defaultManager.currentDirectoryPath; int what = -1;
        if (argc > 1) for (int k = 0; k < (int)(sizeof verb / sizeof *verb); k++) if (!strcmp(argv[1], verb[k])) what = k;
        for (int i = what >= 0 ? 2 : 1; i < argc; i++) [l addObject:full_path(text_z(argv[i]), here)];       /* the work must not depend on the current folder */
        app_start(what, l);
    }
    return 0;
}

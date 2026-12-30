# The graphical program

`logami-gui` is the graphical program for `logami`. It has the usual form of an archive program such as 7-Zip. It is available for Windows 10, Windows 11, Linux, FreeBSD, and macOS. The functions are the same on all systems.

On Windows, the program is one file, `logami-gui.exe`. It does not use DLLs of the compiler. On Linux and FreeBSD, the program is `logami-gui`, and it uses the GTK 4 library of the system. On macOS, the program is `logami.app`. It uses only the libraries of the system. The program does not use `logami` or `logami.exe`.

## Build

`make` builds `logami.exe` and `logami-gui.exe` on Windows. Refer to the build instructions in `README.md`.

On Linux and FreeBSD, `make` builds `logami-gui` if GTK 4.12 or a subsequent version is on the system with its header files. On Debian and Ubuntu, the package is `libgtk-4-dev`. On FreeBSD, the packages are `gtk4` and `pkgconf`. Without GTK, `make` builds only `logami`.

On macOS, `make` builds `logami.app` with the compiler from Apple. The source is for macOS 11 or a subsequent version. The program operates on the macOS version of the build computer and on subsequent versions. For an older version, set `MACOSX_DEPLOYMENT_TARGET` before you start `./configure`.

| Option of configure | Result |
|---|---|
| `--with-gui` | Stops with an error if GTK or Cocoa is not there |
| `--without-gui` | Builds only `logami` |

## Windows of the program

| Window | Function |
|---|---|
| First window | Shows the files of a folder. For each `.lgm` file, it shows the size of the full text, the ratio, the number of lines, and the index. |
| Compress | Level, threads, name of the result, index, and verification |
| Extract | Threads, memory limit, name of the result, and recovery of a damaged file |
| Progress | Progress, time, speed, and messages for each file, with Pause and Cancel |
| Search | A maximum of 16 terms in one or more files. It shows lines, the number of lines, or templates. |
| Options | The default values. On Windows, also the menu of Windows Explorer. |
| About | The logo, the version, and the licenses |

You can also move files into the first window or the search window. Move them from Windows Explorer, the Finder, or the file manager of Linux or FreeBSD. If you open a `.lgm` file, the search window shows its first 10,000 lines.

## Options of `logami` in the graphical program

| Option of `logami` | Location |
|---|---|
| `-1` to `-9` | Compress, Level |
| `-d`, `-o` | Extract |
| `-t` | Test |
| `-f` | "If the file exists" |
| `--recover` | Recover, or the box in Extract |
| `--index` | Index, or the box in Compress |
| `--search` | Search |
| `--count`, `--summary` | Search, "Number of lines" and "Templates" |
| `--no-index` | Search, "Use the index" |
| `-T`, `-M` | Compress, Extract, and Options |
| `-v` | The messages in the progress window |
| `--verify` | Compress, "Verify" |

The option `-c` has no equivalent. To write search results to a file, use "Save results".

## Safety of the files

- The source files stay.
- The program writes each result to a temporary file in the same folder. The file gets its correct name only after the work is complete.
- Thus Cancel, an error, or a full disk does not change a file that has the same name.
- "Extract" writes no file if the source has damage. "Recover" writes the good blocks.

## Windows Explorer

In Options, you can add `logami` to the right-click menu of files and folders. You can also open `.lgm` files with this program. The program changes the registry only if you select this. The keys are only for the current user, and the program removes them when you clear the box.

On Windows 11, the items are below "Show more options".

## File managers on Linux and FreeBSD

`make install` installs a `.desktop` file, an icon, and the file type `application/x-logami` for `.lgm` files. After the installation, the desktop must read these files again:

```
sudo update-mime-database /usr/local/share/mime
sudo update-desktop-database /usr/local/share/applications
```

You can then open `.lgm` files with this program. There is no item for the right-click menu, because each file manager has a different method for it.

"Delete" moves files to the trash. The program keeps its settings in `~/.config/logami/gui.conf`.

### Messages on FreeBSD

In a terminal, the libraries for graphics can write messages such as `MESA: error: ZINK: failed to choose pdev`. This occurs on a computer without a graphics card for Vulkan, for example a virtual machine. The program operates correctly.

## macOS

`make install` installs `logami.app` in `/usr/local/Applications`, and the link `logami-gui` in `/usr/local/bin`. To use a different folder for the program, set `appsdir`:

```
sudo make install appsdir=/Applications
```

You can then open `.lgm` files from the Finder. You can also move files to the icon of the program. There is no item for the right-click menu of the Finder.

These keys operate in the first window. The menu shows all keys.

| Keys | Function |
|---|---|
| Command+O | Open a folder |
| Command+Down, Command+Up | Open the selected item, or go to the folder above |
| Command+L | Go to the field for the folder |
| Command+N | Compress |
| Command+E, Shift+Command+E | Extract, or extract in the same folder |
| Command+T | Test |
| Command+F | Search |
| Shift+Command+I | Make an index |
| Command+I | Info |
| Option+Command+C | Copy the path |
| Command+Delete | Move to the Trash |
| Command+R | Read the folder again |
| Shift+Command+Period | Show hidden files |
| Command+Comma | Options |

"Delete" moves files to the Trash. The program keeps its settings in `~/Library/Application Support/logami/gui.conf`. When you compress a folder, the program does not include `.DS_Store` files.

If you stop the program during the work, it shows a question first. It then stops the work and removes the files that are not complete.

The signature of `logami.app` has no certificate from Apple. This is sufficient on the computer that built it. On a different computer, macOS can refuse to open a copy from the internet.

## Command line

```
logami-gui [FOLDER | FILE.lgm]
logami-gui --add | --add-here | --extract | --extract-here | --recover | --test | --index | --search | --open PATH...
```

## Design

The work runs in a second process: `logami-gui --worker` is the full command line program. Thus the results have the same bytes as those of `logami`. Cancel can stop the work at all times, and a damaged file cannot stop the windows. The worker shows its progress with the option `--progress`.

| File in `src/gui` | Contents |
|---|---|
| `job.c`, `job.h` | The part for all systems: selected values, file names, command line of the worker, messages, and text of the results |
| `worker.c` | The command line program in the graphical program |
| `util.c`, `explorer.c`, `view.c` | Windows: system functions, the Explorer menu, and the view of the results |
| `main_window.c`, `dialogs.c`, `progress.c`, `find.c`, `main_win.c` | Windows: the windows |
| `gtk/main_window.c`, `gtk/dialogs.c`, `gtk/progress.c`, `gtk/find.c`, `gtk/main_gtk.c` | Linux and FreeBSD: the windows |
| `gtk/child.c` | Linux and FreeBSD: start, pause, and stop of the worker, and the memory for the text of the results |
| `gtk/util.c`, `gtk/view.c` | Linux and FreeBSD: messages, the configuration file, tables, and the view of the results |
| `gtk/com.rondilley.logami.desktop`, `gtk/com.rondilley.logami.xml` | Linux and FreeBSD: the data for the desktop |
| `mac/main_window.m`, `mac/dialogs.m`, `mac/progress.m`, `mac/find.m`, `mac/app.m`, `mac/main_mac.m` | macOS: the windows, the menu, and the start |
| `mac/child.c` | macOS: start, pause, and stop of the worker, and the memory for the text of the results |
| `mac/util.m`, `mac/view.m` | macOS: messages, the configuration file, tables, and the view of the results |
| `mac/Info.plist`, `mac/bundle.sh` | macOS: the data for the Finder, and the script that makes `logami.app` |
| `icon.py` | Makes `logami.ico` for Windows, `logami.png` for Linux and FreeBSD, and `logami.icns` for macOS. The build does not use `icon.py`. |

A program for a different system uses `job.c` and `worker.c`, and has its own windows. The GTK program is for Linux and FreeBSD. Only the start of the worker is different. The macOS program uses Cocoa.

On Linux, FreeBSD, and macOS, the worker also stops if the graphical program stops. Pause uses the signals `SIGSTOP` and `SIGCONT`.

## Tests

| Command | Function |
|---|---|
| `make -f maint.mk gui-check` | Windows: builds the programs and does the two tests below. If the shell does not find `python3`, add `PYTHON=PATH`. |
| `python tests/gui/win32.py logami-gui.exe logami.exe NEW_FOLDER` | Operates the windows, and compares each result with that of `logami`. It also does a test of the percentage in the progress window. |
| `tests/gui/explorer.c` | Does a test of the Explorer menu in a private registry file |
| `make -f maint.mk gtk-check` | Linux and FreeBSD: builds the programs and starts `tests/gui/gtk.sh`. On FreeBSD, use `gmake`. |
| `sh tests/gui/gtk.sh gtk-test logami-gui logami NEW_FOLDER` | Operates the windows, compares each result with that of `logami`, and does a test of the start and the end of the program |
| `make -f maint.mk mac-check` | macOS: builds the programs and starts `tests/gui/mac.sh` |
| `sh tests/gui/mac.sh mac-test logami.app logami NEW_FOLDER` | Operates the windows, compares each result with that of `logami`, and does a test of the start and the end of the program |

The Windows tests and the macOS test delete no files. The GTK test deletes only its large log of 500 MB, which it makes in `NEW_FOLDER`.

The GTK test must have `Xvfb`. On Debian and Ubuntu, it is in the package `xvfb`. On FreeBSD, it is in the package `xorg-vfbserver`. The test uses a display of its own. To use your screen, set `GTK_TEST_DISPLAY=1`. The windows then open on your screen, and the test can change your clipboard.

macOS has no virtual display. Thus the macOS test opens its windows on your screen for approximately 40 seconds. It does not use your clipboard, your Trash, or your settings. Each run keeps a log of approximately 500 MB in `NEW_FOLDER`. To get a picture of each window, set `LOGAMI_TEST_PICTURES` to a folder.

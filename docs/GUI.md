# The graphical program

`logami-gui` is the graphical program for `logami`. It has the usual form of an archive program such as 7-Zip. At this time it is available for Windows 10 and Windows 11.

The program is one file, `logami-gui.exe`. It does not use DLLs of the compiler, and it does not use `logami.exe`.

## Build

`make` builds `logami.exe` and `logami-gui.exe` on Windows. Refer to the build instructions in `README.md`.

## Windows of the program

| Window | Function |
|---|---|
| First window | Shows the files of a folder. For each `.lgm` file, it shows the size of the full text, the ratio, the number of lines, and the index. |
| Compress | Level, threads, name of the result, index, and verification |
| Extract | Threads, memory limit, name of the result, and recovery of a damaged file |
| Progress | Progress, time, speed, and messages for each file, with Pause and Cancel |
| Search | A maximum of 16 terms in one or more files. It shows lines, the number of lines, or templates. |
| Options | The default values, and the menu of Windows Explorer |
| About | The logo, the version, and the licenses |

You can also move files from Windows Explorer into the first window or the search window. If you open a `.lgm` file, the search window shows its first 10,000 lines.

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
| `util.c`, `explorer.c`, `view.c` | Windows functions, the Explorer menu, and the view of the results |
| `main_window.c`, `dialogs.c`, `progress.c`, `find.c`, `main_win.c` | The windows |
| `icon.py` | Makes `logami.ico`, the icon of `logami-gui.exe` and `logami.exe`. The build does not use `icon.py`. |

A program for a different system uses `job.c` and `worker.c`, and has its own windows. The plan is GTK for Linux and FreeBSD, and Cocoa for macOS.

## Tests

| Command | Function |
|---|---|
| `make -f maint.mk gui-check` | Builds the programs and does the two tests below. If the shell does not find `python3`, add `PYTHON=PATH`. |
| `python tests/gui/win32.py logami-gui.exe logami.exe NEW_FOLDER` | Operates the windows, and compares each result with that of `logami` |
| `tests/gui/explorer.c` | Does a test of the Explorer menu in a private registry file |

The tests delete no files.

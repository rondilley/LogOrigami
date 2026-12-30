# Handoff: state of logami

**Date:** 2026-12-29. **Status:** the version is 0.2.0, with file format version 1. It adds the search and the index to version 0.1.0, which the owner closed on 2026-12-26.

The comparison with other template compressors started on Windows and was completed on tars. The result is in `docs/COMPARISON.md`.

## State on 2026-12-29: start here

The search and the index are complete on Windows, Linux, macOS, and FreeBSD. Known templates are on hold, and there is no code for them.

**The graphical program.** `logami-gui` operates on Windows, Linux, FreeBSD, and macOS. `docs/GUI.md` gives its functions, design, and tests. `make -f maint.mk gui-check` does its tests on Windows, and `make -f maint.mk gtk-check` does them on Linux and FreeBSD. `make -f maint.mk mac-check` does them on macOS.

Results on Windows 11, 2026-12-29, with the source after commit `6c98052`:

| Test | Result |
|---|---|
| `tests/cli.sh` | 185 of 185 |
| `tests/gui/win32.py`, before the new test `t_percent()` | 40 of 40 |
| `tests/gui/explorer.c` | Satisfactory |
| `make distcheck` in a clean copy | Satisfactory |

**Correction of `--progress`, 2026-12-30.** The progress thread asked the system for the position in the source file. On Windows, `_telli64()` can move the position back while a different thread reads. The program then read the same data two times:

- The extraction of a small file stopped with an error in 69 of 8,448 runs. After the correction, there were no errors in 5,714 runs.
- The compression could make a file with incorrect contents and show no error. `--verify` did not find it. This occurred only in a test that asked for the position very frequently. It did not occur in 911 runs of the usual program.
- `logami-gui.exe` always uses `--progress`. Do a comparison of the `.lgm` files from an older `logami-gui.exe` with their logs before you delete the logs.
- On all systems, `source_read()` in `src/util.c` counts the bytes, and the progress thread reads only this number. Do not use the position of the file in that thread.
- If the system cannot read the source at the end of a compressed file, the message is "cannot read the source". Before, it was "unknown data after the end of the file".
- `tests/cli.sh` has two new tests for `--progress`. They cannot show the initial error each time, because it occurred only in some runs.
- `tests/gui/win32.py` does not use `BM_CLICK`, because the program did not always get the click if its window was not active.
- After the correction, `gui-check` was satisfactory in three runs, with 43 of 43 tests of the windows in each. The compressed files of 41 logs have the same bytes as before, and the speed is the same.

### The graphical program for Linux (GTK 4)

The Linux program is complete. The owner selected GTK 4. The files are in `src/gui/gtk/`, and `docs/GUI.md` gives the design. The only change in the Windows source files is the correction in `src/gui/progress.c` below.

Results on Linux, 2026-12-29, with GCC, clang, and GTK 4.22:

| Test | Result |
|---|---|
| `tests/cli.sh` | 185 of 185 |
| `tests/gui/gtk.sh` on a virtual X11 display | 78 of 78 |
| The same test with the address and undefined behavior sanitizers | 78 of 78, no errors. The leak test was off. |
| Build with `--without-gui`, and build with GTK | Satisfactory |
| `make distcheck` in a clean copy | Satisfactory |

These points are open:

- No test ran with GTK 4.12, which is the minimum version.
- The program ran on Wayland only one time, by accident. All tests but "Copy" were satisfactory. Wayland lets a program copy only after an input of the user, so do this test by hand.
- `make install` and the file type ran only in a test folder. Do a check of them on a desktop.
- `src/gui/progress.c` (Windows) has a correction: the percentage does not include the index tasks. Start `make -f maint.mk gui-check` on Windows, because this change had only a compile check on Linux. The new test `t_percent()` in `tests/gui/win32.py` examines the percentage, and it did not run at this time.
- On Windows, the first lines of a file can be more than 10,000, because the program stops only at the end of a data block.

### The graphical program for FreeBSD (GTK 4)

FreeBSD uses the same source as Linux. For the windows, no change in `src/` was necessary. Only the test changed.

Results on FreeBSD 14.2 (amd64) in a virtual machine, 2026-12-29, with clang 18 and GTK 4.16.12:

| Test | Result |
|---|---|
| `tests/cli.sh`, with zstd 1.5.6 of the system and with the zstd 1.5.7 source | 185 of 185 |
| `gmake -f maint.mk gtk-check` | 78 of 78, in three runs. Also 78 of 78 on 2026-12-30, after the last correction in `src/`. |
| The same test with the address and undefined behavior sanitizers | 78 of 78, in two runs, no errors. The leak test was off. |
| `make distcheck` in a clean copy, with `--with-gui` | Satisfactory |
| `make install` in a test folder, the `.desktop` file, and the file type | Satisfactory |

The test had these problems, and they are corrected:

- FreeBSD has no `xvfb-run`. `tests/gui/gtk.sh` starts `Xvfb` if that script is not there.
- Without a session, GLib starts a temporary D-Bus. If it stops, GLib stops the test with `SIGTERM`. The test does not use D-Bus on a display that it starts.
- The worker replaces its argument `--worker` with `logami`. For a command line of more than 256 bytes, FreeBSD shows the new text. The test looks for `--progress`.
- The test paused the worker before its work started. It then stayed in the pause. The test waits for the temporary file.

These points are open:

- GTK has an error in `gtk_path_bar_set_file_finish()`, in version 4.16.12 and in the source of 2026-12-29. If the file dialog closes while its path bar loads, GTK can stop the program. This occurred only in the test, on a computer with much work. The new test does not cause it.
- No person used the program on a desktop with FreeBSD.
- `tests/gui/gtk.sh` and `tests/gui/gtk.c` changed after the results on Linux above.

### The graphical program for macOS (Cocoa)

The files are in `src/gui/mac/`, and `docs/GUI.md` gives the design. The build makes `logami.app`. The source files for Windows and Linux did not change.

Results on macOS 27.3 with an Apple processor, 2026-12-29:

| Test | Result |
|---|---|
| `tests/cli.sh` | 185 of 185 |
| `mac-check` | 88 of 88 tests of the windows, and all tests of the start and the end |
| The tests of the windows with the address and undefined behavior sanitizers | No errors in the program |
| `search-check`, 60 seconds for each random or fuzz test | 7 of 7 `ok` |
| `check-full` | 52 of 52 files |
| Checksums in the table below | The same as on Windows and Linux, 6 of 6 |
| `make install`, `make uninstall`, and `make distcheck` in a clean copy | Satisfactory |

These points are open:

- No person did a test of the file dialogs, the movement of files with the mouse, and the keys of the menu. The test replaces the file dialogs, and it uses only three keys.
- No test ran on a processor from Intel, or on an older version of macOS.
- `configure.ac` and `Makefile.am` changed. The build on Windows and Linux did not run after this change.
- `logami.app` has no certificate from Apple. To give a copy to other persons, a certificate and a check by Apple are necessary.

**A clone is sufficient.** The build and the tests do not use files from `research/` or `tasks/`, which are not in git. The random test of the search is `tests/search/random_search.c`. Do not put a file that the build or a test uses in `research/`.

**Results on FreeBSD 14.2, 2026-12-30,** with clang 18, `gmake`, and the zstd 1.5.7 source:

| Test | Result |
|---|---|
| `tests/cli.sh` | 187 of 187 |
| `tests/cli.sh` with the sanitizer build | 187 of 187 |
| `check-full` | 41 of 41 files. The 11 private logs were not on the system. |
| `search-check`, 60 seconds for each random or fuzz test | 7 of 7 `ok` |
| `fuzz`, 60 seconds for each of the three targets | No errors: 8,125, 20,673, and 1,617 runs |
| `valgrind` 3.27.1 | 41 of 41 files, no errors and no leaks |
| `gprof` with `openssh.log` | Shows the profile |
| Checksums in the table below | The same as on the other systems, 6 of 6 |

- Before the correction, `san1`, `san2`, and `decode` stopped. For an empty list, the code added 0 to a null pointer. C11 gives no result for this. The search results were correct.
- The corrections are in `src/index.c`, `src/part.c`, and `src/search.c`. In `src/dec.c`, `dict_init()` gives memory to the list of fields, so it is not NULL.
- Do not add a test for this to the loops in `src/dec.c`. Such a test made the decompression 6% slower. The version with `dict_init()` is 1.7% slower than before, for `openssh.log` with one thread.
- `src/lex.c` (line 387) and `src/enc.c` (lines 1093 and 1228) had the same type of code. For a log that started with an empty line, the sanitizer build of `logami` stopped there, and `tests/cli.sh` showed 181 of 185 with it. The usual build was correct. `search-check` did not show this. The three lines are corrected.
- On FreeBSD, `valgrind` reports the output buffer from `setvbuf()` in `src/main.c` as "still reachable". The system library keeps this buffer until the program stops. It is not a defect of `logami`. On FreeBSD, `tests/valgrind.sh` ignores only this buffer.
- After these changes, `tests/cli.sh` also gave 187 of 187 on Windows. No test ran on Linux or macOS.

On each system, these are the commands for the tests. The section "Build and test" gives the limits of each system. On FreeBSD, use `gmake`. The table above shows which tests are open there.

```
make -s -f maint.mk -j8 all
LOGAMI=$PWD/build/$(sh tests/system.sh)/logami sh tests/cli.sh
make -f maint.mk search-check
make -f maint.mk check-full
make -f maint.mk fuzz
make -f maint.mk valgrind
```

`tests/cli.sh` must show 187 of 187. `search-check` shows `ok` or `FAILED` for each of its seven tests.

**Results on Linux, 2026-12-29.** The system was x86_64 with GCC 15.2.0, clang 21.1.8, and zstd 1.5.7. The source was commit `53a98e6` with the correction of `src/part.c` below. The files in `src/` were the same for all these tests:

| Test | Result |
|---|---|
| `tests/cli.sh` | 183 of 183 |
| `search-check`, 45 seconds for each random or fuzz test | 7 of 7 `ok` |
| `check-full` | 52 of 52 files |
| The three libFuzzer targets, 50 seconds each | No errors |
| `tests/valgrind.sh` | 52 of 52 files, no errors and no leaks |
| `make distcheck` in a new clone | Satisfactory |
| Checksums in the table below | The same as on Windows, 6 of 6 |

- The search with `pread()` operates correctly on Linux.
- The thread sanitizer found no data races in the search. `search-check` did the search 5,446 times with it. One more test, which is not in the project, did it 7,080 times in files of up to 334 blocks. Files with this number of blocks make `read_heads()` use more than one thread.
- The clang sanitizer found one defect, in `read_values()` in `src/part.c`. For a column of strings that are not in the dictionary, the code calculated a pointer from a stream that was not loaded. This is undefined behavior, but the search results were correct. The correction uses the stream `S_ILEN` from the start.
- `bootstrap` did not have the execute permission, so `./bootstrap` did not start in a new clone. A commit from Windows can remove this permission. To prevent this, run `git config core.filemode false` in the Windows repository.

**Compare the output with Windows and Linux.** The files must have the same bytes if the zstd version is the same (1.5.7). Use `logami FILE`, then `logami --index FILE.lgm`, then `cksum`:

| Log in `samples/public/` | `.lgm`: checksum/bytes | `.lgm.lgi`: checksum/bytes |
|---|---|---|
| `openssh.log` | 2219105140/310488 | 206011517/2287 |
| `linux.log` | 485885949/65164 | 1223228834/194 |
| `apache.log` | 3716345680/76580 | 2428097379/194 |

The format of the index changed on 2026-12-29. If you have an index from an earlier build, make it again with `--index`.

## Read these first

1. `docs/COMPARISON.md`: the comparison with DeLog, Denum, LogLite, and CLP.
2. `README.md`: what logami does, and the measured results.
3. `docs/HOW-IT-WORKS.md`: the method, with diagrams.
4. `docs/FORMAT.md`: file format version 1.
5. `docs/PLAN.md`: the design, the experiments, and the decisions.
6. `tasks/todo.md`: the tasks that are done and open.

## The second review (2026-12-26)

Five external AIs and seven analysis tools examined the source. The report is `.ai-reviews/2026-12-26_0037_consolidated_review.md`. It found two heap overflows in the encoder. They are corrected, and the test corpus has inputs for them.

## Rules from the owner

- Read each byte of a log only one time. One change of 2026-12-26 reads 1 MB of a block again, but only if the block has many different quoted texts. A test for a new field looks at the separators first. It uses the value from the state machine, and does not read the digits again.
- Only the owner writes to git. Do not write to git, and do not speak about it as a next step.
- Write replies and project documents in ASD-STE100. Do a check with `ste_check.py`.
- Do not include the lossless check (`--verify`) in speed tests. It is for debugging only.
- Do not use slow time functions, and do not change time zones.
- A field with only one value stays in the template as text.
- Do not use the honeypi logs. Do not write a detector for BASE64 fields.
- The private logs in `samples/` and `background/`, and the key files, must not go to external services.
- Give performance results in tables, with usual words.
- Work only on the operating system of the session. The owner moves to the other systems manually. Do not use Wine or a compiler for a different system.

## The code

| File | Contents |
|---|---|
| `src/lex.c` | One-pass state machine and fast paths |
| `src/tset.c` | Table of the templates |
| `src/lgtime.c` | Dates and times as integers |
| `src/enc.c` | Encoder: columns, relations, references to other lines, dictionaries |
| `src/dec.c` | Decoder of one block |
| `src/file.c` | File input and output, threads, and `--recover` |
| `src/search.c` | `--search`: a search for an address, a word, or a number without decompression of the full file |
| `src/index.c` | The index file `FILE.lgm.lgi` |
| `src/part.c` | Decodes only the necessary values of a block, for the search |
| `src/main.c` | Command line |
| `src/util.c`, `src/lgm.h` | Shared functions and definitions |
| `src/win.c`, `src/win.h` | System functions for Windows |
| `src/gui/job.c`, `src/gui/worker.c` | Graphical program: the part for all systems |
| `src/gui/*.c` (the other files) | Graphical program: the windows for Windows |
| `src/gui/gtk/` | Graphical program: the windows for Linux, with GTK 4 |
| `src/gui/mac/` | Graphical program: the windows for macOS, with Cocoa |
| `src/logami.rc`, `src/logami.manifest` | Windows: UTF-8 file names and long paths |

Two rules apply to each change of the encoder:

- The output must be the same for each number of threads.
- The output must not change with the random seed of the hash tables.

## Build and test

| Command | Result |
|---|---|
| `make -s -f maint.mk -j16 all` | Development build, `build/SYSTEM/logami`. `sh tests/system.sh` shows SYSTEM, for example `linux-x86_64`. |
| `make -f maint.mk check-full` | Lossless test of the sample logs and the test corpus, also with sanitizers |
| `tests/cli.sh` | 185 command line tests |
| `make -f maint.mk gtk-check` | Test of the graphical program on Linux. GTK 4 and `xvfb` must be on the system. |
| `make -f maint.mk mac-check` | Test of the graphical program on macOS. The windows open on the screen. |
| `make -f maint.mk gui-check` | Test of the graphical program on Windows |
| `make -f maint.mk search-check` | The search and the index with sanitizers, with synthetic data. clang and Python 3 must be on the system, but not libFuzzer. |
| `make -f maint.mk fuzz` | Fuzz tests |
| `make -f maint.mk valgrind` | Memory errors and leaks. valgrind must be on the system. |
| `python3 tests/bench/bench.py --logami build/linux-x86_64/logami --levels 1,3,9 --gate` | Benchmark |
| `./configure && make && make benchmark` | System data and benchmark of this computer, in `docs/benchmarks/`. It operates without the sample logs. |
| `./configure && make distcheck` | Release archive |

The lossless test, `cli.sh`, `fuzz`, and `distcheck` gave satisfactory results on Linux on 2026-12-26. These tests include time layouts 6 to 9, the field types SIZE and UUID, streams 19 and 20, and text in quotation marks as one string. valgrind ran with four small logs at levels 3 and 9, and found no errors. Do not run other work at the same time as the benchmark.

`third_party/zstd` is not in git. `./bootstrap` uses the zstd library of the system, or downloads the zstd source. `make dist` must have the source: run `./bootstrap --bundled-zstd` first.

On macOS with an Apple processor, `tests/cli.sh`, `check-full`, `make benchmark`, and `make distcheck` gave satisfactory results on 2026-12-25. The other targets have these limits:

- `fuzz` must have a clang with libFuzzer. The compiler from Apple does not have it.
- `valgrind` and `gprof` are not available. `README.md` gives an alternative for leaks.

On FreeBSD 14.2 (amd64), `make check` and `make benchmark` gave satisfactory results on 2026-12-25. `make check` ran with the zstd library of the system and with the zstd source. These notes apply to FreeBSD:

- The sanitizer builds and the fuzz tests gave no errors. The build used `clang` directly, because `gmake` was not on the system.
- FreeBSD does not use `GMON_OUT_PREFIX` for the profile files, and its `gprof` uses the option `-l` for the table of functions. `tests/gprof.sh` operates there. It stops with an error if there is no profile. This version of the script ran only on FreeBSD.
- The results of 2026-12-30 are in the section "State on 2026-12-29: start here".

On Windows 11 (x86_64, MSYS2 UCRT64, gcc 14.2.0), the tests of version 0.1.0 gave satisfactory results on 2026-12-26:

- `make check`: 133 of 133. Before this run, `tests/cli.sh` used a file with the name `nul`. This name is a device on Windows, so the result was a test failure. The new file name is `zeros`.
- 99 logs at levels 1, 3, and 9: lossless, and the same output with other numbers of threads and without fast paths.
- The five checksums of the synthetic log are the same as in the Linux report of 2026-12-26.
- `research/checks/recovery.py`: 54 of 54.
- Random logs and damaged files, with memory guard pages and traps for undefined behavior: no errors.
- A source of 4.6 GB and an `.lgm` file of 4.5 GB: correct.
- The sanitizers of clang and libFuzzer did not run, because clang was not on the system.

## Open work

Version 0.2.0 does not include this work. The first four items are the most important, because on FreeBSD only `tests/cli.sh`, `search-check`, and `gtk-check` ran after the last changes.

1. Tests of time layouts 6 and 7 on FreeBSD. The Windows, Linux, and macOS tests are complete.
2. Tests of the field types SIZE and UUID, time layouts 8 and 9, and the streams for fractions and sequence numbers on FreeBSD. The Windows, Linux, and macOS tests are complete.
3. Tests of quoted text as one string on FreeBSD. The output must be the same as on Linux. The Windows, Linux, and macOS tests are complete.
4. Tests of the changes from the second review on FreeBSD. The Windows, Linux, and macOS tests are complete. `mem_init()` and the SSE2 code have an effect only on some systems.
5. A test with web logs from other servers. The change for quoted text used only the logs in `background/`.
6. Comparison of the state machine with a version that uses only a table.

Version 0.2.0 includes the search and the index. The design is in `docs/INDEX-PLAN.md`. Steps 1 to 6 and step 8 (a log of 100 GB on a disk) are complete. Step 7 (hostile files, and the four systems) is complete on Windows, Linux, macOS, and FreeBSD.

The parts are: the reference program (`tests/search/`), the search with threads (`src/search.c`), the index file (`src/index.c`), and the decode of only the necessary values (`src/part.c`).

Step 3 is at its gate of 1.5 ms only for HDFS blocks with a small number of result lines.

Possible work, only if the owner agrees:

- A better ratio for HPC. `docs/COMPARISON.md` has the known cause.
- A build with a profile: 1% to 12% faster.
- Known templates: on hold. The owner is not sure that they help. The measurements in `docs/TEMPLATES-PLAN.md` show no important gain for the ratio or the speed. Do not start this work without a request from the owner.
- Read only the blocks of a time range.
- Less work for a log with a full dictionary. At this time, the encoder can parse such a block up to four times, one block after the other.

## Known limits

- If one block needs more than 7/16 of the memory limit, the decoder refuses it. The default limit was sufficient for all test logs, and for nine artificial inputs with very short lines. `--memory` changes the limit.
- One damaged block causes the loss of 16 MB of text or less, or 64 MB with level 9.
- If the dictionary copy also has damage, `--recover` refuses the subsequent blocks that use the missing entries.
- `--recover` must have a file, not a pipe, and it uses one thread.
- This version refuses `.lgm` files from the draft formats.
- The five key files are in this folder. It is safer to move them.

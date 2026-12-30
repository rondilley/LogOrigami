# Handoff: state of logami

**Date:** 2026-12-29. **Status:** the version is 0.2.0, with file format version 1. It adds the search and the index to version 0.1.0, which the owner closed on 2026-12-26.

The comparison with other template compressors started on Windows and was completed on tars. The result is in `docs/COMPARISON.md`.

## State on 2026-12-29: start here

The search and the index are complete on Windows and Linux. The tests on macOS and FreeBSD are open. Known templates are on hold, and there is no code for them.

**The graphical program.** `logami-gui.exe` is new and operates on Windows. The windows for the other systems are open. `docs/GUI.md` gives its functions, design, and tests. `make -f maint.mk gui-check` does its tests.

Results on Windows 11, 2026-12-29, with the source after commit `6c98052`:

| Test | Result |
|---|---|
| `tests/cli.sh` | 185 of 185 |
| `tests/gui/win32.py` | 40 of 40 |
| `tests/gui/explorer.c` | Satisfactory |
| `make distcheck` in a clean copy | Satisfactory |

### Next task: the graphical program for Linux (GTK)

No GTK code is available at this time. The owner starts this work on Linux. The windows must have the same functions as the table in `docs/GUI.md`.

**Before the start**

- The Windows work is not in a commit. The new files are `docs/GUI.md`, `src/gui/`, and `tests/gui/`. A clone does not have them until the owner makes the commit.
- On Windows, `bootstrap`, `tests/bench/compare.py`, and `tests/bench/compare_setup.sh` do not have the execute permission in the working tree. If the owner copies the tree, run `chmod +x` on these files.
- If the owner copies the tree, run `./bootstrap` and `./configure` again on Linux. The file `logami` in the project folder is a Linux program from 2026-12-25.
- Do the tests of the command line program first. `--progress` in `src/main.c` and its two tests ran only on Windows.

**What is available**

| File | Use on Linux |
|---|---|
| `src/gui/job.c`, `src/gui/job.h` | All of it: the selected values and their file, the command line of the worker, messages, file names, and result text. It has no Windows code, but no build on Linux was made. |
| `src/gui/worker.c` | `logami_main()` is the command line program. Start the same program again with `--worker` as the first argument. |
| `src/gui/logami.ico`, `src/gui/icon.py` | The icon. `icon.py` can also make a PNG file for the desktop. |
| `docs/images/LogOrigami_Logo_BW.jpeg` | The logo for the About window. The owner wants this logo there. |
| `src/gui/progress.c`, `find.c`, `main_window.c`, `dialogs.c` | Examples of the behavior. They are only for Windows. |

**What is different on Linux**

- Each system must supply `job_text_room()`. The text must not move, because one thread reads it while a different thread adds to it. On Linux, reserve the memory with `mmap()`.
- Write each result to a temporary file in the same folder, and rename it at the end. Cancel must stop the worker and remove only that temporary file.
- Pause can use `SIGSTOP` and `SIGCONT` for the worker.
- The Explorer menu has no direct equivalent. A `.desktop` file and a MIME type for `.lgm` can open files.

**Build**

- `maint.mk` compiles all files of `src/gui/*.c` on Windows. Put the GTK files in a different folder, for example `src/gui/gtk/`, or change that line.
- In `configure.ac`, find GTK with `pkg-config`. The command line program must build without GTK.
- In `Makefile.am`, the target `logami-gui` is only for Windows. Its libraries and `-mwindows` must not go into the Linux build.
- `gui-check` in `maint.mk` is only for Windows. The Linux program must have its own test, with the same comparison with the output of `logami`.

**Decision for the owner:** GTK 4 or GTK 3. GTK 4 is the version with active development. FreeBSD must also have it.

**A clone is sufficient.** The build and the tests do not use files from `research/` or `tasks/`, which are not in git. The random test of the search is `tests/search/random_search.c`. Do not put a file that the build or a test uses in `research/`.

On macOS and FreeBSD, start these commands in this sequence. The section "Build and test" gives the limits of each system.

```
make -s -f maint.mk -j8 all
LOGAMI=$PWD/build/$(sh tests/system.sh)/logami sh tests/cli.sh
make -f maint.mk search-check
make -f maint.mk check-full
make -f maint.mk fuzz
make -f maint.mk valgrind
```

`tests/cli.sh` must show 185 of 185. `search-check` shows `ok` or `FAILED` for each of its seven tests.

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
- `check-full` with the sample logs, `valgrind`, and `gprof` did not run.

On Windows 11 (x86_64, MSYS2 UCRT64, gcc 14.2.0), the tests of version 0.1.0 gave satisfactory results on 2026-12-26:

- `make check`: 133 of 133. Before this run, `tests/cli.sh` used a file with the name `nul`. This name is a device on Windows, so the result was a test failure. The new file name is `zeros`.
- 99 logs at levels 1, 3, and 9: lossless, and the same output with other numbers of threads and without fast paths.
- The five checksums of the synthetic log are the same as in the Linux report of 2026-12-26.
- `research/checks/recovery.py`: 54 of 54.
- Random logs and damaged files, with memory guard pages and traps for undefined behavior: no errors.
- A source of 4.6 GB and an `.lgm` file of 4.5 GB: correct.
- The sanitizers of clang and libFuzzer did not run, because clang was not on the system.

## Open work

Version 0.2.0 does not include this work. The first four items are the most important, because the tests of the last changes ran only on Linux and Windows.

1. Tests of time layouts 6 and 7 on macOS and FreeBSD. The Windows and Linux tests are complete.
2. Tests of the field types SIZE and UUID, time layouts 8 and 9, and the streams for fractions and sequence numbers on macOS and FreeBSD. The Windows and Linux tests are complete.
3. Tests of quoted text as one string on macOS and FreeBSD. The output must be the same as on Linux. The Windows and Linux tests are complete.
4. Tests of the changes from the second review on macOS and FreeBSD. The Windows and Linux tests are complete. `mem_init()` and the SSE2 code have an effect only on some systems.
5. A test with web logs from other servers. The change for quoted text used only the logs in `background/`.
6. Comparison of the state machine with a version that uses only a table.

Version 0.2.0 includes the search and the index. The design is in `docs/INDEX-PLAN.md`. Steps 1 to 6 and step 8 (a log of 100 GB on a disk) are complete. Step 7 (hostile files, and the four systems) is complete on Windows and Linux: start `make -f maint.mk search-check` on macOS and FreeBSD.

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

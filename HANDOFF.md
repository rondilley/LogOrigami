# Handoff: state of logami

**Date:** 2026-12-26. **Status:** version 0.1.0 is complete, with file format version 1. The owner closed it on this date.

The comparison with other template compressors started on Windows and was completed on tars. The result is in `docs/COMPARISON.md`.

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
| `tests/cli.sh` | 133 command line tests |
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

## Work after version 0.1.0

Version 0.1.0 does not include this work. The first four items are the most important, because the tests of the last changes ran only on Linux and Windows.

1. Tests of time layouts 6 and 7 on macOS and FreeBSD. The Windows and Linux tests are complete.
2. Tests of the field types SIZE and UUID, time layouts 8 and 9, and the streams for fractions and sequence numbers on macOS and FreeBSD. The Windows and Linux tests are complete.
3. Tests of quoted text as one string on macOS and FreeBSD. The output must be the same as on Linux. The Windows and Linux tests are complete.
4. Tests of the changes from the second review on macOS and FreeBSD. The Windows and Linux tests are complete. `mem_init()` and the SSE2 code have an effect only on some systems.
5. A test with web logs from other servers. The change for quoted text used only the logs in `background/`.
6. Comparison of the state machine with a version that uses only a table.

Possible work, only if the owner agrees:

- A better ratio for HPC. `docs/COMPARISON.md` has the known cause.
- A build with a profile: 1% to 12% faster.
- An index of compressed files, and a search function that uses it, as in `logpi`. The owner selected this as the next feature. `TODO` has the details.
- Read only the blocks of a time range.
- Less work for a log with a full dictionary. At this time, the encoder can parse such a block up to four times, one block after the other.

## Known limits

- If one block needs more than 7/16 of the memory limit, the decoder refuses it. The default limit was sufficient for all test logs, and for nine artificial inputs with very short lines. `--memory` changes the limit.
- One damaged block causes the loss of 16 MB of text or less, or 64 MB with level 9.
- If the dictionary copy also has damage, `--recover` refuses the subsequent blocks that use the missing entries.
- `--recover` must have a file, not a pipe, and it uses one thread.
- This version refuses `.lgm` files from the draft formats.
- The five key files are in this folder. It is safer to move them.

# Handoff: state of logami

**Date:** 2026-12-26. **Status:** steps 1 to 4 of the plan and file format version 1 are complete. Step 5 (release) is open.

The comparison with other template compressors started on Windows and was completed on tars. The result is in `docs/COMPARISON.md`.

## Read these first

1. `docs/COMPARISON.md`: the comparison with DeLog, Denum, LogLite, and CLP.
2. `README.md`: what logami does, and the measured results.
3. `docs/FORMAT.md`: file format version 1.
4. `docs/PLAN.md`: the design, the experiments, and the decisions.
5. `tasks/todo.md`: the tasks that are done and open.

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
| `tests/cli.sh` | 116 command line tests |
| `make -f maint.mk fuzz` | Fuzz tests |
| `make -f maint.mk valgrind` | Memory errors and leaks. valgrind must be on the system. |
| `python3 tests/bench/bench.py --logami build/linux-x86_64/logami --levels 1,3,9 --gate` | Benchmark |
| `./configure && make && make benchmark` | System data and benchmark of this computer, in `docs/benchmarks/`. It operates without the sample logs. |
| `./configure && make distcheck` | Release archive |

The lossless test, `cli.sh`, `fuzz`, and `distcheck` gave satisfactory results on Linux on 2026-12-26. These tests include time layouts 6 to 9, the field types SIZE and UUID, streams 19 and 20, and text in quotation marks as one string. valgrind did not run with this code. Do not run other work at the same time as the benchmark.

`third_party/zstd` is not in git. `./bootstrap` uses the zstd library of the system, or downloads the zstd source. `make dist` must have the source: run `./bootstrap --bundled-zstd` first.

On macOS with an Apple processor, `tests/cli.sh`, `check-full`, `make benchmark`, and `make distcheck` gave satisfactory results on 2026-12-25. The other targets have these limits:

- `fuzz` must have a clang with libFuzzer. The compiler from Apple does not have it.
- `valgrind` and `gprof` are not available. `README.md` gives an alternative for leaks.

On FreeBSD 14.2 (amd64), `make check` and `make benchmark` gave satisfactory results on 2026-12-25. `make check` ran with the zstd library of the system and with the zstd source. These notes apply to FreeBSD:

- The sanitizer builds and the fuzz tests gave no errors. The build used `clang` directly, because `gmake` was not on the system.
- `check-full` with the sample logs, `valgrind`, and `gprof` did not run.

## Open work

1. Tests of time layouts 6 and 7 on macOS and FreeBSD. The Windows and Linux tests are complete.
2. Tests of the field types SIZE and UUID, time layouts 8 and 9, and the streams for fractions and sequence numbers on Windows, macOS, and FreeBSD. The Linux tests are complete.
3. Tests of quoted text as one string on Windows, macOS, and FreeBSD. The output must be the same as on Linux.
4. A test with web logs from other servers. The change for quoted text used only the logs in `background/`.
5. Comparison of the state machine with a version that uses only a table.

Possible work, only if the owner agrees:

- Larger blocks for `-9`. One web log became 5% larger with 64 MB blocks, so the cause must be found first.
- One list of large numbers for each block (HDFS). `docs/COMPARISON.md` has the measured effect of the two changes.
- A better ratio for HPC. `docs/COMPARISON.md` has the known cause.
- Memory pages of 2 MB for small logs: 6% to 15% faster, 10 to 20 MB more memory.
- A build with a profile: 1% to 12% faster.
- Read only the blocks of a time range.
- A second review by external AIs, for the code after the first review.

## Known limits

- One damaged block causes the loss of 16 MB of text or less.
- If the dictionary copy also has damage, `--recover` refuses the subsequent blocks that use the missing entries.
- `--recover` must have a file, not a pipe, and it uses one thread.
- This version refuses `.lgm` files from the draft formats.
- The five key files are in this folder. It is safer to move them.

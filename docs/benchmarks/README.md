# Benchmarks on different systems

Each system has two files in this directory:

- `NAME.md`: the report, with the system data, the speeds, the memory use, and the checksums.
- `NAME.csv`: all measured values.

`NAME` contains the system, the CPU, and the time (UTC) of the test.

## Make a report

You must have a C compiler. zstd is optional, but it gives a comparison.

On Windows, use the "MSYS2 UCRT64" shell. The primary `README.md` shows how to install the compiler.

```
./configure
make
make benchmark
```

1. Stop other programs that use the CPU.
2. Connect a laptop to its power supply.
3. Do the commands above.

To give options to the script, use `BENCH_ARGS`:

```
make benchmark BENCH_ARGS='-a -m "Raspberry Pi 5 with fan"'
```

| Option | Result |
|---|---|
| `-a` | Also measures `gzip -6`, `xz -6`, and `zstd -19` (slow) |
| `-n RUNS` | Smallest number of measured runs. The default is 5. Short runs are repeated for 1 second. |
| `-s MB` | Size of the log for one thread. The default is 128. |
| `-t MB` | Size of the log for more threads. The default is 512. |
| `-m TEXT` | Adds a remark to the report |
| `-o DIR` | Writes the results to a different directory |
| `LOG ...` | Also measures these logs |

The temporary files use 900 MB of disk space with the default values. To use a different disk, set `TMPDIR`.

## Windows

Some data on Windows is from different sources:

- The CPU time is the number of CPU cycles divided by the frequency of the time counter. The usual CPU time of Windows has steps of 15.6 ms, which is too large for short runs.
- The memory is the largest working set of the program.
- The CPU load is the average number of busy CPUs in one second. On UNIX systems, it is the average of one minute.
- The CPU frequency is the nominal value, not the maximum.

## FreeBSD

FreeBSD includes the `zstd` program, so no package is necessary for the comparison. That version can be different from the zstd in logami. The report does not show the cache values. It shows the CPU frequency only if FreeBSD gives it, which is usually not the case in a virtual machine.

## macOS

Some data on macOS is different:

- The report shows the number of cores of each type, for example "2 Super + 4 Performance + 6 Efficiency". macOS selects the core for each thread. Thus the speed does not increase equally with each thread.
- The cache values are those of the fastest type of core.
- Apple processors do not give a maximum frequency, so the report does not show it.
- The script starts `caffeinate`, which prevents sleep until the script stops.
- macOS does not include zstd. To get the comparison, install it, for example with `brew install zstd`.

## Compare the systems

This command writes one table with all the results in this directory:

```
tests/bench/system_bench.sh -c
```

It gives a caution if two systems did not write the same compressed bytes. Compare only results with the same log size.

Look at "Compiler flags" in each report before you compare speeds. The first reports from Linux and Windows used `-O2`. The reports from macOS and FreeBSD, and the second reports from Linux and Windows, used `-O3`, which is the default at this time.

The two Linux reports of 2026-12-26 are from newer versions of logami than the other reports. The encoder changed, so the checksums of its compressed files are different. Level 9 uses blocks of 64 MB, so it uses more memory.

The report of 18:17 is from the last version. The report of 16:26 is from the version before the larger value tables. These are the differences for the synthetic log with one thread:

| Value | 16:26 | 18:17 |
|---|---|---|
| Compressed bytes, level 3 | 9195763 | 9181122 |
| Compressed bytes, level 9 | 8664556 | 8680074 |
| Compression at level 3 | 333 MB/s | 345 MB/s |
| Compression at level 9 | 90 MB/s | 93 MB/s |

The decompression speeds are not in this table, because their difference between runs was as large as 20%.

## What the script does

1. It collects the data of the hardware and the operating system.
2. It runs the command line tests.
3. It makes a synthetic log, which is the same on each system.
4. It compresses and decompresses the log with each program, and compares the result with the source.
5. It measures the speed and the memory, with one thread and then with more threads.

The exit code is 0 if there are no failures of logami.

The report does not contain the host name, user names, addresses, or serial numbers. It contains the file names of the logs that you give, but not their text.

The synthetic log has more random values than most logs from computers in operation. Thus its speed and its ratio are lower than those in the primary `README.md`.

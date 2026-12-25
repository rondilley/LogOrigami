# logami

by Ron Dilley <ron.dilley@uberadmin.com>

logami is a lossless compressor for text logs. It is a small command line program for UNIX systems, in C.

Logs contain the same text again and again. logami finds the constant text of each line (the template) one time. It stores the times, numbers, and addresses as integers, in columns. Then it compresses the columns with zstd, which is part of the program.

## Results

These results are from 14 logs with a total of 211 MB, on one core of an AMD Zen 5 processor. The speed is source bytes for each second of CPU time.

| Program | Times smaller | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB |
|---|---|---|---|---|---|
| logami -1 | 50.1 | 834 | 1651 | 41 | 28 |
| logami -3 | 61.0 | 585 | 1728 | 55 | 28 |
| logami -9 | 65.6 | 105 | 1624 | 70 | 28 |
| zstd -3 | 14.9 | 763 | 1295 | 7 | 7 |
| zstd -19 | 24.2 | not measured | not measured | 92 | 13 |
| xz -6 | 21.8 | not measured | not measured | 95 | 11 |

All values in this table are from one run (2026-12-25). Between runs, the speeds are different by some percent. For zstd -3, compression was between 682 and 773 MB/s in six runs.

With more threads, on one log of 960 MB, level 3:

| Threads | Compress MB/s | Decompress MB/s | Compress memory MB |
|---|---|---|---|
| 1 | 763 | 2924 | 51 |
| 2 | 1360 | 5100 | 102 |
| 4 | 2346 | 7597 | 197 |
| 8 | 4021 | 12599 | 384 |
| 16 | 4905 | 13375 | 760 |

Three of the logs are public samples from the LogHub collection:

| Log | zstd -3 | zstd -19 | xz -6 | logami -3 | logami -9 |
|---|---|---|---|---|---|
| apache | 18.9 | 28.8 | 28.4 | 67.1 | 70.4 |
| linux | 12.3 | 19.6 | 20.0 | 35.8 | 37.6 |
| openssh | 14.5 | 26.1 | 22.2 | 103.1 | 112.7 |

If the lines of a log are all different, the ratio is near that of zstd.

## Status

The file format is version 1 (refer to `docs/FORMAT.md`). Each subsequent version of logami must read it. The program is not released at this time.

The tests ran on Linux only.

## Install

To build a release archive, you must have a C compiler and `make`:

```
./configure
make
make check
sudo make install
```

For a source tree from the repository, install autoconf and automake, then run `./bootstrap` first.

| Option of configure | Result |
|---|---|
| `--prefix=DIR` | Installs below `DIR`. The default is `/usr/local`. |
| `--enable-hardening` | Adds compiler and linker flags that help against attacks |
| `--disable-lto` | Does not use link-time optimization |

## Use

```
logami FILE                compress FILE to FILE.lgm
logami -d FILE.lgm         decompress
logami -t FILE.lgm         do a test of the file
logami -dc FILE.lgm        decompress to stdout
logami -v FILE             compress, and show the ratio, the speed, and the memory
journalctl | logami > journal.lgm
logami -T 2 FILE           use two threads
logami --recover FILE.lgm  decompress a file with damage
```

The default number of threads is half of the CPUs, 8 at most. Each thread uses approximately 50 MB of memory. The compressed file is the same for each number of threads.

logami always keeps the source file. For the full list of flags, refer to `logami --help` or to the manual page.

## How logami keeps your data safe

- Each block has a checksum of its source text. After decompression, the text must agree with that checksum, or logami stops with an error.
- Checksums also find damage in the headers and in the compressed data.
- `--recover` writes all good blocks of a file with damage and shows which blocks are lost. One damaged block causes the loss of 16 MB of text or less. The file contains a second copy of the dictionary for this.
- The decoder does a check of each length, count, and ID before it uses it.

## Development

These targets are for a source tree with the test logs in `samples/`. The logs are not in the release archive.

| Command | Result |
|---|---|
| `make check` | Command line tests. They make their own data. |
| `make check-full` | Lossless test of all sample logs, also with sanitizers (with clang) |
| `make fuzz` | Fuzz tests of the encoder and the decoder (with clang) |
| `make valgrind` | Memory errors and leaks |
| `make gprof` | Time for each function |
| `make benchmark` | Measures logami on this computer and writes a report. It operates without `samples/`. |
| `make distcheck` | Makes a release archive and tests it |

Results from different systems are in `docs/benchmarks/`. The file `docs/benchmarks/README.md` tells how to make a report.

The file format is in `docs/FORMAT.md`.

## License

GNU General Public License, version 3 or a subsequent version. Refer to the file `COPYING`. The directory `third_party/zstd` contains zstd, which has a BSD license.

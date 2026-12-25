# logami on AMD RYZEN AI MAX+ 395 w/ Radeon 8060S

**Date:** 2026-12-25 15:53 UTC. **Result:** no failures.

## System

| Item | Value |
|---|---|
| Operating system | Ubuntu 26.04.1 LTS |
| Kernel | Linux 7.0.0-44-generic |
| Architecture | x86_64 |
| CPU | AMD RYZEN AI MAX+ 395 w/ Radeon 8060S |
| CPU cores | 16 |
| CPU threads | 32 |
| Maximum CPU frequency | 5188 MHz |
| CPU frequency control | powersave |
| CPU functions | sse4_2 avx2 bmi2 avx512f avx512bw |
| L1 data cache | 48K |
| L2 cache | 1024K |
| L3 cache | 32768K |
| Memory | 63053 MiB |
| Memory page size | 4096 bytes |
| Large memory pages | madvise |
| Power supply | mains |
| CPU load before and after | 0.68 and 3.97 |

## Programs

| Item | Value |
|---|---|
| logami | logami 0.1.0 |
| logami program file | 5960424 bytes |
| C compiler on this system | cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| Compiler flags | -g -O2 -flto=auto |
| zstd | *** Zstandard CLI (64-bit) v1.5.7 by Yann Collet *** |
| xz | xz (XZ Utils) 5.8.3 |
| gzip | gzip 1.14 |
| Command line tests | 91 of 91 command line tests are correct |

## One thread: synthetic log (128 MB)

| Program | Times smaller | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|
| logami -1 | 13.1 | 514 | 1698 | 45 | 32 | 1% | 27% |
| logami -3 | 13.9 | 322 | 1736 | 54 | 32 | 4% | 2% |
| logami -9 | 14.4 | 86 | 1398 | 68 | 32 | 4% | 12% |
| zstd -3 | 5.3 | 390 | 1467 | 7 | 6 | 2% | 0% |
| gzip -6 | 5.7 | 81 | 701 | 2 | 2 | one run | one run |
| xz -6 | 8.0 | 4 | 316 | 88 | 10 | one run | one run |
| zstd -19 | 7.9 | 3 | 1646 | 93 | 12 | one run | one run |

## One thread: apache.log (5 MB)

| Program | Times smaller | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|
| logami -1 | 59.4 | 790 | 2440 | 11 | 10 | 30% | 5% |
| logami -3 | 67.1 | 708 | 2144 | 13 | 10 | 6% | 6% |
| logami -9 | 70.4 | 138 | 2228 | 14 | 10 | 6% | 5% |
| zstd -3 | 18.9 | 876 | 1894 | 7 | 5 | 5% | 3% |
| gzip -6 | 19.5 | 249 | 1700 | 2 | 2 | one run | one run |
| xz -6 | 28.4 | 15 | 577 | 54 | 7 | one run | one run |
| zstd -19 | 28.8 | 5 | 1710 | 88 | 7 | one run | one run |

## One thread: linux.log (2 MB)

| Program | Times smaller | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|
| logami -1 | 33.3 | 419 | 1031 | 9 | 6 | 35% | 55% |
| logami -3 | 35.8 | 357 | 1447 | 11 | 8 | 13% | 2% |
| logami -9 | 37.6 | 49 | 1013 | 13 | 8 | 3% | 19% |
| zstd -3 | 12.3 | 583 | 1257 | 7 | 5 | 6% | 6% |
| gzip -6 | 10.1 | 161 | 1083 | 2 | 2 | one run | one run |
| xz -6 | 20.0 | 9 | 459 | 37 | 4 | one run | one run |
| zstd -19 | 19.6 | 4 | 1036 | 86 | 5 | one run | one run |

## One thread: openssh.log (32 MB)

| Program | Times smaller | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|
| logami -1 | 78.1 | 968 | 2725 | 38 | 27 | 6% | 15% |
| logami -3 | 103.1 | 611 | 2728 | 44 | 27 | 6% | 17% |
| logami -9 | 112.7 | 135 | 2571 | 46 | 27 | 0% | 27% |
| zstd -3 | 14.5 | 865 | 2404 | 7 | 6 | 1% | 3% |
| gzip -6 | 15.6 | 243 | 2152 | 2 | 2 | one run | one run |
| xz -6 | 22.2 | 9 | 724 | 91 | 10 | one run | one run |
| zstd -19 | 26.1 | 4 | 2089 | 92 | 12 | one run | one run |

## More threads: synthetic log (512 MB), level 3

| Threads | Compress MB/s | Times faster | Decompress MB/s | Times faster | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|---|
| 1 | 352 | 1.0 | 1842 | 1.0 | 57 | 33 | 1% | 1% |
| 2 | 617 | 1.8 | 2953 | 1.6 | 116 | 62 | 0% | 2% |
| 4 | 1072 | 3.0 | 4856 | 2.6 | 226 | 122 | 3% | 5% |
| 8 | 1795 | 5.1 | 7915 | 4.3 | 439 | 250 | 1% | 3% |
| 16 | 2264 | 6.4 | 9714 | 5.3 | 864 | 481 | 3% | 4% |
| 32 | 2056 | 5.8 | 8647 | 4.7 | 1255 | 630 | 1% | 9% |

## How the values are measured

- Each speed is the median of 5 or more runs, after one run that is not measured. 1 MB is 1,000,000 bytes of source text.
- One thread: source bytes for each second of CPU time. More threads: source bytes for each second of elapsed time.
- The difference is the range of the middle half of the runs, as a part of the median. If it is large, other programs used the computer.
- The programs read a file that is in memory, and they write to `/dev/null`. Thus the disk has no effect.
- The synthetic log is the same on each system. It has more random values than most logs from computers in operation. Thus its speed and its ratio are usually lower.

## Checksums

These values must be the same on each system, if the logami version and the log size are the same.

| Data | Bytes | cksum |
|---|---|---|
| Synthetic log, one thread | 128000000 | 1716929430 |
| logami -1, log for one thread | 9782490 | 221889086 |
| logami -3, log for one thread | 9195657 | 4102152624 |
| logami -9, log for one thread | 8895994 | 4139954628 |
| logami -3, log for more threads | 36726952 | 3158315215 |

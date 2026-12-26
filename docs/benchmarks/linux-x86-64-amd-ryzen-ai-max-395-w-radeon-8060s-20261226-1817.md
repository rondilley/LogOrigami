# logami on AMD RYZEN AI MAX+ 395 w/ Radeon 8060S

**Date:** 2026-12-26 18:18 UTC. **Result:** no failures.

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
| CPU load before and after | 1.96 and 3.26 |

## Programs

| Item | Value |
|---|---|
| logami | logami 0.1.0 |
| logami program file | 7763848 bytes |
| C compiler on this system | gcc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| Compiler flags | -O3 -g -flto=auto |
| zstd | *** Zstandard CLI (64-bit) v1.5.7 by Yann Collet *** |
| Command line tests | 133 of 133 command line tests are correct |

## One thread: synthetic log (128 MB)

| Program | Times smaller | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|
| logami -1 | 13.1 | 490 | 1674 | 63 | 36 | 1% | 14% |
| logami -3 | 13.9 | 345 | 1652 | 83 | 37 | 1% | 12% |
| logami -9 | 14.7 | 93 | 1417 | 290 | 121 | 1% | 10% |
| zstd -3 | 5.3 | 385 | 1407 | 7 | 6 | 1% | 5% |

## More threads: synthetic log (512 MB), level 3

| Threads | Compress MB/s | Times faster | Decompress MB/s | Times faster | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|---|
| 1 | 344 | 1.0 | 1927 | 1.0 | 82 | 37 | 2% | 0% |
| 2 | 618 | 1.8 | 3144 | 1.6 | 149 | 70 | 1% | 3% |
| 4 | 1077 | 3.1 | 5318 | 2.8 | 281 | 135 | 2% | 6% |
| 8 | 1791 | 5.2 | 8403 | 4.4 | 545 | 266 | 1% | 8% |
| 16 | 2294 | 6.7 | 11659 | 6.0 | 1052 | 527 | 0% | 8% |
| 32 | 2092 | 6.1 | 9834 | 5.1 | 1469 | 716 | 3% | 4% |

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
| logami -3, log for one thread | 9181122 | 4088385829 |
| logami -9, log for one thread | 8680074 | 2191629962 |
| logami -3, log for more threads | 36654510 | 140768321 |

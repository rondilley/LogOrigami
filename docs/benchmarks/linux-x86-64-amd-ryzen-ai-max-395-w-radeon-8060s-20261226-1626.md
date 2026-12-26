# logami on AMD RYZEN AI MAX+ 395 w/ Radeon 8060S

**Date:** 2026-12-26 16:27 UTC. **Result:** no failures.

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
| CPU load before and after | 0.26 and 2.50 |

## Programs

| Item | Value |
|---|---|
| logami | logami 0.1.0 |
| logami program file | 7763568 bytes |
| C compiler on this system | gcc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 |
| Compiler flags | -O3 -g -flto=auto |
| zstd | *** Zstandard CLI (64-bit) v1.5.7 by Yann Collet *** |
| Command line tests | 131 of 131 command line tests are correct |

## One thread: synthetic log (128 MB)

| Program | Times smaller | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|
| logami -1 | 13.1 | 495 | 1857 | 64 | 36 | 3% | 20% |
| logami -3 | 13.9 | 333 | 1890 | 83 | 37 | 2% | 1% |
| logami -9 | 14.8 | 90 | 1719 | 294 | 121 | 2% | 3% |
| zstd -3 | 5.3 | 381 | 1459 | 7 | 6 | 3% | 2% |

## More threads: synthetic log (512 MB), level 3

| Threads | Compress MB/s | Times faster | Decompress MB/s | Times faster | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|---|
| 1 | 352 | 1.0 | 1783 | 1.0 | 82 | 37 | 0% | 6% |
| 2 | 628 | 1.8 | 3439 | 1.9 | 147 | 70 | 0% | 9% |
| 4 | 1105 | 3.1 | 5468 | 3.1 | 282 | 135 | 1% | 8% |
| 8 | 1834 | 5.2 | 8506 | 4.8 | 542 | 265 | 1% | 8% |
| 16 | 2233 | 6.3 | 11638 | 6.5 | 1050 | 527 | 3% | 6% |
| 32 | 2078 | 5.9 | 9973 | 5.6 | 1516 | 698 | 1% | 8% |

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
| logami -3, log for one thread | 9195763 | 2988368888 |
| logami -9, log for one thread | 8664556 | 2223115903 |
| logami -3, log for more threads | 36727588 | 2166330698 |

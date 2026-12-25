# logami on Intel(R) Core(TM) i9-9900X CPU @ 3.50GHz

**Date:** 2026-12-25 16:52 UTC. **Result:** no failures.

## System

| Item | Value |
|---|---|
| Operating system | Windows 11 Pro 26H2 |
| Kernel | Windows build 26300 |
| Architecture | x86_64 |
| CPU | Intel(R) Core(TM) i9-9900X CPU @ 3.50GHz |
| CPU cores | 10 |
| CPU threads | 20 |
| Maximum CPU frequency | 3504 MHz (nominal) |
| CPU frequency control | Balanced |
| CPU functions | sse4_2 avx2 bmi2 avx512f avx512bw |
| L1 data cache | 32 KiB |
| L2 cache | 1024 KiB |
| L3 cache | 19712 KiB |
| Memory | 261817 MiB |
| Memory page size | 4096 bytes |
| Virtual machine or container | no but a hypervisor is active |
| Power supply | mains |
| CPU load before and after | 3.11 and 2.02 |

## Programs

| Item | Value |
|---|---|
| logami | logami 0.1.0 |
| logami program file | 6309285 bytes |
| C compiler on this system | cc.exe (Rev2 Built by MSYS2 project) 14.2.0 |
| Compiler flags | -g -O2 -flto=auto |
| zstd | *** Zstandard CLI (64-bit) v1.5.6 by Yann Collet *** |
| xz | xz (XZ Utils) 5.6.3 |
| gzip | gzip 1.13 |
| Command line tests | 91 of 91 command line tests are correct |

## One thread: synthetic log (128 MB)

| Program | Times smaller | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|
| logami -1 | 13.1 | 207 | 517 | 48 | 33 | 1% | 2% |
| logami -3 | 13.9 | 152 | 526 | 57 | 34 | 0% | 1% |
| logami -9 | 14.4 | 39 | 527 | 72 | 34 | 2% | 2% |
| zstd -3 | 5.3 | 206 | 744 | 10 | 9 | 0% | 1% |
| gzip -6 | 5.7 | 45 | 218 | 8 | 8 | one run | one run |
| xz -6 | 8.0 | 2 | 148 | 94 | 16 | one run | one run |
| zstd -19 | 7.9 | 2 | 851 | 95 | 15 | one run | one run |

## More threads: synthetic log (512 MB), level 3

| Threads | Compress MB/s | Times faster | Decompress MB/s | Times faster | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|---|
| 1 | 157 | 1.0 | 573 | 1.0 | 57 | 35 | 0% | 0% |
| 2 | 295 | 1.9 | 983 | 1.7 | 113 | 63 | 1% | 1% |
| 4 | 518 | 3.3 | 1574 | 2.7 | 217 | 120 | 1% | 1% |
| 8 | 807 | 5.1 | 2289 | 4.0 | 424 | 237 | 2% | 5% |
| 16 | 932 | 5.9 | 2999 | 5.2 | 827 | 467 | 2% | 5% |
| 20 | 996 | 6.3 | 3189 | 5.6 | 972 | 522 | 2% | 2% |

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

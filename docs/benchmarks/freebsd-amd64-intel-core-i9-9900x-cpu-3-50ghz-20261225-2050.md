# logami on Intel(R) Core(TM) i9-9900X CPU @ 3.50GHz

**Date:** 2026-12-25 20:52 UTC. **Result:** no failures.

## System

| Item | Value |
|---|---|
| Operating system | FreeBSD 14.2-RELEASE |
| Kernel | FreeBSD 14.2-RELEASE |
| Architecture | amd64 |
| CPU | Intel(R) Core(TM) i9-9900X CPU @ 3.50GHz |
| CPU cores | 2 |
| CPU threads | 2 |
| Memory | 8149 MiB |
| Memory page size | 4096 bytes |
| Virtual machine or container | vmware |
| Power supply | mains |
| CPU load before and after | 0.70 and 1.53 |

## Programs

| Item | Value |
|---|---|
| logami | logami 0.1.0 |
| logami program file | 4529032 bytes |
| C compiler on this system | FreeBSD clang version 18.1.6 (https://github.com/llvm/llvm-project.git llvmorg-18.1.6-0-g1118c2e05e67) |
| Compiler flags | -O3 -g -flto=auto |
| zstd | *** zstd command line interface 64-bits v1.5.2 by Yann Collet *** |
| Command line tests | 91 of 91 command line tests are correct |

## One thread: synthetic log (128 MB)

| Program | Times smaller | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|
| logami -1 | 13.1 | 201 | 547 | 52 | 35 | 7% | 1% |
| logami -3 | 13.9 | 143 | 585 | 64 | 36 | 1% | 2% |
| logami -9 | 14.4 | 38 | 581 | 91 | 36 | 0% | 6% |
| zstd -3 | 5.3 | 200 | 860 | 6 | 6 | 1% | 2% |

## More threads: synthetic log (512 MB), level 3

| Threads | Compress MB/s | Times faster | Decompress MB/s | Times faster | Compress memory MB | Decompress memory MB | Compress difference | Decompress difference |
|---|---|---|---|---|---|---|---|---|
| 1 | 146 | 1.0 | 618 | 1.0 | 64 | 36 | 1% | 1% |
| 2 | 258 | 1.8 | 1038 | 1.7 | 136 | 67 | 0% | 3% |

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

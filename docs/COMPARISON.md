# Comparison with other template compressors

**Date:** 2026-12-26. **Computer:** AMD Ryzen AI Max+ 395 (Zen 5), Ubuntu, GCC 15.2.

The work started on Windows 11. The Linux ratios of the first six logs agree with the Windows ratios. The first comparison used an earlier version of logami. Subsequent changes made the ratios of most new logs better.

## Result

- **Six logs that had no part in the work on logami:** `logami -9` has a mean ratio of 77.0, and DeLog has 72.7. `logami -9` is better on four of the six logs. DeLog is better on HDFS and Windows. Use this result to compare the programs. The other two groups of logs give logami an advantage.
- **Web logs:** on ten private Apache access logs, `logami -9` has a mean ratio of 46.7, and the best variant of DeLog has 38.2. These logs had an effect on logami.
- On eight logs that had an effect on logami after its first development, `logami -9` has a mean ratio of 61.6, and DeLog has 52.0. `logami -9` is better on seven of these logs. On HPC, the two are almost equal: the difference is less than the usual change of DeLog between runs.
- DeLog has regular expressions for each of these public logs. It selects them by the name of the log. Without them, its ratio is 44.7, and `logami -9` is better on all eight logs.
- On the nine logs from the development of logami, `logami -9` is better than DeLog on all nine. Do not use these logs to compare the programs.
- `logami -3` compresses 8 times faster than DeLog. Its ratio is 8% higher on the eight logs, and 4% lower on the six logs.
- Denum is not lossless on these logs.

## Ratio

The values show how many times smaller the compressed file is. The means are geometric.

| Log | MB | logami -3 | logami -9 | DeLog | DeLog, no rules | DeLog-L | Denum (loses data) | LogLite + xz | CLP -19 | zstd -19 | xz -9 |
|---|---|---|---|---|---|---|---|---|---|---|---|
| Proxifier | 2.5 | 31.7 | 34.0 | 31.1 | 26.4 | 27.0 | 27.2 | 16.8 | 12.1 | 21.0 | 21.1 |
| Zookeeper | 10.4 | 167.3 | 194.2 | 156.8 | 136.1 | 86.0 | 136.1 | 59.4 | 45.1 | 39.0 | 29.6 |
| Mac | 16.9 | 49.7 | 53.9 | 46.6 | 40.6 | 42.5 | 40.1 | 26.2 | 16.9 | 26.8 | 24.5 |
| HealthApp | 23.5 | 63.9 | 70.9 | 53.2 | 45.5 | 34.4 | 44.9 | 17.0 | 16.4 | 16.4 | 15.7 |
| HPC | 33.6 | 40.6 | 45.0 | 44.7 | 44.6 | 27.3 | 44.8 | 20.5 | 19.2 | 17.0 | 19.8 |
| OpenStack | 61.4 | 28.3 | 29.8 | 23.5 | 23.2 | 21.5 | 21.9 | 16.6 | 15.2 | 16.2 | 15.6 |
| Hadoop | 48.6 | 94.1 | 103.9 | 79.5 | 62.4 | 67.5 | 82.6 | 40.4 | 32.9 | 42.8 | 38.1 |
| BGL, first 100 MB | 100.0 | 54.0 | 59.2 | 53.5 | 37.4 | 37.8 | 39.1 | 29.7 | 13.4 | 22.6 | 23.2 |
| **Mean, 8 new logs** | | 56.1 | 61.6 | 52.0 | 44.7 | 38.7 | 46.3 | 25.5 | 19.3 | 23.6 | 22.5 |
| **Mean, 9 development logs** | | 52.8 | 57.5 | 43.4 | 38.0 | 35.5 | 38.9 | 24.7 | 18.1 | 22.7 | 21.2 |

The results for the six logs that had no part in the work are the first 100 MB of each log:

| Log | logami -3 | logami -9 | DeLog | DeLog, no rules | DeLog-L | Denum (loses data) | LogLite + xz | CLP -19 | zstd -19 | xz -9 |
|---|---|---|---|---|---|---|---|---|---|---|
| HDFS | 21.0 | 22.0 | 30.3 | 24.1 | 28.7 | 27.0 | 13.0 | 19.4 | 15.8 | 15.6 |
| HDFS, second log | 101.0 | 112.0 | 87.1 | 87.1 | 61.8 | 54.3 | 37.2 | 30.1 | 29.2 | 24.9 |
| Spark | 78.4 | 86.0 | 55.8 | 47.5 | 45.2 | 48.6 | 32.0 | 31.7 | 25.1 | 24.1 |
| Thunderbird | 67.2 | 76.7 | 61.3 | 54.0 | 56.5 | 49.2 | 30.3 | 27.3 | 25.4 | 23.6 |
| Windows | 358.8 | 400.6 | 536.1 | 494.7 | 482.2 | 483.6 | 366.5 | 262.6 | 267.4 | 193.8 |
| Android | 28.7 | 32.0 | 30.5 | 29.5 | 28.8 | 33.6 | 20.4 | 30.1 | 22.9 | 20.8 |
| **Mean, 6 logs** | 69.7 | 77.0 | 72.7 | 65.4 | 63.1 | 62.1 | 39.0 | 39.8 | 34.8 | 31.0 |

DeLog has rules for five of these six logs. It has no rules for the second HDFS log.

The eight new logs are not fully new, because six changes of logami came from five of them:

- **Time formats:** logami did not know the time formats of Proxifier and HPC. Time layouts 6 and 7 changed the ratio of `logami -9` from 23.6 to 27.7 for Proxifier, and from 39.0 to 41.3 for HPC.
- **Sizes:** the text `(1.39 KB)` comes from the number before it, so logami does not store it. This changed the ratio for Proxifier from 27.7 to 34.0. The other seven logs do not contain such text.
- **More time formats:** logami did not know the time formats of HealthApp and BGL. Time layouts 8 and 9 came from these logs.
- **Fractions of a second:** logami stores the difference from the fraction of the line before.
- **Sequence numbers:** each HPC line starts with an event number. logami stores its difference from the line before. This changed the ratio of `logami -9` for HPC from 41.3 to 45.0. Of the other logs, only `linux` became smaller, by 1%.
- **UUIDs:** logami read a UUID as five words. It stores one value of 16 bytes. This changed the ratio of `logami -9` for OpenStack from 23.5 to 29.8. Six other logs became smaller, by less than 1%.

The changes for more time formats and for fractions together changed the ratio of `logami -9` from 49.4 to 70.9 for HealthApp, and from 50.1 to 59.2 for BGL. The change for fractions also helped Zookeeper, Hadoop, and OpenStack, which use known time formats.

Of the eight logs, Zookeeper, Mac, and Hadoop show less of this effect. No change came from these three logs. Their mean is 102.9 for `logami -9` and 83.4 for DeLog.

## Web logs

These are the access logs of ten private web sites. The logs are not public. The comparison uses a maximum of 100 MB of each log. The ratios are the geometric means of the ten logs:

| Program | Mean ratio |
|---|---|
| logami -3 | 41.5 |
| logami -9 | 46.7 |
| DeLog | 31.3 |
| DeLog-L | 38.2 |
| Denum (loses data) | 25.6 |
| LogLite + xz | 19.8 |
| CLP -19 | 12.9 |
| zstd -19 | 26.4 |
| xz -9 | 25.0 |

`logami -9` is better than DeLog-L on all ten logs. The first test gave a mean of only 29.6 for `logami -9`. Each different address, referrer, and browser name made a new template, and one log got 65,570 templates.

The encoder can store a quoted text as one string. It selects the method for each block of 16 MB from the first 1 MB. The output of the 28 other test logs did not change. The file format did not change.

## Speed and memory

These values are for the eight new logs together (297 MB). The speed is source bytes for each second of elapsed time, with four threads. CLP and LogLite use one thread. The values for logami and DeLog are from 2026-12-26, with all changes. The other values are from 2026-12-25.

| Program | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB |
|---|---|---|---|---|
| logami -3 | 424 | 796 | 272 | 132 |
| logami -9 | 134 | 728 | 326 | 132 |
| DeLog | 49 | 178 | 535 | 182 |
| DeLog-L | 42 | 317 | 587 | 152 |
| Denum | 28 | 318 | 370 | 17 |
| LogLite + xz | 21 | 155 | 685 | 174 |
| CLP -3 | 162 | 403 | 178 | 202 |
| CLP -19 | 9 | 328 | 266 | 206 |
| zstd -19 | 5 | 1142 | 345 | 13 |
| xz -9 | 7 | 367 | 727 | 166 |

The times include the start of the sandbox, which has a larger effect on the fast programs. Without the sandbox, `logami -3` compresses at 688 MB/s and decompresses at 2674 MB/s.

These values are for the six logs that had no part in the work (600 MB), with all changes:

| Program | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB |
|---|---|---|---|---|
| logami -3 | 716 | 1229 | 293 | 124 |
| logami -9 | 148 | 1229 | 372 | 124 |
| DeLog | 80 | 294 | 717 | 275 |
| DeLog-L | 79 | 607 | 756 | 218 |
| CLP -3 | 257 | 551 | 101 | 107 |

These values are for four of the web logs (353 MB), with all changes:

| Program | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB |
|---|---|---|---|---|
| logami -3 | 771 | 984 | 166 | 101 |
| logami -9 | 119 | 982 | 197 | 100 |
| DeLog | 60 | 171 | 858 | 422 |
| DeLog-L | 70 | 411 | 778 | 258 |

## Data loss

A result is correct only if the decompressed file has the same bytes as the source.

| Program | Logs with the same bytes |
|---|---|
| logami, DeLog, DeLog-L, CLP, zstd, xz | 33 of 33 |
| LogLite | 31 of 33. It adds the newline that is missing at the end of the HPC log. Its decompressor stops with an error on the Android log. |
| Denum | 0 of 33. For example, the Apache time `00:10:25` does not come back. |

The Denum program is the version in the DeLog repository. The authors of Denum write that its decompressor must be changed for each type of log.

## Where logami can become better

- **Size of the blocks:** logami compresses each block of 16 MB alone. Larger blocks help logs that contain the same text again after a long time. The table below shows the effect.
- **HDFS:** the block numbers, for example `blk_-1608999687919862906`, are 67% of the output. There are 44,030 different numbers, and each occurs approximately 16 times, in different templates. logami stores a number again for each template. A model with one list of numbers for the full block gives a ratio of approximately 34.
- **HPC:** the lines are not in time sequence, and the times are the largest part of the output. The time usually changes in the same direction as the event number. A method that uses this can save approximately 2%, but only for this log.
- **OpenStack:** UUIDs are the largest part of the output. A new random UUID has 122 random bits, so no program can store it in less than 15.25 bytes.

The ratios of `logami -9` with larger blocks are:

| Log | 16 MB (now) | 64 MB | One block | DeLog |
|---|---|---|---|---|
| HDFS | 22.0 | 22.3 | 22.3 | 30.3 |
| HDFS, second log | 112.0 | 114.9 | 116.8 | 87.1 |
| Spark | 86.0 | 86.8 | 87.6 | 55.8 |
| Thunderbird | 76.7 | 79.2 | 79.8 | 61.3 |
| Windows | 400.6 | 538.3 | 722.3 | 536.1 |
| Android | 32.0 | 35.5 | 42.7 | 30.5 |
| **Mean** | 77.0 | 83.4 | 90.9 | 72.7 |

The format permits blocks of 64 MB, but not one block of 100 MB. Larger blocks use more memory for each thread, and a file gives work to fewer threads.

For web logs, the effect of 64 MB blocks is not constant. Of the five largest web logs, four became 7% to 22% smaller, and one became 5% larger. The cause is not known.

## Limits of this comparison

- LogReducer did not operate with Python 3.14 and pandas 3.0. It made empty archives, so it has no results here.
- LogShrink did not run. The public repository of LogPrism is empty.
- DeLog and Denum compress blocks of 100,000 lines, as their authors recommend. logami uses blocks of 16 MB.
- CLP stores data for searches. Its purpose is not only a small file.
- The BGL log and the six logs that had no part in the work are only the first 100 MB.
- The ratios of DeLog and Denum change by less than 2% between runs.

## How to do it again

```
tests/bench/compare_setup.sh DIR
tests/bench/compare.py DIR size
tests/bench/compare.py DIR speed
```

`compare_setup.sh` downloads the logs and builds the programs in `DIR`. Its first lines show the necessary packages. `compare.py` starts all programs in a sandbox without a network. Each run takes some minutes. Do not run other work at the same time as the `speed` run.

## Sources

| Item | Version |
|---|---|
| [DeLog](https://github.com/gaiusyu/Delog), also contains Denum | cc23df0 |
| [LogLite](https://github.com/benzhaotang/LogLite) | 68f851e |
| [CLP](https://github.com/y-scope/clp) | 0.14.1 |
| [LogHub logs](https://zenodo.org/records/8196385) | record 8196385 |

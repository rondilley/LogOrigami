# Plan: logami, a template log compressor in C and ASM

**Goal:** compress a log to templates, template IDs, and typed field columns. The decompressed file must be the same as the source, byte for byte.

## What I found

- **tmpltr:** the state machine finds typed fields, but it drops control bytes and an unterminated last field. It also changes each word to `%s`. Thus a new lossless tokenizer is necessary. I will keep the field types and the cluster idea (`-c`).
- **tarc (`template-archiver`):** this is your earlier start on the same tool. It has a value registry, but the archive writer is only a comment.
- **Published tools:** [Denum](https://arxiv.org/html/2408.05760v1), [LogReducer](https://www.usenix.org/conference/fast21/presentation/wei), and [CLP](https://www.usenix.org/conference/osdi21/presentation/rodrigues) use templates, number encoding, and a general compressor at the end. [DeLog](https://arxiv.org/html/2601.15084) reports that better parse accuracy does not reliably give a better ratio.
- **Prototype:** I wrote a scratch C prototype. It rebuilt each sample line correctly in memory. It has no file decoder.
- **Ratios on the first 16 MB (maillog: 4.6 MB), prototype with zstd -3, prototype with zstd -19, plain zstd -19, xz -6:**
  - daemon: 46, 52, 21, 19
  - maillog: 24, 25, 16, 14
  - auth (TACACS): 24, 26, 15, 14. An earlier value of 51 was too high, because half of that 32 MB sample was repeated lines.
  - firewall syslog: 37, 45, 32, 28
- **Speed on one core, in memory:** the prototype with zstd -3 compressed 145 to 185 MB/s. I measured each step alone and added the times, without the lossless check. Plain zstd -3 ran at 450 to 770 MB/s, but its files were 1.9 to 3.6 times larger.
- **IDs alone are not sufficient:** on the firewall log, IDs and integers gave 9:1. With zstd -19 after them, the result was 45:1.

- **Repeats in the four logs:** 93% to 99.8% of lines use a template from an earlier line. Of the field values, 68% to 92% are the same as an earlier value in that column.

## Design

**Main rule:** the log structure does the work. The encoder writes only what is new in a line. zstd is only the last step.

1. **Tokenizer:** a word without a digit stays in the template. A token with a digit becomes a field. The tokenizer is a one-pass state machine with fast paths for known log formats. Refer to "The tokenizer".
2. **Template merge:** if only one word is different between templates, that word becomes a field. This controls the template count.
   - The firewall log shows why this is necessary. It has only a small number of formats, but the prototype made 1,390 templates.
   - The encoder also predicts the next template from the last one. A simple test was correct for 18% to 82% of lines.
3. **Time and date:** each block header stores the first timestamp of the block. Thus the file header is not necessary to decode a block. Each line then stores the difference from the line before it.
   - No time uses a constant 32 bits. On ten logs, a packed offset from the earliest time would use 12 to 23 bits for each line. The difference from the line before, after zstd, uses 0.7 to 6.0 bits.
   - Offsets use 17 to 27 bits in the samples. After zstd, line differences were approximately 62% smaller than offsets on the firewall log.
4. **Number fields:** the file always stores a number as an integer, not as text. Ports, counts, and hex values become integers. IPv4 uses 32 bits, MAC 48 bits, and IPv6 128 bits. The template keeps the width, leading zeros, and letter case.
   - Test on four logs with zstd -3: integers used 40% less space than text. Compression of the number fields used 21% less time.
   - Decompression of the number fields took approximately two times longer than with text, because the decoder must write the digits again. This is a primary target for SIMD.
   - Ports and counters do not use IDs. Addresses frequently have the same values, so a column of addresses can use a table of integers with short IDs. For the IPv4 fields in three logs, that was 24% to 38% smaller than integers alone.
   - The most frequent address gets the smallest ID. That made the IPv4 data 2% to 9% smaller than IDs in the order of arrival.
   - I also did a test of bit codes, in which a frequent address uses fewer bits. A Huffman code was 1% to 3% smaller than IDs with zstd -3 on firewall addresses. It was 38% to 94% larger on auth and daemon. Thus it is only a possible option for each column, in step 3.
   - The position in a frequency tree as the code was larger than IDs on all five address sets.
5. **Value IDs:** if a value is the same as the last value in its column, the encoder writes only a "same" bit. True strings get an ID in a dictionary for each column. For integers, the encoder selects plain value, difference, or ID by size. The encoder writes a constant column one time.
   - A hash table finds the ID, not a tree. On four logs it was 3 to 27 times faster than a frequency-leveled tree. For integer IPv4 keys it was 5 to 8 times faster, and the memory use was almost the same.
   - I will keep the frequency idea for the ID numbers: the most frequent value gets the smallest ID. After zstd -3, the ID data was 0.4% to 4% smaller.
6. **No BASE64 detector:** a very long token becomes one string field. No code tries to identify it.
7. **Lossless rule:** the file has a checksum of the source text of each block, and the decoder compares it with the text that it writes. For debugging only, `--verify` makes the encoder decode each block and compare it with the source. The benchmark does not use `--verify`.
8. **Blocks:** 16 MB each, with a checksum. All blocks use one template and value dictionary for the file, so a known template is not written again. The file keeps a second copy of that dictionary for damage recovery.
   - With a block size of 1 MB, the templates and strings were 26% (daemon) and 41% (firewall) of the output.
   - An optional template file lets small logs start with known templates, as `tmpltr` does with its saved templates.
   - If plain zstd is smaller, the block uses plain zstd. On the two files below 50 KB, zstd was better than the prototype.
9. **ASM:** only for measured hot loops (delimiter scan, digit conversion, hash, bit packing). Each has a C version and a test that compares the two. AVX2 is first, then AVX-512 and NEON.
10. **CLI:** `logami [-d|-c|-t] [-v] [-1..-9] [-T threads] [file ...]`, with stdin and stdout.
    - `-v` writes the results of the run to stderr: the ratio, the speed (elapsed time and CPU time), and the maximum memory.
    - With `-v -v`, logami also writes the bytes and the ratio for each stream, the number of templates, and the quantity of raw lines. This shows where the bytes go.

## The tokenizer

**Rule:** the state machine reads each byte one time and does not go back. Fast paths use what we know about logs to do less work. A fast path can only change the speed, not the output.

**State machine (the reference version, in C):**

- It keeps the method of `tmpltr`: one state for each field type, a character class table, and field memory that it gets one time, at the start.
- The newline is a state. There is no other search for the end of the line.
- It calculates the decimal, hex, and IPv4 values while it reads the token. The end of the token selects the type.
- It calculates the template hash from the short template key, after the line. The string hash comes with the string columns.
- It does not copy these parts of `tmpltr`: the BASE64 states, the `strlen` for each line, the second read of digits with `atoi`, and the limits that stop the parse of a long line.

**Test sequence from probability:** as in `tmpltr`, the state and the next byte with the highest probability come first. `tmpltr` does the test for a string first, then for an integer. In the string state, it looks for a letter or a digit first. In the integer state, it looks for a digit first.

I measured the next byte on nine tars samples (102 MB total). The states are those of a simple test program:

- **Word without a digit (45% of bytes):** a letter 82%, punctuation 10%, a space 6%, a digit 1%.
- **Decimal number (26% of bytes):** a digit 62%, punctuation 27%, a space 7%, a letter 4%.
- **After a delimiter (23% of bytes):** a digit 43%, a letter 37%, a space 10%, punctuation 10%.
- **String with letters and digits (6% of bytes):** a digit 55%, a letter 23%, punctuation 18%, a space 5%.
- **Hex (1% of bytes):** a digit 53%, a letter from a to f 28%, punctuation 14%, a space 5%.

From these results:

- Each frequent state has its own small loop. For 63% of bytes the state does not change, so the loop continues without a new state selection.
- In each state, the tests are in the sequence of the list above. Infrequent bytes, such as control bytes, come last.
- After a delimiter, a digit and a letter have almost the same probability. Thus the CPU cannot reliably predict that branch, and this state uses a table, not a sequence of tests.
- The sequence is constant in the code. It does not change while the program operates.
- The benchmark compares this version with a version that uses only a table. The faster one stays.

**Fast paths from the known structure of logs:**

1. **Start of the line:** the first byte selects the possible header formats. A month letter selects `Mmm dd hh:mm:ss`. A digit selects `YYYY-MM-DDThh:mm:ss`. A `<` selects a syslog priority.
2. **Selected byte checks:** the code looks at the separators in their known positions first, for example bytes 3, 6, 9, and 12 of a syslog date. Only then does it read the digits. `tmpltr` has the same type of check for the two date formats.
3. **Full timestamp:** the fraction and the time zone are part of the timestamp field. The prototype makes different fields from them.
4. **Same time as the line before:** the code compares the timestamp with the last one as a block. If the day is the same, it does not calculate the date again.
5. **Same host and program:** the expected template (6) includes these words as constant text. The process number stays a number field.
6. **Expected template:** the encoder predicts the template from the last template. It compares the fixed text in blocks, and it reads each field with its known type.
   - If a word is different, the state machine continues from the start of that word. It keeps the results before that word.
7. **`key=value` logs:** the expected template gives the type of each value, so there is no special code for the keys.

**What the tars samples show (up to 16 MB each):**

- The syslog files from November and December 2026 use the `YYYY-MM-DDThh:mm:ss-08:00` format. A file from January 2026 uses `Mmm dd hh:mm:ss`. The TACACS log uses `Mmm dd hh:mm:ss.mmm`. Thus all three formats are necessary.
- In the eight syslog samples, the day was the same as in the line before for 99.7% to 100% of lines.
- The full timestamp was the same for 5% to 87% of lines.
- The program was the same for 79% to 100% of lines. The host was the same for 29% to 100% of lines.

Compression speed in MB/s for each fast path alone (level 3, best of 7 runs):

| Log | No fast path | Header | Same time | Expected template | All |
|---|---|---|---|---|---|
| daemon | 540 | 543 | 552 | 559 | 591 |
| tacacs | 384 | 384 | 382 | 379 | 390 |
| firewall | 603 | 612 | 600 | 597 | 616 |
| local0 | 856 | 849 | 932 | 1079 | 1242 |
| mail | 560 | 564 | 544 | 577 | 633 |
| openssh | 611 | 615 | 616 | 730 | 775 |

These numbers are from before the lossless check became optional.

One path alone can be up to 3% slower on one log (same time, on mail). All paths together are faster on each log, so all of them stay.

**Experiments (2026-12-25), level 3:**

| Change | Compression speed | Decision |
|---|---|---|
| Lossless check only with `--verify` | 20% to 40% faster | Kept |
| Large memory pages (`madvise`) | 2% to 13% faster, decompression 4% to 32% faster | Kept |
| A second template prediction at the place of a miss | Correct for more lines, but 5% to 13% slower on most logs | Removed |
| Fixed fields become template text (32 lines or more) | Files 0.3% larger, less work for the decoder | Kept, by decision of the owner |
| Relations: line time, same line, reference to a different line | With SPLIT, trials, and sorted tables: level 3 files 14% smaller | Kept |
| Sorted value tables: addresses of one network are adjacent | 3% to 22% smaller address columns. Two columns, network and node, saved 1% to 13%. | Kept |
| zstd level 6 for the line templates, line times, and template text | Files 3.4% smaller, approximately 6% slower | Kept |
| Three forms of the line times | Files approximately 1% smaller | Kept |
| Merge of 16 or more templates that differ in one word | openssh 12% smaller, the others almost the same | Kept |
| Search for related lines only near each line (32 before, 8 after) | Large log 18% faster, files 0.2% smaller. Before, 95% of the search time gave no result. | Kept |
| Trial data used again, radix sort, word hashes kept | Large log 10% faster, same output | Kept |
| Huge pages for all memory of the C library | Small logs 6% to 15% faster, 10 to 20 MB more memory | Not used: an environment variable is necessary |
| Prediction of the template of each line | Larger than zstd alone | Not used |
| Lookup: one field selects the value of a second field | Less than 1% in total | Not used |
| Threads, one block for each | 8 threads: 5.2 times faster compression, 4.8 times faster decompression | Kept |
| SSE2 for short words, and 64-bit arithmetic for numbers | No gain, slower on some logs | Removed |
| SSE2 to skip constant text in blocks of 16 bytes | The lexer alone is 5% to 12% slower | Removed |
| Build with a profile from the public logs | 1% to 12% faster | Possible for the release |
| clang, not gcc | No clear gain | No change |
| `-march=native` | No gain | No change |

**Permitted second reads:**

- A header check that fails can read the first 40 bytes again.
- An expected template that fails can read one word again.
- A dictionary match compares the bytes, because two strings can have the same hash.
- `--verify` compares the decoded text with the source. It is off by default.

**Tests:**

- Each fast path has a switch. The output with the switch on and off must be the same, for all corpus files and fuzz input.
- The benchmark measures each fast path alone. A fast path stays only if it makes the parse faster on the corpus and does not make one log more than 2% slower.

## Steps and gates

1. **Format and tests:** write the format document, the test corpus, and the benchmark script.
   - The benchmark measures the ratio, the compression speed, the decompression speed, and the maximum memory of each tool.
   - The results are `docs/FORMAT.md`, `tests/corpus/`, and `tests/bench/bench.py`.
2. **C codec, one thread:** gate is the same bytes after decompression, for all corpus files and fuzz input, with no sanitizer errors. This step includes the state machine and the fast paths in C. The output must be the same with each fast path on and off.
   - The `-v` results must agree with the benchmark.
   - The memory must not increase with the length of the file after the dictionaries are full.
3. **Ratio work (done):** level 3 files are 18% smaller than after step 4. The gate passes. The initial text of this step was: merge, column selection, and related columns. Gate is a better ratio than `zstd -19` and `xz -6` on each log larger than 1 MB.
4. **Threads and ASM (done before step 3, by decision of the owner):** the threads are complete. The output is the same for each number of threads. The SIMD lexers were not faster, because there are only 8 to 12 bytes between two words with digits. The scalar version stays.
   - **Initial text of this step:** compare the C tokenizer with a SIMD version that finds the token limits in blocks of 32 or 64 bytes. The SIMD version can read a block more than one time, but its output must be the same. The goal is 400 MB/s for each core at the fast level, and faster decompression than compression.
   - The build has targets for valgrind, gprof, and fuzz tests. Do them after each change of the C or ASM code.
5. **Release (open):** the tests on Linux, FreeBSD, Windows 11, and macOS, file format version 1, `--recover`, the autotools files, the man page, and the README are complete.

**Corpus:** `tests/corpus/make_corpus.sh` makes it in `samples/`, which is not in git.

- **Private:** 11 logs from tars, 172 MB. They have no lines from honeypi00.
- **Public:** the Loghub sets Linux, OpenSSH, and Apache, 39 MB.
- **Edge cases:** 38 small or unusual files for the lossless test.

## Decisions

- **Plan:** approved on 2026-12-25.
- **zstd as the last step:** yes, with the source in the tree. A custom entropy coder can be a subsequent project.
- **Linux host:** tars.
- **File format:** version 1 since 2026-12-25. It does not change. A different format gets a higher number, and each subsequent version of logami must read version 1.
- **Git:** only the owner writes to git.
- **API keys:** this folder has five `*.key.txt` files. `.gitignore` contains them. It is safer to move them out of this folder.

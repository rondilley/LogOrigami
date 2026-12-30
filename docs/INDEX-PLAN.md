# Search and index for logami files

**Date:** 2026-12-28. **Status:** the owner agreed with the design on 2026-12-29.

Steps 1 to 8 are complete. Step 3 is at its gate for only some blocks. Refer to "Results of the steps".

**Goal:** answer a question about compressed logs at more than 100 GB of source text each second on one computer, and write only the lines that agree.

## The primary idea

logami put the log in order when it compressed it. The search uses that order, and does not make text again.

1. **Do the search on the templates, not on the lines.** A log with 11 million lines has 472 templates. The search compares its terms with each template one time. Most templates cannot contain the terms, and all their lines go away together.
2. **Do the search on the encoded values, not on the decoded values.** The encoder does not write a value again if it can refer to it (SAME, TABLE, LINK). Thus each address in a block is in the address stream one time or more, as an integer. If it is not there, no line of the block has it in an address field.
3. **Write text last.** Only the lines that agree become text. The search decodes only the columns of their templates, and the columns that these refer to.
4. **The index contains the IDs of logami.** It shows which blocks use a template, a string, or an address. Its primary function is to prevent reads from the disk.

File format version 1 is sufficient for all of this.

## Prototype results

The computer was the Windows computer (Core i9-9900X, 10 cores). All files were in memory, at level 3. The prototype finds IPv4 addresses in address fields.

**Search for an address that is not in the log, with no index:**

| Log | Source | `.lgm` | 1 thread | 8 threads | 16 threads |
|---|---|---|---|---|---|
| HDFS (public) | 1,578 MB | 53.4 MB | 72 ms (22 GB/s) | 9.9 ms (159 GB/s) | 8.1 ms (196 GB/s) |
| BGL (public) | 743 MB | 14.5 MB | 37 ms (20 GB/s) | 6.3 ms (119 GB/s) | 5.5 ms (136 GB/s) |
| 14 sample logs | 211 MB | 3.5 MB | 5.4 ms (39 GB/s) | not measured | not measured |

`grep -F` used 3.1 s for the HDFS source text and 0.9 s for BGL.

**Search with results, HDFS, 8 threads:**

| Address | Lines | Blocks with the address | Time |
|---|---|---|---|
| Minimum frequency | 313 | 41 of 95 | 49 ms |
| Median | 39,358 | 94 of 95 | 88 ms |
| Maximum frequency | 40,221 | 94 of 95 | 97 ms |

**What the results show:**

- **The block test is correct.** I compared it with the full decoder in 66,594 tests, at levels 1, 3, and 9 for the sample logs and level 3 for the two large logs. It gave no incorrect result.
- **The lines are correct.** For two HDFS addresses and four OpenSSH addresses, the output was the same as that of `grep`.
- **A block without the address uses 0.3 to 0.8 ms. A block with the address uses 5 to 7 ms more.** The prototype decodes all columns of such a block. This is the largest part of the time, so it is the next target.
- **Most of that work is not necessary.** The search must have only some values to write the lines of one template. The mean is 0% to 3.5% of the values in a block for the sample logs, and 5.8% for HDFS. This includes the links. A frequent template uses more.

## The search, step by step

### 1. Compile the search

The search terms can be an address, a network, a number, a UUID, a word, or a text. The search compares each term with each template and gives one of three results:

| Result | Meaning | Work for its lines |
|---|---|---|
| **Yes** | The constant text contains the term | None. All lines agree. |
| **No** | The constant text does not contain it, and no field can | None. No line agrees. |
| **Possible** | A field, or fields and text together, can contain it | Compare the values of these fields |

- The field type decides if a field can contain the term. A decimal field cannot contain `root`.
- A result of "No" must be correct for all lines. If the search cannot show this, the result is "Possible", and the search makes the text of the lines to compare it. This rule also finds an IPv6 address with uppercase letters or more zeros, which logami divides into different fields.
- The search examines each string of the dictionary one time. The result is a set of string IDs.
- With more than one term, a line must agree with all of them. A template with one "No" goes away immediately.

### 2. Select the blocks

Each test is less expensive than the subsequent one, and a block can go away at each test:

1. **Time:** the earliest and latest line time of the block. These are only in the index. The block header has only the first line time, and lines are not always in the sequence of time.
2. **Templates:** does the block use a template with "Yes" or "Possible"?
3. **Values:** does the block have the address or the string ID?

With an index, these tests do not read the block. Without an index, the search reads the template table and the address streams of each block. These streams are 4% to 55% of the file (HDFS: 50%, BGL: 24%).

### 3. Examine the encoded columns

The search goes through the column encodings and does the comparison in the form with the minimum work:

| Encoding | Method |
|---|---|
| CONST | One comparison for the full column |
| TABLE | Find the value in the table. If it is not there, ignore all positions. If it is, compare positions of one or two bytes. |
| SPLIT | Compare the bytes of each part, 16 or 32 values together |
| SAME | A line gets the result of the line before it |
| LINK | A line gets the result of its source line. The value is not necessary. |
| DELTA | Add the differences, and compare |
| TIME, LINE, FRAC, SEQ | Decode the column. The value is not in the file directly. |

The result is one bit for each line, not a column of values. For more than one term, the search uses AND on the bits.

If a template is not necessary, the search does not decode its columns. It only counts their bytes to find the next column. The prototype does this at approximately 0.2 to 0.3 ms for each block.

### 4. Write the lines

The search decodes the other columns of the templates that agree, and their source columns. It then writes only the selected lines, in the sequence of the source.

For some questions, text is not necessary:

- **`--count`:** count the bits.
- **`--summary`:** for each template that agrees, show its text, the number of lines, and the first and last time. For an address in 40,000 lines, this can show a small number of sentences.

### Data without columns

Raw lines, PLAIN blocks, and inline strings have no IDs. The search examines their text directly. A PLAIN block can start or stop in the middle of a line, so the search must put the parts together.

## The index

The index is a list of blocks for each ID. It does not contain line numbers, because the search finds the lines of a block quickly. `src/index.c` has the format.

| Part | Key | Contents |
|---|---|---|
| Blocks | Block number | The size of the block, and one flag: the search must always examine this block |
| Templates | Template ID | Blocks that use it |
| Dictionary strings | String ID | Blocks that use it |
| Inline strings | The string | Blocks that contain it. These strings are not in the dictionary. |
| Addresses | IPv4, IPv6, MAC, or UUID value, in sequence | Blocks that contain it in an address field |

- **Pages:** the addresses are in small pages with a table of the first address of each page. Thus a search reads one page for each term.
- **The test of a block** is the same as the first test of the search without an index: the templates, then the addresses and strings. If the index does not reject a block, the search examines it as usual.
- **Blocks that the search always examines:**
  - PLAIN blocks
  - Blocks with raw lines or with a part of a line
  - The last block, if it adds dictionary entries
  - Blocks with too many inline strings
- **Limit of the size:** the inline strings of one block can use 1/8 of its size, and the addresses also. If they are larger than this, they are not in the index.

**Numbers are not in the index.** The two large logs have 4.9 million different pairs of a number and a block, and only 32,000 pairs of an address and a block. With 3 bytes for each pair (an estimate), an index of all numbers uses 20% of the `.lgm` size. The search for a number uses the templates and the columns. An index of long numbers, for example the block numbers of HDFS, is possible subsequently.

**The index can change only the speed.** The search compares all block headers of the `.lgm` file with the index. The index contains the size of each block, so that many threads can read the headers. The size and the totals are not sufficient, because two small logs with one different address can have the same size. If the index does not agree, or has damage, the search shows a message and does not use it.

**One difference:** the search does not read a block that the index rejects. Thus it does not find damage in that block. `logami -t` finds it.

**Position:** a second file, `FILE.lgm.lgi`. A version 1 decoder refuses unknown data after the END block, so the index cannot be in the `.lgm` file.

**Block times** are not in the index at this time, because the search has no `--from` and `--to`. The index has a version number, and it is fast to make again.

## Direct access to a block

The DICT blocks at the end of the file contain the dictionary. The search reads them first, and can then decode each block alone and in each sequence. The prototype does this. It used 0.4 ms for HDFS and 5.9 ms for BGL, which has 9,263 templates and 8,127 strings.

The last LOG block contains its own new entries. A file without a good dictionary copy is also possible to examine, from the first block to the last.

## Command line

| Command | Function |
|---|---|
| `logami --search TERM FILE.lgm ...` | Write the lines that contain the term. More than one `--search`: all terms must agree. |
| `logami --any LIST FILE.lgm ...` | Write the lines that contain one or more terms of the file `LIST` |
| `--count`, `--summary` | Show numbers or templates, not lines |
| `--from TIME`, `--to TIME` | Time limits |
| `logami --index FILE.lgm ...` | Make the index |

A term must agree with a full word or value: `10.1.2.3` does not find `10.1.2.30`. Addresses agree by value, so the letter case and the zeros at the start are not important. The exit codes are 0 for a result, 1 for no result, and 2 for an error.

## Steps and gates

The speeds are for this computer. The search must give the same lines as a reference program that reads only the source text. This applies to each step.

| Step | Work | Gate |
|---|---|---|
| 1 | Reference program and test terms: addresses, words, numbers, address forms | Examples of the match rule |
| 2 | Direct block access, compile step, block test, one thread | 20 GB/s or more for HDFS if the address is not there |
| 3 | Bits for each line, and only the necessary columns | A block with a result: 1.5 ms or less (step 2: 4 to 5 ms) |
| 4 | Threads, with the output in sequence | 100 GB/s or more with 8 threads if the address is not there |
| 5 | Words, texts, numbers, more than one term, `--count`, `--summary` | Same lines as the reference |
| 6 | Index file | Same lines with and without it. Size 2% or less. |
| 7 | Damaged and hostile files, fuzz tests, the four systems | No sanitizer errors |
| 8 | A log of 100 GB or more on a disk | Report the time with and without the index |

## Results of the steps

**Step 1, the reference program:** `tests/search/reference.py` contains the match rule for addresses, and `examples.txt` has 94 examples of it. `tests/search/examples.py` compares logami with the reference. Two decisions were necessary, and the owner agreed with them on 2026-12-29:

- `10.1.2.3.443` contains the address `10.1.2.3`, because tcpdump writes a port in this way. `1.10.1.2.3` does not contain it.
- A MAC address can be a part of a longer row, because iptables writes `MAC=` with 14 bytes.

The rule for words, texts, and numbers is in the results of step 5.

**Step 2, `src/search.c` with one thread:** `logami --search TERM FILE.lgm` operates for IPv4, IPv6, and MAC addresses, and for UUIDs. These times include the start of the search, the file read from the memory of the system, and the checksums. The prototype results did not include the file read.

| Search | Lines | Blocks decoded | Time | Speed |
|---|---|---|---|---|
| HDFS, IPv4 address that is not there | 0 | 0 of 95 | 74 ms | 21 GB/s |
| HDFS, IPv6 address that is not there | 0 | 0 of 95 | 24 ms | 65 GB/s |
| HDFS, IPv4 address | 313 | 41 of 95 | 230 ms | 7 GB/s |
| HDFS, IPv4 address | 37,791 | 94 of 95 | 500 ms | 3 GB/s |
| BGL, IPv4 address that is not there | 0 | 0 of 45 | 48 ms | 15 GB/s |
| BGL, IPv6 address that is not there | 0 | 0 of 45 | 33 ms | 23 GB/s |

The gate was 20 GB/s for HDFS. BGL is slower, because the search compares the term with 9,263 templates, and the source text is only half as large.

**How the templates are compared:** the term is a small state machine that reads text. Each field of a template is a set of texts, for example "all numbers". The machine reads the template with these sets and keeps each possible state. If it cannot get to its last state, the result is "No".

The same machine examines strings, raw lines, and PLAIN blocks. It can also use words and texts in step 5.

**The mark "Possible" has two forms.** In the usual form, a line can agree only if an address field has the value, so the search compares only integers. In the other form, the search must make the text of all lines of the template. This occurs, for example, if a template contains an address in parts.

**A string that contains only a part of the term is not a sufficient cause to decode a block.** The template around it must also make the other part possible.

**Tests on Windows, no errors:**

| Test | Results compared |
|---|---|
| Examples and random logs, compared with the reference | 3,556 |
| Sample logs, compared with the reference | 487 |
| HDFS and BGL, compared with the reference | 11 |
| Random encodings, compared with a test of each line | 34,568 |
| Files with damage, with guard pages after each buffer | 124,652 (no crash) |

The speed of compression and decompression did not change, and the compressed files are the same.

**Not done in step 2:** other systems, the address and thread sanitizers, networks, and more than one `--search`.

**Step 3, `src/part.c`:** the search finds the lines from the encoded columns, and decodes only the values that these lines use. **Only some blocks are at the gate.** HDFS blocks with a small number of result lines are below 1.5 ms. Blocks with many result lines and the BGL blocks are above it.

| Search | Result lines for each block | Step 2: time | Step 3: time | Step 2: each block with a result | Step 3: each block with a result |
|---|---|---|---|---|---|
| HDFS, IPv4 address that is not there | 0 | 68 ms | 64 ms | | |
| HDFS, 313 lines in 41 blocks | 8 | 225 ms | 115 ms | 3.8 ms | 1.2 ms |
| HDFS, 37,791 lines in 94 blocks | 402 | 502 ms | 255 ms | 4.6 ms | 2.0 ms |
| BGL, IPv4 address that is not there | 0 | 42 ms | 47 ms | | |
| BGL, 59,995 lines in 19 blocks | 3,158 | 274 ms | 114 ms | 12.2 ms | 3.5 ms |
| BGL, 4 lines in 2 blocks | 2 | 63 ms | 56 ms | 10 ms | 2 to 5 ms |

The time for each block is the difference from the search without a result. For the last row, it is not accurate, because there are only two blocks.

The search does this work for a block with a result:

1. It finds the start of each column, but decodes no values.
2. It compares the address columns in their encoded form, and sets one bit for each value that is equal.
3. It goes from the last column to the first and marks the necessary values. A link adds one value of an earlier column.
4. It reads the marked values and writes the lines.

These parts of a BGL block use most of the remaining time:

| Part | Time for each block |
|---|---|
| Decompression of the necessary streams | 0.7 ms |
| Fractions of a second. They are a running sum, so all lines before the last result are necessary. | 0.5 ms |
| Text of 3,158 lines | 0.5 ms |
| Line times. They are also a running sum. | 0.3 ms |

**Tests of step 3 on Windows, no errors:**

| Test | Results compared |
|---|---|
| Examples and random logs, compared with the reference | 2,866 |
| Sample logs, compared with the reference | 426 |
| HDFS and BGL, compared with the output of step 2 | 84 |
| Random encodings, compared with a test of each line | 45,192 |
| Files with damage, with guard pages after each buffer | 67,788 (no crash) |

Some of these tests used three changed copies of `src/part.c`. These copies always use the code for many templates, for a small number of rows, or for a large number of rows. Usual random logs are too small to use all of this code.

The speed of compression and decompression did not change, and the compressed files are the same.

**Not done in step 3:** other systems, and the address and thread sanitizers.

**Step 4, threads:** `--search` uses the number of threads from `-T`. The gate is 100 GB/s with 8 threads for an address that is not there. **A log of 6.3 GB is above the gate.** The usual HDFS log of 1.6 GB is at 85 GB/s, and BGL is far below it.

| Search | 1 thread | 4 threads | 8 threads | 16 threads |
|---|---|---|---|---|
| HDFS four times in one file (6.3 GB), address that is not there | 257 ms (25 GB/s) | 99 ms (64 GB/s) | 57 ms (111 GB/s) | 43 ms (147 GB/s) |
| HDFS (1.6 GB), address that is not there | 67 ms (24 GB/s) | 27 ms (58 GB/s) | 19 ms (85 GB/s) | 17 ms (94 GB/s) |
| HDFS, 313 lines | 114 ms | 49 ms | 33 ms | 29 ms |
| HDFS, 37,791 lines | 252 ms | 113 ms | 72 ms | 55 ms |
| BGL (0.7 GB), address that is not there | 46 ms (16 GB/s) | 30 ms (25 GB/s) | 28 ms (27 GB/s) | 28 ms (26 GB/s) |
| BGL, 59,995 lines | 109 ms | 66 ms | 51 ms | 47 ms |

An earlier run gave 104 GB/s for the usual HDFS log. The same program was slower in a subsequent run, so the state of the computer has an effect of approximately 20%. The table shows the slower results. With 8 threads, the search used 14 to 78 MB of memory.

**A search has a fixed cost that does not increase with the size of the log:**

| Part | HDFS | BGL |
|---|---|---|
| Read the dictionary | 0.3 ms | 6 ms |
| Compare the term with the templates | 0.2 ms | 7 ms |
| Free the memory of the threads | 2.3 ms | 2 ms |

BGL has 9,263 templates, so one thread works for 13 ms before the others can start. More threads can also do the second part, but this is not done.

**How the threads operate:**

- The search reads the dictionary copy at the end of the file first. Then a thread can examine a block without the other blocks.
- Each thread reads its blocks by their position in the file, and has its own copy of the state machine.
- A block with a result waits for its turn to write. A block without a result does not wait.
- If the memory for a block is not sufficient, the thread waits for its turn. Then it starts the block again with the memory that is reserved for this. The decompression uses the same method.
- For a pipe, or for compressed files end to end in one file, the search uses one thread.

**Defects that the tests found in step 4. They are corrected:**

- The dictionary copy does not contain the entries of the last LOG block. If a PLAIN block came after it, the search stopped with an error.
- The first version of the random test used the threads in only 70 of approximately 7,600 runs. It did not find an intentional error. The new version uses the threads almost always, and it finds the error immediately.

**Tests of step 4 on Windows with the last version, no errors:**

| Test | Results compared |
|---|---|
| Examples and random logs, compared with the reference | 2,866 |
| Sample logs, compared with the reference | 426 |
| HDFS and BGL, compared with the output of step 3 | 80 |
| Random encodings with small blocks, 1 to 8 threads, compared with a test of each line | 3,792 |
| The same terms with a small memory limit, 1 thread compared with more threads | 3,792 |
| Files with damage, 1 thread compared with 3 threads, with guard pages after each buffer | 18,948 |

**Not done in step 4:** other systems, and the address and thread sanitizers. The thread sanitizer does not operate on Windows, so run it on Linux before a release.

**Step 5, words, texts, and numbers:** the gate is the same lines as the reference. **The search is at the gate.** These functions are new:

- `--search` finds a word, a number, or a text of up to 250 bytes.
- With more than one `--search`, a line must contain all terms. The maximum is 16.
- `--count` shows the number of lines.
- `--summary` shows each template with its number of lines and its lowest and highest time.

**The rule for a text:** the owner agreed with it on 2026-12-29.

A text agrees by its bytes, so the letter case is important. If it starts or ends with a letter or a digit, there must be no other letter or digit there. Thus `22` finds `port 22`, `10.22.1.1`, and `10:22:01`, but not `220`, `022`, or `ssh22`. The character `_` is not a letter here, so `foobar` finds `foobar_hello`. This is different from `grep -w`.

| Search in the HDFS log (1.6 GB) | Lines | 1 thread | 8 threads |
|---|---|---|---|
| `foobar` | 0 | 21 ms | 12 ms |
| `terminating` | 1,706,679 | 489 ms | 126 ms |
| `terminating` with `--count` | 1,706,679 | 74 ms | 21 ms |
| `blk_-1608999687919862906` | 269 | 654 ms | 121 ms |
| `50010` | 5,654,522 | 2,012 ms | 416 ms |
| `22` | 39,395 | 4,128 ms | 727 ms |
| `10.250.19.102:50010` as one text | 121 | 1,561 ms | 314 ms |
| `10.250.19.102` and `50010` as two terms | 193 | 368 ms | 87 ms |
| `10.250.19.102` with `--summary` | 313 | 79 ms | 23 ms |

| Search in the BGL log (0.7 GB) | Lines | 1 thread | 8 threads |
|---|---|---|---|
| `foobar` | 128 | 31 ms | 23 ms |
| `FATAL` | 855,501 | 393 ms | 174 ms |
| `FATAL` with `--count` | 855,501 | 68 ms | 38 ms |
| `FATAL` with `--summary` | 855,501 | 110 ms | 54 ms |
| `R02-M1-N0-C:J12-U11` | 64,651 | 2,249 ms | 460 ms |
| `22` | 287,806 | 3,050 ms | 664 ms |

The speed for an address did not change.

**What makes a text fast or slow:**

- **Fast:** a word in the constant text of the templates. The search does not decode the lines to count them.
- **Medium:** a long number. The search takes the longest number of the text, and compares it with the number columns.
- **Slow:** a short number, or a text that goes across some fields. Times and addresses can contain it, so the search makes the text of most lines. Two terms are faster than one text with an address in it.

**Defects that the tests found in step 5. They are corrected:**

- On Windows, a term with `*` or `?` changed into file names. Now only file names change.
- `--summary` was slow if the output had no buffer, because it wrote many small parts.

**Tests of step 5 on Windows with the last version, no errors:**

| Test | Results compared |
|---|---|
| Examples, texts, and random logs, compared with the reference | 7,194 |
| Sample logs, compared with the reference | 2,135 |
| HDFS and BGL, 11 texts, compared with regular expressions on the source text | 11 |
| Random encodings, 1 to 3 terms, 1 to 8 threads, compared with a test of each line | 2,870 |
| Files with damage, 1 thread compared with 3 threads | 11,040 |

HDFS and BGL also gave the same output as step 4 for 47 addresses.

**Limits of `--summary`:**

- A line that is in two blocks, and the last line of a file without an end of line, are in the row `(no template)`.
- A log with an unknown time format has no times in the summary. HDFS is an example.

**Not done in step 5:** `--any`, `--from`, `--to`, and the search for a network. The plan has them on the command line, but in no step. The tests on other systems and with the sanitizers are also not done.

**Step 6, the index file:** `logami --index FILE.lgm` makes `FILE.lgm.lgi`, and `--search` uses it automatically. `--no-index` stops this. The gate is the same lines with and without the index, and a size of 2% or less. **The index is at the gate for the large logs.**

| Log | Size of the index | Time to make it, 8 threads |
|---|---|---|
| HDFS four times (6.3 GB) | 7,942 bytes (0.003% of the `.lgm` file) | 81 ms |
| HDFS (1.6 GB) | 3,478 bytes (0.006%) | 25 ms |
| BGL (0.7 GB) | 48,761 bytes (0.34%) | 36 ms |
| Test log with 57,000 random addresses (125 MB) | 244,644 bytes (2.53%) | 48 ms |

The last log is above 2%, because it is a bad case: almost each address is only in one block. For very small logs, the index is also larger than 2%, but an index is not necessary for them.

| Search with 8 threads | Without the index | With the index |
|---|---|---|
| HDFS four times, address that is not there | 58 ms | 4.7 ms |
| HDFS four times, address in 1,252 lines | 103 ms | 77 ms |
| HDFS, address that is not there | 19 ms | 2.7 ms |
| HDFS, address in 313 lines | 33 ms | 27 ms |
| HDFS, `foobar` | 12 ms | 2.7 ms |
| HDFS, `blk_-1608999687919862906` | 120 ms | 120 ms |
| BGL, address that is not there | 28 ms | 20 ms |
| BGL, `foobar` | 24 ms | 21 ms |

- **Large effect:** a term that is in no block or in a small number of blocks.
- **No effect:** a number, or a term that is in almost all blocks.
- **BGL:** the comparison of the term with 9,263 templates uses most of the time. The index does not change this.
- All these files were in the memory of the system. For a file on a disk, the effect is larger, because the search does not read most of the file. Refer to step 8.

**A change to the plan:** the plan had a flag for each block with inline strings, and the search examined such a block always. But 45 of 45 blocks in BGL and 64 of 95 in HDFS have inline strings. Thus the index contains these strings.

**A correction to steps 4 and 5:** in the random test, 98% of the small blocks were PLAIN blocks. Thus the test compared fewer LOG blocks than the results of these steps show. For the tests, the encoder makes small LOG blocks also. The test found no error in the search with threads after this change.

**Defects that the tests found in step 6. They are corrected:** a hostile index could put parts of two different lines together, or stop the search with an error. The block header must also show that the search can ignore the block.

**Tests of step 6 on Windows, no errors:**

| Test | Results compared |
|---|---|
| Examples and random logs with an index, compared with the reference | 4,941 |
| Sample logs with an index, compared with the reference | 2,135 |
| HDFS, BGL, and the log with many addresses: with and without the index | 314 |
| Random logs with small blocks: correct index, index of a different file, and hostile index | 4,214 |
| Files with damage: the index of 1 and 3 threads, and the search with it | 5,720 |

In the random logs, the index rejected 26% of the blocks. Four intentional errors in the index code were all found.

**Step 7, hostile files and the four systems:** the gate is no sanitizer errors. **The step is complete on the four systems.** The sanitizers of clang ran on Linux, macOS, and FreeBSD. They did not run on Windows, because that computer has no clang, and WSL does not start.

On Windows, three other tools did a part of the work of the sanitizers:

- **An allocator for the tests:** a protected page is after each buffer. It also finds a second `free`, memory that is not free at the end, and the use of memory without a value.
- **Traps for undefined behavior** from GCC. A library is not necessary for them.
- **`tests/fuzz/cover_fuzz.c`**, a small fuzz engine that keeps the inputs that start new code. It found seven of seven intentional errors.

These tools do not find data races between threads, or errors in buffers on the stack in all cases.

| Defect found in step 7, corrected | Effect |
|---|---|
| `read_values()` in `src/part.c`: for a column of strings that are not in the dictionary, the code calculated a pointer from a stream that was not loaded. The clang sanitizer found this on Linux. | The results were correct, but it is undefined behavior in C |
| Two empty strings in a damaged block: a null pointer went to `memcmp` with the size 0 | None in practice, but it is an error in the C standard |
| A hostile index of 15 KB with 400 million empty strings | The search used 8.4 s. With the correction, it uses 0.13 s and ignores the index. |

| Weak test found in step 7, corrected | Result |
|---|---|
| `fuzz-decode` started without good files, so it saw almost only PLAIN blocks | `tests/fuzz/seeds.c` makes 64 small files. The test ran 3,570 parts of the code, not 1,180. |
| No fuzz test for a hostile index with correct checksums | `tests/fuzz/index.c`. It found four of four intentional errors in the limits. |

| Test on Windows, no errors after the corrections | Quantity |
|---|---|
| Fuzz test of a hostile index | 111,067 runs in 5 minutes |
| Fuzz test of the decoder, the search, and the maker of the index | 152,414 runs |
| Fuzz test of the encoder and the decoder | 15,254 runs |
| Random logs: searches with one to eight threads, with and without the index | 2,954 |
| HDFS index with one changed byte, or short: the search gives the same lines | 3,091 |
| Sample logs with three different contents of new memory: the same output | 30 |
| Reference tests, with an index | 5,271 |
| Command line tests | 182 of 182 |

Most fuzz runs were before the two corrections on Windows. After the last of these two, the fuzz tests of the index and the decoder did 8,695 runs.

| Test on Linux with clang 21.1.8, 2026-12-29, no errors after the correction of `src/part.c` | Quantity |
|---|---|
| `search-check`: random logs with the address and undefined behavior sanitizers | 9,072 times the search |
| `search-check`: random logs with the thread sanitizer | 5,446 times the search |
| `search-check`: fuzz test of a hostile index | 4,866 runs |
| `search-check`: fuzz test of the decoder, the search, and the maker of the index | 36,191 runs |
| `search-check`: examples and random logs, compared with the reference | 13,977 |
| libFuzzer: index, decoder, and encoder, 50 seconds each | 58,526 runs |
| `check-full`: lossless, and the search with the sanitizers | 52 of 52 files |
| `valgrind`, also with the index and the search | 52 of 52 files |
| Command line tests | 183 of 183 |

The thread sanitizer found no data races. These tests also do the Linux and sanitizer work that is "not done" in the text of steps 2 to 5. The checksums of three `.lgm` files and their indexes are the same on Linux and Windows. `HANDOFF.md` has these values.

| Test on macOS 27.3 with an Apple processor, 2026-12-29, no errors | Quantity |
|---|---|
| `search-check`: random logs with the address and undefined behavior sanitizers | 3,290 times the search |
| `search-check`: random logs with the thread sanitizer | 1,890 times the search |
| `search-check`: fuzz test of a hostile index | 8,746 runs |
| `search-check`: fuzz test of the decoder, the search, and the maker of the index | 80,948 runs |
| `search-check`: examples and random logs, compared with the reference | 13,977 |
| `check-full`: lossless, and the search with the sanitizers | 52 of 52 files |
| Command line tests | 185 of 185 |

The three `.lgm` files and their indexes also have the same checksums on macOS. libFuzzer and `valgrind` did not run there, because they are not available with the tools from Apple.

| Test on FreeBSD 14.2 with 2 CPUs, 2026-12-29, no errors | Quantity |
|---|---|
| `search-check`: random logs with the address and undefined behavior sanitizers | 1,022 times the search |
| `search-check`: random logs with the thread sanitizer | 602 times the search |
| `search-check`: fuzz test of a hostile index | 1,168 runs |
| `search-check`: fuzz test of the decoder, the search, and the maker of the index | 7,639 runs |
| `search-check`: examples and random logs, compared with the reference | 13,977 |
| Command line tests | 185 of 185 |

The first run on FreeBSD found calculations with a null pointer for empty lists. They are corrected. The checksums of the three `.lgm` files and their indexes are also the same there. `check-full`, `fuzz`, and `valgrind` did not run on FreeBSD.

**To do step 7 again,** start these commands. On FreeBSD, use `gmake`:

```
make -s -f maint.mk -j8 all
make -f maint.mk search-check
LOGAMI=$PWD/build/$(sh tests/system.sh)/logami sh tests/cli.sh
```

`search-check` must have clang and Python 3. It uses only synthetic data, and libFuzzer is not necessary. It runs the search with the address, undefined behavior, and thread sanitizers, and it shows one line for each test. If the system has the necessary tools, start `make -f maint.mk check-full`, `fuzz`, and `valgrind` also. These three use the sample logs or libFuzzer.

**Step 8, a log of 100 GB on a disk:** the index makes a search for an address 23 to 37 times faster from the disk. Without the index, the disk is the limit for almost all searches.

The test log is 64 copies of the HDFS log, with different dates and addresses in each copy. It has 101 GB of source text and 715 million lines. The `.lgm` file has 3.4 GB and 6,020 blocks. The index has 107,003 bytes (0.003%), and logami makes it in 4.0 s from the disk.

This table shows the time with 8 threads. "Disk" is a file that is not in the memory of the system. The disk gives 1.0 GB/s.

| Search | Lines | Disk, no index | Disk, index | Memory, no index | Memory, index |
|---|---|---|---|---|---|
| Address that is not there | 0 | 3,511 ms | 96 ms | 819 ms | 52 ms |
| Address in one copy | 313 | 3,499 ms | 135 ms | 819 ms | 66 ms |
| Frequent address in one copy | 39,288 | 3,532 ms | 151 ms | 826 ms | 86 ms |
| `foobar` | 0 | 3,535 ms | 93 ms | 438 ms | 49 ms |
| `PacketResponder` | 218,454,400 | 3,650 ms | 3,503 ms | 1,261 ms | 1,160 ms |
| `blk_-1608999687919862906` | 17,216 | 7,975 ms | 7,981 ms | 7,133 ms | 7,121 ms |

- **The goal of 100 GB/s:** an address that is not there is at 123 GB/s from memory without the index. From the disk, it is at 29 GB/s without the index, and at more than 1,000 GB/s with it.
- **Below the goal:** a word that is in most blocks (80 GB/s from memory), and a long number (14 GB/s). The index does not help these searches, because the term can be in almost all blocks.
- **Limit of this test:** the copies have the same block numbers and the same text. A log of 100 GB from one system can have more templates, and its index can be larger.

**Defect found in step 8, corrected:** the search read the 6,020 block headers one after the other. From the disk, a search with the index used 1,170 to 2,040 ms. The index contains the size of each block after this change, so 32 threads read the headers at the same time. Small logs have the same speed as before.

logami refuses an index that an earlier build made, and shows a message. Make such an index again with `--index`.

| Test of step 8 on Windows, no errors | Quantity |
|---|---|
| Decompression of the test log, compared with the source | 100,990,905,984 bytes |
| Search results, compared with the lines of the source | 10 |
| HDFS index with one changed byte, or short: the search gives the same lines | 3,478 |
| Fuzz test of a hostile index | 12,527 runs |
| Fuzz test of the decoder | 14,063 runs |
| Random logs: results with and without the index | 1,722 |
| Reference tests, with an index | 5,845 |
| HDFS and BGL: results with and without the index | 98 |
| Command line tests | 183 of 183 |

One command line test is new: the index of a different log with the same size. It finds the error if the search does not compare the headers.

## Not measured

- Different disks. Step 8 used one disk, with 1.0 GB/s.
- Searches for words and numbers, and the time of a search for a MAC address or a UUID.
- Level 9 with large logs. Its blocks are four times larger, so a block with a result costs more.

## Ideas that I rejected

| Idea | Cause |
|---|---|
| A list of line numbers for each address | 9.6% of the `.lgm` size for the sample logs, and 20% for HDFS. The columns give the lines quickly. |
| A text index | Much larger than the `.lgm` file |
| A map of the column positions in each block | It saves only the count step, and only in blocks with a result |
| An index of all numbers | Too large, refer to "The index" |

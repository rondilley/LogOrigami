# How LogOrigami works

An origami artist folds a large sheet of paper into a small shape, and cuts nothing. You can open the shape again and get the same sheet. LogOrigami does this with a log. The program, `logami`, folds the text along the lines that the log messages themselves supply: their structure.

This document explains the method with pictures and an example from a public log. You do not have to know the source code. For all the bytes of the file, refer to [FORMAT.md](FORMAT.md).

## The idea

A program writes most log lines with a small number of print statements. For example, an SSH server has one statement for each incorrect password:

```c
log("Failed password for %s from %s port %d ssh2", user, address, port);
```

The statement is in the program one time, but its text is in the log thousands of times. Only the user, the address, and the port change. `logami` finds the statement again from its output. Its name is a **template**. The parts that change are the **fields**.

The public `openssh` log shows the effect. It has 290,841 lines, but `logami` stores only 448 templates for it. In the first block, ten templates make 97% of the lines.

| `openssh` log | Bytes | Bytes for each line |
|---|---|---|
| Source text | 31,999,925 | 110 |
| `zstd -19` | 1,227,595 | 4.2 |
| `logami -3` | 310,488 | 1.1 |

A usual compressor, such as zstd, sees a log as a sequence of bytes. It finds text that comes again, and writes a reference to it. For each line, it must write some of these references again. `logami` knows what a line is, so it can write one small number for all the constant text of the line.

## The full process

```mermaid
flowchart TD
    A["Log text"] --> B["Cut into blocks of full lines<br/>16 MB, or 64 MB at level 9"]
    B --> C["1. Read each byte one time<br/>find the fields"]
    C --> D["2. Templates<br/>the constant text, one time"]
    C --> E["3. Columns<br/>the values of each field"]
    D --> F["4. Relations and encodings<br/>store only what is new"]
    E --> F
    F --> G["5. zstd<br/>for each stream of data"]
    G --> H["Compressed file .lgm"]
```

Most of the gain comes from steps 1 to 4. zstd is only the last step. The subsequent sections show each step.

## Step 1: read the line one time

The first part of the program is a **state machine**. It reads the bytes of a line from left to right. At each byte, it knows what type of word it is in. It does not go back to read the word again, because that uses time.

```mermaid
stateDiagram-v2
    [*] --> Separator
    Separator --> Word: a letter
    Separator --> Number: a digit
    Word --> Separator: end, constant text
    Word --> Mixed: a digit
    Number --> Separator: end, number field
    Number --> Hex: a letter from a to f
    Number --> Composite: a colon, a period, or a hyphen
    Composite --> Separator: end, time or address field
    Hex --> Separator: end, hex field
    Hex --> Mixed: a different letter
    Mixed --> Separator: end, string field
    Separator --> [*]: end of the line
```

The picture shows the primary states, not all of them. The basic rule is simple:

- A word **without a digit** is constant text. It stays in the template.
- A word **with a digit** is a field.

The state machine calculates the value of a number while it reads the digits. Thus the value is available at the end of the word. `logami` stores it as an integer, not as text.

| Text in the log | Field type | What `logami` stores |
|---|---|---|
| `Dec 10 07:11:44` | Time | Seconds, as the difference from the line before |
| `32484` | Decimal number | An integer |
| `202.100.179.208` | IPv4 address | 4 bytes, not 15 |
| `00ff` | Hex number | An integer. The template stores the width and the letter case. |
| `test9` | String | The text, one time |

There are also types for IPv6 and MAC addresses, UUIDs, dates, and quantities of data such as `(1.39 KB)`. The decoder must write the same text again from the value. If it cannot do this, `logami` uses a different type. For example, `01.2.3.4` has a zero at the start, so it is not an address field.

**Fast paths** make this step faster. Log lines are not random: the next line frequently has a template that `logami` can predict from the line before. If the prediction is correct, `logami` compares the constant text in large pieces and reads only the fields. For the `openssh` log, 86% of the predictions are correct.

A fast path changes only the speed. The output is the same without it.

## Step 2: make the templates

These lines are from the `openssh` log. They are three steps of one attempt to log in:

```
Dec 10 07:11:42 LabSZ sshd[24224]: Invalid user chen from 202.100.179.208
Dec 10 07:11:42 LabSZ sshd[24224]: input_userauth_request: invalid user chen [preauth]
Dec 10 07:11:44 LabSZ sshd[24224]: Failed password for invalid user chen from 202.100.179.208 port 32484 ssh2
```

`logami` makes these templates from them:

| Name | Template |
|---|---|
| A | `<TIME> LabSZ sshd[<DEC>]: Invalid user <STR> from <IPV4>` |
| B | `<TIME> LabSZ sshd[<DEC>]: input_userauth_request: invalid user <STR> [preauth]` |
| C | `<TIME> LabSZ sshd[<DEC>]: Failed password for invalid user <STR> from <IPV4> port <DEC> ssh2` |

The user name `chen` has no digit, so the state machine thinks that it is constant text. At first, each user name thus makes its own template. Two more folds correct this type of problem:

```mermaid
flowchart LR
    subgraph M["Merge: too many templates"]
        A1["Invalid user chen from IPV4"] --> A4["Invalid user STR from IPV4"]
        A2["Invalid user admin from IPV4"] --> A4
        A3["Invalid user oracle from IPV4"] --> A4
    end
    subgraph F["Fixed field: too many fields"]
        B1["from IPV4: 14<br/>always 103.99.0.122"] --> B2["from 103.99.0.122: 14<br/>constant text"]
    end
```

- **Merge:** if 16 or more templates are different in only one word, they become one template. That word becomes a string field.
- **Fixed field:** if a field has only one value in all lines of its template, it becomes constant text. This applies to templates with 32 lines or more in a block.

Web logs have a third problem. Their page addresses and browser names have many different words, and each one can make a new template. If the first 1 MB of a block shows this, `logami` stores each text in quotation marks as one string.

## Step 3: turn lines into columns

After step 2, each line is a template number and some values. Now `logami` turns the data. It puts all values of one field together, in a **column**.

```mermaid
flowchart LR
    subgraph L["Lines: each has values of different types"]
        L1["line 1: 24224, chen, 202.100.179.208, 32484"]
        L2["line 2: 24227, admin, 5.36.59.76, 42393"]
        L3["line 3: 24230, test9, 52.80.34.196, 36060"]
    end
    subgraph K["Columns: each has values of one type"]
        K1["process: 24224, 24227, 24230"]
        K2["user: chen, admin, test9"]
        K3["address: 202.100.179.208, 5.36.59.76, 52.80.34.196"]
        K4["port: 32484, 42393, 36060"]
    end
    L --> K
```

The values in this picture are an example. This step helps because the values in one column are almost the same, or have a pattern:

- Process numbers increase by small steps.
- The same addresses come again and again.
- User names come from a small group.

In a line, these related values are far apart. In a column, they are adjacent, and each column can use the method that is best for its data.

The template numbers of the lines also become a list of small numbers. The most frequent template in the block is number 1. This list keeps the sequence of the lines, so the decoder can put them back in the correct sequence.

## Step 4: store only what is new

This is the most important fold. For each column, `logami` examines two questions.

### Can a different value predict this one?

This is a **relation**. In the example above, the number `24224` is in all three lines. It is sufficient to store it one time.

```mermaid
flowchart LR
    A["Template A<br/>process 24224<br/>user chen<br/>address 202.100.179.208"]
    B["Template B<br/>process: link to A<br/>user: link to A"]
    C["Template C<br/>process: link<br/>user chen: position in a table<br/>address: position in a table<br/>port 32484: new"]
    B -- "same value, a line near this one" --> A
    C -- "same value, a line near this one" --> B
```

The picture shows the principle. `logami` selects the relation for each column, and the source of a link can also be a different template.

| Relation | The value comes from | Example |
|---|---|---|
| LINK | The same value in a line near this one, frequently with a different template | The process number of a session |
| LINE | A different field in the same line, plus a difference | A start number and an end number |
| TIME | The time of the line, plus a difference | A second time in the line, in seconds or milliseconds |
| FRAC | The fraction of a second in the line before, plus a difference | `07:11:44.125` |
| SEQ | A counter that increases through all lines | An event number |

### What is the smallest form of the other values?

This is the **encoding**. A column can use one of these forms:

| Encoding | Method | Good for |
|---|---|---|
| CONST | One value for the full column | A value that does not change |
| DELTA | The difference from the value before | Counters, process numbers |
| TABLE | Each different value one time, then its position | Addresses, user names |
| SPLIT | All high bytes first, then the lower bytes | Port numbers |
| PLAIN | Each value as it is | Small numbers |
| INLINE | The text of each string | Strings that do not come again |

`logami` does not only use rules to select the form. At level 3 and above, it compresses the column in different forms and keeps the smallest one. In the `openssh` log, the most frequent template got these encodings:

| Field of `Failed password for <STR> from <IPV4> port <DEC>` | Encoding |
|---|---|
| Process number | DELTA |
| User | TABLE |
| Address | TABLE. One bit shows that the address is the same as in the line before. |
| Port | SPLIT |

Times have their own method. `logami` stores the difference in seconds from the line before. In a busy log, this difference is usually 0 or 1.

## Step 5: compress the streams

At this time, the data is in different **streams**: one for the numbers, one for the addresses, one for the times, and so on. There are 21 types of stream. `logami` compresses each stream with zstd. Data of one type compresses better alone than together with other types.

These are the parts of the compressed `openssh` log at level 3:

```mermaid
pie showData
    title Compressed bytes of the openssh log (310,488 in total)
    "Numbers" : 162171
    "Line times" : 60351
    "Template of each line" : 16421
    "Positions in tables" : 16265
    "Links" : 14057
    "Templates and strings" : 13443
    "Addresses" : 9251
    "Other" : 18529
```

The part "Other" contains the copy of the dictionary, the bits for equal values, and some small streams.

The constant text of all 290,841 lines is almost free: it is a part of the 4% for "Templates and strings". More than half of the file is numbers. Port numbers are the largest part of them, and they are almost random. No lossless program can make random data much smaller.

If zstd alone gives a smaller result for a block, `logami` stores the block in that form. Thus a file without a log structure does not become much larger than with zstd.

## The file

```mermaid
flowchart TD
    H["File header"] --> B1["Block 1<br/>new templates and strings<br/>columns"]
    B1 --> B2["Block 2<br/>only the new templates and strings<br/>columns"]
    B2 --> B3["More blocks"]
    B3 --> D["Copy of the dictionary"]
    D --> E["End block<br/>total bytes and lines"]
    B1 -. "block 2 uses the entries of block 1" .-> B2
```

All blocks use one **dictionary** of templates and strings. A block contains only the entries that no earlier block has. Thus the first block pays for most of the templates, and the subsequent blocks use them.

The disadvantage is that a damaged block can remove entries that a subsequent block must have. For this reason, the end of the file has a second copy of the dictionary. With this copy, `logami --recover` can write the good blocks after the damage.

## More than one thread

Each thread does the work for one full block. Most of the work uses no data from other blocks, so the threads operate independently. Only the last part has a sequence: the block gets its dictionary entries, and `logami` writes it.

```mermaid
sequenceDiagram
    participant T1 as Thread 1
    participant T2 as Thread 2
    participant F as Dictionary and output file
    T1->>T1: read block 1
    T2->>T2: read block 2
    par at the same time
        T1->>T1: templates, columns, zstd
    and
        T2->>T2: templates, columns, zstd
    end
    T1->>F: add new entries, write block 1
    Note over T2: waits for its turn
    T2->>F: add new entries, write block 2
```

The compressed file has the same bytes for each number of threads. This is a rule of the project, and the tests examine it.

## Open the file again

To decompress a file, `logami` does the steps in the opposite direction:

```mermaid
flowchart LR
    A["Block"] --> B["Checksum<br/>of the block"]
    B --> C["zstd:<br/>get the streams"]
    C --> D["Make the columns:<br/>tables, differences, links"]
    D --> E["For each line:<br/>copy the template text,<br/>write the values"]
    E --> F["Checksum<br/>of the text"]
    F --> G["Write the text"]
```

This is faster than compression, because the decoder does not have to find templates or compare encodings. It knows the template of each line. It copies the constant text and writes the values between the pieces.

The last checksum is important. The block contains a checksum of its source text. If the new text does not agree with it, `logami` stops with an error and does not write the incorrect text. The decoder also does a check of each length and position before it uses it. This is necessary because a file can have damage or come from an attacker.

## Compression levels

| | Level 1 | Level 3 (default) | Level 9 |
|---|---|---|---|
| Merge and relations | no | yes | yes, with a wider range for links |
| Selection of the encoding | by rules | by trials | by trials |
| Block | 16 MB | 16 MB | 64 MB |
| zstd level | 1 | 3, and 6 for some small streams | 16 to 19 |
| `openssh` log | 409,591 bytes | 310,488 bytes | 272,850 bytes |

## When this does not help

- **Text that is not a log:** if the lines do not have the same templates, the result is near that of zstd.
- **Very small files:** the templates use space, and only a small number of lines use them.
- **Random values:** keys, checksums, and random UUIDs do not become smaller. They set the limit for a log that contains many of them.

## Where to read more

| Document | Contents |
|---|---|
| [README.md](../README.md) | Install, use, and results |
| [FORMAT.md](FORMAT.md) | Each byte of the file format |
| [COMPARISON.md](COMPARISON.md) | Comparison with DeLog, Denum, LogLite, CLP, and usual compressors |
| [PLAN.md](PLAN.md) | The design, and the experiments that did and did not help |

This table shows where the steps are in the source code:

| File | Step |
|---|---|
| `src/lex.c` | 1: the state machine and the fast paths |
| `src/tset.c`, `src/lgtime.c` | 1 and 2: templates, dates, and times |
| `src/enc.c` | 2 to 5: merge, columns, relations, encodings, and the dictionary |
| `src/search.c` | Search for addresses, words, and numbers in a compressed file |
| `src/index.c` | The index file `FILE.lgm.lgi`, for the search |
| `src/part.c` | Decode of only the necessary values of a block, for the search |
| `src/dec.c`, `src/file.c` | Decompression, checksums, threads, and `--recover` |

To see the streams of your own log, use `logami -v -v FILE`.

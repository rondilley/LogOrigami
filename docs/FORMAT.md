# The logami file format

<p align="center">
  <img src="images/LogOrigami_Logo_Text.jpeg" alt="LogOrigami logo, with the text: Lossless log compressor" width="480">
</p>

**Version:** 1. This version does not change. If a subsequent version of logami changes the format, it uses a higher version number, and it must continue to read version 1. A decoder must refuse a version that it does not know.

The files in `tests/format1/` are examples of version 1. The tests read them.

Version 1 has these additions from 2026-12-25, before the first release: time layouts 6 to 9, field types 12 and 13, relations 4 and 5, and streams 19 and 20. A development build from before these changes refuses a file that uses them.

The change of 2026-12-26 for quoted text is only in the encoder. It uses the field type STR, so it did not change the format.

## Rules

1. The decoder writes the same bytes as the source, or it stops with an error.
2. The encoder can write a file to a pipe. It does not go back in the output.
3. A block needs only the dictionary entries from the blocks before it. The dictionary copy at the end also contains these entries.
4. All integers in the headers are little-endian. "u32" is an integer of 32 bits without a sign. "i64" is an integer of 64 bits with a sign.
5. A **varint** contains 7 bits in each byte, with the low bits first. Bit 7 is 1 in each byte but the last. A varint has a maximum of 10 bytes and holds a maximum of 64 bits. The encoder writes the shortest form.
6. A **signed varint** is a varint of `(v << 1) ^ (v >> 63)`. Thus 0, -1, 1, -2 become 0, 1, 2, 3.
7. The checksum is XXH64 with seed 0. `src/util.c` contains the function. The checksum finds damage. It does not give protection against an attacker.
8. A reserved byte or flag is 0. The decoder refuses other values.

## File structure

| Part | Quantity |
|---|---|
| File header | 1 |
| LOG and PLAIN blocks | 0 or more, in the sequence of the source |
| DICT blocks | 0 or more |
| END block | 1 |

A second logami file can come immediately after the END block. The decoder then writes the two sources, one after the other. The usual file extension is `.lgm`.

### File header (48 bytes)

| Byte | Type | Contents |
|---|---|---|
| 0 | 8 bytes | `89 4C 47 4D 0D 0A 1A 0A` |
| 8 | u8 | Version: 1 |
| 9 | 3 bytes | Reserved |
| 12 | u32 | Maximum source bytes in a block. The usual value is 16,777,216. The limit is 67,108,864. |
| 16 | u64 | Reserved |
| 24 | u64 | ID of the start dictionary. 0 means none. Version 1 must have 0. |
| 32 | u32 | Maximum number of templates. The limit is 16,777,216. |
| 36 | u32 | Maximum dictionary size (refer to "Dictionary size"). The limit is 67,108,864. |
| 40 | u64 | Checksum of bytes 0 to 39 |

The first eight bytes show damage from a text-mode copy, as in a PNG file. The decoder uses the three maximum values to set its memory limits before it reads a block.

### Block header (64 bytes)

| Byte | Type | Contents |
|---|---|---|
| 0 | 4 bytes | `LGMB` |
| 4 | u8 | Block type: 1 LOG, 2 PLAIN, 3 DICT, 4 END |
| 5 | u8 | Flags. Bit 0: the last line of this block has no newline. |
| 6 | u16 | Number of streams |
| 8 | u32 | Block number. The first block is 0. |
| 12 | u32 | Source bytes in this block |
| 16 | u32 | Payload bytes after this header |
| 20 | u32 | Number of lines (LOG only) |
| 24 | u32 | First template ID in this block |
| 28 | u32 | First string ID in this block |
| 32 | i64 | First line time in this block, in seconds from 1970-01-01 00:00:00 (LOG only). It is 0 if there is no line time. |
| 40 | u64 | Checksum of the source bytes |
| 48 | u64 | Checksum of the payload |
| 56 | u64 | Checksum of bytes 0 to 55 |

A reader can go from header to header with the payload length. Thus it can find a block or a time range without decompression.

### Payload

The payload of a LOG, PLAIN, or DICT block starts with the stream directory. Each entry has 12 bytes:

| Byte | Type | Contents |
|---|---|---|
| 0 | u8 | Stream number |
| 1 | u8 | Codec: 0 stored, 1 zstd (one frame) |
| 2 | u16 | Reserved |
| 4 | u32 | Bytes before compression |
| 8 | u32 | Bytes in the file |

The stream numbers increase, and each number occurs one time. The stream data follows in the same sequence. A stream that is not in the directory is empty.

The total stream bytes before compression must not be more than four times the source bytes plus 1,048,576. If a LOG block is above this limit, the encoder writes a PLAIN block. For a DICT block, the limit is 67,108,864 bytes.

### Block types

- **LOG:** full lines, as templates and columns.
- **PLAIN:** source bytes in stream 16, without a structure. The encoder uses it if it is smaller than a LOG block, or for a line that is longer than a block. A PLAIN block can start or stop in the middle of a line.
- **DICT:** a copy of dictionary entries in streams 0 to 2. The source byte count is 0. The first DICT block starts at template ID 0 and string ID 0, and the subsequent blocks continue from there. The copy does not contain the entries that the last LOG block added, because no other block needs them.
- **END:** no streams. The payload has four u64 values:
  - the total source bytes
  - the total number of lines in LOG blocks
  - the number of LOG and PLAIN blocks
  - the distance in bytes from the file header to the first DICT block, or 0 if there is none

A decoder that reads a pipe can ignore the DICT blocks after a check of the checksums. If there is no END block, the file is not complete, and the decoder must give an error after the last good block.

## Templates and strings

### Template definition (stream 0)

New templates get the subsequent IDs. The first ID is in the block header. A definition is a varint with the number of elements, then the elements. Each element starts with a varint `x`:

- If `x` is even, `x / 2` bytes of constant text follow. The length is 1 or more. Two constant texts cannot come one after the other.
- If `x` is odd, `(x - 1) / 2` is a field type. The parameters of the field follow.

A template does not contain the newline of the line. It has a maximum of 4,096 fields. Its longest text, without the strings, has a maximum of 1,245,184 bytes. The encoder writes a line above its own limits as a raw line.

### Field types

| Type | Name | Parameters | Text that the decoder writes | Class |
|---|---|---|---|---|
| 1 | DEC | none | Decimal, no zeros at the start, 0 to 2^64 - 1 | INT |
| 2 | DECW | u8 width, 1 to 19 | Decimal, with zeros at the start to fill the width | INT |
| 3 | HEXL | u8 width, 0 to 16 | Hex with a to f. Width 0: no zeros at the start. | HEX |
| 4 | HEXU | u8 width, 0 to 16 | The same as HEXL, with A to F | HEX |
| 5 | IPV4 | none | Four decimal numbers with no zeros at the start | IP4 |
| 6 | IPV6 | none | The RFC 5952 form | IP6 |
| 7 | MAC | u8 separator (`:` or `-`), u8 case (0 low, 1 high) | Six pairs of hex digits | MAC |
| 8 | STR | none | The bytes of the string. They can include spaces and other separators. | STR |
| 9 | TIME | refer to "Time" | Date and time | INT |
| 10 | DATE | none | `YYYY-MM-DD` | INT |
| 11 | CLOCK | none | `hh:mm:ss` | INT |
| 12 | SIZE | u8 form, refer to "Sizes" | A size, for example `1.39 KB` | none |
| 13 | UUID | u8 case (0 low, 1 high) | 32 hex digits in groups of 8, 4, 4, 4, and 12, with `-` between the groups | UUID |

A value that does not fit the width is an error. If the decoder cannot write the same text from a type, the encoder must use a different type. For example, `01.2.3.4` is not an IPV4 field.

IPV6 fields do not use the mixed form with an IPv4 address at the end. The encoder writes such a text with other fields.

A UUID field contains all 16 bytes of the text. The version and variant bits have no special function. The encoder writes a UUID that has letters of the two cases with other fields.

### Sizes

A SIZE field has no value and no column. The decoder calculates its text from `n`, the value of the last DEC field before it in the template. For example, `1228 bytes (1.19 KB)` has one DEC field and one SIZE field. The decoder must refuse a template with a SIZE field that has no DEC field before it.

| Bits of the form | Meaning |
|---|---|
| 0 to 2 | Digits after the decimal point, 0 to 3. The value 4 means three digits in total. There are 2 digits after the point if the number before the point is less than 10. There is 1 digit if it is less than 100. There are 0 digits for a larger number. Other values are not permitted. |
| 3 | 0: remove the digits that are not in the text. 1: use the nearest number that has these digits. If two numbers are equally near, use the larger one. |
| 4 | `k`, the step between units. 0: 1024. 1: 1000. |
| 5 | 1: write `i` before the `B`, for example `KiB`. |
| 6 and 7 | 0 |

These steps give the text:

1. If `n` is less than `k`, the text is `n` as a decimal number, a space, and `B`. There are no more steps.
2. The unit `u` is the largest of 1 to 5 for which `k^u` is not more than `n`. The letters are `K`, `M`, `G`, `T`, and `P`.
3. If bit 3 is 0, divide `n` by `k` `u - 1` times, and remove the remainder each time. Then divide by `k` to get the number, and remove the digits that are not in the text.
4. If bit 3 is 1, divide `n` by `k^u` one time and use the nearest number. The number of digits comes from the result of the division. Thus `9.999` gives `10.00`.
5. The text is the number, a space, the letter of the unit, `i` if bit 5 is 1, and `B`.

The encoder in this source tree uses SIZE only between `(` and `)`, and only if the calculated text is the same as the source. If it is not the same, the encoder writes the number with other fields.

### Fixed fields

If a field has only one value in all lines of its template in a block, it is not a field. The encoder writes the value as constant text in the template definition, and the field has no column. The SIZE fields that use this value also become constant text. The decoder does no special step for this.

The encoder in this source tree does this if the template has 32 lines or more in the block. With fewer lines, it is not sufficiently sure that the value is fixed. A field with one value then stays a field, with the CONST encoding. Date and time fields always stay fields.

### Strings (streams 1 and 2)

New strings get the subsequent IDs. Stream 1 has one varint for each new string: its length, 1 or more. Stream 2 has the bytes. All columns use the same string dictionary. Each column in a block has its own small table with the frequent values first (refer to TABLE).

### Dictionary size

The dictionary size is the sum of these values:

- the bytes of all template definitions
- 48 for each template
- 24 for each template element
- the bytes of all strings
- 4 for each string

These constants include the memory for the tables of the decoder. Without them, a hostile file with many small entries can use much more memory than the limit. If a new template does not fit, the encoder writes the line as a raw line. If new strings do not fit, it uses INLINE.

## Time

The parameters of a TIME field are:

1. u8 layout
2. u8 digits in the fraction, 0 to 9
3. u8 character before the fraction, only if there are digits (`.` or `,`)
4. u8 zone form
5. signed varint of the zone in minutes, only for zone forms 2, 3, and 4

| Layout | Text |
|---|---|
| 1 | `Mmm dd hh:mm:ss`. A day less than 10 has a space before it. |
| 2 | `YYYY-MM-DDThh:mm:ss` |
| 3 | `YYYY-MM-DD hh:mm:ss` |
| 4 | `Www Mmm dd hh:mm:ss YYYY`. The day has two digits. |
| 5 | `dd/Mmm/YYYY:hh:mm:ss` |
| 6 | `MM.DD hh:mm:ss`. The month and the day have two digits. |
| 7 | Seconds from 1970-01-01 00:00:00, as a decimal number of 10 digits: 1000000000 to 9999999999 |
| 8 | `YYYY-MM-DD-hh.mm.ss` |
| 9 | `YYYYMD-h:m:s:f`. The month, the day, the hour, the minute, the second, and the fraction have no zeros at the start. For example, `201811-14:7:0:125` is 2018-01-01 14:07:00.125. |

| Zone form | Text |
|---|---|
| 0 | none |
| 1 | `Z` |
| 2 | `+hh:mm` or `-hh:mm` |
| 3 | `+hhmm` or `-hhmm` |
| 4 | a space, then `+hhmm` or `-hhmm` |

- The fraction comes after the seconds. The zone comes last. Layouts 4 and 7 cannot have a fraction or a zone. Layouts 8 and 9 cannot have a zone.
- Layout 9 always has a fraction with 3 digits and the character `:` before it. Other layouts cannot use this character. The value 5 has the text `5`, not `005`.
- In layout 9, a date such as `2018111` can have two meanings. The encoder can select each date that gives the correct text. It selects the date with the smallest difference from the line before.
- The time value is the clock time in the text, as seconds from 1970-01-01 00:00:00. The decoder does not use the zone to change the value.
- The year is 0001 to 9999 and the calendar is Gregorian. Second 60 and hour 24 are not permitted.
- Layouts 1 and 6 have no year. The encoder can select each year that gives the correct text. It selects the year with the smallest difference from the line before.
- A number of 10 digits is not always a time. The encoder can write each such number as a DEC field, and the decoder writes the same text. Refer to "Seconds since 1970".
- A zone of -0 minutes is not permitted. The encoder writes `-00:00` with other fields.

**Line time:** the first TIME field in a template is the line time. Stream 5 contains the line times. It is empty if no template of the block has a line time. The first byte is the form:

| Form | Data after the first byte |
|---|---|
| 0 | One signed varint for each line with a line time, in the sequence of the lines: the difference in seconds from the line time before it. |
| 1 | One bit for each line with a line time, with the low bit of each byte first. The remaining bits of the last byte are 0. A bit of 0 means that the time is the same as the time before it. Then one signed varint for each bit of 1, as in form 0. |
| 2 | One signed varint for each line, template by template in the sequence of stream 3. It is the difference from the line time before it in the same template. |

The first difference, and in form 2 the first difference of each template, is from the time in the block header. The encoder selects the smallest form.

**Seconds since 1970:** the encoder in this source tree uses layout 7 only for the line time, and only in a template that has no other TIME field. The first DEC column that agrees with these rules becomes the line time:

1. All its values are from 1000000000 to 2147483647 (2001 to 2038).
2. If the template has 32 lines or more in the block, the values are not all the same. Their differences, from one line of the template to the next, use an average of 3 bytes or less as signed varints.
3. If the template has fewer lines, all values are in the range of the times that rule 2 found in the block.

**Columns from time fields:**

- The seconds of the line time have no column.
- A TIME field that is not the line time has a column with the difference from the line time.
- A DATE field has a column with its day number minus the day number of the line time.
- A CLOCK field has a column with its seconds from midnight minus those of the line time.
- If the template has no line time, the three differences use the first line time of the block. If the block has no line time, they use 0.
- These columns contain the signed varint value as an integer without a sign.
- If a TIME field has a fraction, one more column follows. It contains the fraction digits as an integer.

### Fractions of the line times (stream 19)

This stream is optional. If it is not empty, it contains the fractions of all line times that have a fraction. The columns of these fractions then have the relation FRAC and no other data.

| Byte | Contents |
|---|---|
| 0 | Form: 0 or 1 |
| 1 | `w`, the bytes for each value, 1 to 4 |
| 2 and subsequent | The high bytes of all values, then the bytes after them, and so on to the low bytes |

In form 0, the values are in the sequence of the lines. In form 1, they are template by template, in the sequence of stream 3.

The decoder calculates the fractions in the sequence of the lines, for the two forms:

1. `p` is the fraction of the line before that has a line time with a fraction. For the first line, `p` is 0.
2. If the number of digits is different, the decoder changes `p` to the digits of this line. For more digits, it multiplies `p` by a power of ten. For fewer digits, it divides `p` and removes the remainder.
3. The fraction is `p` plus the value, modulo 10^digits. Each value must be less than 10^digits.

The encoder in this source tree uses the stream if the block has 64 fractions or more. The stream must also be smaller than the usual columns.

## LOG blocks

### Sequence numbers (stream 20)

Some logs have one counter for the lines of all templates. This stream is optional. If it is not empty, it contains the values of all columns with the relation SEQ. These columns have no other data.

A template can have one SEQ column or none. The field must have the type DEC or DECW. Stream 6 has one byte for each column. Thus the decoder can find the SEQ columns before it decodes the other columns.

The first byte is the form. Then there is one signed varint for each line with a SEQ column:

- Form 0: in the sequence of the lines.
- Form 1: template by template, in the sequence of stream 3.

For the two forms, the value is the difference from the SEQ value of the line before that has a SEQ column. The first difference is from 0. The arithmetic is modulo 2^64.

The encoder in this source tree examines the first four decimal fields of each template. It uses the stream if 3/4 or more of the differences are from 1 to 128, up or down. The stream must also be smaller than the usual columns.

### Lines (streams 3, 4, 15, and 16)

- **Stream 3:** a varint with the number of templates in this block, then one varint template ID for each. The most frequent template is first. Each template must occur in the block.
- **Stream 4:** one varint for each line. 0 is a raw line. `n` is template `n` in stream 3, and the first one is 1.
- **Stream 15:** one varint for each raw line: its length without the newline.
- **Stream 16:** the bytes of the raw lines, without the newlines.

The decoder writes a newline after each line. If flag bit 0 is 1, it does not write the newline after the last line.

### Columns

The columns have a constant sequence: the templates in the sequence of stream 3, and the fields of each template from left to right. SIZE fields have no column. A column has one value for each line of its template. The decoder counts these lines in stream 4, so the file does not contain the column lengths.

Stream 6 has one byte for each column. Bits 0 to 3 are the encoding. Bit 4 is the SAME flag. Bits 5 to 7 are the relation (refer to "Relations").

| Encoding | Name | Data in the class stream |
|---|---|---|
| 0 | CONST | One value for all lines |
| 1 | PLAIN | One value for each line |
| 2 | DELTA | Signed varint of the difference from the value before it. The first difference is from 0. The arithmetic is modulo 2^64. |
| 3 | TABLE | A varint with the number of values, then the values. This number is not more than the number of values in the column. Stream 11 has one varint for each line: the position in the table, from 0. |
| 4 | SPLIT | The high bytes of all values, then the bytes after them, and so on to the low bytes. For INT and HEX, one byte with the width (1 to 8) comes first. |
| 5 | INLINE | Stream 13 has one varint length, 1 or more, for each value. Stream 14 has the bytes. |

| Class | Stream | One value in CONST and PLAIN | Other permitted encodings | Bytes in SPLIT |
|---|---|---|---|---|
| INT | 8 | varint | DELTA, SPLIT | 1 to 8 |
| HEX | 10 | varint | DELTA, SPLIT | 1 to 8 |
| IP4 | 9 | 4 bytes, high byte first | SPLIT | 4 |
| MAC | 9 | 6 bytes, high byte first | SPLIT | 6 |
| IP6 | 9 | 16 bytes, high byte first | SPLIT | 16 |
| UUID | 9 | 16 bytes, in the sequence of the text | SPLIT | 16 |
| STR | 12 | varint string ID | INLINE | none |

**Values in a TABLE:** for STR, IP6, and UUID, they have the same form as in PLAIN. For the other classes, each value is a signed varint: the difference from the value before it in the table. The first difference is from 0.

The encoder puts the 128 most frequent values first, then the next 16,256, then the others. Thus the frequent values have positions of one byte. In each of these three groups, the smallest value is first. Addresses of the same network are then adjacent, and their differences are small.

**SAME flag:** stream 7 has one bit for each line of the column, with the low bit of each byte first. The remaining bits of the last byte are 0.

A bit of 1 means that the value is the same as the value before it. The first bit is 0. The encoding then contains only the values with a bit of 0. The flag is not permitted with CONST.

Encodings 6 to 15 are reserved.

### Relations

A relation uses other data of the block to make the values of a column smaller. Stream 17 has one varint parameter for each column with the relation TIME, LINE, or LINK.

| Bits 5 to 7 | Name | Classes | Parameter | Value of the column |
|---|---|---|---|---|
| 0 | none | all | none | The value from the encoding |
| 1 | TIME | INT | Power of ten `p`, 0 to 9 | Line time in seconds × 10^p, plus the signed varint value from the encoding |
| 2 | LINE | INT, HEX | Distance to an earlier column of the same template | Value of that column in the same line, plus the signed varint value from the encoding |
| 3 | LINK | all | Distance to an earlier column of the block | Refer to the text below |
| 4 | FRAC | INT | none | The fraction of the line time, from stream 19 |
| 5 | SEQ | INT | none | The sequence number, from stream 20 |

- The distance is a number of entries in stream 6, 1 or more. The line time has no entry in stream 6, so it cannot be the source.
- For TIME and LINE, the encoding contains the difference as an integer without a sign, as a signed varint does. The arithmetic is modulo 2^64.
- TIME is only permitted if the template has a line time.
- FRAC is only permitted for the fraction of a line time, and only if stream 19 is not empty. Bits 0 to 4 are 0. The column can be the source of a subsequent column.
- SEQ is only permitted if stream 20 is not empty. Bits 0 to 4 are 0. The column can be the source of a subsequent column.
- For LINE and LINK, the two columns must have the same class. For addresses, they must have the same type.

**LINK:** the same value is in a line before or after this line, frequently in a line with a different template. An example is the process number of a session. Stream 18 has one varint `x` for each line of the column:

- `x` is 0: there is no link. The value comes from the encoding, which contains only the values without a link. If all lines have a link, the encoding is PLAIN without the SAME flag, and it has no data.
- `x` is more than 0: `d` is the signed varint value of `x - 1`. `c` is the number of lines of the source template that are not after this line in the block. The value is in line `c - 1 - d` of the source column, from 0.

Thus `d` is 0 for the last line of the source template before this line, and -1 for the first one after it.

### Stream numbers

| Stream | Contents |
|---|---|
| 0 | New template definitions |
| 1 | Lengths of new strings |
| 2 | Bytes of new strings |
| 3 | Template table of the block |
| 4 | Template of each line |
| 5 | Line time differences |
| 6 | Column encodings |
| 7 | SAME bits |
| 8 | INT values |
| 9 | Address values |
| 10 | HEX values |
| 11 | Table positions |
| 12 | String IDs |
| 13 | Lengths of inline strings |
| 14 | Bytes of inline strings |
| 15 | Lengths of raw lines |
| 16 | Bytes of raw lines, or of a PLAIN block |
| 17 | Parameters of the relations |
| 18 | Links |
| 19 | Fractions of the line times |
| 20 | Sequence numbers |

## Why the format has this structure

- **Threads:** a block uses its own template table and value tables. Threads can make the columns of different blocks at the same time. The sequence of the blocks is necessary only for the new dictionary IDs.
- **Frequent values:** a dictionary ID cannot change after the encoder writes it. The table in each block gives the smallest numbers to the values that are frequent in that block.
- **Relations:** a source column always comes before the column that uses it. Thus the decoder can make the columns in one pass.
- **Memory:** strings that occur one time use INLINE. They do not fill the dictionary.

## Decoder checks

The input can be hostile. The decoder must do these checks before it uses a value:

1. All checksums, the version, the reserved fields, and the block numbers.
2. All lengths and counts, against the limits in the file header and the bytes that are available.
3. Each template ID, string ID, and table position, against the size of its table.
4. The bytes that a zstd frame gives, against the stream directory.
5. The bytes that the block writes, against the source byte count. The check must come before each string and each raw line. For the other fields of a line, one check after the line is sufficient if the buffer has space for the largest template.
6. Each time value and fixed-width value, against its permitted range.
7. The distance of each relation, the class of the source column, and each link.
8. After the last line, each stream must be empty.

A small file with correct checksums can use much memory: one block of 64 MB can use more than 1 GB. Thus a decoder must have a limit for its memory.

## Damage recovery

`logami --recover` reads a file with damage and writes all good blocks. The format has these properties for it:

- Each block header has its own checksum, and it contains all data that is necessary to decode the block. The file header is not necessary.
- A decoder can find a block header without the blocks before it. It finds the bytes `LGMB` and does a check of the checksum.
- If the first ID in a block header is more than the subsequent ID, a block is lost. Its dictionary entries are in the DICT blocks.
- The checksum of the source bytes finds an incorrect dictionary entry. Thus the decoder does not write incorrect text.
- The END block gives the total source bytes. Thus the decoder knows if text is lost.

These are the limits:

- Damage in one block causes the loss of the full block. The encoder uses blocks of 16 MB, or 64 MB for level 9.
- If the DICT blocks are also lost, a block is lost if it uses an entry of the lost block.
- A PLAIN block can contain a logami file without compression. If the header of that PLAIN block has damage, the decoder can find the blocks of the internal file. It then writes the text of that internal file.

## Example

This source has four lines and 188 bytes:

```
Dec 22 00:00:01 fw app[12]: from 10.0.0.1 port 443 id 00ff
Dec 22 00:00:01 fw app[12]: from 10.0.0.2 port 443 id 01a0
Dec 22 00:00:04 fw app[12]: from 10.0.0.1 port 443 id beef
-- MARK --
```

This example uses the year 2026, so the first line time in the block header is 1797897601. Lines 1 to 3 have one template with five fields: TIME, DEC, IPV4, DEC, and HEXL with width 4. In this example, line 4 is a raw line.

The four columns are the process number (CONST), the address (TABLE), the port (CONST), and the ID (PLAIN). The line time has no column. These are the streams of the LOG block, without compression:

| Stream | Bytes |
|---|---|
| 0 | `09 13 01 00 00 10 20 66 77 20 61 70 70 5B 03 10 5D 3A 20 66 72 6F 6D 20 0B 0C 20 70 6F 72 74 20 03 08 20 69 64 20 07 04` |
| 3 | `01 00` |
| 4 | `01 01 01 00` |
| 5 | `00 00 00 06` |
| 6 | `00 03 00 01` |
| 8 | `0C BB 03` |
| 9 | `02 82 80 80 A0 01 02` |
| 10 | `FF 01 A0 03 EF FD 02` |
| 11 | `00 01 00` |
| 15 | `0A` |
| 16 | `2D 2D 20 4D 41 52 4B 20 2D 2D` |

The payload has 217 bytes, and the first DICT block is at byte 329. The full file has 541 bytes. The example shows a permitted file with all parts. The encoder of logami writes a smaller file for this source: a PLAIN block, and no DICT block.

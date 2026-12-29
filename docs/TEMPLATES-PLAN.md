# Known templates for logami

**Date:** 2026-12-29. **Status:** on hold. The owner is not sure that known templates help. There is no code for this.

**Goal:** the user tells logami the names of the templates and fields in a log. Then a question can use these names, for example "all lines where `user` is `root`".

## Result of the measurements

The `TODO` file expected three gains: a better ratio, more speed, and better answers. I measured the first two with a changed copy of the encoder. **The gain is in the search and the index, not in the compression.**

| Expected gain | Measured | Conclusion |
|---|---|---|
| Ratio: the encoder knows the fields | Between 2.0% smaller and 2.9% larger | No |
| Ratio: small logs start with known templates | 2% to 21% smaller for logs of 100 KB and 1 MB, but only with a format change | Not at this time |
| Speed of the compression | 9% to 11% at most, and only for the first block of each thread | No |
| Answers that use a label | Not possible at this time | Yes |
| Speed of the search for a block number in HDFS | It is in 3 of 95 blocks, but the search examines all 95 | Yes |

Thus this plan does not change the encoder. It adds names to the search, and key fields to the index.

## The measurements

The computer was the Windows computer (Core i9-9900X). The encoder learned from the first half of each log. Then it compressed a maximum of 12 parts of the second half, each as one small log. The logs are the 11 public and private samples.

### Ratio

| Size of the small log | Known fields | Known fields and a start dictionary |
|---|---|---|
| 10 KB | 0% to +2.9% | 0% to -28% |
| 100 KB | -2.0% to +0.4% | -3% to -21% |
| 1 MB | -1.5% to 0% | -2% to -13% |

- **Known fields:** the encoder used the merges that it found in the first half. At this time, a merge must have 16 templates or more. Only 3 of the 11 logs had such merges.
- **An incorrect field costs much.** With a merge of only 4 templates, `authpriv` became 24% larger. A user can make the same error in a template file.
- **Start dictionary:** the new log does not contain the templates and strings that the first half has. This is the best case, because the two parts are from the same log. The gain is small in bytes: 100 KB of `apache` uses 2.2 KB, and the gain is 0.3 KB.

### Speed

This table shows the time of one thread. "Again" is a second read of the same block, when all its templates are known. The gain cannot be larger than this difference, because the text is also in the cache then.

| Log | Read the lines | Again | Merge | Columns and zstd |
|---|---|---|---|---|
| `openssh`, 32 MB | 49 ms | 38 ms | 6 ms | 56 ms |
| `daemon`, 32 MB | 62 ms | 52 ms | 4 ms | 51 ms |
| `firewall`, 32 MB | 72 ms | 58 ms | 11 ms | 49 ms |
| `mail`, 6 MB | 11 ms | 8 ms | 1 ms | 12 ms |

Each thread keeps its templates from one block to the next. Thus a large log has this cost only one time for each thread.

### Search

- **`--search root` is not a question about users.** In `openssh`, it also finds the user `www-root`, because `-` is not a letter or a digit. It would also find a host with the name `root`.
- **One message has many templates.** The `authentication failure` lines for `root` have 52 templates in `openssh`, because each form of host name makes its own template. One name for all of them makes `--summary` much shorter.
- **A user name can be a field or constant text.** The dictionary of `openssh` has `Failed password for <STR> from` and also `Too many authentication failures for root`.

## The primary idea

**Compare the known templates with the templates of the file, not with its lines.** HDFS has 11 million lines and 472 templates. After this comparison, logami knows the position of each label in each template. This is the same principle as in the search.

This has three results:

1. It operates on all `.lgm` files that exist. The user can make or change the template file after the compression.
2. The `.lgm` format does not change, and an incorrect template file cannot cause data loss.
3. The compression does not become slower.

## The template file

It is a text file that the user can edit. This is an example:

```
# logami templates 1

template  ssh-failed
tags      auth, failure
text      <time> <host> sshd[<pid>]: Failed password for <user> from <source:ip> port <port:dec> ssh2
text      <time> <host> sshd[<pid>]: Failed password for invalid user <user> from <source:ip> port <port:dec> ssh2

template  hdfs-receive
text      <date> <clock> <pid> INFO dfs.DataNode$DataXceiver: Receiving block blk_<block> src: /<source:ip>:<port> dest: /<dest:ip>:<?>
key       block
```

| Part | Function |
|---|---|
| `template` | The name. It is one word. |
| `tags` | Optional words for a group of templates |
| `text` | The form of the line. A template can have more than one. |
| `key` | Optional: the fields that go into the index |
| `<label>` | A field with a label |
| `<label:type>` | The text must also have this type: `dec`, `hex`, `ip`, `mac`, `uuid`, or `time` |
| `<?>` | A field without a label |
| `<label...>` | All text to the end of the line |
| `<<` | The character `<` |

`tmpltr` writes `%s` and `%d` for its fields. This form has no position for a label, so logami does not use it.

### When a line agrees with a template

The rule is for the text of the line. It does not refer to the templates of logami, so a reference program can use only the source text.

1. The constant text must be the same, byte for byte.
2. A field is one byte or more, and has no blank. A field directly after a quotation mark can contain blanks, and stops at the next quotation mark.
3. A field stops at the first position where the subsequent constant text of the template starts. The search does not try a second position, so a hostile line cannot use much time.
4. If a line agrees with more than one template, the first one in the file applies.

### Compare a known template with a template of the file

| Result | Action |
|---|---|
| All lines of the file template agree | The label is a field, constant text, or a group of adjacent parts. For example, `blk_<block>` contains `-` and a number. |
| No line can agree | Ignore the file template |
| The result changes with the values, for example `<STR>` in the position of `sshd` | Make the text of these lines, and compare it. This is slower, but it is correct. |

PLAIN blocks and raw lines have no templates. Thus the search compares their text with the rule above.

## Command line

| Command | Function |
|---|---|
| `logami --make-templates FILE.lgm` | Write a template file with the templates of the log, the most frequent first. The user then adds names and labels. |
| `logami --templates TFILE --field user=root FILE.lgm` | Write the lines where the full field `user` is `root` |
| `logami --templates TFILE --tag failure FILE.lgm` | Write the lines of all templates with this tag or name |
| `logami --templates TFILE --summary ... FILE.lgm` | Show the names of the templates, not their text |
| `logami --templates TFILE --index FILE.lgm` | Make the index with the key fields and the labels |

`--field`, `--tag`, and `--search` can be in one command. A line must then agree with all of them. Addresses agree by value, as with `--search`.

## Key fields in the index

At this time, numbers are not in the index, because an index of all numbers is too large. A key field is different: the user selects one field that is worth the space.

These are the sizes for the HDFS block numbers. The log has 575,061 different numbers, and each one is in 3.5 blocks of 16 MB on average. The `.lgm` file has 53 MB.

| Method | Size | Part of the `.lgm` file |
|---|---|---|
| The full number and a list of blocks | 5.2 MB | 9.8% |
| **32 bits of a hash and a list of blocks** | **2.6 MB** | **4.9%** |
| 24 bits of a hash and a list of blocks | 1.8 MB | 3.4% |
| A filter with 8 bits for each block | 2.4 MB (calculated) | 4.6% |

I recommend the hash with 32 bits. A search reads only one small page of it. The filter has almost the same size, but a search must read a part of it for each block. A hash can only add a block that has no result, because the search examines each block again.

The effect must be large. A search for one block number uses 120 ms in HDFS, and 7.1 s in the log of 100 GB. With a key field, it must examine 3% of the blocks.

**The labels go into the index file also.** Then `--field` operates without the template file. The `.lgm` file does not change. The version number of the index becomes 2, and the user must make the indexes of earlier versions again.

## Steps and gates

The rules of the project apply to each step: the same output for each number of threads, and the same lines as the reference program.

| Step | Work | Gate |
|---|---|---|
| 1 | The template file: read it, and show errors with the line number. A reference program in Python for the rule. | Examples for each part of the rule |
| 2 | `--make-templates` | Each line of the samples agrees with a template in the result |
| 3 | Compare the known templates with the templates of the file | 10 ms or less for 100 known templates and 16,169 file templates |
| 4 | `--field`, `--tag`, and names in `--summary` | Same lines as the reference. For `user=root` in `openssh`, not slower than `--search root`. |
| 5 | Key fields and labels in the index | HDFS: 5% or less for the block numbers. A search for one of them: 15 ms or less (120 ms before), and 500 ms or less in the log of 100 GB (7.1 s before). |
| 6 | Hostile template files and indexes, fuzz tests, and documents | No errors |

Each step has a report, and the next step starts after the owner agrees.

## Decisions for the owner

| Question | Recommendation | Cause |
|---|---|---|
| Does the encoder use the known templates? | No | The ratio changes by 3% or less, and an incorrect field can make the log 24% larger |
| Do small logs get a start dictionary? | Not at this time | It is a format change. Without the second file, the user cannot decompress the log. |
| Where are the labels? | In the template file and in the index | The `.lgm` format has no position for them |
| Is the form of the template file correct? | As in the example above | It is easy to read, and a new line can add a new part subsequently |

If you want better results for many small logs, the start dictionary is a different task, for format version 2.

## Not measured

- **Known templates with two or more new fields.** The encoder can merge templates that are different in one word only. A user can show two, for example the host and the user. The prototype did not do this, so its result can be too low.
- **The time of the comparison** of known templates with file templates. The gate of step 3 is an estimate.
- **The search with a key field.** The gates of step 5 come from the number of blocks, not from a prototype.

## Ideas that I rejected

| Idea | Cause |
|---|---|
| Put the labels into the `.lgm` file | A format change, and the user must compress the log again to change a label |
| Compare each line with the known templates during compression | It reads each byte again, and that is against the rules of the project |
| Regular expressions in the template file | The comparison with a file template is not easy, and a hostile expression can use much time |
| Use the template file of `tmpltr` | It has no labels, and `%s` does not show the constant words |

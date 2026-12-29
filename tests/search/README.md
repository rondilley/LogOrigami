# Tests of the search and the index

`make -f maint.mk search-check` starts all these tests with sanitizers. They use only synthetic data.

| File | What it does |
|---|---|
| `check.sh` | Starts the tests, and shows one line for each |
| `reference.py` | The reference program. It reads only the source text. |
| `examples.py`, `examples.txt` | Examples of the match rule, and random logs, compared with the reference |
| `random_search.c` | Random logs, random encodings, damage, and hostile indexes. The arguments are the seed and the time in seconds. |

## Random logs

`random_search.c` contains `src/search.c`, so compile it with `tests/fuzz/decode.c` and the other source files, but without `src/search.c`. It makes random logs with addresses, uses random permitted encodings, and compares the number of lines. Then it causes damage to the files. The arguments are the seed and the time in seconds. It ran on Windows only, on 2026-12-29: 6 seeds of 40 seconds, no error.

After step 3 of the search it ran with 7 seeds. Three of these used a changed copy of `src/part.c`: one with `p->wide = 1`, one that always uses `lines_to`, and one that does not use it. Keep these variants, because the random logs are too small to use all of this code.

For step 4, it also uses small blocks, 1 to 8 threads, and small memory limits, and it compares the full output. Random delays change the sequence in which the threads complete their blocks. Use changed copies of `src/search.c` also:

- `g->file = NULL` in place of `win_reader` (Windows): the reads that use one file position.
- `DONE 2` and `OUT_PART 1`: the waits for the turn.
- `while (0)` in `wait_turn`: an intentional error. The check must find it. If it does not, the number of files that use the threads is too small.

For step 5, it also uses texts, one to three terms, `--count`, and `--summary`. The state machine of each term gives the correct result, and the search uses a different method for texts. Use these two intentional errors also. The check found each of them with three seeds in 45 seconds:

- In `text_image`, ignore the states that are not from the key, if the key has one or two characters.
- In `select_lines`, `sure[i] = res & YES` in place of `sure[i] &= res & YES`.

For step 6, it also makes an index and compares the search with and without it. It uses the index of a different log and hostile indexes also. With `test_seed`, the encoder makes small LOG blocks. Without this, almost all small blocks are PLAIN blocks, and the test is weak. Look at the number of blocks that the index rejected: it must be more than 10%.

The check found each of these intentional errors in 45 seconds with two or three seeds:

- In `use_index`, use `compile_new(g, none, none)`.
- In `use_index`, ignore `IX_NO_ADDR`.
- In `use_index`, ignore the first inline string.
- In `index_find`, `more = at + 1 < a->lo`.

For step 7, `make -f maint.mk search-check` builds this program with the sanitizers. On a system without clang, use a GCC build with `-fsanitize=undefined -fsanitize-undefined-trap-on-error`, and `tests/fuzz/cover_fuzz.c` as the fuzz engine:

- Compile the project files with `-fsanitize-coverage=trace-pc`, but not `cover_fuzz.c`.
- Use `tests/fuzz/seeds.c` to make the start files. Without them, almost all small files have only PLAIN blocks.
- Fill new memory with a value that is not 0. Memory from the system is usually 0, and this hides errors.

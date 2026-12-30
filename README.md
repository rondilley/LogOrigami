# logami

<p align="center">
  <img src="docs/images/LogOrigami_Logo_BW.jpeg" alt="LogOrigami logo: an origami bird with a wood log as its body" width="320">
</p>

by Ron Dilley <ron@rondilley.com>

logami is a lossless compressor for text logs. It is a small command line program for UNIX systems, macOS, and Windows, in C. Windows, Linux, FreeBSD, and macOS also have a graphical program, `logami-gui`. Refer to [docs/GUI.md](docs/GUI.md).

Logs contain the same text again and again. logami finds the constant text of each line (the template) one time. It stores the times, numbers, and addresses as integers, in columns. If a log has many different quoted texts, as web logs do, it stores each different text one time. Then it compresses the columns with zstd, which is part of the program.

[How LogOrigami works](docs/HOW-IT-WORKS.md) explains the method with diagrams.

## Results

These results are from 14 logs with a total of 211 MB, on one core of an AMD Zen 5 processor. The speed is source bytes for each second of CPU time.

| Program | Times smaller | Compress MB/s | Decompress MB/s | Compress memory MB | Decompress memory MB |
|---|---|---|---|---|---|
| logami -1 | 50.2 | 788 | 1687 | 65 | 34 |
| logami -3 | 61.2 | 585 | 1669 | 78 | 37 |
| logami -9 | 68.0 | 185 | 1507 | 118 | 53 |
| zstd -3 | 14.9 | 744 | 1271 | 7 | 7 |
| zstd -19 | 24.2 | not measured | not measured | 92 | 13 |
| xz -6 | 21.8 | not measured | not measured | 95 | 11 |

All values in this table are from one run (2026-12-26). Between runs, the speeds are different by some percent. For zstd -3, compression was between 682 and 781 MB/s in fourteen runs.

With more threads, level 3. The log is the public `openssh` log 30 times, 960 MB in total. The speed is source bytes for each second of elapsed time:

| Threads | Compress MB/s | Decompress MB/s | Compress memory MB |
|---|---|---|---|
| 1 | 723 | 3257 | 78 |
| 2 | 1303 | 6014 | 146 |
| 4 | 2283 | 10490 | 264 |
| 8 | 3566 | 13988 | 501 |
| 16 | 4689 | 18533 | 974 |

Three of the logs are public samples from the LogHub collection:

| Log | zstd -3 | zstd -19 | xz -6 | logami -3 | logami -9 |
|---|---|---|---|---|---|
| apache | 18.9 | 28.8 | 28.4 | 67.1 | 70.2 |
| linux | 12.3 | 19.6 | 20.0 | 36.1 | 37.8 |
| openssh | 14.5 | 26.1 | 22.2 | 103.1 | 117.3 |

On ten private web logs, the mean ratio is 41.5 for `logami -3`, 50.0 for `logami -9`, and 26.4 for `zstd -19`.

If the lines of a log are all different, the ratio is near that of zstd.

The logs above also had a part in the development of logami. For results on other logs, and a comparison with DeLog, Denum, LogLite, and CLP, refer to `docs/COMPARISON.md`.

## Status

The file format is version 1 (refer to `docs/FORMAT.md`). Each subsequent version of logami must read it. The version of the program is 0.2.0 (2026-12-29). It adds the search and the index. `NEWS` shows the contents of each version.

The tests ran on Linux, on FreeBSD 14.2, on Windows 11, and on macOS with an Apple processor. In those tests, the compressed files were the same on the four systems.

After that, the program changed. The tests of the new parts ran on the four systems, and the compressed files were the same. On FreeBSD, `check-full` and `valgrind` ran without the private logs.

## Install

To build a release archive, you must have a C compiler and `make`:

```
./configure
make
make check
sudo make install
```

For a source tree from the repository, install autoconf and automake, then run `./bootstrap` first.

The repository does not contain zstd. `./bootstrap` looks for it in this sequence:

1. The source in `third_party/zstd`, if it is there.
2. The zstd library of the system, version 1.4.0 or a subsequent version, with its header files.
3. The zstd 1.5.7 source from GitHub. `./bootstrap` downloads it to `third_party/zstd` and makes sure that its SHA-256 is correct.

To always use the source, run `./bootstrap --bundled-zstd`. This is necessary for `make dist`. The release archive contains the zstd source.

If the zstd library is not version 1.5.7, the compressed files can have different bytes. All versions of logami can read them.

The build finds the system and makes the program for it: `logami.exe` and `logami-gui.exe` on Windows, and `logami` on Linux, BSD, and macOS. On macOS, it also makes `logami.app`. On Linux and FreeBSD, it also makes `logami-gui` if GTK 4.12 or a subsequent version is there. On Debian and Ubuntu, install the package `libgtk-4-dev`.

If you copy the tree to a different system, run `./bootstrap` and `./configure` again. `configure` removes the compiled files of the previous system. If the autotools versions are the same on the two systems, `make` starts `configure` for you.

| Option of configure | Result |
|---|---|
| `--prefix=DIR` | Installs below `DIR`. The default is `/usr/local`. |
| `--enable-hardening` | Adds compiler and linker flags that help against attacks |
| `--disable-lto` | Does not use link-time optimization |
| `--without-gui` | Does not make the graphical program on Linux, FreeBSD, and macOS |
| `--with-system-zstd` | Uses the zstd library of the system, also if `third_party/zstd` is there |

### FreeBSD

FreeBSD includes the compiler and `make`. For a release archive, no other programs are necessary. For a source tree from the repository, install these packages:

```
pkg install autoconf automake zstd pkgconf
```

Then build the program:

```
./bootstrap
./configure
make
make check
```

- The package `zstd` supplies the zstd library with its header files. Without it, `./bootstrap` downloads the zstd source. The two methods operate.
- For the graphical program, install the package `gtk4` before you start `./configure`. The program is `logami-gui`.
- `make check-full`, `make fuzz`, `make valgrind`, and `make gprof` must have GNU make. Install the package `gmake` before you start `./configure`.
- If you edit `Makefile.am`, run `make` before `make dist`. If you do not, the archive can contain the previous list of files.

### Windows

The build uses MSYS2 with the UCRT64 compiler. Install these packages:

```
pacman -S --needed make autoconf automake mingw-w64-ucrt-x86_64-gcc
```

Open the "MSYS2 UCRT64" shell and go to the source tree. Then build the program:

```
./bootstrap
./configure
make
make check
```

The result is `logami.exe`. MSYS2 and other DLLs are not necessary to run it, so you can copy it to a directory in your `PATH`. It operates in PowerShell, in `cmd.exe`, and in the MSYS2 shells.

- logami replaces wildcards such as `*.log` with the file names. It does not do this for a search term.
- File names can contain all Unicode characters.
- In PowerShell before version 7.4, do not send compressed data through `|` or `>`. That shell changes binary data. Use `-o` as an alternative.
- `make check-full`, `make fuzz`, and `make valgrind` are for UNIX systems only.

### macOS

Apple supplies the compiler and `make`. Install them with this command:

```
xcode-select --install
```

For a release archive, no other programs are necessary. For a source tree from the repository, install autoconf and automake, for example with Homebrew:

```
brew install autoconf automake
./bootstrap
./configure
make
make check
```

- `make` also builds the graphical program, `logami.app`. `make install` puts it in `/usr/local/Applications`. To use the usual folder, run `sudo make install appsdir=/Applications`.
- `make check-full` operates with the compiler from Apple.
- `make fuzz` must have a clang with libFuzzer. The compiler from Apple does not have it.
- `make valgrind` and `make gprof` do not operate, because macOS does not have these programs. To find leaks, use `leaks --atExit -- ./logami -t FILE.lgm`.
- The completion of options with the Tab key must have bash 4.0 or a subsequent version. macOS has bash 3.2, and its default shell is zsh.
- To compress the system log, use `log show --last 1h --style syslog | logami > system.lgm`.

## Use

```
logami FILE                compress FILE to FILE.lgm
logami -d FILE.lgm         decompress
logami -t FILE.lgm         do a test of the file
logami -dc FILE.lgm        decompress to stdout
logami -v FILE             compress, and show the ratio, the speed, and the memory
journalctl | logami > journal.lgm
logami -T 2 FILE           use two threads
logami --recover FILE.lgm  decompress a file with damage
logami --search 10.1.2.3 FILE.lgm              write the lines with this address
logami --search sshd --search root FILE.lgm    write the lines that contain the two words
logami --search root --count FILE.lgm          show the number of lines
logami --search root --summary FILE.lgm        show the templates of the lines, and their times
logami --index FILE.lgm                        make the index FILE.lgm.lgi
```

`--search` does not decompress the full file. With an index, it reads only the blocks that can contain the term, and the lines are the same. If you change the compressed file, make the index again. The manual page gives the full match rule.

The default number of threads is half of the CPUs, 8 at most. Each thread uses approximately 60 MB of memory for compression. Level 9 uses blocks of 64 MB, so each thread can use 200 MB or more. The compressed file is the same for each number of threads.

logami always keeps the source file. For the full list of flags, refer to `logami --help` or to the manual page.

## How logami keeps your data safe

- Each block has a checksum of its source text. After decompression, the text must agree with that checksum, or logami stops with an error.
- Checksums also find damage in the headers and in the compressed data.
- `--recover` writes all good blocks of a file with damage and shows which blocks are lost. One damaged block causes the loss of 16 MB of text or less, or 64 MB with level 9. The file contains a second copy of the dictionary for this.
- The decoder does a check of each length, count, and ID before it uses it.
- The decompression has a memory limit, so a hostile file cannot use all the memory. The default is 2048 MB, or 256 MB for each thread if this is more. `--memory` changes it. If the blocks do not fit, logami uses fewer threads.

## Development

These targets are for a source tree with the test logs in `samples/`. The logs are not in the release archive.

| Command | Result |
|---|---|
| `make check` | Command line tests. They make their own data. |
| `make -f maint.mk gtk-check` | Linux and FreeBSD: test of the graphical program. It must have GTK 4 and `Xvfb`. On FreeBSD, use `gmake`. |
| `make -f maint.mk gui-check` | Windows: test of the graphical program |
| `make -f maint.mk mac-check` | macOS: test of the graphical program |
| `make check-full` | Lossless test of all sample logs, also with sanitizers (with clang) |
| `make search-check` | The search and the index with sanitizers (with clang). It operates without `samples/`. |
| `make fuzz` | Fuzz tests of the encoder, the decoder, and the index (with clang) |
| `make valgrind` | Memory errors and leaks |
| `make gprof` | Time for each function |
| `make benchmark` | Measures logami on this computer and writes a report. It operates without `samples/`. |
| `make distcheck` | Makes a release archive and tests it |

Results from different systems are in `docs/benchmarks/`. The file `docs/benchmarks/README.md` tells how to make a report.

The file format is in `docs/FORMAT.md`.

## License

GNU General Public License, version 3 or a subsequent version. Refer to the file `COPYING`. logami uses zstd, which has a BSD license. In the release archive, zstd is in the directory `third_party/zstd`.

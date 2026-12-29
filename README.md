# fq for Linux

A native Linux port of [fq 0.9.0](https://github.com/dmarawan/fq/tree/5cefb61f90195322393b70d5cbc2d5c4c0d7d4f8), a Windows file finder written in C. We used [linux-anything](https://github.com/kbtale/linux-anything) to identify Windows dependencies, record the original executable and check the port against that recording.

**All 56 steps across 10 scenarios matched on x86-64 Linux.** A deliberately broken build failed five scenarios.

[Build and run](#build-and-run) · [What we found](#what-we-found) · [Replay the Windows tests](#replay-the-windows-tests) · [Porting notes](PORTING.md)

## Build and run

On GNU/Linux with a C11 compiler, Make and glibc with C.UTF-8 support, run

```sh
git clone https://github.com/kbtale/fq-linux.git
cd fq-linux
make
./build/fq '*.c' . --glob
```

Search by name, preview matching files or get structured results.

```sh
./build/fq main . --preview 3
./build/fq '^(match|regex)\.c$' . --regex --json
```

## What we found

The most revealing failure was a file that existed but contained nothing.

One [scenario](scenarios/output.toml) creates `Notes.txt` and runs `fq notes --out result.log`. Windows finds the file because fq ignores case by default. We deliberately changed that default in a separate Linux build.

| Observation | Windows | Broken Linux build | Final Linux port |
| --- | --- | --- | --- |
| Exit code | 0 | 0 | 0 |
| Standard output | Empty | Empty | Empty |
| Contents of `result.log` | `Notes.txt` and a newline | Empty | `Notes.txt` and a newline |

Checking only the exit code and terminal output would have missed the regression. The filesystem observer caught it at step 3. The next step previewed the empty file. [See the failed gate](verification/control-gate.txt).

Three other findings shaped the port.

- **A passing replay can leave gaps.** The first six scenarios matched, but the gate still required coverage for clocks. The Linux scan later flagged locale handling. We added a [preview test](scenarios/locale.toml) and verified that a 1,536-byte image still prints `1.5 KB` under a German locale.
- **An emoji can take two wildcards.** The Windows matcher operates on UTF-16 code units. Preserving that rule lets `rocket??.txt` match `rocket🚀.txt` on Linux. [Unicode cases](scenarios/unicode.toml)
- **Some Windows dependencies belonged to the tests.** The [assessment](verification/windows-assessment.txt) found 29 references across five areas and reported seven analysis warnings. The process-launching code belonged to the benchmark helper. We ported and tested it separately from the search command.

[How we adapted the code, what differs on Linux and how to reproduce the regression](PORTING.md)

## Replay the Windows tests

The repository includes the [Windows recording](verification/win64.labundle). You can replay it on Linux without a Windows machine. The tests require Python 3. For the replay, install the same [linux-anything CLI](https://github.com/kbtale/linux-anything) version we used.

```sh
make test
npm install -g linux-anything@0.19.2
make verify
```

`make verify` uses a temporary workspace. It imports the recording, validates the scenarios, builds the verification plan and checks the local executable.

| Check | Recorded result |
| --- | --- |
| [Windows to Linux replay](verification/gate.txt) | 10 of 10 scenarios matched across 56 steps |
| [Upstream matcher tests](test/unit.c) | 75 of 75 passed on both platforms |
| [Linux integration tests](verification/tests.txt) | 8 of 8 passed |
| [Native dependencies](verification/elf.json) | glibc and the Linux dynamic loader |

The replay compares exit codes, exact output streams and file changes for the [tested scenarios](scenarios). Directory ordering, performance and behavior on other filesystems can differ.

## Credits

[Original fq](https://github.com/dmarawan/fq) by the fq contributors · [Porting and verification tool](https://github.com/kbtale/linux-anything) · [MIT license](LICENSE)

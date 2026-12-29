# Porting fq from Windows to Linux

We started with the unmodified [upstream commit 5cefb61](https://github.com/dmarawan/fq/tree/5cefb61f90195322393b70d5cbc2d5c4c0d7d4f8). We used MSVC on Windows x86-64 and GCC 14 on Debian 13 x86-64 in an offline Docker container. Both hosts ran [linux-anything 0.19.2](https://github.com/kbtale/linux-anything).

## What the tool did

1. `linux-anything assess .` inspected the Windows source. The [assessment](verification/windows-assessment.txt) reported 11 filesystem findings, nine clock findings, five process findings, two error-handling findings and one SDK finding. Its seven warnings included incomplete parsing and build resolution. We inspected the actual call sites before choosing replacements.
2. We wrote [scenarios](scenarios) with disposable files and recorded the MSVC executable. The first recording rejected one of our expectations. A lone `build` argument selects an existing directory as the search root. The [tree scenario](scenarios/tree.toml) now uses the anchored regex `^build$` to find that directory by name.
3. We exported the Windows recording, imported it on Linux and used `plan` and `next` to inspect outstanding work. The [first plan](verification/initial-plan.txt) contained 11 tasks. Six matching scenarios left gaps, including clock coverage. We added [deadline](scenarios/clocks.toml), [file output](scenarios/filesystem.toml) and [error-handling](scenarios/runtime.toml) cases and recorded them on Windows.
4. After the source changes, the Windows SDK and process findings disappeared. The [new plan](verification/port-plan.txt) flagged `setlocale` in [match.c](match.c). Nine scenarios matched but lacked a locale contract. We recorded the [tenth scenario](scenarios/locale.toml) on Windows and replayed it with `LC_ALL=de_DE.utf8` on Linux.
5. The [final Linux run](verification/run-native.json) matched the [Windows baseline](verification/win64.labundle). The [gate](verification/gate.txt) checked the executable, scenario definitions and coverage against the current plan. We also [inspected the ELF dependencies](verification/elf.json) and ran the [native tests](verification/tests.txt).

We wrote the Linux implementation in C. The tool supplied the findings, recordings and comparisons.

## Decisions in the port

| Area | Windows behavior | Linux implementation |
| --- | --- | --- |
| [Traversal](walk.c) | Directory handles, file attributes and reparse points | `readdir` and `statx`, with device and inode checks to stop symlink cycles |
| [Parallelism](walk.c) | Windows threads, locks and wait events | POSIX threads, worker queues with work stealing, a mutex, a condition variable and atomics |
| [Text](text.c) | The matcher consumes UTF-16 code units | UTF-8 at the filesystem boundary, UTF-16 units for the existing [glob](match.c) and [regex](regex.c) engines |
| [Output](out.c) | Console output, redirected writes and previews | UTF-8 writes, terminal detection and support for UTF-8 and UTF-16LE previews |
| [Time](main.c) | Windows performance counters and file times | Monotonic deadlines, UTC date filters and Linux timestamp metadata |
| [Benchmark](test/bench.c) | `CreateProcessW` with command-line quoting | `posix_spawnp` with separate arguments, redirected output and `waitpid` |

## Reproduce the broken build

Run this in a Git checkout on Linux with the prerequisites from the [README](README.md#replay-the-windows-tests). It makes a disposable copy and changes only the default case-sensitivity flag. The recording and scenarios stay unchanged.

```sh
work=$(mktemp -d)
git archive HEAD | tar -x -C "$work"
cd "$work"
sed -i 's/icase = true, stats/icase = false, stats/' main.c
make
linux-anything import verification/win64.labundle
linux-anything plan
linux-anything replay --baseline win64 --build linux --id case-sensitive
linux-anything gate --run case-sensitive
```

The replay and gate should each exit with code 1. Run the gate separately if your shell stops after a failed command. The [control report](verification/control-gate.txt) shows failures in filesystem, locale, matching, output and Unicode. The step that writes `result.log` still returns success, but its contents change.

## Record again on Windows

From the Linux port's checkout, use PowerShell on Windows x64 with MSVC, Git and the CLI installed. Use a fresh destination.

```powershell
git clone https://github.com/dmarawan/fq.git ../fq-windows
git -C ../fq-windows checkout --detach 5cefb61f90195322393b70d5cbc2d5c4c0d7d4f8
Copy-Item linux-anything.toml,scenarios -Destination ../fq-windows -Recurse
Set-Location ../fq-windows
.\build.bat
linux-anything assess .
linux-anything scenario check
linux-anything record --profile original --id win64
linux-anything export win64
linux-anything export win64 --out win64.labundle
```

Review the export preview before writing the file. Transfer only the bundle to the `verification` directory of a fresh Linux checkout and run `make verify`. Keep each host's `.linux-anything` directory local. The [replay script](verification/replay.py) creates a fresh workspace on each run.

## Limits of the comparison

The cross-platform scenarios compare exit codes, stdout, stderr and file paths and contents. The [integration suite](test/integration.py) separately checks parallel traversal, symlink loops, raw filename bytes, JSON, preview encodings, write failures and the benchmark helper.

- Linux prints forward slashes. Case-insensitive searches use glibc case mappings, which can differ from Windows. Lookup of the search root follows Linux filesystem rules.
- A leading dot marks hidden entries. Linux has no NTFS hidden attribute. Directory symlinks are followed with `-L`. Broken links and special files are skipped.
- At `/` the default skip list includes `proc`, `sys`, `dev` and `run`. Use `--no-skip` to include them.
- Creation time uses filesystem birth time when available, otherwise inode change time. Times have one-second resolution. A cooperative timeout cannot interrupt blocked I/O.
- Parallel result order and speed depend on the filesystem and scheduler. The Windows-only `FQ_ENUM` and `FQ_BUF` benchmark controls do not apply.

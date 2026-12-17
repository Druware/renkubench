# renkubench

A native Haiku/RenkuOS benchmark application for A/B evaluation of OS patches. The design is in `SPEC.md`, which is authoritative.

Status: stage 5. The engine runs the `kernel`, `cpu`, `draw` and `compile` suites as timed child processes (plan, runner, monitor, lock, contamination and crash checks, throttle sentinel, NTP clock check, capabilities with `SKIP:no-cap:*` rows, min-of-k processes, parallel copies, engine-timed compile steps), in image mode (one run per boot) or overlay mode (candidate libraries via `LIBRARY_PATH`, blocks A B B A A B in one session, with a mapped-image proof). Comparison follows SPEC §8 (V1-V8, refusals, VM rules, fingerprints, identity), with A/A calibration, text and Markdown reports, campaigns, and read-only import of the Pi shell harness's results. Campaigns are recorded in `<run_root>/campaigns/<name>.campaign` (mode, tier and suites fixed, the A B B A A B plan, identity status per run), every run is added to `<run_root>/history.jsonl`, and the boot suite measures the session start from inside via a marked UserBootscript line. The GUI and the browser suite are not implemented yet.

## Layout

| Path | Content |
|---|---|
| `engine/` | Engine, built as a static library without GUI dependencies (SPEC §10) |
| `cli/` | Command line front end |
| `gui/` | Placeholder for the GUI front end |
| `tests/` | Engine tests (`renkubench_tests`), no test framework |
| `kits/build/` | Per-arch cross build scripts for the kit, the app and the hpkg (SPEC §4.2) |
| `kits/src/` | Out-of-tree benchmark sources bundled in the kit |
| `kits/suites/` | Suite manifests (driver_settings format, SPEC §5.1; format in `engine/Manifest.h`), installed next to the kit |
| `kits/suite-items.txt` | Kit items per suite, for `suite_kit_id` at build time (SPEC §4.1); must match the manifests' `kit_items` |
| `kits/package/` | Package info template and application resources |

## Build

Cross build (docker, a cross-compiler container with a configured and built Haiku tree; see the header of each script for the defaults and options):

```
kits/build/arm64.sh       # -> out/arm64/renkubench-<version>-1-arm64.hpkg
kits/build/x86_64.sh      # -> out/x86_64/renkubench-<version>-1-x86_64.hpkg
```

Inside the container the build works only in its own directory, `/w/renkubench-build` (override with `RB_WORK`), and outside it changes only jam's test outputs in the base tree. Each build writes `out/<arch>/kit/` (kit items, `kit.sha256`, `kit-ids.txt` with `kit_id` and `suite_kit_id`, `STATUS.tsv`, `build-identity.txt`), the app binary, the test binary `renkubench_tests` and `build.log`. With `RB_REFERENCE_KIT_SHA256=<previous kit.sha256>` the build checks that every kit item is byte-identical to the previous kit. `kits/build/riscv64.sh` and `kits/build/ppc.sh` are stubs (SPEC §13).

Native build on Haiku: `make` (outputs in `out/native/`).

Host-side check of the portable engine parts (any POSIX host with a C++17 compiler): `make host-test`.

## Install and run

Copy the hpkg to `~/config/packages` (remove it from there to uninstall), then:

```
renkubench --version
renkubench detect          # machine facts and settings as key=value lines
renkubench run --suites kernel --tier quick --label <label> [--quiet]
renkubench run --resume <runid> [--quiet]    # continue an interrupted run, same boot only
renkubench run ... --campaign <name> --side A|B   # image mode: A = base, B = candidate (SPEC §7)
renkubench run ... --campaign <name> --overlay-dir <dir> [--order ABBAAB]
                                             # overlay mode: side B's children load <dir>'s libraries
renkubench compare [--md] <run>... [--vs <run>...]  # one run: summary; sides A then B
renkubench report <campaign> [--md]          # writes campaigns/<name>/report.md, compare.txt
renkubench calibrate <x1> <y1> [<x2> <y2>...]  # A/A calibration (V8) from pairs of same-system runs
renkubench calibrate --campaign <name>       # ... from the A/B block pairs of a calibration campaign
renkubench campaign [<name> [--next]]        # list or show campaigns, what to run next
renkubench campaign <name> --create --tier quick --suites kernel [--expect kernel_arm64] [--calibration]
renkubench history [--metric <glob>]         # medians over time (history.jsonl)
renkubench import-legacy --legacy-machine <name> <dir>   # shell-harness runs into history (read-only)
renkubench boot-stamp [--install | --remove] # boot suite: the marked UserBootscript line
```

`--expect <file,...>` (on the campaign's first run or `--create`) lists the identity files the patch may change; a run or comparison that shows other changed files is `CONFOUNDED`. With `boot-stamp --install`, every boot runs the kit helper `rb_stamp`, and the first run in each boot records `session_stamp_s` (SPEC §5.4.5); `boot-stamp --remove` deletes only renkubench's marked line.

Comparison rules, labels and their order are documented in `engine/Compare.h`, the command options in `engine/Commands.h`. `compare` and `calibrate` also read run directories of the Pi shell harness (schema 1, read-only); declare what the harness did not record with `--legacy-machine <name>` and `--legacy-env bare-metal|vm`.

`run` needs `machine_name` in the settings file. When a non-loopback interface has an address, each run checks its clock against `ntp_server` (default `pool.ntp.org`, `-` disables) with one SNTP query at the start and one at the end (SPEC §6.2); otherwise the run is `CLOCK_UNCHECKED` with the reason in `run.json`. Results go to `<run_root>/runs/<runid>/` (default run root `/boot/home/RenkuBench`); the layout is described in `engine/Run.h`. Exit status of `run`: 0 done, 1 error, 2 usage, 3 busy (lock held or foreign load at start, nothing run), 4 refused (settings, kit, suite or resume conditions), 5 interrupted (`DONE` says `ABORTED`).

Settings live in `~/config/settings/RenkuBench/settings` (driver_settings format, SPEC §3.2).

## License

MIT, see `LICENSE`. The kit bundles third-party content under its own terms: Haiku test sources (MIT, per their headers), the SQLite amalgamation (public domain) and NetBSD-derived benchmark sources from the Haiku tree. See `NOTICE`, which is also installed next to the kit.

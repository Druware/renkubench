# renkubench

A native Haiku/RenkuOS benchmark application for A/B evaluation of OS patches. The design is in `SPEC.md`, which is authoritative.

Status: stage 1. The engine library, the CLI commands `renkubench --version` and `renkubench detect`, the engine tests, and the arm64/x86_64 cross builds of the app, the kit and the hpkg exist. Nothing runs benchmarks yet.

## Layout

| Path | Content |
|---|---|
| `engine/` | Engine, built as a static library without GUI dependencies (SPEC §10) |
| `cli/` | Command line front end |
| `gui/` | Placeholder for the GUI front end |
| `tests/` | Engine tests (`renkubench_tests`), no test framework |
| `kits/build/` | Per-arch cross build scripts for the kit, the app and the hpkg (SPEC §4.2) |
| `kits/src/` | Out-of-tree benchmark sources bundled in the kit |
| `kits/suite-items.txt` | Kit items per suite, for `suite_kit_id` (SPEC §4.1) |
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
```

Settings live in `~/config/settings/RenkuBench/settings` (driver_settings format, SPEC §3.2).

## License

MIT, see `LICENSE`. The kit bundles third-party content under its own terms: Haiku test sources (MIT, per their headers), the SQLite amalgamation (public domain) and NetBSD-derived benchmark sources from the Haiku tree.

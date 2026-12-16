# renkubench: design spec

Status: research spec. Nothing is built yet. Written 2026-12-16 from the existing harnesses in this workspace; revised the same day for the native-application architecture (R7). All paths are relative to the root of the author's RenkuOS workspace (the directory holding the `Source` tree, its `Source-*` worktrees, `RenkuOSPorts` and `build-arm64`) unless absolute. These citations refer to the author's local workspace and serve as provenance; the evidence files are not part of this repository. `file:line` citations refer to the files as they were on 2026-12-16. Figures marked *(estimate)* are not measured. Figures marked *(measured)* come from the ~100 Pi 4 runs in `build-arm64/rpi4/bench/results/` or from `build-arm64/perf780/evidence/`.

## 0. Requirements (authoritative, from the user)

| # | Requirement | Where this spec handles it |
|---|---|---|
| R1 | Open target set. **Initial supported targets: arm64 and x86_64, bare metal and VMs.** PowerPC and RISC-V are deferred (user decision 2026-12-16) and exist only as build stubs (§13). New architectures, including those two, are added later as a per-arch package build (kit build script / recipe), not as code branches in the engine | §3, §4, §13 |
| R2 | VMs (QEMU, Parallels, ...) are allowed but are flagged as VM in every result and treated as subject to external limiters (host scheduling, host thermal, virtualized timers, emulated devices). VM results are never mixed with bare-metal comparisons | §3.3, §8.5, §9 |
| R3 | Browser benchmarks, with WebKitLegacy as the common denominator for now | §5.4.6 |
| R4 | No dependence on profiler hooks (`profile`, debugger-based samplers, perf counters, kernel tracing). Measurements come from the wall clock and the benchmarks' own output. Profiling is an optional, separately labeled diagnosis add-on, never needed for a run or a verdict | §6, §5.6 |
| R5 | Main use case: A/B evaluation of a patch (base vs candidate) that produces a PR-ready Markdown result | §7, §8, §9 |
| R6 | No Python (or other external interpreter) on the machine under test. Reasons from the user: Python was seen to limit performance in some cases, so it contaminates measurements, and it may not exist on new ports. With R7 this is satisfied by construction: the application and its benchmarks are native code | §2.4 |
| R7 | renkubench is a **native Haiku/RenkuOS application that runs on the machine under test** and writes a log at the end. No host controller is needed for running or comparing. One C++ engine serves a GUI (BApplication window) and a command line mode. Benchmarks run as separate child processes. Comparison, verdicts and PR-ready Markdown are produced by the application. Reboot-requiring A/B is done as separate runs whose logs are compared; overlay A/B (LIBRARY_PATH) runs inside one session (user decision 2026-12-16) | §2, §7, §9 |

## 1. Scope and non-goals

In scope:

- One native application, `renkubench`, installed on the machine under test: a C++ engine (library linked into the app), a GUI front end and a CLI front end over the same engine.
- Suites: kernel, cpu/libroot, draw/app_server, compile, boot, browser (WebKitLegacy). Storage and network come later and are only sketched.
- A/B workflows: overlay (swap a library per child process, alternating blocks in one session) and image (separate runs in separate boots, grouped into a campaign by label and side).
- Statistics and verdict rules, VM rules, refuse-to-verdict rules, all in the engine.
- A text log, `results.jsonl` and `run.json` per run; comparison output and PR-ready Markdown; a run history on the machine.

Non-goals:

- Not a profiler and not a tracing tool (R4). Diagnosis tools may be attached as a labeled add-on (§5.6). They never feed a verdict.
- No remote control. renkubench does not drive other machines, does not reboot the machine, and does not resume itself after a reboot. Getting logs off the machine is the user's business (§2.6).
- No comparisons across architectures or machines. Numbers are compared only within one fingerprint (§8.6). An arm64 vs x86_64 comparison is not offered at all, because the JIT differs (x86_64 WebKitLegacy has JIT, arm64/riscv64 use the C loop interpreter, `RenkuOSPorts/haiku-libs/haikuwebkit/haikuwebkit-1.10.0.recipe:130,134`), port versions differ (p7zip 17.04 on riscv64 vs 17.05 on arm64, `Source/build/jam/repositories/HaikuPorts/riscv64:107`, `.../arm64:306`), and so does everything else. `compare` accepts run directories copied from other machines but refuses incomparable fingerprints (§8.6, Q24).
- No continuous-integration service. CI could call the CLI later.
- No correctness test framework. Correctness gates (e.g. `AlphaCompositeExactTest`) run only to decide whether timings of that suite may be trusted.
- No flashing or boot-image switching. The user boots the side they want to measure.

## 2. Architecture

### 2.1 Components

```
renkubench (one hpkg per arch)                         machine under test
-----------------------------------------------------------------------------------------------
/boot/system/apps/RenkuBench/ (or non-packaged)
  RenkuBench            app binary: GUI when started from Tracker/Deskbar, CLI when given args
    engine (static library, C++)
      Settings + Detect   settings file, auto-detection, fingerprint (§3)
      Planner             suites x tier x side -> ordered step list (in memory)
      Runner              child processes: spawn, time, wait, timeout, retry (§2.3)
      Monitor             idle %, team list, blanker guard, memory sampling, syslog delta (threads)
      Parsers             one per benchmark output format (ported from parse.py)
      Stats + Verdicts    compare.py rules + V1-V8 + VM rules (§8)
      Writers             run log (text), results.jsonl, run.json, compare output, Markdown (§9)
    gui/                  BApplication + BWindow: pick suites/tier/label/side, start, progress, results, compare
    cli/                  renkubench run | compare | report | campaign | history | detect | reparse
  kit/                  benchmark binaries + helpers + inputs, kit.sha256 (§4)
    rb_sentinel rb_httpd rb_libprobe rb_cputime_probe rb_stamp wklrun ...
~/config/settings/RenkuBench/settings     user-edited facts (driver_settings format, §3.2)
<run root>/runs/<runid>/                   log.txt, results.jsonl, run.json, raw/, state/ (§9.1)
```

The core idea, unchanged from the host/target design it replaces: **planning, parsing, statistics and reporting are kept out of the timed windows**. The engine builds the full step list before the first timed step, runs each step as a child process, saves raw output to disk, and parses after each step (between timed windows) or at the end. Nothing that the engine does concurrently with a timed child is heavier than a few syscalls every couple of seconds (§2.5).

What R7 removes compared with the earlier host-driver design: the host/Mac controller, the plan file and ledger transfer, transports (ssh/serial/vm-disk/manual), host-side parsing, host-measured boot time, the host clock cross-check, host load and hypervisor facts, and host-side Python (Q1 superseded). The consequences are stated where they bite: boot time (§5.4.5), clock checking (§6.2), VM limits (§3.3, §8.5), reboot-requiring A/B (§7.3).

### 2.2 Front ends

| | CLI | GUI |
|---|---|---|
| Start | `renkubench run --suites kernel,cpu --tier quick --label strcmp-A --campaign strcmp --side A`; `renkubench compare <rundir|campaign>...`; `renkubench report <campaign> --md`; `renkubench campaign <name> --next`; `renkubench detect`; `renkubench reparse <rundir>` | Window: suite checkboxes, tier, label, campaign + side, Start/Stop; run list with results; compare two or more runs or a campaign; "Copy Markdown" and "Export" |
| Process | No `BApplication`, no window, no app_server connection of its own | `BApplication` with one window; the engine runs in its own thread and posts `BMessage`s to the window only at step boundaries |
| Output while running | Nothing on stdout during a timed step. One line per finished step unless `--quiet` (then only the log file). Started from Terminal, each printed line costs a Terminal redraw through app_server, so `--quiet` is recommended there, and required for draw/browser evidence (§2.5) | Progress updated only between steps; no animation, no pulse, no live counters |
| Noise | Lowest (§2.5) | Higher; recorded as `frontend = gui` in `run.json`, part of the fingerprint for draw and browser suites (§8.6) |
| Use for | PR evidence, scripted runs (UserBootscript, ssh session, CI later) | Exploration, viewing and comparing results, producing the Markdown |

Recommendation: PR evidence comes from CLI runs (`--quiet`). The GUI is used to set up, to look at results and to compare, and may also run suites; its runs are labeled and are not compared with CLI runs for the draw and browser suites.

Single instance: the GUI uses the application signature `application/x-vnd.Druware-RenkuBench` (Q19, resolved) and both front ends take the run lock (§2.3) so two runs never overlap.

### 2.3 Engine: runner and monitor

Duties carried over from the Pi harness's `suite.sh`, now in C++ in the engine:

| Duty | Pi harness today | renkubench engine |
|---|---|---|
| Lock | `mkdir bench.lock` + `owner`, exit 3 `BUSY` (`suite.sh:28-42`; same convention in `perf780/tools/bench-a.sh:15-17`) | Same directory-lock convention, path from settings (default `/boot/home/bench.lock`, the path the `build-vm` scripts use), so leftover shell harnesses and renkubench exclude each other |
| Foreign-load guard | `ps \| grep -E` against a regex (`suite.sh:46-47`) | `get_next_team_info` + regex from settings and suites, no fork. `python3` is in the default foreign list (R6) |
| Idle check | `top -d -i 2 -n 1` parsed with grep, compared in Python (`suite.sh:49,59-70`) | `get_cpu_info()` `active_time` deltas over 2 s (`Source/headers/os/kernel/OS.h:456-460`) |
| Timing | `$EPOCHREALTIME` around the command (`suite.sh:92-95`) | `system_time()` (µs; `system_time_nsecs()` where useful, `OS.h:395-397`) immediately before spawn and after `waitpid` returns |
| Child process | `"$@" > raw 2>&1 < /dev/null` | `fork`/`execve` (or `posix_spawn`) with stdout/stderr to `raw/<seq>-<bench>-<rep>.txt`, stdin `/dev/null`, explicit environment (overlay `LIBRARY_PATH`, JSC options), working directory in the run's `tmp/`; timeout kills the child's team |
| Crash detection | syslog line count before and after, grep (`suite.sh:96-102`) | Same: byte offset of `/var/log/syslog` before/after, pattern `debug_server|crash|segment violation|vm_soft_fault`, exit by signal → `CRASH`. If there is no syslog, `syslog=absent` and only the signal counts |
| Retry contaminated rep | up to 3 attempts (`suite.sh:107-112`) | Same |
| Resume | grep `results.jsonl` (`suite.sh:76`) | `renkubench run --resume <runid>` skips steps already in the run log (same boot only; a reboot ends a run, §7.3) |
| Screen saver | background loop forking `ps` every 2 s (`suite.sh:177-186`) | Monitor thread: team list every 2 s, `kill_team` on `screen_blanker`, logged; overlapping reps `CONTAMINATED` |
| Memory sampling (browser) | `mem.py` forking `ps` + `listarea` per team every 10 s (`perf780/tools/mem.py`, `bench-a.sh:40`) | Monitor thread: `get_next_area_info` over the child's teams every 10 s, no fork |

Helpers that run as **separate processes** (in the kit, §4), and why:

| Helper | In-process or child | Reason |
|---|---|---|
| `rb_sentinel` | Child | It is measured like any benchmark: fresh process, its own heap and page placement, no engine threads in its address space. Same treatment for base and candidate |
| `rb_httpd` | Child, alive for the browser suite only | Its CPU time and sockets must not be inside the app process; it can be restarted per run; a crash cannot take the engine down |
| `rb_libprobe` | Child | Overlay proof (§7.2): started with the same environment as the B benchmarks, it maps the libraries under test and prints its own image list (`get_next_image_info`) with paths; the engine hashes the listed files. Avoids racing to inspect a short-lived benchmark |
| `rb_cputime_probe` | Child | Spins 1 s in user mode; must not share the engine's threads. Port of `cpu_time_accounting_test.cpp` from `Source-arm64-cpu-time` |
| `rb_stamp` | Child of the UserBootscript, not of the app | Writes the boot stamp (§5.4.5) |
| `wklrun` | Child | Browser runner (§5.4.6) |
| Idle check, team list, blanker guard, memory sampling, syslog delta, timing | In-process (engine threads) | Syscalls only, no fork; cheaper than today's shell loops |

### 2.4 Requirements on the machine under test

| Need | Minimum | Why |
|---|---|---|
| OS | RenkuOS/Haiku with libroot, libbe, libstdc++ for the GUI; libroot + libstdc++ for the CLI | Native application |
| Package | The renkubench hpkg for the arch, which carries the kit (§4) | Native code is the only thing guaranteed to exist on a new port; the port's own toolchain can build it |
| Interpreter | **None** (R6) | Satisfied by construction. Shell scripts remain only where a benchmark is itself a shell workload (`compile_bench.sh`, the compile workload); they run as timed children and are part of what is measured |
| Clock | `system_time()` advancing at the right rate | Checked against NTP when the network allows (§6.2); otherwise `CLOCK_UNCHECKED` |
| Optional | desktop (app_server), compiler, network, WebKitLegacy, 7z | Detected (§3.2); suites that need them are skipped and recorded as skipped |

Python and the shell harness on the target today, and what replaces them:

| Current use | Where | Replacement |
|---|---|---|
| Per-rep output parsing to JSON | `rpi4/bench/tools/suite.sh:115` → `parse.py rows` | C++ parsers in the engine, ported from `parse.py:45-226`; `tests/test_parse.py` and its real Pi fixtures become the engine's parser test data |
| Idle threshold compare, wall-time rounding | `suite.sh:64,106` (`$PY -c`) | Engine |
| Throttle flags, `state.json` | `suite.sh:247` → `parse.py finalize` | Engine, end of run |
| Benchmark HTTP server | `perf780/tools/srv.py`, started by `bench-a.sh:27`; `python3 -m http.server` for `scroll.html` | `rb_httpd` (§5.4.6) |
| Memory sampling | `perf780/tools/mem.py` | Engine monitor thread |
| Speedometer/JetStream scoring | `perf780/tools/score.py`, `jsscore.py` (`bench-a.sh:63-64`) | Engine parsers, same formulas |
| Comparison and verdicts | `rpi4/bench/compare.py` (Mac) | Engine, ported, with `tests/test_compare.py` as test data |

Evidence that Python on the target affected measurements: I found **no recorded measurement** in this workspace that isolates Python as the limiter (searched `build-arm64` notes and `*.md` across the workspace for Python together with slow/limit/bottleneck/CPU). The user's report is the authority for R6. The workspace does show the mechanisms by which it can contaminate:

- `srv.py` serves every Speedometer resource and receives the result stream from inside the page on the same CPUs as the browser during the timed run, with a listen backlog of 5 (`perf780/tools/srv.py:38`). Two harnesses replaced the HTTP/1.0 server because "HTTP/1.0 connections get dropped by loopback TCP and hang runs" (`build-vm/draw/dbench.sh:11`) and to avoid "the loopback connect failures that hung runs" (`build-vm/timers/bench.sh:13`).
- `srv.py` fetches cache misses live from `https://browserbench.org` (`srv.py:6,76`), so a cold cache adds network latency to a timed run.
- `mem.py` forks `ps` and one `listarea` per team every 10 s for the whole browser run (`perf780/tools/mem.py`, started at `bench-a.sh:40`).
- `suite.sh` starts python3 two or three times per repetition right next to the timed command (`suite.sh:106,115`).
- The rpi4 SPEC already noted that python3 is no malloc proxy ("pymalloc hides libroot malloc for <512 B objects", `rpi4/bench/SPEC.md:41`).

### 2.5 Self-contamination: the app runs on the machine it measures

The engine and, in GUI mode, the window are processes on the machine under test. Rules:

| Source | Rule |
|---|---|
| Engine threads during a timed step | Only: one thread blocked in `waitpid`; the monitor thread waking every 2 s (team list, blanker) and every 10 s for memory sampling when the browser suite runs; nothing else. No parsing, no file writes other than the child's own redirected output, no JSON, no logging until the step ends |
| Engine between steps | Parse the finished step, append to the log, write rows; then wait for `settle` before the next timed step (§6.5) so this work is not adjacent to a measurement |
| GUI window | Engine posts one message per finished step; the window redraws a list row and a step counter only then. No `BMessageRunner` pulses, no `BStatusBar` animation, no elapsed-time counter |
| GUI during draw and browser suites | The window is hidden (`Hide()`) for the whole suite and shown again after it, always, not as an option: these suites measure app_server and their own windows must be the only drawing clients. The GUI process still holds its app_server connection; ipcbench rows measured from a GUI-started run are therefore labeled `frontend=gui` and not compared with CLI runs (§8.6) |
| GUI during other suites | "Hide window while running" option, default on |
| CLI output | Nothing during a timed step; `--quiet` writes only the log file. A Terminal window printing lines is an app_server client that redraws; for draw/browser evidence run with `--quiet` or from an ssh session (the ssh session is just a shell, not a controller) |
| Engine's own libraries | The engine always uses the system libraries; overlay `LIBRARY_PATH` is set only in the children's environment (§7.2) |
| Disk | Raw output goes to the run directory on the boot volume; a storage suite (later) must use a scratch volume and the run root must not be on it |

Residual cost, stated honestly: the engine still runs threads, owns memory and (GUI) an app_server connection during measurements. It is less than today's shell loops (a `ps` fork every 2 s for the blanker, `suite.sh:177-186`; python3 starts per rep), but it is not zero, and it is the same for base and candidate only if both sides use the same front end, which §8.6 enforces.

### 2.6 Installation, distribution and getting logs off the machine

- One hpkg per architecture, package name `renkubench` (Q19): the application plus the kit (benchmark binaries, helpers, inputs including the browser page kit with its license files, `kit.sha256`). `kit_id` = first 12 hex digits of the sha256 of `kit.sha256` (the list of all bundled benchmark binaries and inputs); the app binary is not part of it, so a GUI or report fix does not change `kit_id`. Comparability uses the per-suite `suite_kit_id` (§4.1).
- Cross-built from this repository by the per-arch cross build scripts (`kits/build/<arch>.sh` plus the app build), which also create the hpkg (Q20, resolved). The arm64 build keeps the existing cross-clang toolchain and flags so the existing benchmark binaries come out byte-identical (`kit/BUILD.md`). A RenkuOSPorts recipe may later wrap the cross-built output for distribution, but must not rebuild the kit natively (a native gcc build would change every benchmark binary and break `suite_kit_id` continuity). Initial packages: arm64 and x86_64.
- Transports are gone. Getting logs off the machine is the user's business: copy the run directory, use the GUI's "Export" (one archive of selected run directories), `scp` from an ssh session, or a shared volume. `compare` on another machine accepts copied run directories (§8.6).

## 3. Machine configuration and detection

### 3.1 Principles

- Everything that can be detected is detected at run start and stored in `run.json`. Only what cannot be detected is in a small user-edited settings file.
- The **fingerprint** (§8.6) is computed from detected facts plus declared facts. Comparisons are only allowed within one fingerprint.
- Adding a new board needs nothing; adding a new architecture needs a package build for it (R1).

### 3.2 Detected facts and settings file

Detected at run start (outside timed windows):

| Fact | Source |
|---|---|
| arch, CPU vendor/model, CPU count, topology | `get_system_info`, `get_cpu_topology_info`; `cpu_platform` enum (`OS.h:509-522`) |
| RAM | `get_system_info` |
| OS build | `uname -a` equivalent (`utsname`), hrev string |
| Identity files | sha256 of kernel (`/boot/system/kernel_<arch>`), `libroot.so`, `libbe.so`, `app_server`, `runtime_loader` (generalizes `suite.sh:158-159`) plus user-listed extras |
| Packages | `/boot/system/packages` listing; non-packaged lib dirs (`suite.sh:160-161`) |
| Screen mode | `BScreen` (GUI) or `screenmode` as a child (CLI) — needed by the draw suite (`rpi4/bench/SPEC.md:93`) |
| Desktop up | app_server and registrar teams present |
| Compiler, 7z, WebKitLegacy | presence of `gcc`, `7z`, `libWebKitLegacy.so` + `wklrun` in the kit |
| Devices | `listdev` (in the base image, `Source/build/jam/images/definitions/minimum:51`) as a child, parsed: PCI vendor/device IDs (`src/bin/listdev/listdev.cpp:218-220`) |
| VM indicators | §3.3 |
| Time since boot at run start | `system_time()` (used for the uptime band, §6.4) |
| CPU-time accounting | `rb_cputime_probe` (quirk `arm64-cputime-as-system`, §3.5) |

Settings file `~/config/settings/RenkuBench/settings` (`find_directory(B_USER_SETTINGS_DIRECTORY)`, `Source/headers/os/storage/FindDirectory.h:66`), in Haiku's `driver_settings` text format, parsed with libroot's public API (`Source/headers/os/drivers/driver_settings.h:26-28`, implemented in `src/system/libroot/os/driver_settings.cpp`), so no parser dependency (Q2):

```
# ~/config/settings/RenkuBench/settings  (example)
machine_name    pi4-example        # stable name; part of the fingerprint
environment     bare-metal         # bare-metal | vm   (required if detection is inconclusive, §3.3)
hypervisor      -                  # qemu | parallels | ...   (vm only)
acceleration    -                  # hw | emulated            (vm only; cannot be detected on arm64)
notes           "Record the cooling setup, the UEFI CPU clock setting and the room temperature."
quirks          uefi-nvstore-fill draw-bimodal-by-uptime
run_root        /boot/home/RenkuBench           # default, Q21
lock            /boot/home/bench.lock
foreign         "perf780/gap|whatif|bench\\.sh"  # extra foreign process regex
identity_extra  /boot/system/add-ons/kernel/busses/mmc/bcm2711_emmc2
ntp_server      pool.ntp.org       # clock check (§6.2); default; "-" disables it
limits {
    sentinel_drift_max  0.02
    idle_min_pct        95
}
```

The engine refuses to run while `machine_name` is unset (the first GUI start asks for it; the CLI prints how to set it).

### 3.3 VM detection from inside, and labeling (R2)

What the machine can find out about itself:

| Arch | Method | What it gives | Status |
|---|---|---|---|
| x86_64 | `get_cpuid` (public for x86 only, `OS.h:579-628`): leaf 1 ECX bit 31, the hypervisor-present bit (named `IA32_FEATURE_EXT_HYPERVISOR` in `headers/private/kernel/arch/x86/arch_cpu.h:274`) | VM yes/no | Reliable when the hypervisor sets the bit (standard practice) |
| x86_64 | `get_cpuid` leaf `0x40000000`: hypervisor vendor signature (EBX/ECX/EDX) | Hypervisor name, recorded verbatim | Standard x86 convention; the strings per hypervisor were not verified here. Whether QEMU TCG can be told from KVM this way is not verified |
| arm64 | No user-mode CPUID equivalent in the public API | — | — |
| both | `listdev` (§3.2): virtio PCI vendor `0x1AF4` (`src/add-ons/kernel/busses/virtio/virtio_pci/virtio_pci.h:40`); virtio-mmio devices from the device tree (`"virtio,mmio"`, `virtio_mmio/virtio_mmio.cpp:107`) | "VM likely" | Heuristic: virtio devices on bare metal are very unlikely; absence proves nothing (a VM with emulated devices only) |
| both | SMBIOS vendor/product strings | — | Not usable from user space: the kernel's `smbios` module only offers `match_vendor_product` to kernel code (`headers/private/drivers/smbios.h:13-17`) |

Policy:

- `env` in `run.json` = detected + declared. If detection says VM (x86 hypervisor bit or virtio present) and the settings say `bare-metal`, or the reverse, the run is flagged `ENV_CONFLICT` and gets no verdicts until the user resolves it.
- If detection is inconclusive (arm64 without virtio), `environment` must be declared, or the run gets `ENV_UNDECLARED` and no verdicts.
- `acceleration` (hw vs emulated) cannot be detected on arm64 and is not reliably detectable on x86; it must be declared for VMs. Undeclared → treated as `vm-emulated` (no timing verdicts).
- Host facts (host load, host thermal state, other VMs, hypervisor version) **cannot be measured from inside**. Every VM run carries the fixed limitation `HOST_CONDITIONS_UNKNOWN`; §8.5 is adjusted accordingly. The user can record host facts in `notes`; they are shown but not checked.
- Every results row carries `env` (`bare-metal`, `vm-hw`, `vm-emulated`). The report puts VM results under the banner "VM result (hypervisor, acceleration). Subject to host scheduling, host thermal limits, virtualized timers and emulated devices; host conditions unknown. Not comparable to bare metal." Comparing runs whose `env` differs is refused (§8.6).

### 3.4 Example settings

Pi 4 (arm64, bare metal) — the settings example above, with `quirks uefi-nvstore-fill draw-bimodal-by-uptime`; the other Pi quirks are detected (§3.5).

x86_64 box used by the perf780 harness (bare metal; CPU detected, e.g. Ryzen 9 8945HS per `build-arm64/pr2/PR-BODY.md:25`):

```
machine_name    x86_64-example
environment     bare-metal
quirks          shared-box
lock            /boot/home/perf780/bench.lock     # bench-a.sh:15, if old harnesses still run there
foreign         "perf780/gap|whatif|bench\\.sh|bench2|sweep|mbrun|profrun|suiterun|ff\\.sh|stracerun"   # bench-a.sh:13
```

Parallels arm64 VM on Apple Silicon (`RenkuOS-on-Parallels/README.md`; virtio network and video, so detection says "VM likely"):

```
machine_name    parallels-arm64-example
environment     vm
hypervisor      parallels
acceleration    hw
notes           "4 vCPU, 8 GB; host otherwise idle during runs (user statement)"
```

QEMU setups already used in this workspace: `qemu-system-aarch64 -M virt -accel hvf -cpu host` (`build-arm64/clang/boot.sh`) is `vm`/`qemu`/`hw`; the x86_64 setups with `-accel tcg` (`build-arm64/clang/x86_64/boot.sh`, `rpi4/issues/09d-boot-modules/qemu-x86/xrun.sh`) are `vm`/`qemu`/`emulated`.

### 3.5 Known limitations and quirks

Quirks are data compiled into the engine (a table) and can be enabled by detection or by the settings file. Effects the engine understands:

| Effect | Meaning |
|---|---|
| `untrusted_metrics` | Glob over `suite/bench/metric`. Those rows are recorded and shown, but flagged `UNTRUSTED:<quirk>` and never get a verdict |
| `forbid_sources` | Timing sources the engine must not use on this machine |
| `actions` | Runner actions, e.g. `kill-screen-blanker` |
| `advice` | Text the app shows before the user reboots for the next run (e.g. the UEFI store check) |
| `compare_constraints` | Extra fingerprint fields that must match for a comparison (e.g. uptime band) |
| `probe` | Kit helper or engine check that detects the quirk |

Initial quirks, generalized from the Pi and the other harnesses:

| Quirk id | Evidence | Detection | Effects |
|---|---|---|---|
| `arm64-cputime-as-system` | User CPU time is booked as system time: a 9.9 s user loop reports `user 0.003 sys 9.881` (`rpi4/bench/README.md:46`). In the full baseline `cc_sqlite` shows `sys_s` 142.4 vs `user_s` 5.25 for a compute-bound compile (`results/20261214T011437Z-full-baseline/compare.md`). Fixed in worktree `Source-arm64-cpu-time` (commit e1489ee7c9) | `rb_cputime_probe` (spin 1 s in user mode, require user share ≥ 0.8). Generic: catches the same bug on any new port | `untrusted_metrics = */user_s, */sys_s`. Benchmarks that time themselves with CPU time must use a wall-clock build (`walltimes.h`, `rpi4/bench/kit-src/walltimes.h`) |
| `screen-blanker-stalls-drawing` | One rep waited 22 min while the saver showed (`README.md:50`) | Always on when a desktop is up | `kill-screen-blanker`; a rep during which a kill happened is `CONTAMINATED` (`suite.sh:104`); draw benchmarks run under a timeout |
| `uptime-wrong` | `uptime` reports ~104 days on a fresh Pi (`README.md:51`) | Not needed: the engine never uses `uptime` | `forbid_sources = uptime` (on every machine) |
| `no-rtc` | Pi has no battery RTC (`rpi4/bench/SPEC.md:120`). Run `20261214T051616Z-issue3-B...` recorded a start time of `2026-08-31T21:02:36Z` in `state/start.txt` on 2026-12-14 | Not needed: wall-clock time is used only as a label | Durations only from `system_time()`; run ids use the real-time clock only as a label, with a monotonic sequence number to keep them unique and ordered |
| `no-thermal-readout` | `acpi_thermal` is only in x86 images; Pi has no cpufreq driver (`rpi4/bench/SPEC.md:179-181`) | arch/board | Sentinel is the only throttle signal (§6.3) |
| `uefi-nvstore-fill` | pftf v1.53 adds a record per boot; crossing 0x3b6000 bricks the boot (`README.md:69-80`) | Declared in settings | `advice`: before each reboot between runs, check the store (today `rpi4/bench/tools/efi-guard.sh check`, run from another machine, §11); an on-machine read-only check is Q25 |
| `draw-bimodal-by-uptime` | Same image: alpha rows 3.3 ms in a run started 90 min after boot vs 3.7 ms in runs started ~2 min after boot, a 10.6 % "boot-state effect, not a code effect" (`rpi4/issues/kernel-plt/PI-RESULTS.md:132`) | Declared | `compare_constraints = uptime_band` for draw rows (§6.4, §8.6) |
| `boot-device-stall` | A USB stick stalled the boot by 245 s on one boot and mounted in 1.4 s on the previous one (`PI-RESULTS.md`, "Found issues" 1) | Boot stamp > 2 × the machine's median | Boot rows of that boot flagged `OUTLIER_BOOT`; notes should list attached storage |
| `loopback-http10-drops` | `build-vm/draw/dbench.sh:11`, `build-vm/timers/bench.sh:13` | none | `rb_httpd` always uses HTTP/1.1 keep-alive and a larger backlog |
| `tcg-time-dilation` | QEMU TCG emulates the CPU; guest-measured durations do not reflect any hardware | `acceleration emulated` | All timing rows `UNTRUSTED:vm-emulated`; functional results only (§8.5) |
| `shared-box` | The 780 was shared with another benchmarking session (`perf780/progress.md`, 21:15/21:33 entries) | Declared | Lock path shared with the other harness |

## 4. Kits per architecture

### 4.1 What a kit is

The kit is the set of benchmark binaries, helpers and inputs bundled in the renkubench package for one arch, with `kit.sha256`, `BUILD.md`, `build-identity.txt` and `STATUS.tsv`. This generalizes `rpi4/bench/kit/` (`kit/BUILD.md`, `kit/kit.sha256`). `kit_id` (§2.6) goes into every run. Because a package update can change the kit, kit hashes decide comparability, not the package version.

`suite_kit_id`: for each suite, the first 12 hex digits of the sha256 over the `kit.sha256` lines of exactly the items that suite runs (its benchmarks, inputs and, for the browser suite, `wklrun`, `rb_httpd` and the page kit). The sentinel and other helpers are recorded separately and not included, because their results are never compared. This is what §8.6 compares. Reason: the whole-kit `kit_id` changes whenever any item is added (e.g. the new `rb_*` helpers or the page kit), while the per-suite hash stays the same as long as that suite's own binaries are byte-identical. That is how the existing cross-clang arm64 binaries keep their identity, and their calibration (V8), across the move into the package (Q20).

| Item | Source | Notes |
|---|---|---|
| Helpers | New, C/C++, Haiku API + POSIX: `rb_sentinel`, `rb_httpd`, `rb_libprobe`, `rb_cputime_probe`, `rb_stamp` | §2.3 |
| In-tree benchmarks | `src/tests/system/benchmarks/{syscallbench,ctxbench,forkbench,execbench,memspeed}.c`, `src/tests/system/kernel/syscall_time.cpp`, `src/tests/servers/app/benchmark/`, `src/tests/servers/app/alpha_composite/` | Built as in `rpi4/bench/kit-src/build-kit-container.sh` (jam targets, plus out-of-tree compiles with jam's flags for files clang rejects, e.g. K&R `forkbench.c`) |
| Out-of-tree benchmarks | `libroot_bench.c`, `walltimes.h` (`rpi4/bench/kit-src/`), `ipcbench.cpp` (`build-vm/perf-review/ipcbench.cpp`) | Plain C/C++. `libroot_bench.c` has no arch code |
| Browser runner | `wklrun` (new, C++, WebKitLegacy API) | §5.4.6. Built only where `haikuwebkit_devel` exists for the arch |
| Inputs | `sqlite3.c`/`sqlite3.h` (pinned amalgamation, SHA3 check in `build-kit.sh:31-40`), the browser page kit with its `LICENSES/` and `NOTICE` (§5.4.6), `compile_bench.sh` | Arch-independent |
| Correctness gates | `AlphaCompositeExactTest`, the libroot string tests (`Source-libroot-string-test`) | Run once per suite to validate timings |

### 4.2 How kits are built

- One build script per arch, `kits/build/<arch>.sh`, called with the path of the **base** source tree. It runs in that arch's cross-compiler container or cross-tools directory. Today only arm64 exists (`kit-src/build-kit.sh` uses container `renkuos-rpi4-clang`, image `renkuos-cross-compiler:arm64-clang19`, `kit/BUILD.md`). x86_64 has a clang tree in `build-arm64/clang/x86_64/`. Initial kits: `kits/build/arm64.sh` and `kits/build/x86_64.sh`. The same scripts build the app and create the hpkg (`package create`) from the kit output and the app binary (Q20, resolved: cross-built from this repository only). `kits/build/arm64.sh` starts from `kit-src/build-kit.sh` and `build-kit-container.sh` unchanged in toolchain and flags, and its first acceptance test is that every existing kit binary comes out byte-identical to `rpi4/bench/kit/kit.sha256`.
- `kits/build/riscv64.sh` and `kits/build/ppc.sh` exist only as **stubs** that print "renkubench: kit build for <arch> is not yet supported (deferred, see SPEC §13)" and exit with status 2, without creating a kit directory. To become real they need: (1) a Haiku cross toolchain for the arch (Haiku's standard `configure --build-cross-tools <arch>` setup, or a container like the arm64 one) and a configured base tree to build jam targets in; (2) the kit items expected to build, since they are plain C/C++ without arch code: the helpers, `syscallbenchTest`, `ctxbenchTest`, `forkbenchTest`, `execbenchTest`, `syscall_time`, `memspeed_wall`, `libroot_bench`, and with a working app_server and libbe also `Benchmark`, `AlphaCompositeBenchmark`/`ExactTest` and `ipcbench`; `wklrun` only where `haikuwebkit_devel` exists for the arch (riscv64 recipe untested, no ppc build known), otherwise recorded as `unsupported` in `STATUS.tsv`; (3) the app itself (same code); (4) one `smoke` run on a real machine.
- Every command is echoed into `build.log` (`set -x`, as `build-kit-container.sh:8,17`). Toolchain and BuildConfig values go into `build-identity.txt` (`build-kit.sh:42-44`).
- Kit benchmark binaries link dynamically against the system's `libroot.so`/`libbe.so` (`kit/BUILD.md`, last paragraph). This is intended: a libroot or libbe patch shows up in the kit benchmarks. The engine itself also runs on the system libraries under test (in image mode); its work is outside the timed windows (§2.5).
- Reproducibility: rebuilding unchanged sources gave byte-identical binaries on arm64 (`kit/BUILD.md`). The build script compares a rebuild with the previous kit and reports which files changed.
- A kit is reused for many runs and rebuilt only when a benchmark source changes or the ABI breaks. A new `kit_id` invalidates the machine's calibration (V8) and makes old runs incomparable with new ones; the release notes of a package that changes the kit must say so.

### 4.3 When a benchmark does not build or cannot run

`STATUS.tsv` has one line per kit item: `item  status  reason`, with status `built`, `build-failed` (with the log excerpt), or `unsupported` (e.g. `wklrun` without `haikuwebkit_devel`).

At plan time the engine resolves every bench of the selected suites against `STATUS.tsv` and the detected capabilities. Anything that cannot run is recorded as a skip row: `metric = "skipped"`, `value = null`, `flags = ["SKIP:<reason>"]`, e.g. `SKIP:no-cap:desktop` or `SKIP:kit:build-failed`. The log and the Markdown list every skipped bench under "Not measured" (§9). Nothing is dropped silently. Today, `suite.sh:187-193` only writes such skips to `suite.log`.

### 4.4 Port binaries

Some benches use port packages that are not in the kit (`7z`, `gcc`). They are not frozen, so the engine records their path and package version in `run.json`, and compare refuses a comparison whose sides used different versions of such a binary (§8.6). Availability per arch in the build repositories (checked by name):

| Port | x86_64 | arm64 | riscv64 (deferred, for reference) | ppc (deferred, for reference) |
|---|---|---|---|---|
| p7zip | 17.05 (`x86_64:210`) | 17.05 (`arm64:306`) | 17.04 (`riscv64:107`) | no |
| openssl3 | 3.5.7 (`x86_64:206`) | 3.5.9 (`arm64:301`) | 3.0.14 (`riscv64:106`) | no |
| gcc | 13.3.0 (`x86_64:87`) | 13.3.0 (`arm64:132`) | 13.2.0 (`riscv64:49`) | no binary compiler; `gcc` only as a source package (`ppc:44`), plus runtime `gcc_syslibs` 8.3.0 (`ppc:27`) |
| python3 (not used, R6) | 3.14.7 (`x86_64:217`) | 3.14.8 (`arm64:314`) | no | no binary; unversioned `python` source package only (`ppc:51`) |
| haikuwebkit (WebKitLegacy) | 1.10.0 (`x86_64:108`) | 1.10.0-6 from the RenkuPorts repository (`https://renkuports.druware.com/repo/arm64`), pinned in Source origin/main `build/jam/repositories/RenkuPorts/arm64:14-15` with sha256 in `RenkuPorts/arm64.sha256:6-7`; recipe at `REVISION="6"` (`haikuwebkit-1.10.0.recipe:12`). Not in the HaikuPorts/arm64 list. The local `haikuwebkit*-1.10.0-3` hpkgs in `build-arm64/build-vm/repo/packages/` are stale (no sync-XHR and window.opener fixes) and are not used | recipe says `?riscv64` (untested), not in the list | no |

Benchmark ports in `RenkuOSPorts/app-benchmarks` (recipe `ARCHITECTURES` claims; none of them is verified to build on riscv64 or ppc, and none is in the arm64 repo tarball per `rpi4/bench/SPEC.md:44-47`):

| Port | ARCHITECTURES | Plausible on all four arches? (riscv64/ppc deferred, for reference) |
|---|---|---|
| stress-ng 0.21.04 | `all !x86_gcc2` | Plausible (C). Bogo-ops include harness overhead (`rpi4/bench/SPEC.md:63`) |
| iozone 3.493, bonnie++ 2.00a | `all` | Plausible (C/C++). Storage suite later |
| ffsb 6.0_rc2 | `all ?x86_gcc2` | Plausible |
| ltp 20140422 | `!x86_gcc2` | Old version; unknown |
| hyperfine 1.8.0 | `all !x86_gcc2 ?x86` | Needs Rust/cargo (`hyperfine-1.8.0.recipe:254`). Not on ppc/riscv64; not needed (renkubench repeats on its own) |

Recommendation: prefer kit-built native benchmarks over ports for any suite that must work on every arch, including the deferred ones later. Ports are optional extras behind a capability.

## 5. Suites

### 5.1 Suite contract

A suite is a manifest (data, `driver_settings` format, shipped in the package) plus parsers (C++ in the engine):

| Part | Content |
|---|---|
| Manifest | `name`, `version` (bumped when commands, iterations or parsing change), `requires` (capabilities), `kit_items`, quirk sensitivity, list of benches |
| Per bench | `id`, `command` (template with `{kit}`, `{tmp}`), `reps` per tier, `timeout_s`, `parser`, `processes` (k separate processes per rep, keep min: the `alpha.sh` pattern, `tools/alpha.sh:1-7`), `needs_window`, `gate` (correctness gate, not timed) |
| Per metric | `metric` pattern, `unit`, `better` (`higher`/`lower`), `class` (`verdict` or `info`, §8.3) |
| Parser | Name of a C++ parser registered in the engine (ported from `parse.py:45-226`), or the generic `kv` parser for `name key=value` lines (the `libroot_bench` format, `parse.py:105-124`) or a manifest-declared regex parser for simple one-number outputs. A new output format needs a new C++ parser and an app release |

Raw output always goes to `raw/<seq>-<bench>-<rep>[.<attempt>].txt` and is kept, so `renkubench reparse` can regenerate rows with a newer parser.

### 5.2 Results rows

`results.jsonl`, one object per metric per rep. This generalizes `parse.py:251-255` (`run, bench, metric, value, unit, better, rep, group, flags, t`):

```json
{"schema":2,"run":"20261216T160928Z-0007-pi4-example-strcmp-B1","campaign":"strcmp",
 "machine":"pi4-example","arch":"arm64","env":"bare-metal","kit":"3f9c0e1a2b4d","suite_kit":"a71c55e0d912","frontend":"cli",
 "suite":"cpu","suite_version":3,"tier":"quick","bench":"libroot","metric":"strcmp_4KiB_ns",
 "value":512.3,"unit":"ns","better":"lower","class":"verdict",
 "side":"B","block":1,"rep":1,"attempt":1,"flags":[],"t_mono_us":81234567}
```

| Field | Change vs today |
|---|---|
| `schema` | New. Version of this row format |
| `campaign` | New. Groups runs of one A/B evaluation (§7) |
| `machine`, `arch`, `env`, `kit`, `suite_kit`, `frontend` | New. In every row so rows cannot be mixed by accident (R2). `kit` = whole-kit `kit_id`, `suite_kit` = `suite_kit_id` of the row's suite (§4.1) |
| `suite`, `suite_version`, `tier` | `group` becomes `suite`; version and tier are new |
| `class` | New: `verdict` or `info` (§8.3) |
| `side`, `block` | New: A/B side and block (§7); in image mode one run = one block |
| `t_mono_us` | Replaces wall-clock `t` (quirk `no-rtc`) |
| `flags` | Adds `SKIP:*`, `UNTRUSTED:*`, `CLOCK_SKEW`, `CLOCK_UNCHECKED`, `ENV_CONFLICT`, `ENV_UNDECLARED`, `OUTLIER_BOOT`, `TIMEOUT` to today's `CONTAMINATED`, `THROTTLE_SUSPECT`, `CRASH`, `NO_DATA`, `CANCELED` |

Run-level data (identity hashes, packages, detected facts, settings, sentinel series, clock check) live in `run.json`.

### 5.3 Tiers

| Tier | Purpose | Reps | Duration on Pi 4 | Verdicts |
|---|---|---|---|---|
| `smoke` | Does every bench run and parse on this machine? First thing on a new port or kit | 1, minimal iterations | ~1-2 min *(estimate)* | Never. Reports pass/fail and parser coverage only |
| `quick` | Iterative A/B | ≥ 3 for every `verdict` metric (today several rows have 1: `suite.sh:203-205`, see §8.2) | 4 min 37 s for today's quick *(measured, e.g. run `20261216T160928Z-16a-A1-quick`)*; ~6-7 min with 3 reps everywhere *(estimate)* | Yes, per §8 |
| `full` | PR evidence | 3-5 | 31.5 min for today's full *(measured, `20261214T011437Z-full-baseline`, 01:14:38 → 01:46:10)* | Yes |
| `browser` | Long browser runs | 3-4 per side | Speedometer 10 iterations: 68-94 s on the 780 *(measured, `perf780/evidence/results-780.txt`)*, 94-196 s on an arm64 VM *(measured, `build-vm/raster2-arm64/vm/sm-results.txt`)* | Yes (bare metal); VM rules apply |

The boot suite is not a tier: it contributes rows to every run made in a fresh boot (§5.4.5).

### 5.4 Initial suites

All metrics come from wall clock or the benchmark's own printed output (R4). Durations are per rep on the Pi 4 unless noted.

#### 5.4.1 `kernel`

| Bench | Command | Metric (better) | Duration | Class | Prereqs |
|---|---|---|---|---|---|
| syscall_time | `{kit}/syscall_time` | `us_per_syscall` (lower) | < 1 s | verdict | none |
| syscallbench | `{kit}/syscallbenchTest` | `syscall_ns` (lower), `libcall_ns` (lower) | ~1 s | `syscall_ns` verdict; `libcall_ns` info (integer ns, within-run spread up to 40 % *(measured)*); `overhead_ns` info | none |
| ctxbench | `{kit}/ctxbenchTest` | `mean_latency_us`, `min_latency_us` (lower); `max_latency_us` | ~3 s | mean/min verdict; **max info** (A/A on the same image went 6.84 → 120.6 µs, §8.2) | none |
| fork | `{kit}/forkbenchTest 500 0`, `... 200 16777216` | `us_per_fork` (lower) | < 1 s | verdict | none |
| exec | `{kit}/execbenchTest 500` | `us_per_exec` (lower) | ~2 s | verdict | none |

#### 5.4.2 `cpu` (CPU, memory, libroot)

| Bench | Command | Metric (better) | Duration | Class | Prereqs |
|---|---|---|---|---|---|
| libroot | `{kit}/libroot_bench [--quick]` | per size class: `*_ns` (lower), `*_gbps`/`*_mops` (higher) | 53 s full *(measured: 160 s / 3 reps)* | verdict, except rows whose A/A calibration spread is > 10 % (today: 4-thread malloc, `realloc_grow_ns`, `memset_64KiB`, `memmove_1MiB`; within-run spreads up to 125 % *(measured)*) → info until fixed | none |
| memspeed | `{kit}/memspeed_wall 64` | `read_*`, `write_*` MB/s (higher) | 2 s | verdict only with ≥ 3 reps (single reps varied up to 16.7 % between same-image runs, §8.2) | none |
| 7z | `7z b 3 -mmt1 -md22`, `-mmt4` | `compress_mips`, `decompress_mips`, `total_mips` (higher) | ~47 s *(measured)* | verdict | 7z present |
| sentinel | `{kit}/rb_sentinel` | MB/s (higher) | 3 s | not compared; drives `THROTTLE_SUSPECT` (§6.3) | none |

#### 5.4.3 `draw` (app_server)

| Bench | Command | Metric (better) | Duration | Class | Prereqs |
|---|---|---|---|---|---|
| alpha_min3 | `{kit}/AlphaCompositeBenchmark 1024 768 50`, 3 processes, keep min per row | `us/op` per mode/row (lower) | 25 s *(measured)* | verdict; constraint `uptime_band` on Pi | desktop |
| Benchmark | `{kit}/Benchmark <Test> <mode> [--clipping]` with timeout 300 s | `lines_per_s`/`glyphs_per_s` (higher); `avg_iteration_ms` | 4-26 s *(measured)* | throughput verdict; **`avg_iteration_ms` info** (A/A swing 20.9 %, within-run up to 18.9 %) | desktop, visible window, blanker quirk |
| ipcbench | `{kit}/ipcbench` | µs per call per row (lower) | 2 s | verdict, except `plain_BBitmap_400x300_create/delete` and `PushState+PopState` (within-run spread up to 20-29 % *(measured)*) → info | desktop |
| exact gate | `{kit}/AlphaCompositeExactTest` | pass/fail, hash | 1 s | gate: if it fails, all draw verdicts are withheld | desktop |

The GUI window is hidden for this whole suite (§2.5).

#### 5.4.4 `compile`

| Bench | Command | Metric (better) | Duration | Class | Prereqs |
|---|---|---|---|---|---|
| compile_bench | `sh {kit}/compile_bench.sh` (in-tree script, unchanged) | `wall_s` (lower) | 29 s *(measured)* | verdict; `user_s`/`sys_s` untrusted under `arm64-cputime-as-system` | compiler |
| cc_sqlite | `gcc -O2 -c {kit}/sqlite3.c` | `wall_s` (lower) | 148 s *(measured)* | verdict | compiler |
| cc_sqlite_par | `ncpu` copies at once (today 4, `tools/cc.sh par4`) | `wall_s` (lower) | 262 s with 4 *(measured)* | verdict | compiler |

The engine times these steps itself, so the `time` wrapper of `tools/cc.sh:11` is not needed; the parallel variant is spawned by the engine (ncpu children, wall time from first spawn to last exit).

#### 5.4.5 `boot` (measured from inside)

Boot time can no longer be measured from another machine. What the machine can measure about its own boot:

| Metric | How | Better | Class | Limits |
|---|---|---|---|---|
| `session_stamp_s` | `system_time()` when the user session's `UserBootscript` ran. The app installs (with the user's consent, removable from the GUI and with `renkubench boot-stamp --remove`) one marked line in `~/config/settings/boot/UserBootscript` that runs `{kit}/rb_stamp`, which writes the current `system_time()` to `<run_root>/boot/stamp`. The next run in that boot reads and consumes it (renames it to `stamp.used-<runid>`), so a stamp is never counted twice or carried into a later boot. Same stamp line idea as today (`run.sh:74-78`, `README.md:57-59`) | lower | verdict | UserBootscript is started by launch_daemon's user `desktop` target (`Source/data/launch/user:35-36`) and "does not wait for Tracker or Deskbar" (`README.md:59`): it marks "user session started", shortly before the desktop is fully drawn. What `system_time()` zero means is platform-specific: on arm64 it is the raw generic-timer count / CNTFRQ with no boot offset (`rpi4/bench/SPEC.md:116`), so on the Pi it likely includes firmware, the 5 s UEFI timeout and the loader (`rpi4/bench/SPEC.md:116,122`; not verified against a stopwatch). On x86_64 the zero point was not checked. So the metric is comparable across boots of one machine and one firmware setup, never across machines |
| `boot_timeline/<milestone>_s` | Lines `boot_timeline: <name> <us>` in the syslog, printed once per boot by the optional boot timeline in worktree `Source-boot-timeline` (commit 9b6fee216e; `headers/private/kernel/boot/boot_timeline.h`: arm64 only, enabled by the `boot_timeline` safemode/kernel setting, loader and kernel milestones on one clock). The engine parses them from the syslog when present | lower | verdict for loader→kernel→fs milestones; info otherwise | Only on images that carry that patch and have the setting on; arm64 only. Firmware time before the loader stays invisible |
| `stamp_system_time_us` | Raw value | — | info | — |

Dropped: `reboot_to_ping_s`, `reboot_to_ssh_s`, `reboot_to_desktop_s` (they needed a host clock, `run.sh:91-137`). Shutdown time is no longer measured at all.

One boot gives one value. V2 (n ≥ 3 per side) therefore needs three runs per side, each in a fresh boot, which the image-mode A B B A A B order provides (§7.3). Session-level shifts are large: side A of campaign 12a gave 25.8 and 25.9 s (host-measured reboot-to-desktop) in its first two boots and 29.6-30.1 s in the last three, while the within-run spread was 0.6 % *(measured, runs `*-12a-2750-A1..A5`)*; the cause was not established. The `boot-device-stall` quirk applies.

#### 5.4.6 `browser` (WebKitLegacy)

What exists in the workspace:

| Tree / binary | Engine | Evidence |
|---|---|---|
| `haikuwebkit` package (RenkuOSPorts recipe 1.10.0) | **WebKitLegacy**, single process. Built with `build-webkit --haiku --no-webkit2`; installs `libWebKitLegacy` and `libJavaScriptCore` | `RenkuOSPorts/haiku-libs/haikuwebkit/haikuwebkit-1.10.0.recipe:136,145`. `ARCHITECTURES="all !x86_gcc2 ?riscv64"` (`:26`). arm64 and riscv64: C loop interpreter, no JIT (`:130,134`) |
| WebPositive (`Source/src/apps/webpositive`) | **WebKitLegacy**: links the `webkit` build feature (`Jamfile:48-75`), whose library is `libWebKitLegacy.so` from `haikuwebkit_devel` (`Source/build/jam/BuildFeatures:303-314`) | Only added to images for x86_gcc2/x86/x86_64 (`Source/build/jam/DefaultBuildProfiles:127-131,172-176`) |
| HaikuLauncher (`Tools/HaikuLauncher` in the haikuwebkit tree) | **WebKitLegacy** test shell (links `WebKitLegacy`, `Tools/HaikuLauncher/CMakeLists.txt:9-19`), built when `ENABLE_WEBKIT_LEGACY` (`Tools/PlatformHaiku.cmake:5-7`) | Its CMakeLists has no install rule (30 lines, none is `install`), so it is probably not in the package (not checked in an hpkg) |
| `haikuwebkit2` package, `/boot/system/apps/HaikuWebKit2/bin/MiniBrowser` | **WebKit2**, multi-process (MiniBrowser, WebProcess, NetworkProcess) | Used by perf780 (`bench-a.sh:33-35`, processes in `results-a.txt`: `MiniBrowser=…MB WebProcess=…MB NetworkProcess=…MB`). Recipe is `?arm64`, unpublished, ~2 h 16 min build at -j6 (`RenkuOS-on-Parallels/PR-renkuports-haikuwebkit2.md:3,11`). Its package also carries a private `libWebKitLegacy` (`:117`) |
| `WebKit-wk2-clang` (branch `wk2-clang`) | WebKit2 tree (has `Tools/MiniBrowser/haiku`), clang/lld build fixes | `git log`: "Make clang 19 + lld builds reproducible in-tree" |
| `WebKit-WebPositive/haikuwebkit` (branch `wp-step2`) | WebKit2 API facade work (`BWebView` etc. on WebKit2) for NetNegative; the tree also contains `Source/WebKitLegacy/haiku` | `git log`: "[Haiku] WebKit2 API: new windows and tabs (UIClient)" |
| `NetNegative` | **WebKit2**: "the RenkuOS web browser built on WebKit2 ... (UI process, WebProcess, NetworkProcess)", fork of WebPositive | `NetNegative/README.md:3` |
| `WebKit-upstream` | Partial clone (`blob:none`) of `codeberg.org/haiku/haikuwebkit` on `main`, no files checked out | `git remote -v`, `ls` |

What the browser suite drives, and why:

- **Engine: WebKitLegacy from the system `haikuwebkit` package** (`libWebKitLegacy` + `libJavaScriptCore` in `/boot/system/lib`). It is the only engine whose recipe claims every architecture (`all`, riscv64 marked untested; no ppc build is known), it is single-process (no WebProcess/NetworkProcess IPC, fewer moving parts on a new port), and it is what WebPositive ships with. WebKit2 is `?arm64`-only and unpublished today. The browser suite is available on both initial arches: x86_64 uses `haikuwebkit` 1.10.0 from HaikuPorts (`x86_64:108`), arm64 uses 1.10.0-6 from the RenkuPorts repository (§4.4). The kit build takes `haikuwebkit_devel` from the repository, pinned by version-revision and by the sha256 from `RenkuPorts/<arch>.sha256`, and records both in `build-identity.txt`.
- **Driver: `wklrun`, a small kit-built C++ program** that opens one `BWebView` in a fixed-size window (1400 × 1100, the same size perf780 forced with `hey ... set Frame ... BRect(40,40,1440,1140)`, `bench-a.sh:39`), loads one URL, keeps no session or cookies between runs (private settings directory under the run's `tmp/`), and exits when the page signals completion or on timeout. Why not WebPositive: it is only in x86 images, restores sessions and settings that add variance, and has no clean exit hook. Why not HaikuLauncher: probably not packaged (above). WebPositive stays available as an "as-shipped" variant (`browser-webpositive`, x86_64 only) with lower trust.
- **Pages: a frozen page kit** in the package: offline copies of Speedometer 3.1, JetStream 2.2 and `scroll.html` (`perf780/tools/scroll.html`), plus the result shim that perf780 injects (`srv.py` SHIM, chunks `RESULTJSON[n]` and `RESULTJSON-END` sent as `/__log?m=` image requests; JetStream posts `/report`). The page kit has a sha256 list (part of `kit_id` and of the browser suite's `suite_kit_id`). No live fetches: srv.py's fallback to `browserbench.org` (`srv.py:76`) is not carried over, and a missing file fails the run. The page copies are bundled in the package for now (Q26, resolved); a separate download step is a later stub (§13). Licensing requirements: below.
- **Server: `rb_httpd` on 127.0.0.1**, a child process (§2.3), native C, HTTP/1.1 keep-alive, single thread with `poll()`, backlog ≥ 64, writes `/__log` lines to `sm.log` and `POST /report` to `report.json` in the run directory. Serving pages from another machine is no longer offered (no host).
- **Scoring in the engine** from `sm.log`/`report.json`, using the same formulas as `score.py` (Speedometer `Score.mean`, per-iteration totals, `score.py:9-11`) and `jsscore.py` (geometric mean of test scores).
- **JIT state is part of the fingerprint**: x86_64 WebKitLegacy has JIT, arm64/riscv64 do not. JSC options passed as environment (perf780 used `JSC_useDFGJIT=0/1`, `matrix.sh`) are recorded per run and must match between sides.
- The GUI window is hidden for the whole suite (§2.5).

| Bench | Metric (better) | Duration | Class | Prereqs |
|---|---|---|---|---|
| speedometer31 | `score` runs/min (higher); per-iteration totals ms (lower, info) | 68-94 s on 780 (WK2); arm64 C-loop WebKitLegacy unknown, likely several times longer *(estimate)* | `score` verdict | desktop, WebKitLegacy, page kit |
| jetstream22 | geomean `score` (higher); per test (info) | ~16 min before the WK2 assert on the 780 (`perf780/progress.md`); Legacy unknown | `score` verdict | same |
| scroll | `frames` in 25 s (higher), `worst_frame_ms` (lower, info) | ~30 s | `frames` verdict | same, visible window |
| pageload | ms to `load` event for N pinned local pages (lower) | ~1 min *(estimate)* | verdict | same |
| memory | WebKitLegacy process committed MB after the run (lower), sampled by the engine | during the above | info | same |

Measured noise for planning: Speedometer on the 780, 4 runs per configuration: base 7.95-8.24 (3.6 % range), bmalloc 8.83-8.91 (0.9 %) *(measured, `perf780/evidence/results-780.txt`)*. On an arm64 VM, the same configuration gave 3.37-4.07 (19 %) *(measured, `build-vm/raster2-arm64/vm/sm-results.txt`, the `b*-fixed-*` rows)*.

**Page kit licensing (Q26).** The page kit ships `LICENSES/` (the full upstream license texts) and a `NOTICE` file with one entry per component: name, version, license (SPDX id), copyright holder, source URL and upstream commit. The package build refuses to package a page kit whose `NOTICE` does not cover every top-level component directory. The page kit is built from the upstream repositories at pinned commits, not from the scraped cache used by perf780: that cache (`build-arm64/perf-midframe/inst/sp-cache.tar`, a crawl of browserbench.org) contains **no license files at all** and has query-string artefact files (`jetstreams.svg__q<hash>`). What the local copies show (checked 2026-12-16 in that cache, which holds Speedometer 3.1 and JetStream 2.2, and in the in-tree copy `WebKit-wk2-clang/PerformanceTests/JetStream2`, which is JetStream 2.1):

| Component | License evidence in the local copies | Redistribution |
|---|---|---|
| Speedometer 3.1 harness (`resources/*.mjs`) | Apple 2-clause BSD header in `resources/statistics.mjs:2-11`; `main.mjs` and most harness files carry no header; no top-level `LICENSE` in the cache | Likely fine (BSD-2-Clause), but the upstream repository's `LICENSE` must be obtained and shipped; not verified locally |
| Speedometer 3.1 workloads (TodoMVC variants, news site, editors, charts, stock charts) | Bundled third-party code: React, Lit, jQuery, Vue, Preact, Handlebars, Underscore, nanoid, Chart.js, CodeMirror, Tiptap, Next.js, Nuxt; headers found: `@license MIT`, "MIT License", `SPDX-License-Identifier: BSD-3-Clause` (12×), Apache-2.0 (Adobe Spectrum CSS in the six `*-complex` workloads, e.g. `todomvc/vanilla-examples/javascript-es6-webpack-complex/dist/big-dom.css:3-5`) | Fine (MIT, BSD-3-Clause, Apache-2.0); Apache-2.0 needs its text and any upstream NOTICE carried along. Many bundles are minified; their upstream licenses must come from the Speedometer repository's per-workload sources, not from the minified files |
| JetStream 2.2 driver (`JetStreamDriver.js`) and Apple-authored tests | Apple 2-clause BSD (`JetStreamDriver.js:3-12`; "Copyright (C) 2017 Apple" 178× in the 2.1 tree) | Fine |
| JetStream: web-tooling-benchmark | V8 project BSD-3-Clause (`PerformanceTests/JetStream2/web-tooling-benchmark/LICENSE`) plus bundled MIT code | Fine |
| JetStream: Octane `gbemu-part1.js`/`-part2.js` | "GNU General Public License version 2" (`Octane/gbemu-part1.js:3-6`, GPL-2.0-only) | **Flag:** redistributable only under GPL-2.0 terms: ship the GPL-2.0 text and the (unminified) source, which these files are. Allowed as separate files aggregated in the package, not linked with renkubench. Must be listed as GPL-2.0-only in `NOTICE` |
| JetStream: Octane `box2d.js`, `deltablue.js`, `pdfjs.js` | GPL "version 2 of the License, or (at your option) any later version" headers (`box2d.js:470-479`, `deltablue.js:5-14`, `pdfjs.js:5-14`) | **Flag:** same GPL obligations as above (GPL-2.0-or-later) |
| JetStream: SunSpider `date-format-xparb.js` (+ `worker/bomb-subtests` copy) | LGPL (`SunSpider/date-format-xparb.js:5-10`) | **Flag:** LGPL text required; fine as a separate source file |
| JetStream: SunSpider `base64.js` (+ `string-base64.js` copy) | MPL 1.1/GPL 2.0/LGPL 2.1 tri-license (`SunSpider/base64.js:2-26`) | Fine; choose and record one (e.g. MPL-1.1) in `NOTICE` |
| JetStream: SunSpider `string-unpack-code.js` (+ worker copy) | Packed library code "dual licensed under the MIT (MIT-LICENSE.txt) and GPL (GPL-LICENSE.txt) licenses" (`SunSpider/string-unpack-code.js:28`) | Fine under MIT; record it |
| JetStream: SeaMonster `sjlc.js` | Dual "BSD license or ... GNU GPL, version 2.0" (`SeaMonster/sjlc.js:4`) | Fine under BSD; record it |
| `scroll.html` | Written for perf780 (`perf780/tools/scroll.html`, 1508 lines of generated markup and a small rAF loop), no license header | Needs a license chosen by its author before it goes into the public repository (Q28) |
| Result shim (`srv.py` SHIM) | Written for perf780, no license header | Same as `scroll.html` (Q28) |

No component found locally is under a license that forbids redistribution. The GPL/LGPL items are the ones that add obligations (full license texts, source availability, correct `NOTICE` entries) and need care in how the package states its own license: the renkubench code keeps its own license, and the page kit is described as an aggregate of separately licensed files. This is a reading of file headers, not legal advice; JetStream 2.2's and Speedometer 3.1's upstream repositories may carry additional `LICENSE` files that change the picture and must be checked at the pinned commits.

A WebKit2 variant (`browser-wk2`, MiniBrowser or NetNegative) is possible later. Its results get `engine=webkit2` in the fingerprint and are never compared with WebKitLegacy results.

#### 5.4.7 Later: `storage` and `net`

- `storage`: a kit-native `fsbench` (C: sequential write+fsync and read of a 256 MiB file, create/stat/delete of 10 000 small files, directory listing) on a scratch volume named in the settings, never the volume holding the run root. iozone/bonnie++ recipes exist (`ARCHITECTURES="all"`) as optional ports. The page cache must be dropped or the file sized beyond RAM; how to drop caches on Haiku is open.
- `net`: needs a peer machine. Without a host controller, the peer is a second renkubench (or a plain `rb_tcpsink` helper) started by the user on another machine; the measuring side records the peer's address only as a label. Throughput and request/response latency over the real NIC. The `build-vm/tcpfix` scripts are correctness tests, not timing sources.

### 5.5 Patch area → suite mapping

The engine cannot see the patch's source tree. The mapping is offered as guidance: the GUI and `renkubench suggest <file-list>` (the user pastes `git diff --name-only base..candidate` from their build machine) suggest suites. Mapping derived from the `Source-*` worktrees present on 2026-12-16:

| Path glob | Example worktrees | Required suites | Recommended | A/B mode |
|---|---|---|---|---|
| `src/system/libroot/posix/string/**`, `src/system/libroot/posix/musl/string/**` | `Source-libroot-arm64-strcmp`, `-strchr`, `-strlen-memchr`, `-memcmp-strcpy` | cpu (libroot rows), libroot string tests (gate) | kernel, compile | overlay (libroot via LIBRARY_PATH, see Q12) |
| `src/system/libroot/posix/malloc/**` | `Source-malloc-no-refill-memset` | cpu (malloc rows) | compile, browser | overlay |
| `src/system/runtime_loader/**`, `build/jam/ArchitectureRules` (linker flags) | `Source-build-gnu-hash`, `Source-arm64-kernel-bsymbolic` | kernel (exec), compile | boot, draw | image |
| `src/system/kernel/arch/*/arch_int.cpp`, `arch_asm.S`, `arch_thread*`, syscall path | `Source-arm64-cpu-time`, `-fpsr-skip`, `-syscall-fp-light`, `-vm-relax-tlbi` | kernel | cpu, compile | image |
| `src/system/kernel/arch/*/VMSAv8TranslationMap.cpp`, `src/system/kernel/vm/**` | `Source-arm64-vm-access-flag`, `Source-vm-page-requeue`, `-vm-page-scrubber-pool`, `-madvise-split` | kernel (fork/exec), compile | browser (memory), boot | image |
| `src/system/kernel/arch/*/*system_time*`, `arch_real_time_clock`, timers | `Source-arm64-system-time` | all suites (timer changes move every duration); a **checked** clock (§6.2) on both sides is mandatory | — | image |
| `src/system/boot/**`, `src/kits/package/hpkg/**` (loader) | `Source-boot-timeline`, `-loader-boot-file-systems`, `-loader-hpkg-chunk-cache`, `-efi-arm64-quiet-memmap` | boot | — | image |
| `src/servers/app/**` (server side) | `Source-pr-raster2`, `Source-fix-light-hinting` | draw (+ exact gate) | browser | image (alternative app_server via a `user_launch` override and a reboot, as in `build-vm/raster2-arm64/vm/RESTORE.txt`) |
| `src/kits/interface/**`, `src/kits/app/**` (libbe client side) | `Source-pr-libbe` | draw | browser | overlay (libbe via LIBRARY_PATH, as `raster2-arm64/vm/sm.sh:3-4`) |
| `src/add-ons/kernel/busses/mmc/**`, `bus_managers/mmc/**`, `bus_managers/usb/**`, `busses/usb/**` | `Source-emmc2-dma`, `-emmc2-interrupts`, `-mmc-sd-high-speed`, `-usb-disk-dma-limit`, `-xhci-dma-window` | boot, storage (later) | compile | image |
| `src/system/kernel/fs/**` (VFS) | `Source-vfs-entry-cache-resize` | compile, storage (later) | boot | image |
| `src/add-ons/kernel/drivers/network/**` | `Source-rtwx`, `Source-brcmfmac-firmware` | net (later) | boot | image |
| `src/add-ons/kernel/drivers/graphics/**`, video | `Source-video-bcm2711` | draw | boot | image |
| WebKit trees (`WebKit-*`) | perf780 work | browser | — | overlay (WebKit libraries via LIBRARY_PATH, as `bench-a.sh:33-35`) |
| tests only, CI, docs | `Source-libroot-string-test`, `Source-fp-state-test`, `Source-ci-clang` | none (no performance claim) | — | — |
| anything else | — | smoke + quick of all suites | — | image |

The campaign's "changed identity files" (§7.4) is what the engine can see itself; it is used to check the user's choice (e.g. warn when a kernel-only campaign shows a changed `libbe.so`).

### 5.6 Optional diagnosis add-on (R4)

`renkubench diag <suite> <bench> --tool <name>` runs one bench under a diagnosis tool (`profile`, `perf-review/sampler.cpp`, `strace`, as `build-vm/draw/dbench.sh` modes `wp`/`st` do). Rules:

- Separate run directory `diag/<runid>/`, separate `kind = "diag"` in `run.json`. The tool name goes into every row.
- Diagnosis output never appears in `results.jsonl`, never in a comparison, and never in the verdict section of a report. A report may link to it under "Diagnosis (not part of the measurement)".
- A missing diagnosis tool is never a reason for a run or a verdict to fail.

## 6. Measurement without profilers

### 6.1 Timing sources

| Source | Resolution | Use | Pitfalls |
|---|---|---|---|
| `system_time()` / `system_time_nsecs()` in the engine (`OS.h:395-397`) | µs (ns API) | Every step duration, boot stamp | Wrong if the port's timer frequency is wrong (§6.2). On arm64 `system_time` is the raw generic-timer count / CNTFRQ with no boot offset (`rpi4/bench/SPEC.md:116`), so only differences are used, except for the boot stamp (§5.4.5) |
| Benchmark self-reports (ns/op, MB/s, lines/s, us/op) | benchmark-specific | Primary metrics | Only valid if the benchmark times itself with a wall clock. `memspeed.c` uses `times()`/`tms_utime` and printed "3.6 TB/s" under the CPU-time bug; the kit builds it with `walltimes.h` instead (`kit/BUILD.md`, `kit-src/walltimes.h`). Every new kit benchmark must be audited for CPU-time timing |
| `user_s`/`sys_s` (rusage of the child) | µs | Recorded, info only | Untrusted under `arm64-cputime-as-system`; untrusted on any machine until `rb_cputime_probe` passes |
| `real_time_clock_usecs()` | µs | Run labels only | It is `system_time()` plus a stored offset (`src/system/libroot/os/time.cpp:56-58`), so it cannot check `system_time()`; it jumps when the time is set (`no-rtc`) |
| `uptime`, `date` | — | Not used | `uptime-wrong`, `no-rtc` |
| `launch_roster log` | 1 s | Info only (ordering) | `rpi4/bench/SPEC.md:119` |

### 6.2 Clock check without a host

The host cross-check is gone, and nothing inside the machine can check `system_time()` by itself: the real-time clock is derived from it (`time.cpp:56-58`). Replacement:

- **NTP check (on by default when networking is up, Q27 resolved).** Networking counts as up when a non-loopback interface has an address (`getifaddrs`). Then the engine sends one SNTP query to `ntp_server` (default `pool.ntp.org`; `-` disables the check) at run start and one at run end (outside timed windows) and compares the NTP elapsed time with the `system_time()` elapsed time over the whole run. Over a ≥ 5 min run, network jitter of tens of ms is < 0.1 %. If the ratio differs from 1 by more than 0.5 % *(estimate)*, every row of the run is flagged `CLOCK_SKEW`. This catches a wrong timer frequency on a new port, a drifting guest clock and a broken timer patch. Status `clock = ntp-checked` in `run.json`.
- **Otherwise** (no network, check disabled, or a query that does not answer within 2 s *(estimate)*) the check is skipped silently: no warning, no retry, and the run is `CLOCK_UNCHECKED` with the reason recorded in `run.json`.

Consequence for verdicts (V7, revised): `CLOCK_SKEW` blocks verdicts. `CLOCK_UNCHECKED` does **not** block verdicts on bare metal in general, because base and candidate run on the same timer hardware and a constant rate error cancels in relative gains. It does block them when (a) the campaign changes timekeeping code (the timer row of §5.5, or `kernel_<arch>` changed and the user marks the patch as timer-related), or (b) the machine has never had one checked run (new ports must show the timer runs at the right rate once). On VMs, `CLOCK_UNCHECKED` lowers nothing further than §8.5 already does.

### 6.3 Throttle detection with a kit-built sentinel

Today: `openssl speed -elapsed -seconds 3 -bytes 16384 sha256` before each group and at the end. Rows between two sentinels are flagged `THROTTLE_SUSPECT` if either bounding sentinel differs from the run's first one by more than 2 % (`parse.py:25,293-324`, `suite.sh:121-127`). `-elapsed` is needed because of the CPU-time bug (`README.md:47`).

renkubench: `rb_sentinel` (child process) — a fixed-work, single-threaded, L1-resident loop (portable C SHA-256 over a 16 KiB buffer, compiled without ISA-specific crypto instructions), timed by `system_time()`, reporting MB/s. Properties: in the kit for every arch, makes no libroot calls inside the timed loop (so a libroot patch cannot move it), and is identical for base and candidate. The drift rule stays the same, with the threshold from the settings.

Measured on the Pi: the openssl sentinel's maximum drift within a run was 0.03-0.35 % over 31 quick/full runs *(measured)*, so the 2 % threshold never fired. Recommendation: keep 2 % as the bare-metal default. Consider 1 % for the Pi once `rb_sentinel` has its own history. Run both sentinels side by side for the first 5 runs on each existing machine to calibrate (Q11).

Optional advisory: `get_cpu_info()` has a `current_frequency` field (`OS.h:459`). If it is non-zero, the engine records it per idle check. It never decides anything on its own, because many platforms report 0 or a nominal value.

### 6.4 Idle and contamination checks

- Before each suite: idle ≥ `idle_min_pct` over 2 s, up to 6 tries 10 s apart; if it never reaches the threshold, the whole suite block is `CONTAMINATED` (as `suite.sh:59-70`).
- Before and after each rep: foreign team check; up to 3 waits of 20 s before, retry up to 3 attempts after (as `suite.sh:85-112`).
- Quirk actions (blanker guard), crash detection via syslog delta and exit signal (as today).
- Self-contamination rules of §2.5.
- Uptime band: time since boot at run start (`system_time()`), banded (`<10 min`, `10-60 min`, `>60 min`, Q14). Required to match for draw rows on machines with `draw-bimodal-by-uptime`. Image-mode runs started right after boot get matching bands naturally; the app's "next run" hint (§7.1) tells the user to start the run within 10 min of boot.
- VMs: host load cannot be checked (§3.3); the user statement in `notes` is shown, not verified.

### 6.5 Interleaving and repeats

- Within a suite, reps run round-robin across benches (`suite.sh:131-145`) so slow drift spreads over all metrics.
- Benches whose noise is per process (physical page placement) use `processes = k` with min-of-k per rep: `alpha_min3` went from up to 18 % single-run spread to ≤ 5.6 % (`README.md:41`, `tools/alpha.sh:3-6`). Candidates for the same treatment, by within-run spread *(measured)*: 4-thread malloc rows, `memmove_1MiB`, `memset_64KiB`, ipcbench `plain_BBitmap_400x300_create/delete`.
- Benches with in-process noise use best-of-n passes inside one process (`libroot_bench`, `README.md:42`).
- Warm-up 20 s and settle 60 s as today (`suite.sh:197,214-215`); the warm-up is `rb_sentinel --threads ncpu --seconds 20` instead of multi-threaded openssl. A short settle (e.g. 2 s *(estimate)*) separates each timed step from the engine's parsing of the previous one.

## 7. A/B patch workflow

### 7.1 Campaigns

A campaign is a name plus a set of runs, each tagged with a side (`A` = base, `B` = candidate) and a label. It is stored as `<run_root>/campaigns/<name>.campaign` (`driver_settings` format) listing the run ids and the planned order. The app:

- creates the campaign on the first `run --campaign <name> --side A` (or in the GUI), records mode (overlay or image), tier and suites, and fixes them for the campaign (later runs with a different tier or suite list are refused for that campaign);
- shows the planned order (default `A B B A A B`, `README.md:84`) and **what run is next**, e.g. "next: side B, run 2 of 3 — boot the candidate image, then start within 10 min of boot";
- checks on each run that the identity (§7.4) matches the side: a side-B run whose identity files equal side A's is `NO_CHANGE`; a side-A run whose identity differs from earlier side-A runs is `CONFOUNDED`;
- never reboots, switches images or resumes across a reboot. The user does that.

### 7.2 Overlay mode (one session, no reboot)

For patches to userland shared libraries (libroot, libbe, WebKit libraries): the user points the campaign at a directory with the candidate libraries (`--overlay-dir <dir>`). The engine runs blocks in the order `A B B A A B` within one invocation (each block = the whole selected tier; each block written as its own run directory with `side` and `block`); B children get `LIBRARY_PATH=<dir>:%A/lib:...` (the method of `build-vm/raster2-arm64/vm/sm.sh:2-4` and `perf780/tools/bench-a.sh:33-35`), A children get the default path. Minimum 2 blocks per side, recommended 3.

- Proof of overlay: before each block, `rb_libprobe` runs with that block's environment and reports the images it mapped (`get_next_image_info`); the engine hashes the listed files (generalizing `bench-a.sh:42`, which records the WebKit libraries via `listimage`). If the B probe does not map the candidate library (or an A probe maps it), the block is `OVERLAY_NOT_APPLIED`.
- Limits: anything loaded before the overlay (app_server, registrar, programs started by launch_daemon, the engine itself) uses the system library. Overlay mode only measures the child processes it starts. Whether `libroot.so` itself can be replaced via `LIBRARY_PATH` must be verified per machine with the probe (Q12).

### 7.3 Image mode (separate runs in separate boots)

For kernel, loader, driver, server (app_server) and whole-image changes:

- The user boots side A, runs `renkubench run --campaign <name> --side A ...`, reboots into side B, runs again, and so on in the order the app shows (`A B B A A B`; 3 runs per side recommended, **at least 2 per side for V3**, and 3 per side for boot rows because one boot gives one boot value, §5.4.5). The Pi campaigns already worked like this (`k2-PA1, PB1, PB2, PA2, PA3`, `16a-A1, B1, A2, B2` in `results/`).
- Each run is one block. Runs should start soon after boot (uptime band, §6.4) and after the settle the engine applies anyway.
- Before rebooting, the app shows quirk advice (e.g. the UEFI store check on the Pi, §3.5).
- How the user switches images (kernel file swap, `user_launch` override for app_server as in `raster2-arm64/vm/RESTORE.txt`, snapshot switch for a VM, reflash) is outside the app.

### 7.4 Identity of base and candidate

Recorded per run in `run.json` and summarized per side in the campaign:

| Field | Source |
|---|---|
| `os_build` | hrev string and build id from `uname` |
| `identity_files` | sha256 of kernel, libroot, libbe, app_server, runtime_loader, plus `identity_extra` from settings (`suite.sh:158-159` generalized) |
| `overlay_libs` | sha256 of each overlay library and the `rb_libprobe` image list |
| `packages` | `/boot/system/packages` listing and non-packaged lib dirs (`suite.sh:160-161`) |
| `source_rev` | Optional text given by the user (`--rev <git rev>`); the machine cannot know which source tree built it unless the build id says so |

The campaign report lists the identity files that differ between A and B ("Changed on machine: kernel_arm64"). If nothing differs, or files differ that the user said the patch does not touch, the campaign is `NO_CHANGE` or `CONFOUNDED` and no verdicts are given.

## 8. Statistics and verdicts

All of this is engine code (C++), ported from `rpi4/bench/compare.py` and extended. `tests/test_compare.py` becomes test data for the port.

### 8.1 Current rule (compare.py)

Per (group, bench, metric): n, median, min, max, spread = (max − min) / median. Gain = (median_cand − median_base) / median_base, sign-normalized so positive is better. `IMPROVEMENT`/`REGRESSION` if |gain| > max(2 × larger spread, 1 %) and the [min, max] ranges do not overlap; `?` if above the floor but overlapping; `~` otherwise; `THROTTLE` if any rep of the group on either side is `THROTTLE_SUSPECT` (`compare.py:64-79`, `FLOOR = 0.01` at `:26`).

### 8.2 What the measured runs show

A/A comparisons (same side of a campaign, presumed identical software) with the current rule *(measured, `compare.py` run over `results/`)*:

| Pair | Rows | False IMPROVEMENT/REGRESSION | Of which n = 1 per side |
|---|---|---|---|
| `16a-A1-quick` vs `16a-A2-quick` | 148 | 10 | 9 (7z_mt4 ×3, memspeed ×5, ctxbench max) |
| `16a-B1-quick` vs `16a-B2-quick` | 148 | 16 | 11 |
| `2741-A1` vs `2741-A2` | 148 | 10 | 8 |
| `2748-B1` vs `2748-B2` | 148 | 15 | 9 |

Findings:

1. **n = 1 rows produce most false verdicts.** With one rep the spread is 0, so the floor collapses to 1 %. Single `memspeed_8M` reps differed by up to 16.7 % between same-image runs, `ctxbench max_latency_us` went from 6.84 to 120.6 µs.
2. **n = 3 rows still produce a few false verdicts** where noise is per process: `memset_1MiB` −12 %, `malloc_64B_t4` +20 %, `memchr_1MiB` −9 % (B1 vs B2 pairs above). Three values per side cannot show a bimodal distribution.
3. **Session/boot-level shifts exceed within-run spread**: boot 25.9 → 30.0 s for the same side across sessions (§5.4.5); draw rows −10.6 % by uptime (`PI-RESULTS.md:132`).
4. **Some metrics are noise by construction**: `avg_iteration_ms` (A/A +20.9 %), `ctxbench max`, `syscallbench libcall_ns` (integer ns, spread up to 40 %).
5. **Stable metrics are very stable**: 7z_mt1 within-run spread ≤ 1.6 %, `cc_sqlite wall_s` ≤ 1.7 %, `alpha_min3` most rows ≤ 2 %, sentinel drift ≤ 0.35 %.

A note on formal tests: with 3 vs 3 values, a two-sided Mann-Whitney test has a smallest possible p of 0.1, and that case is exactly "ranges do not overlap". So the range rule is already the strongest rank-based statement n = 3 allows. More power needs more reps or more blocks, not another test.

### 8.3 renkubench rules

A metric gets `IMPROVEMENT` or `REGRESSION` only if **all** of these hold:

| # | Rule | Reason |
|---|---|---|
| V1 | `class = verdict` (not `info`), and no `UNTRUSTED:*` flag | §5.4 classes, §3.5 quirks |
| V2 | n ≥ 3 valid reps per side after dropping `CONTAMINATED`/`NO_DATA`/`TIMEOUT` | Finding 1 |
| V3 | ≥ 2 blocks per side (overlay blocks in one session, or separate image-mode runs) | Finding 3 |
| V4 | \|gain\| > floor = max(2 × larger spread, 1 %, `calib_floor`) | Today's rule plus calibration (V8) |
| V5 | Pooled [min, max] ranges do not overlap | Today's rule |
| V6 | Block consistency: the gain has the same sign in every adjacent (A, B) block pair | Finding 2: a per-process outlier in one block cannot carry the verdict |
| V7 | No `THROTTLE_SUSPECT`, `CLOCK_SKEW`, `ENV_CONFLICT`, `ENV_UNDECLARED` in that suite on either side; `CLOCK_UNCHECKED` only under the conditions of §6.2; the suite's correctness gate passed | §3.3, §6.2, §6.3 |
| V8 | A calibration exists for this fingerprint and suite: at least 2 A/A block pairs. `calib_floor` = 1.5 × the largest A/A \|gain\| of that metric. Metrics whose A/A within-run spread median exceeds 10 % become `info` on that machine | Findings 2 and 4; makes thresholds per machine instead of global |

Otherwise: `?` (above the floor but V5 or V6 fails), `~` (below the floor), or a refusal label (§8.4). The report also counts verdict-eligible metrics and states the calibration false-positive rate ("A/A: 0 of 120 eligible metrics flagged"), because with ~150 metrics some false calls are expected by chance.

Calibration is a campaign with `--calibration` (both sides the same system); the app stores its result per fingerprint under `<run_root>/calib/`.

### 8.4 Refuse-to-verdict conditions

| Condition | Output |
|---|---|
| Fingerprints differ (§8.6) | Whole comparison refused: `INCOMPARABLE: <field>` |
| `CONFOUNDED` or `NO_CHANGE` identity (§7.4) | All verdicts withheld |
| `OVERLAY_NOT_APPLIED` | Block discarded; if fewer than 2 blocks remain, withheld |
| Suite throttle/clock/env flags | That suite: `THROTTLE` / `CLOCK` / `ENV` |
| Correctness gate failed | That suite: `GATE_FAILED` |
| n < 3 or blocks < 2 | Metric: `n<3` / `blocks<2` |
| No calibration | Metric: `uncalibrated` (gain shown, no verdict) |
| VM `emulated` (or undeclared acceleration) | Timing: `VM-EMULATED` (§8.5) |
| Tier differs between sides | Refused (iteration counts differ, `README.md:86`) |

### 8.5 VM rules (R2)

| `env` | Allowed | Floor | Labels |
|---|---|---|---|
| `bare-metal` | All rules above | §8.3 | `IMPROVEMENT`/`REGRESSION` |
| `vm-hw` | Verdicts with V1-V8, **plus** a floor of at least 5 % *(estimate; justification: arm64 VM Speedometer varied 19 % within one configuration vs 0.9-3.6 % on the 780, and PR #1125 reported "1.2-2x" on a loaded host, `build-arm64/pr2/PR-BODY.md:41`)*, **plus** the fixed limitation `HOST_CONDITIONS_UNKNOWN` printed with every VM verdict, **plus** ≥ 3 blocks per side (instead of 2), because host load can no longer be checked and only more alternation spreads it over both sides | max(5 %, §8.3 floor) | `VM:IMPROVEMENT` / `VM:REGRESSION` / `VM:?` / `VM:~` |
| `vm-emulated` | No timing verdicts at all. Functional results only: ran, parsed, crash/no crash, gate pass/fail | — | `VM-EMULATED` |

VM results never appear in the same table as bare-metal results, and the report header says VM (§9.3). A PR body that contains only VM evidence says so in its first line.

### 8.6 Fingerprint and comparability

Two runs are comparable only if these match: `machine_name` and detected hardware (arch, CPU model and count, RAM), `env` (incl. declared hypervisor and acceleration), the suite's `suite_kit_id` (§4.1; the whole-kit `kit_id` may differ), suite versions, tier, `frontend` (for draw and browser suites; recommended for all), `display` (draw), `engine` + JIT options (browser), port binary versions used by the suite (7z, gcc), and every `compare_constraints` field of the active quirks (e.g. `uptime_band`). The only thing allowed (and expected) to differ is the system under test (§7.4).

`compare` accepts run directories from any machine (copied over) and applies the same check: runs from different machines are refused as `INCOMPARABLE: machine`, never merged. Comparing several machines side by side as separate, labeled tables (no cross-machine verdicts) is Q24.

## 9. Output

### 9.1 Run directory layout

```
<run_root>/                         default /boot/home/RenkuBench (Q21)
  runs/<runid>/
    log.txt                         human-readable run log (§9.2), written incrementally, finalized at the end
    results.jsonl                   rows (§5.2)
    run.json                        detected facts, settings snapshot, identity, fingerprint, sentinel series,
                                    clock check, quirks, flags, app version, kit_id, frontend
    raw/<seq>-<bench>-<rep>[.<attempt>].txt   raw child output
    state/                          uname, sysinfo, screenmode, listdev, package list at start
    tmp/                            working directory for children (deleted at the end)
    DONE                            OK | ABORTED <reason>
  campaigns/<name>.campaign         sides, runs, order, mode, tier, suites (§7.1)
  campaigns/<name>/report.md        PR-ready Markdown (§9.3)
  campaigns/<name>/compare.txt      fixed-width comparison
  calib/<fingerprint>/<suite>       A/A calibration (V8)
  history.jsonl                     one line per run: run id, campaign, side, identity, per-metric medians
  boot/stamp                        boot stamp (§5.4.5)
```

`runid` = `<UTC timestamp from the real-time clock>-<4-digit sequence>-<machine_name>-<label>`. The sequence number keeps ids unique and ordered when the real-time clock is wrong (`no-rtc`).

### 9.2 Text log

`log.txt` content, in order:

1. Header: app version, kit_id, machine name, detected hardware, env (detected + declared), OS build, identity hashes, frontend, tier, suites, campaign/side/block, label, settle/warm-up settings, time since boot at start.
2. Pre-checks: lock, idle, foreign teams, quirks active and their effects, skipped benches with reasons, clock check status.
3. One line per step: step number, suite, bench, rep, attempt, duration (s), exit status, flags, and the parsed headline values.
4. Sentinel series and drift; throttle segments.
5. Per-suite summary table (n, median, min, max, spread), as `compare.py` prints for a single run (`compare.py:116-131`).
6. Footer: end time, total duration, crash list (syslog excerpts), blanker kills, NTP result, `DONE` status.

### 9.3 Comparison output and PR-ready Markdown

`renkubench compare <runs or campaign>` prints the fixed-width comparison; `renkubench report <campaign> --md` (or the GUI's "Copy Markdown") writes `report.md`. Structure:

1. Header line: machine, arch, CPU, env. For VMs, the VM banner from §3.3.
2. "What was compared": base and candidate OS builds, optional source revs, mode (overlay/image), changed identity files, kit id, tier, frontend, blocks per side and order, dates.
3. "Summary": counts of `IMPROVEMENT`/`REGRESSION`/`?`/`~`/withheld, the A/A calibration false-positive rate, and the list of significant rows (bench, metric, base median, candidate median, gain, verdict).
4. One table per suite (as `compare.py --md` today, `compare.py:157-162`) with n b/c, blocks b/c, medians, gain, spread b/c, verdict. Info-class rows go in a collapsed `<details>` block.
5. "Not measured": every `SKIP:*` with reason.
6. "Flags and limitations": throttle/contamination/crash counts per suite, clock status, active quirks and their effects (e.g. "user/sys CPU time not trusted on this kernel"), VM limitations including `HOST_CONDITIONS_UNKNOWN`.
7. "How to reproduce": the exact CLI commands per side, the kit id and the app version.
8. Optional "Diagnosis (not part of the measurement)" links (§5.6).

No absolute performance claims across machines. No numbers from runs outside the campaign.

### 9.4 Cross-run history

`history.jsonl` is appended after every run. `renkubench history --metric <glob>` (and a GUI view) prints the medians over time with identities, so slow drift of the machine (firmware, card wear, room temperature) shows up. History is never used for verdicts; it is used to pick calibration runs and to notice that the machine changed, e.g. that the sentinel's typical value moved by more than its drift threshold, which prompts a new calibration.

## 10. Code conventions

- C++ (C++17 minimum, Q22), Haiku API (Application/Interface/Storage/Support kits for the GUI; `OS.h` kernel calls for the engine), POSIX for process control.
- Doxygen-style comments (`/** @brief ... */`) on every class and non-obvious function.
- Minimal dependencies: libroot, libbe (GUI only), libstdc++. No JSON library (the writers emit the fixed row format; the reader for `compare` parses only that format), no TOML (settings and manifests use `driver_settings`), no scripting language.
- The engine is a static library with no GUI dependency, so the CLI can run without `BApplication` and the parsers/statistics can be unit-tested on any Haiku build machine.
- Helpers are small single-file C programs where possible.

## 11. Migration

| Existing piece | Fate |
|---|---|
| `rpi4/bench/tools/parse.py` parsers (`:45-226`) + `tests/test_parse.py` + fixtures | Ported to C++ engine parsers; the tests and real Pi fixtures become the engine's parser test data |
| `rpi4/bench/compare.py` + `tests/test_compare.py` | Ported to C++, extended with V2-V8, blocks, VM rules, fingerprint check; the tests become test data |
| `rpi4/bench/tools/suite.sh`, `alpha.sh`, `cc.sh` | Retired. Bench lists become suite manifests; `alpha.sh` becomes `processes = 3`; `cc.sh` workloads are spawned by the engine. Lock convention kept |
| `rpi4/bench/run.sh` | Retired. Host-measured boot timing is replaced by the inside boot stamp (§5.4.5); results measured the old way are not comparable with the new boot metrics |
| `rpi4/bench/tools/efi-guard.sh` | Stays as a documented **manual** pre-reboot check for Pi users (run from another machine, as today); the app shows the reminder (quirk `uefi-nvstore-fill`). An on-machine read-only check is Q25 |
| `rpi4/bench/kit/`, `kit-src/` | Become `kits/build/arm64.sh` and the kit inside the arm64 package. Binaries reused (same sha256, same cross-clang toolchain, Q20) → same `suite_kit_id` for the kernel, cpu, draw and compile suites; the whole-kit `kit_id` changes because helpers and the page kit are added (§4.1) |
| `rpi4/bench/results/` (~100 runs) | Importable read-only into `history.jsonl` with `schema:1` (`renkubench import-legacy <dir>`); the A/A pairs in §8.2 can seed calibration if the kit is unchanged. Old boot rows are host-measured and are imported as `info` |
| openssl sentinel | Replaced by `rb_sentinel` after a side-by-side period (Q11) |
| `perf780/tools/bench-a.sh`, `queue-a.sh`, `matrix.sh` | Retired. Patterns kept (lock, foreign guard, contamination retry) in the engine |
| `perf780/tools/srv.py` | Replaced by `rb_httpd` (same `/__log`, `RESULTJSON[n]`, `POST /report` protocol, no live proxy). The shim JavaScript is reused in the page kit |
| `perf780/tools/score.py`, `jsscore.py` | Ported to engine parsers |
| `perf780/tools/mem.py` | Replaced by the engine's memory sampling |
| `perf780/tools/prof.py`, `PROF=` mode of `bench-a.sh` | Becomes the diagnosis add-on (§5.6) |
| perf780's MiniBrowser (WebKit2) runs | Not comparable with the new WebKitLegacy browser suite. Kept as history only, or rerun as `browser-wk2` later |
| `build-vm/*/bench.sh` (timers, draw, media, libroot-build) | Patterns only (LIBRARY_PATH overlay, `bench.lock` wait loop). Retired |

## 12. Open questions

| # | Question | Recommendation |
|---|---|---|
| Q1 | May the host side use Python? | **Superseded (2026-12-16) by R7.** It was resolved as "Python 3 stdlib on the host"; with the native application there is no host side. `compare.py`/`parse.py` are ported to C++ |
| Q2 | Settings and manifest format | Was TOML (recommendation, for Python's `tomllib`). Now: Haiku `driver_settings` text format, parsed by libroot (`driver_settings.h:26-28`), no dependency. JSON only for machine-written `results.jsonl`/`run.json` |
| Q3 | Browser driver: kit-built `wklrun` or WebPositive as shipped? | `wklrun` as the primary driver; WebPositive as an optional, lower-trust variant on x86_64 |
| Q4 | Browser pages from loopback or another machine? | **Resolved by R7:** loopback only (`rb_httpd`) |
| Q5 | Where does renkubench live? | **Resolved (user decision, 2026-12-16):** its own public GitHub repository, `Druware/renkubench`. With R7 there are no machine profiles in the repository at all: machine facts live in each machine's settings file. The repository may ship example settings files only |
| Q6 | Default reps and blocks vs time budget: quick with n = 3 everywhere and 2 blocks per side is ~25-30 min per campaign on the Pi *(estimate)*, plus reboots in image mode | Accept it: quick campaign = 2 × 2 blocks; full only for PR evidence |
| Q7 | VM verdicts: allowed with a 5 % floor and `VM:` labels for hardware-virtualized VMs, or never? Now also: host conditions unknown | Allow for `vm-hw` under §8.5 (≥ 3 blocks per side, fixed `HOST_CONDITIONS_UNKNOWN` limitation); never for `vm-emulated` |
| Q8 | Require A/A calibration (2 pairs) per fingerprint and suite before the first verdict? | Yes. Seed the Pi's calibration from the existing A/A runs if the kit is unchanged |
| Q9 | PowerPC target and toolchain | **Resolved (user decision, 2026-12-16): deferred.** Build stubs only (§13) |
| Q10 | RISC-V target | **Resolved (user decision, 2026-12-16): deferred.** Build stubs only (§13) |
| Q11 | Replace the openssl sentinel on existing machines right away, or run both for a calibration period? | Run both for 5 runs per machine, then drop openssl |
| Q12 | Does `LIBRARY_PATH` really replace `libroot.so` for a started process? `README.md:85` claims it for libroot; the proven cases are libbe (`sm.sh`) and WebKit (`bench-a.sh`) | Verify once per machine with `rb_libprobe`; fall back to image mode if it fails |
| Q13 | Default foreign list includes `python3`? | Yes, in line with R6 |
| Q14 | Uptime bands for the draw constraint: fixed bands or "start within ±N min of the other side's start uptime"? | ±10 min, configurable; the "next run" hint asks the user to start within 10 min of boot |
| Q15 | Where does the arm64 `haikuwebkit_devel` come from? | **Resolved (2026-12-16): already published, no action needed.** `haikuwebkit` and `haikuwebkit_devel` 1.10.0-6 are on the RenkuPorts arm64 repository and pinned in Source origin/main (`build/jam/repositories/RenkuPorts/arm64:14-15`, sha256 in `arm64.sha256:6-7`); the kit uses them (§4.4, §5.4.6). The local 1.10.0-3 hpkgs are stale and not used. Provenance note: the -6 packages are marked self-verified (single build client) on the repository server (per the server's package listing on 2026-12-16) |
| Q16 | Serial capture for a firmware/loader/kernel boot split | **Obsolete with R7** (no host). `boot_timeline` syslog lines (§5.4.5) cover loader and kernel milestones on arm64 images that carry `Source-boot-timeline` |
| Q17 | Serial transport for bring-up | **Obsolete with R7** (no transports) |
| Q18 | GUI toolkit details: plain Interface Kit layouts (`BLayoutBuilder`), `BColumnListView` for results (private `columnlistview` library, as NetNegative links it, `NetNegative/Makefile:57`), or public classes only? | Interface Kit layouts; `BColumnListView` is convenient but private/unstable API, so prefer `BListView`/`BOutlineListView` unless the dependency is accepted |
| Q19 | Application signature and package name | **Resolved (user decision, 2026-12-16):** signature `application/x-vnd.Druware-RenkuBench`, package `renkubench` (§2.2, §2.6) |
| Q20 | Packaging: RenkuOSPorts recipe (native build), in-repo cross build, or both? | **Resolved (user decision, 2026-12-16):** cross-built from this repository by the per-arch cross build scripts, keeping continuity with the existing cross-clang arm64 kit (byte-identical binaries, same `suite_kit_id`, §4.1-4.2). A RenkuOSPorts recipe may wrap the cross-built output later but must not rebuild the kit natively |
| Q21 | Default run root: `/boot/home/RenkuBench`, `~/config/settings/RenkuBench/runs` (settings dir is meant for small files), or user-chosen on first start? | `/boot/home/RenkuBench` by default, changeable in settings; never on a volume a storage suite measures |
| Q22 | C++ version | C++17 (both gcc 13 and clang 19 in use here support it fully); C++20 only if a concrete need appears |
| Q23 | GUI runs: allowed for PR evidence at all? | Allowed but labeled `frontend=gui` and not comparable with CLI runs for draw/browser; the Markdown says which front end was used. Recommend CLI `--quiet` for PR evidence |
| Q24 | `compare` with logs from other machines: refuse only, or also show multi-machine side-by-side tables without verdicts? | Refuse verdicts always; a side-by-side "informational, different machines" table later if wanted |
| Q25 | Port the Pi UEFI NV store check (`efi-guard.sh check`, read-only: copy `RPI_EFI.fd` off the ESP and walk the store) into the app or a helper, so it runs on the Pi itself before reboots? | Yes as a read-only helper later; `restore` stays a manual procedure |
| Q26 | Can the Speedometer/JetStream page copies be redistributed in a public package? | **Resolved (user decision, 2026-12-16):** bundled in the package for now, with `LICENSES/` and a `NOTICE` per component (license, source URL, commit); a separate download step later (§13). License findings and flagged GPL/LGPL components: §5.4.6 "Page kit licensing" |
| Q27 | NTP for the clock check | **Resolved (user decision, 2026-12-16):** allowed; on by default when networking is up, skipped silently otherwise (run `CLOCK_UNCHECKED` per §6.2). Default server `pool.ntp.org` (my choice; changeable, `-` disables) |
| Q28 | License for the perf780-written page parts (`scroll.html`, the result shim) before they go into the public repository and package | The author picks one (MIT would match the rest of the RenkuOS-authored code headers seen in this workspace) and adds headers |

## 13. Deferred / stubs

Decisions recorded 2026-12-16: initial scope is arm64 and x86_64 (bare metal and VMs); with R7 there are no transports.

| Stub | Placeholder that exists | Behaviour while a stub | Trigger to enable | What enabling needs |
|---|---|---|---|---|
| riscv64 package/kit build | `kits/build/riscv64.sh` (§4.2) | Prints "not yet supported (deferred, see SPEC §13)", exits 2, writes nothing | A real riscv64 board, or a decision to run functional-only QEMU (TCG) | Cross toolchain and base tree; expected kit items in §4.2; app build; a `smoke` run on the machine |
| ppc package/kit build | `kits/build/ppc.sh` (§4.2) | As above | A PowerPC machine (or `qemu-system-ppc` for functional runs) and a cross toolchain | As above. Note: the ppc build repository has no gcc binary, no openssh and bash 4.4 only (`ppc:15-16,44`), so the app and kit must be cross-built and copied on by other means |
| Deferred columns in §4.4 | riscv64/ppc package availability | Reference only | Arch enabled | Re-check against the current build repositories |
| `browser-wk2` | §5.4.6 | Not in any manifest | haikuwebkit2 published for the arch | `engine=webkit2` fingerprint field, MiniBrowser/NetNegative driver |
| `storage`, `net` suites | §5.4.7 | Not in any manifest | A user need | Scratch volume setting; peer helper |
| Page kit download step | §5.4.6 (pages are bundled for now, Q26) | Not implemented; the package carries the pages | Package size, a license concern found at the pinned upstream commits, or a wish to update pages without a package release | `renkubench fetch-pages`: download from the pinned upstream commits, verify against the page kit's sha256 list, install with `LICENSES/` and `NOTICE`; never during a run. The browser suite's `suite_kit_id` must come out the same as with the bundled copy |

Removed with R7 (no longer stubs): the `serial` and `vm-disk` transports, the `reboot_to_marker_s` boot metric, the riscv64/ppc target profile templates (machine facts are now detected plus the settings file).

Design choices that were partly argued from ppc/riscv64 and stay in force, because they also serve arm64/x86_64 and fresh ports: no interpreter on the machine (R6), native helpers instead of port tools, and the kit-built sentinel instead of openssl (§6.3).

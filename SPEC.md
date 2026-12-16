# renkubench: design spec

Status: research spec. Nothing is built yet. Written 2026-12-16 from the existing harnesses in this workspace. All paths are relative to the root of the author's RenkuOS workspace (the directory holding the `Source` tree, its `Source-*` worktrees, `RenkuOSPorts` and `build-arm64`) unless absolute. These citations refer to the author's local workspace and serve as provenance; the evidence files are not part of this repository. `file:line` citations refer to the files as they were on 2026-12-16. Figures marked *(estimate)* are not measured. Figures marked *(measured)* come from the ~100 Pi 4 runs in `build-arm64/rpi4/bench/results/` or from `build-arm64/perf780/evidence/`.

## 0. Requirements (authoritative, from the user)

| # | Requirement | Where this spec handles it |
|---|---|---|
| R1 | Open target set. **Initial supported targets: arm64 and x86_64, bare metal and VMs.** PowerPC and RISC-V are deferred (user decision 2026-12-16) and exist only as stubs (§12). New architectures, including those two, are added later as data (target profile + kit build script), not as code branches in the core | §3, §4, §12 |
| R2 | VMs (QEMU, Parallels, ...) are allowed but are flagged as VM in every result and treated as subject to external limiters (host scheduling, host thermal, virtualized timers, emulated devices). VM results are never mixed with bare-metal comparisons | §3.3, §8.5, §9 |
| R3 | Browser benchmarks, with WebKitLegacy as the common denominator for now | §5.4.6 |
| R4 | No dependence on profiler hooks (`profile`, debugger-based samplers, perf counters, kernel tracing). Measurements come from the wall clock and the benchmarks' own output. Profiling is an optional, separately labeled diagnosis add-on, never needed for a run or a verdict | §6, §5.6 |
| R5 | Main use case: A/B evaluation of a patch (base vs candidate) that produces a PR-ready Markdown result | §7, §8, §9 |
| R6 | No Python (or other external interpreter) on the **target**. Reasons from the user: Python was seen to limit performance in some cases, so it contaminates measurements, and it may not exist on new ports. The target side is a POSIX shell plus native binaries built into the kit. Whether the **host** side may use Python is an open question (§11, Q1) | §2.3, §2.4, §10 |

## 1. Scope and non-goals

In scope:

- One host-side driver that runs suites on any target described by a profile, collects raw output, parses it on the host, and compares base vs candidate.
- One target-side runner made of a POSIX `sh` script plus `rbh`, a native helper binary built into each architecture's kit.
- Suites: kernel, cpu/libroot, draw/app_server, compile, boot, browser (WebKitLegacy). Storage and network come later and are only sketched.
- A/B workflows: overlay (swap a library per process, no reboot) and image (alternate boots).
- Statistics and verdict rules, VM rules, refuse-to-verdict rules.
- PR-ready Markdown and a run history across runs.

Non-goals:

- Not a profiler and not a tracing tool (R4). Diagnosis tools may be attached as a labeled add-on (§5.6). They never feed a verdict.
- No comparisons across architectures or machines. Numbers are compared only within one target fingerprint (§8.6). An arm64 vs x86_64 comparison is not offered at all, because the JIT differs (x86_64 WebKitLegacy has JIT, arm64/riscv64 use the C loop interpreter, `RenkuOSPorts/haiku-libs/haikuwebkit/haikuwebkit-1.10.0.recipe:130,134`), port versions differ (p7zip 17.04 on riscv64 vs 17.05 on arm64, `Source/build/jam/repositories/HaikuPorts/riscv64:107`, `.../arm64:306`), and so does everything else.
- No continuous-integration service. It is a tool someone runs against a target they control. CI could call it later.
- No correctness test framework. Correctness gates (e.g. `AlphaCompositeExactTest`) run only to decide whether timings of that suite may be trusted.
- No automatic flashing of images. Image mode asks the profile's own hooks to switch boot images (§7.3). How a given board is flashed stays a per-target hook script.

## 2. Architecture

### 2.1 Components

```
host (Mac/Linux)                                     target (RenkuOS, any arch)
------------------------------------------           -----------------------------------------
renkubench run|ab|compare|report                     $RB/ (e.g. /boot/home/renkubench)
  profiles/<target>.toml   (§3)                        kit/          frozen native binaries (§4)
  suites/<suite>/suite.toml + parser (§5)              rb/runner.sh  POSIX sh, executes plan.tsv
  kits/<arch>/<kit_id>/    (§4)                        runs/<runid>/ raw/, ledger.tsv, state/, DONE
  plan builder  -> plan.tsv ------- transport ----->   rbh (native helper): run/time/idle/teams/
  collector     <- raw + ledger --- (ssh|manual;       mem/sentinel/httpd/images/pack
  parsers -> results.jsonl           serial, vm-disk = stubs)
  compare/verdicts -> report.md
```

The core idea: **the host decides, the target only executes and records**. The host turns suites, tier, profile and A/B mode into a flat `plan.tsv` (one line per step: sentinel, idle check, benchmark repetition, settle). The target runner executes it line by line with `rbh run`, writes raw stdout and a ledger line per step, and never parses benchmark output or writes JSON. Parsing, throttle flagging, verdicts and Markdown all happen on the host.

This removes the on-target Python that the Pi harness uses today (`build-arm64/rpi4/bench/tools/suite.sh:64,106,115,247`) and the per-tool logic in the target script (`suite.sh:196-242`).

### 2.2 Host-side driver

| Function | Today (Pi harness) | renkubench |
|---|---|---|
| Sync kit and runner | `run.sh` `sync_kit`, tar over ssh if the checksum list differs (`run.sh:37-47`) | Same mechanism through a transport interface. Kit selected by the profile's `arch` |
| Start run | `ssh -n ... nohup bash suite.sh` (`run.sh:57`) | `transport.start(plan)` |
| Poll | `cat runs/<id>/DONE` every 30 s (`run.sh:58-65`) | Same, per transport. Serial polls the console for a `RB-DONE <runid>` line |
| Pull | `tar -cf - runs/<id>` over ssh (`run.sh:49-51`) | `transport.pull` (§2.5) |
| Parse | On target, `parse.py rows` per rep (`suite.sh:115`) | On host, from `raw/` + `ledger.tsv` |
| Throttle flags | On target, `parse.py finalize` (`suite.sh:247`, `parse.py:293-324`) | On host |
| Reboot/boot timing | Mac side, ping + ssh poll + stamp file (`run.sh:91-137`) | Same; a serial-line variant is a stub (§5.4.5, §12) |
| Guards | `efi-guard.sh check` before reboots (`run.sh:145`) | Profile `guards` list, run before any reboot (§3.4) |
| Host state | `host-state.json` (image name and sha256, `run.sh:29-34`) | `host-state.json` plus host load and, for VMs, hypervisor facts (§3.3) |

### 2.3 Target-side runner

`rb/runner.sh <runid>` is a POSIX `sh` script. It uses only `sh` built-ins and `mkdir`, `cat`, `rm`, `mv`, `sleep`, `kill`. It must not need bash features: the PowerPC build repository has bash 4.4 (`Source/build/jam/repositories/HaikuPorts/ppc:15`), which has no `EPOCHREALTIME` (bash 5.0 added it), and the current Pi suite depends on it (`suite.sh:92,95`). PowerPC is deferred (§12), but the choice stays: it costs nothing on arm64/x86_64 and keeps a fresh port's minimal shell sufficient. All timing, process listing, idle measurement, memory sampling and checksums go through `rbh`.

Runner duties, carried over from `suite.sh`:

| Duty | Today | renkubench |
|---|---|---|
| Lock | `mkdir bench.lock` + `owner`, exit 3 `BUSY` (`suite.sh:28-42`; same convention in `perf780/tools/bench-a.sh:15-17`) | Same, path from profile. Convention kept so the old harnesses and renkubench exclude each other |
| Foreign-load guard | `ps \| grep -E` against a regex (`suite.sh:46-47`) | `rbh teams --match <regex>` via `get_next_team_info`, regex from profile + suites. `python3` is added to the default foreign list (R6: an interpreter running next to a benchmark is contamination) |
| Idle check | `top -d -i 2 -n 1` parsed with grep, compared in Python (`suite.sh:49,59-70`) | `rbh idle 2` from `get_cpu_info()` `active_time` deltas (`Source/headers/os/kernel/OS.h:456-460`) |
| Timing | `$EPOCHREALTIME` around the command (`suite.sh:92-95`) | `rbh run` (fork/exec/wait, `CLOCK_MONOTONIC` ns, exit status and signal, timeout) |
| Crash detection | syslog line count before and after, grep (`suite.sh:96-102`) | Same in sh (`cat` + line count via `rbh lines`), flag `CRASH`. If `/var/log/syslog` does not exist, record `syslog=absent` and rely on the exit signal only |
| Retry contaminated rep | up to 3 attempts (`suite.sh:107-112`) | Same, decided on target from `rbh teams` and blanker log only (no parsing) |
| Resume | grep `results.jsonl` for (bench, rep) (`suite.sh:76`) | Skip plan lines whose `seq` already has a ledger line |
| Screen saver | background loop killing `screen_blanker` every 2 s (`suite.sh:177-186`) | Quirk action `kill-screen-blanker` (§3.5), implemented as `rbh guard-blanker` |

### 2.4 Minimum target requirements

| Need | Minimum | Why this minimum |
|---|---|---|
| Shell | POSIX `sh` (Haiku's `/bin/sh` is bash; any version ≥ 4.4 is fine because only POSIX features are used) | Every Haiku build repository has bash, including the PowerPC bootstrap list (`ppc:15`) |
| Userland tools | `mkdir cat rm mv sleep kill` | coreutils is in every repository (`ppc:16`, `riscv64:27`, `arm64:93`, `x86_64:56`) |
| Kit binaries | `rbh` + the benchmark binaries for the arch, built by the same cross toolchain as the OS (§4) | Native code is the only thing guaranteed to exist on a new port, because the port's own toolchain must be able to build it |
| Interpreter | **None.** No python3, perl or awk is needed on the target (R6) | No Python binary package is in the riscv64 or ppc build repositories (checked by name: `riscv64` lists bash, coreutils, gcc, openssh, openssl3, p7zip but no python, while it does list perl 5.40.0 and gawk, `riscv64:46,110`; `ppc` has binary packages bash 4.4 and coreutils 8.22 among these (`ppc:15-16`), and lists `python` only under "# source package" (`ppc:35,51`), without a version, so which Python it is cannot be read from the file; given the 2015-2019 package set it is plausibly Python 2, not verified). riscv64/ppc are deferred (§12); the rule stands on R6 alone for arm64/x86_64, which do ship python3. See also the evidence on Python as a limiter below |
| Transport | sshd, or manual copy (§2.5). Serial console and shared VM disk are stubs (§12) | ssh is how the Pi and the 780 are driven today. sshd is not in the ppc repository list, which is why serial exists as a stub for later |
| Clock | `system_time()`/`CLOCK_MONOTONIC` that advances at the right rate | Checked every run against the host clock (§6.2). The real-time clock (`date`) may be wrong and is never used for durations |
| Optional | desktop (app_server), compiler, network, ability to reboot, WebKitLegacy | Declared as capabilities (§3.2); suites that need them are skipped and recorded as skipped |

Python on the target today and what replaces it:

| Current use | Where | Replacement |
|---|---|---|
| Per-rep output parsing to JSON | `rpi4/bench/tools/suite.sh:115` → `parse.py rows` | Host-side parsers on `raw/` (the parsers in `parse.py:45-226` move to the host unchanged, with their tests `tests/test_parse.py` and real Pi fixtures) |
| Idle threshold compare, wall-time rounding | `suite.sh:64,106` (`$PY -c`) | `rbh idle --min 95` exits 0/1. Durations stay integer ns in the ledger |
| Throttle flags, `state.json` | `suite.sh:247` → `parse.py finalize` | Host |
| Boot timestamps | `run.sh:80` (host side, fine) | Unchanged, host side |
| Benchmark HTTP server (Speedometer/JetStream/scroll pages, result sink) | `perf780/tools/srv.py`, started by `bench-a.sh:27`; also `python3 -m http.server` for `scroll.html` | `rbh httpd`, a single-threaded keep-alive static server with the same `/__log` and `POST /report` endpoints (§5.4.6) |
| Memory sampling during browser runs | `perf780/tools/mem.py` (spawns `ps` and `listarea` per team every 10 s, `bench-a.sh:40`) | `rbh mem` using `get_next_team_info`/`get_next_area_info` in-process |
| Speedometer/JetStream scoring | `perf780/tools/score.py`, `jsscore.py` on target (`bench-a.sh:63-64`) | Host, from the raw `sm.log`/`report.json` |

Evidence that Python on the target affected measurements: I found **no recorded measurement** in this workspace that isolates Python as the limiter (searched `build-arm64` notes and `*.md` across the workspace for Python together with slow/limit/bottleneck/CPU). The user's report is the authority for R6. The workspace does show the mechanisms by which it can contaminate:

- `srv.py` serves every Speedometer resource and receives the result stream from inside the page on the same CPUs as the browser during the timed run, with a listen backlog of 5 (`perf780/tools/srv.py:38`). Two harnesses replaced the HTTP/1.0 server because "HTTP/1.0 connections get dropped by loopback TCP and hang runs" (`build-vm/draw/dbench.sh:11`) and to avoid "the loopback connect failures that hung runs" (`build-vm/timers/bench.sh:13`).
- `srv.py` fetches cache misses live from `https://browserbench.org` (`srv.py:6,76`), so a cold cache adds network latency to a timed run.
- `mem.py` forks `ps` and one `listarea` per team every 10 s for the whole browser run (`perf780/tools/mem.py`, started at `bench-a.sh:40`).
- `suite.sh` starts python3 two or three times per repetition right next to the timed command (`suite.sh:106,115`). It is outside the timed window but inside the gap that the next rep's idle state depends on.
- The rpi4 SPEC already noted that python3 is no malloc proxy ("pymalloc hides libroot malloc for <512 B objects", `rpi4/bench/SPEC.md:41`).

### 2.5 Transports

A transport implements five operations: `probe` (is the target up, what is it), `push <dir>` (kit + runner + plan), `start <runid>` (detached), `poll <runid>` (DONE content or nothing), `pull <runid>`. `reboot` is a separate profile hook (§3.4).

| Transport | push/pull | start | Status | Notes |
|---|---|---|---|---|
| `ssh` | tar over ssh, as `run.sh:43-44,50` | `ssh -n ... nohup sh runner.sh` ("plain ssh hangs", `perf780/progress.md`, kept in `run.sh:57`) | Exists today | Default for Pi and 780 |
| `serial` | push: the kit is put on the image or a disk beforehand, and only `plan.tsv` is typed in as a here-document. pull: `rbh pack runs/<runid>` prints a framed hex dump with per-file sha256, and the host reassembles it from the console log | Typed command line on the console | **Stub** (§12); see Q17 | For early bring-up without network. Slow (115200 baud is about 11 KB/s, so a ~400 KB quick run takes about a minute *(estimate)*). The host keeps a per-line timestamped console log, which also gives boot-phase timing (§5.4.5) |
| `vm-disk` | A second raw disk image attached to the VM: the host writes kit + plan before boot and reads `runs/` after shutdown | Boot script runs the plan | **Stub** (§12) | For VMs without working network. Needs a host-side reader for the filesystem used. Recommendation: a FAT image if the port mounts FAT, otherwise use `serial` |
| `manual` | The user copies `push/` to the target and `runs/<runid>` back | User runs `sh rb/runner.sh <runid>` | Always available | Last resort. Results are flagged `transport=manual` and are otherwise equal |

Initial transports are `ssh` and `manual`. A profile naming `serial` or `vm-disk` is refused by the driver with "transport not yet supported" until the stub is implemented. The transport never changes what is measured: the runner writes to local disk and nothing goes over the transport during a timed step. The exception is boot timing, which is measured from the host by design (§5.4.5).

## 3. Target profiles

### 3.1 Principles

- A profile is data (TOML, see Q2) in `profiles/<target_id>.toml`. Adding a new board or architecture means adding a profile and a kit, nothing else (R1).
- `target_id` names one physical machine or one VM definition. Two Pi 4 boards are two targets.
- A **fingerprint** is computed per run from the profile plus probed facts (§3.6). Comparisons are only allowed within one fingerprint (§8.6).

### 3.2 Schema

| Key | Type | Meaning |
|---|---|---|
| `target_id` | string | Stable name, e.g. `pi4-example` |
| `arch` | `arm64 \| x86_64` today; `riscv64 \| ppc` stubs (§12) | Selects the kit. Free string: a new arch needs only a kit with that name |
| `status` | `active \| stub` (default `active`) | `stub` makes the driver refuse to run the profile (§3.4) |
| `machine` | string | Board/CPU, e.g. `rpi4b-bcm2711`, `ryzen9-8945hs` |
| `env.kind` | `bare-metal \| vm` | Required. There is no default |
| `env.hypervisor` | `qemu \| parallels \| ...` | Required if `vm` |
| `env.accel` | `hw \| emulated` | Required if `vm`. `hw` = hardware virtualization (QEMU `-accel hvf`/`kvm`, Parallels). `emulated` = binary translation (QEMU `-accel tcg`) |
| `env.host` | string | For VMs: host machine name and model. Recorded, and part of the fingerprint |
| `env.vcpus`, `env.ram_mb` | int | For VMs: part of the fingerprint |
| `transport.kind` | `ssh \| manual`; `serial \| vm-disk` are stubs | §2.5 |
| `transport.ssh_host` / `serial_device` / `baud` | string | Transport details |
| `paths.root` | path | Target directory, e.g. `/boot/home/renkubench` |
| `paths.lock` | path | Lock directory, shared with older harnesses where needed |
| `paths.identity_files` | list | Files whose sha256 identifies the system under test (kernel, libroot, libbe, app_server, runtime_loader). Generalizes `suite.sh:158-159` (which hard-codes `kernel_arm64`) |
| `caps` | list | Declared capabilities: `can-reboot`, `has-desktop`, `has-network`, `has-compiler`, `has-webkitlegacy`, `has-webkit2`, `has-7z`, `has-syslog`, `has-serial-log`. Probed at run start; a declared cap that the probe does not confirm stops the run (the profile is wrong) |
| `guards` | list | Host-side scripts that must exit 0 before an action, e.g. `{before = "reboot", cmd = "guards/efi-guard.sh check {host} {n}"}` |
| `hooks.reboot` | command | How to reboot (default `ssh -n host shutdown -r`; for VMs, `prlctl restart` or a QEMU monitor command) |
| `hooks.select_image` | command | Image mode: make side A or B the next boot (§7.3) |
| `quirks` | list of quirk ids | Known limitations (§3.5) |
| `foreign` | regex | Extra foreign process names for the guard |
| `settle_s`, `warmup_s` | int | Defaults 60 and 20, from `suite.sh:214-215` |
| `limits.sentinel_drift_max` | fraction | Default 0.02 on bare metal (§6.3), 0.03 on `vm/hw` *(estimate, to calibrate)* |
| `limits.idle_min_pct` | number | Default 95 (`suite.sh:64`) |
| `display` | string | Expected `screenmode` (draw suite results depend on it, `rpi4/bench/SPEC.md:93`) |
| `notes` | string | Free text (fan wiring, UEFI CPU clock setting, room) |

### 3.3 VM labeling (R2)

- `env.kind`, `env.hypervisor` and `env.accel` are mandatory. A profile without them is rejected.
- Every results row carries `env` (`bare-metal`, `vm-hw` or `vm-emulated`), so a row copied out of context still says it came from a VM (§5.2).
- The host records hypervisor facts per run in `host-state.json`: hypervisor version, vCPU count, RAM, host model, host load average before and after each block, and on macOS the thermal/performance state if it can be read (`pmset -g therm` is a candidate; to verify on Apple Silicon). The run is flagged `HOST_BUSY` if the host load average exceeds `env.host_load_max` (default: host cores × 0.25 *(estimate)*).
- The Markdown report puts VM results under a banner: "VM result (hypervisor, accel, host). Subject to host scheduling, host thermal limits, virtualized timers and emulated devices. Not comparable to bare metal." (§9.2).
- Comparing runs whose `env` differ (e.g. VM base vs bare-metal candidate) is refused outright (§8.6).

### 3.4 Example profiles

These are illustrative. The Pi and 780 values come from the cited files. RISC-V and PowerPC are deferred and appear only as stub templates at the end of this section.

```toml
# profiles/pi4-example.toml  (values from build-arm64/rpi4/bench; the real one lives in profiles/local/)
target_id = "pi4-example"
arch = "arm64"
machine = "rpi4b-bcm2711"
env = { kind = "bare-metal" }
transport = { kind = "ssh", ssh_host = "<pi4-host>" }          # an ssh alias; key login as `user`
paths = { root = "/boot/home/renkubench", lock = "/boot/home/bench/bench.lock",
          identity_files = ["/boot/system/kernel_arm64", "/boot/system/lib/libroot.so",
                            "/boot/system/lib/libbe.so", "/boot/system/servers/app_server",
                            "/boot/system/runtime_loader"] }     # suite.sh:158-159
caps = ["can-reboot", "has-desktop", "has-network", "has-compiler", "has-7z", "has-syslog"]
guards = [{ before = "reboot", cmd = "guards/rpi4-efi-guard.sh check {host} {n}" }]   # run.sh:145
quirks = ["arm64-cputime-as-system", "screen-blanker-stalls-drawing", "uptime-wrong",
          "no-rtc", "no-thermal-readout", "uefi-nvstore-fill", "draw-bimodal-by-uptime"]
display = "1920x1080 32"      # to be read from state/screenmode.txt of a baseline run
notes = "Record the cooling setup, the UEFI CPU clock setting (Default/Max) and the room temperature."
```

```toml
# profiles/x86_64-example.toml  (the x86_64 box the perf780 harness used; the real one lives in profiles/local/)
target_id = "x86_64-example"
arch = "x86_64"
machine = "ryzen9-8945hs"                 # build-arm64/pr2/PR-BODY.md:25
env = { kind = "bare-metal" }
transport = { kind = "ssh", ssh_host = "<x86-host>" }
paths = { root = "/boot/home/renkubench", lock = "/boot/home/perf780/bench.lock",   # bench-a.sh:15
          identity_files = ["/boot/system/kernel_x86_64", "/boot/system/lib/libroot.so",
                            "/boot/system/lib/libbe.so", "/boot/system/servers/app_server"] }
caps = ["can-reboot", "has-desktop", "has-network", "has-compiler", "has-7z",
        "has-webkitlegacy", "has-webkit2", "has-syslog"]
foreign = "perf780/gap|whatif|bench\\.sh|bench2|sweep|mbrun|profrun|suiterun|ff\\.sh|stracerun"  # bench-a.sh:13
quirks = ["shared-box"]   # another session may benchmark here (perf780/progress.md, 21:15 and 21:33 entries)
```

The QEMU arm64 setup already used in this workspace (`qemu-system-aarch64 -M virt -accel hvf -cpu host`, `build-arm64/clang/boot.sh`) is `vm/qemu/hw`. The QEMU x86_64 setups (`-accel tcg`, `build-arm64/clang/x86_64/boot.sh`, `rpi4/issues/09d-boot-modules/qemu-x86/xrun.sh`) are `vm/qemu/emulated`. Parallels on Apple Silicon (`RenkuOS-on-Parallels/README.md`) is `vm/parallels/hw`.

**Stub templates (deferred architectures).** They live in `profiles/_templates/` with the suffix `.toml.stub`. They cannot be loaded as targets, by two independent rules: the profile loader only reads `profiles/*.toml` and the local overlay `profiles/local/*.toml` (Q5), never `profiles/_templates/` or `*.stub`, and a profile containing `status = "stub"` is refused by the driver with "target <id> is a stub: <arch> is not yet supported" even if someone copies it to `profiles/<id>.toml` without editing it. Enabling one means: copy it, fill in the placeholders, remove `status = "stub"`, and provide the kit (§4.2, §12). No RISC-V or PowerPC target or bring-up script exists in the author's workspace (searched `build-arm64` scripts).

```toml
# profiles/_templates/riscv64.toml.stub  (NOT LOADABLE: deferred, see SPEC §12)
status = "stub"
target_id = "<riscv64-target>"
arch = "riscv64"
machine = "<board, or qemu-virt>"
# QEMU on Apple Silicon or x86 hosts has no hardware virtualization for a riscv64 guest: it is TCG only,
# so a QEMU profile must say accel = "emulated" and gets no timing verdicts (§8.5). A real board is
# needed for performance work (the haikuwebkit recipe mentions an "Orange Pi RV cross-build",
# haikuwebkit-1.10.0.recipe:133).
env = { kind = "<bare-metal | vm>", hypervisor = "<qemu>", accel = "<emulated>" }
# Transport: riscv64 build repo has openssh 9.8p1 (riscv64:104), so ssh may work once network is up;
# otherwise serial (a stub transport today, §2.5).
transport = { kind = "<ssh | serial>" }
# riscv64 build repo binaries: bash 5.2 (riscv64:21), coreutils 9.0 (:27), gcc 13.2 (:49),
# openssl3 3.0.14 (:106), p7zip 17.04 (:107), perl, gawk; no python. haikuwebkit not in the list
# (recipe: ?riscv64, C loop, no JIT).
caps = []
quirks = ["tcg-time-dilation"]   # only for QEMU profiles
```

```toml
# profiles/_templates/ppc.toml.stub  (NOT LOADABLE: deferred, see SPEC §12)
status = "stub"
target_id = "<ppc-target>"
arch = "ppc"
machine = "<board>"
env = { kind = "<bare-metal | vm>" }   # qemu-system-ppc would be vm/qemu/emulated
# Transport: serial expected. The ppc build repo has no openssh (and no openssl). Binaries: bash 4.4
# (ppc:15, no EPOCHREALTIME), coreutils 8.22 (ppc:16), mawk; gcc and python only as source packages
# (ppc:44,51). The set dates from 2015-2019.
transport = { kind = "serial", serial_device = "<device>", baud = 115200 }
caps = ["has-serial-log"]
quirks = []
```

### 3.5 Known limitations and quirks

Quirks are data in `quirks/<id>.toml`. A quirk applies when the profile lists it or when a probe detects it. Each quirk declares effects that the core understands:

| Effect | Meaning |
|---|---|
| `untrusted_metrics` | Glob over `suite/bench/metric`. Those rows are recorded and shown, but flagged `UNTRUSTED:<quirk>` and never get a verdict |
| `forbid_sources` | Timing sources the core must not use on this target (e.g. `uptime`, `date`) |
| `actions` | Runner actions, e.g. `kill-screen-blanker` |
| `guards` | Host-side checks before actions (e.g. reboot) |
| `compare_constraints` | Extra fingerprint fields that must match for a comparison (e.g. uptime band) |
| `probe` | Kit command that detects the quirk; exit 1 = present |

Initial quirks, generalized from the Pi and the other harnesses:

| Quirk id | Evidence | Probe | Effects |
|---|---|---|---|
| `arm64-cputime-as-system` | User CPU time is booked as system time: a 9.9 s user loop reports `user 0.003 sys 9.881` (`rpi4/bench/README.md:46`). In the full baseline `cc_sqlite` shows `sys_s` 142.4 vs `user_s` 5.25 for a compute-bound compile (`results/20261214T011437Z-full-baseline/compare.md`). Fixed in worktree `Source-arm64-cpu-time` (commit e1489ee7c9) | `rbh cputime-probe`: a port of `cpu_time_accounting_test.cpp` from that worktree (spin 1 s in user mode, require user share ≥ 0.8). Generic: catches the same bug on any new port | `untrusted_metrics = ["*/user_s", "*/sys_s"]`. Benchmarks that time themselves with CPU time must use a wall-clock build (the `walltimes.h` method, `rpi4/bench/kit-src/walltimes.h`) |
| `screen-blanker-stalls-drawing` | One rep waited 22 min while the saver showed (`README.md:50`) | `rbh teams --match screen_blanker` during runs | `actions = ["kill-screen-blanker"]`; a rep during which a kill happened is `CONTAMINATED` (`suite.sh:104`); draw benchmarks run under a timeout |
| `uptime-wrong` | `uptime` reports ~104 days on a fresh Pi (`README.md:51`) | Compare `uptime` with host-measured time since the reboot | `forbid_sources = ["uptime"]` |
| `no-rtc` | Pi has no battery RTC (`rpi4/bench/SPEC.md:120`). Run `20261214T051616Z-issue3-B...` recorded a start time of `2026-08-31T21:02:36Z` in `state/start.txt` on 2026-12-14 | Compare target `date` with host time at run start | `forbid_sources = ["date"]` for durations; all target timestamps are monotonic ns |
| `no-thermal-readout` | `acpi_thermal` is only in x86 images; Pi has no cpufreq driver (`rpi4/bench/SPEC.md:179-181`) | none | Sentinel is the only throttle signal (§6.3) |
| `uefi-nvstore-fill` | pftf v1.53 adds a record per boot; crossing 0x3b6000 bricks the boot (`README.md:69-80`) | `efi-guard.sh check` | `guards = [{before="reboot", cmd=...}]` |
| `draw-bimodal-by-uptime` | Same image: alpha rows 3.3 ms in a run started 90 min after boot vs 3.7 ms in runs started ~2 min after boot, a 10.6 % "boot-state effect, not a code effect" (`rpi4/issues/kernel-plt/PI-RESULTS.md:132`) | none | `compare_constraints = ["uptime_band"]`: draw rows only compared when both sides started in the same band (§8.6) |
| `boot-device-stall` | A USB stick stalled the boot by 245 s on one boot and mounted in 1.4 s on the previous one (`PI-RESULTS.md`, "Found issues" 1) | Host: reboot time > 2 × profile median | Boot rows of that boot flagged `OUTLIER_BOOT`; profile notes must list attached storage |
| `loopback-http10-drops` | `build-vm/draw/dbench.sh:11`, `build-vm/timers/bench.sh:13` | none | `rbh httpd` always uses HTTP/1.1 keep-alive and a larger backlog |
| `tcg-time-dilation` | QEMU TCG emulates the CPU; guest-measured durations do not reflect any hardware | Profile `env.accel = emulated` | All timing rows `UNTRUSTED:vm-emulated`; functional results only (§8.5) |
| `shared-box` | The 780 was shared with another benchmarking session (`perf780/progress.md`, 21:15/21:33 entries) | lock + foreign guard | Lock path shared with the other harness |

## 4. Kits per architecture

### 4.1 What a kit is

A kit is a directory `kits/<arch>/<kit_id>/` with frozen binaries and inputs, `kit.sha256`, `BUILD.md`, `build-identity.txt` and `STATUS.tsv`. This generalizes `rpi4/bench/kit/` (`kit/BUILD.md`, `kit/kit.sha256`). `kit_id` is the first 12 hex digits of the sha256 of `kit.sha256`, so any change to any file gives a new id. The id goes into every run and into the fingerprint.

Contents:

| Item | Source | Notes |
|---|---|---|
| `rbh` | New, C, Haiku API + POSIX only | Subcommands: `run`, `now`, `idle`, `teams`, `images`, `mem`, `sentinel`, `warm`, `cputime-probe`, `guard-blanker`, `httpd`, `lines`, `sha256`, `pack`. Output is plain `key=value` lines or TSV, never JSON. Target size: a few hundred lines per subcommand *(estimate)* |
| In-tree benchmarks | `src/tests/system/benchmarks/{syscallbench,ctxbench,forkbench,execbench,memspeed}.c`, `src/tests/system/kernel/syscall_time.cpp`, `src/tests/servers/app/benchmark/`, `src/tests/servers/app/alpha_composite/` | Built as in `rpi4/bench/kit-src/build-kit-container.sh` (jam targets, plus out-of-tree compiles with jam's flags for files clang rejects, e.g. K&R `forkbench.c`) |
| Out-of-tree benchmarks | `libroot_bench.c`, `walltimes.h` (`rpi4/bench/kit-src/`), `ipcbench.cpp` (`build-vm/perf-review/ipcbench.cpp`) | Plain C/C++. `libroot_bench.c` has no arch code |
| Browser runner | `wklrun` (new, C++, WebKitLegacy API) | §5.4.6. Built only where `haikuwebkit_devel` exists for the arch |
| Inputs | `sqlite3.c`/`sqlite3.h` (pinned amalgamation, SHA3 check in `build-kit.sh:31-40`), the browser page kit (§5.4.6) | Arch-independent inputs live in `kits/any/<input_id>/` and are referenced by id |
| Correctness gates | `AlphaCompositeExactTest`, the libroot string tests (`Source-libroot-string-test`) | Run once per suite to validate timings |

### 4.2 How kits are built

- One build script per arch, `kits/build/<arch>.sh`, called with the path of the **base** source tree. It runs in that arch's cross-compiler container or cross-tools directory. Today only arm64 exists (`kit-src/build-kit.sh` uses container `renkuos-rpi4-clang`, image `renkuos-cross-compiler:arm64-clang19`, `kit/BUILD.md`). x86_64 has a clang tree in `build-arm64/clang/x86_64/`. Initial kits: `kits/build/arm64.sh` and `kits/build/x86_64.sh`.
- `kits/build/riscv64.sh` and `kits/build/ppc.sh` exist only as **stubs** that print "renkubench: kit build for <arch> is not yet supported (deferred, see SPEC §12)" and exit with status 2, without creating a kit directory. To become real they need: (1) a Haiku cross toolchain for the arch (Haiku's standard `configure --build-cross-tools <arch>` setup, or a container like the arm64 one) and a configured base tree to build jam targets in; (2) the kit items expected to build, since they are plain C/C++ without arch code: `rbh`, `syscallbenchTest`, `ctxbenchTest`, `forkbenchTest`, `execbenchTest`, `syscall_time`, `memspeed_wall`, `libroot_bench`, and with a working app_server and libbe also `Benchmark`, `AlphaCompositeBenchmark`/`ExactTest` and `ipcbench`; `wklrun` only where `haikuwebkit_devel` exists for the arch (riscv64 recipe untested, no ppc build known), otherwise recorded as `unsupported` in `STATUS.tsv`; (3) one `smoke` run on a real target to confirm each item.
- Every command is echoed into `build.log` (`set -x`, as `build-kit-container.sh:8,17`). Toolchain and BuildConfig values go into `build-identity.txt` (`build-kit.sh:42-44`).
- Kit benchmark binaries link dynamically against the system's `libroot.so`/`libbe.so` (`kit/BUILD.md`, last paragraph). This is intended: a libroot or libbe patch shows up in the kit benchmarks. It also means the kit's own code (including `rbh`) runs on the libraries under test. The timed window of `rbh run` covers only fork, exec and wait of the benchmark, which the benchmark pays anyway (same as `suite.sh:92-95` today).
- Reproducibility: rebuilding unchanged sources gave byte-identical binaries on arm64 (`kit/BUILD.md`). The build script compares a rebuild with the previous kit and reports which files changed.
- A kit is built once from the base tree of a campaign and reused for many runs. It is rebuilt only when a benchmark source changes or the ABI breaks. Base and candidate always run the **same** kit; the runner refuses a run whose `kit_id` differs from the campaign's.

### 4.3 When a benchmark does not build or cannot run

`STATUS.tsv` has one line per kit item: `item  status  reason`, with status `built`, `build-failed` (with the log excerpt), or `unsupported` (declared by the suite, e.g. `wklrun` without `haikuwebkit_devel`).

At plan time the host resolves every bench of the selected suites against `STATUS.tsv` and the target's confirmed `caps`. Anything that cannot run becomes a `SKIP` plan line, which the runner records in the ledger like any other step. The host emits one row per skipped bench: `metric = "skipped"`, `value = null`, `flags = ["SKIP:<reason>"]`, e.g. `SKIP:no-cap:has-desktop` or `SKIP:kit:build-failed`. The Markdown report lists every skipped bench under "Not measured" (§9.2). Nothing is dropped silently. Today, `suite.sh:187-193` only writes such skips to `suite.log`.

### 4.4 Port binaries

Some benches use port packages that are not in the kit (`7z`, `openssl`, `gcc`). They are not frozen, so the runner records `command -v` and the package version (`ls /boot/system/packages`, `suite.sh:160`) in the run state. The host refuses a comparison whose sides used different versions of such a binary (§8.6). Availability per arch in the build repositories (checked by name):

| Port | x86_64 | arm64 | riscv64 (deferred, for reference) | ppc (deferred, for reference) |
|---|---|---|---|---|
| p7zip | 17.05 (`x86_64:210`) | 17.05 (`arm64:306`) | 17.04 (`riscv64:107`) | no |
| openssl3 | 3.5.7 (`x86_64:206`) | 3.5.9 (`arm64:301`) | 3.0.14 (`riscv64:106`) | no |
| gcc | 13.3.0 (`x86_64:87`) | 13.3.0 (`arm64:132`) | 13.2.0 (`riscv64:49`) | no binary compiler; `gcc` only as a source package (`ppc:44`), plus runtime `gcc_syslibs` 8.3.0 (`ppc:27`) |
| python3 (not used on target, R6) | 3.14.7 (`x86_64:217`) | 3.14.8 (`arm64:314`) | no | no binary; unversioned `python` source package only (`ppc:51`) |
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

## 5. Suites as plugins

### 5.1 Suite contract

A suite is a directory `suites/<name>/`:

| File | Content |
|---|---|
| `suite.toml` | `name`, `version` (bumped when commands, iterations or parsing change), `requires` (caps), `kit_items`, `quirk_sensitivity`, and a list of benches |
| per bench | `id`, `command` (template with `{kit}`, `{tools}`, `{tmp}`), `reps` per tier, `timeout_s`, `parser`, `processes` (k separate processes per rep, keep min: the `alpha.sh` pattern, `tools/alpha.sh:1-7`), `needs_window` (bool), `gate` (correctness gate, not timed) |
| per metric | `metric` pattern, `unit`, `better` (`higher`/`lower`), `class` (`verdict` or `info`, §8.3) |
| `parse.<lang>` | Host-side parser: raw text → list of `(metric, value, unit, better)`. Same interface as `parse.py:42-44` |
| `target/` (optional) | Extra POSIX sh scripts copied to the target (e.g. `cc.sh` for compile workloads) |

Inputs given to a suite at plan time: tier, target profile (arch, caps, quirks), side (A/B) and overlay environment. Outputs: plan lines. Raw output only goes to `raw/<seq>-<bench>-<rep>[.<attempt>].txt`.

### 5.2 Ledger and results rows

Target ledger `ledger.tsv`, one line per executed plan step, written by `runner.sh` (no parsing on the target):

```
seq  step  suite  bench  rep  attempt  side  block  t_start_ns  t_end_ns  rc  signal  flags  raw
```

`t_*` are `CLOCK_MONOTONIC` ns from `rbh run`. `flags` are what the target can know: `CONTAMINATED`, `CRASH`, `TIMEOUT`, `BLANKER_KILLED`, `SKIP:<reason>`.

Host `results.jsonl`, one object per metric per rep. This generalizes `parse.py:251-255` (`run, bench, metric, value, unit, better, rep, group, flags, t`):

```json
{"schema":2,"run":"20261216T160928Z-pi4-example-libroot-strcmp-ab","campaign":"c-7f3a",
 "target":"pi4-example","arch":"arm64","env":"bare-metal","kit":"3f9c0e1a2b4d",
 "suite":"cpu","suite_version":3,"tier":"quick","bench":"libroot","metric":"strcmp_4KiB_ns",
 "value":512.3,"unit":"ns","better":"lower","class":"verdict",
 "side":"B","block":2,"rep":1,"attempt":1,"flags":[],"t_mono_ns":81234567890}
```

| Field | Change vs today |
|---|---|
| `schema` | New. Version of this row format |
| `campaign` | New. Groups the runs of one A/B evaluation |
| `target`, `arch`, `env`, `kit` | New. In every row so rows cannot be mixed by accident (R2). `env` is `bare-metal`, `vm-hw` or `vm-emulated` |
| `suite`, `suite_version`, `tier` | `group` becomes `suite`; version and tier are new |
| `class` | New: `verdict` or `info` (§8.3) |
| `side`, `block` | New: A/B side and alternation block (§7) |
| `t_mono_ns` | Replaces wall-clock `t` (target clock may be wrong, quirk `no-rtc`) |
| `flags` | Adds `SKIP:*`, `UNTRUSTED:*`, `CLOCK_SKEW`, `HOST_BUSY`, `OUTLIER_BOOT`, `TIMEOUT` to today's `CONTAMINATED`, `THROTTLE_SUSPECT`, `CRASH`, `NO_DATA`, `CANCELED` |

Run-level data (identity hashes, packages, state, sentinel series, host state) live in `run.json`, not in rows.

### 5.3 Tiers

| Tier | Purpose | Reps | Duration on Pi 4 | Verdicts |
|---|---|---|---|---|
| `smoke` | Does every bench run and parse on this target? First thing on a new port or kit | 1, minimal iterations | ~1-2 min *(estimate)* | Never. Reports pass/fail and parser coverage only |
| `quick` | Iterative A/B | ≥ 3 for every `verdict` metric (today several rows have 1: `suite.sh:203-205`, see §8.2) | 4 min 37 s for today's quick *(measured, e.g. run `20261216T160928Z-16a-A1-quick`)*; ~6-7 min with 3 reps everywhere *(estimate)* | Yes, per §8 |
| `full` | PR evidence | 3-5 | 31.5 min for today's full *(measured, `20261214T011437Z-full-baseline`, 01:14:38 → 01:46:10)* | Yes |
| `boot` | Reboots | 3 per side minimum, 5 recommended (`README.md:55`) | ~2 min per reboot incl. 60 s settle *(measured from run start times)* | Yes, per §8 |
| `browser` | Long browser runs | 3-4 per side | Speedometer 10 iterations: 68-94 s on the 780 *(measured, `perf780/evidence/results-780.txt`)*, 94-196 s on an arm64 VM *(measured, `build-vm/raster2-arm64/vm/sm-results.txt`)* | Yes (bare metal); VM rules apply |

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
| 7z | `7z b 3 -mmt1 -md22`, `-mmt4` | `compress_mips`, `decompress_mips`, `total_mips` (higher) | ~47 s *(measured)* | verdict | `has-7z` |
| sentinel | `rbh sentinel` | MB/s (higher) | 3 s | not compared; drives `THROTTLE_SUSPECT` (§6.3) | none |

#### 5.4.3 `draw` (app_server)

| Bench | Command | Metric (better) | Duration | Class | Prereqs |
|---|---|---|---|---|---|
| alpha_min3 | `{kit}/AlphaCompositeBenchmark 1024 768 50`, 3 processes, keep min per row | `us/op` per mode/row (lower) | 25 s *(measured)* | verdict; constraint `uptime_band` on Pi | `has-desktop` |
| Benchmark | `{kit}/Benchmark <Test> <mode> [--clipping]` under timeout 300 | `lines_per_s`/`glyphs_per_s` (higher); `avg_iteration_ms` | 4-26 s *(measured)* | throughput verdict; **`avg_iteration_ms` info** (A/A swing 20.9 %, within-run up to 18.9 %) | `has-desktop`, needs a visible window, blanker quirk |
| ipcbench | `{kit}/ipcbench` | µs per call per row (lower) | 2 s | verdict, except `plain_BBitmap_400x300_create/delete` and `PushState+PopState` (within-run spread up to 20-29 % *(measured)*) → info | `has-desktop` |
| exact gate | `{kit}/AlphaCompositeExactTest` | pass/fail, hash | 1 s | gate: if it fails, all draw verdicts are withheld | `has-desktop` |

#### 5.4.4 `compile`

| Bench | Command | Metric (better) | Duration | Class | Prereqs |
|---|---|---|---|---|---|
| compile_bench | `sh {kit}/compile_bench.sh` (in-tree script, unchanged) | `wall_s` (lower) | 29 s *(measured)* | verdict; `user_s`/`sys_s` untrusted under `arm64-cputime-as-system` | `has-compiler` |
| cc_sqlite | `gcc -O2 -c {kit}/sqlite3.c` (`tools/cc.sh single`) | `wall_s` (lower) | 148 s *(measured)* | verdict | `has-compiler` |
| cc_sqlite_par4 | 4 at once (`cc.sh par4`); generalize to `ncpu` copies | `wall_s` (lower) | 262 s *(measured)* | verdict | `has-compiler` |

`cc.sh` uses bash `time` (`tools/cc.sh:11`). In renkubench the runner times the step with `rbh run` and the script only does the work, so no shell `time` is needed.

#### 5.4.5 `boot`

| Metric | How | Better | Class | Prereqs |
|---|---|---|---|---|
| `reboot_to_ping_s`, `reboot_to_ssh_s` | Host clock from the reboot hook to first ping reply / first ssh (`run.sh:96-106`) | lower | verdict | `can-reboot`, `has-network` |
| `reboot_to_desktop_s` | Host clock to the UserBootscript stamp, converted with a difference of two `system_time` readings of the same boot (`run.sh:107-116`, `README.md:57-61`) | lower | verdict | `can-reboot`, `has-desktop`, a stamp line (installed and removed by the suite) |
| `reboot_to_marker_s` (serial; **stub**, needs the serial transport/console log, §12) | Host clock to the first console line matching a per-target regex (e.g. the kernel's first line, the loader's first line, a `RB-BOOTED` echo from the bootscript) | lower | verdict | `can-reboot`, `has-serial-log` |
| `desktop_stamp_system_time_us` | Raw | — | info | as above |

Boot verdicts need image-mode alternation within one session (§7.3), because session-level shifts are large: side A of campaign 12a gave 25.8 and 25.9 s in its first two boots and 29.6-30.1 s in the last three, while the within-run spread is 0.6 % *(measured, runs `*-12a-2750-A1..A5`)*. The cause was not established. The `boot-device-stall` quirk applies. The guards in the profile run before every reboot.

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
- **Driver: `wklrun`, a small kit-built C++ program** that opens one `BWebView` in a fixed-size window (1400 × 1100, the same size perf780 forced with `hey ... set Frame ... BRect(40,40,1440,1140)`, `bench-a.sh:39`), loads one URL, keeps no session or cookies between runs (private settings directory under `runs/<runid>/`), and exits when the page signals completion or on timeout. Why not WebPositive: it is only in x86 images, restores sessions and settings that add variance, and has no clean exit hook. Why not HaikuLauncher: probably not packaged (above). WebPositive stays available as an "as-shipped" variant (`browser-webpositive`, x86_64 only) with lower trust.
- **Pages: a frozen page kit** (`kits/any/pages-<id>/`): offline copies of Speedometer 3.1, JetStream 2.2 and `scroll.html` (`perf780/tools/scroll.html`), plus the result shim that perf780 injects (`srv.py` SHIM, chunks `RESULTJSON[n]` and `RESULTJSON-END` sent as `/__log?m=` image requests; JetStream posts `/report`). The kit has a sha256 list. No live fetches: srv.py's fallback to `browserbench.org` (`srv.py:76`) is not carried over, and a missing file fails the run.
- **Server: `rbh httpd` on 127.0.0.1**, native C, HTTP/1.1 keep-alive, single thread with `poll()`, backlog ≥ 64, writes `/__log` lines to `sm.log` and `POST /report` to `report.json`. Alternative for targets with network but a broken loopback: serve from the host over the real NIC (`served_from=host`). That adds the NIC driver and network stack of the target to what is measured and needs `has-network`. Runs with different `served_from` are never compared.
- **Scoring on the host** from `sm.log`/`report.json`, using the same formulas as `score.py` (Speedometer `Score.mean`, per-iteration totals, `score.py:9-11`) and `jsscore.py` (geometric mean of test scores).
- **JIT state is part of the fingerprint**: x86_64 WebKitLegacy has JIT, arm64/riscv64 do not. JSC options passed as environment (perf780 used `JSC_useDFGJIT=0/1`, `matrix.sh`) are recorded per run and must match between sides.

| Bench | Metric (better) | Duration | Class | Prereqs |
|---|---|---|---|---|
| speedometer31 | `score` runs/min (higher); per-iteration totals ms (lower, info) | 68-94 s on 780 (WK2); arm64 C-loop WebKitLegacy unknown, likely several times longer *(estimate)* | `score` verdict | `has-desktop`, `has-webkitlegacy`, page kit |
| jetstream22 | geomean `score` (higher); per test (info) | ~16 min before the WK2 assert on the 780 (`perf780/progress.md`); Legacy unknown | `score` verdict | same |
| scroll | `frames` in 25 s (higher), `worst_frame_ms` (lower, info) | ~30 s | `frames` verdict | same, visible window |
| pageload | ms to `load` event for N pinned local pages (lower) | ~1 min *(estimate)* | verdict | same |
| memory | WebKitLegacy process committed MB after the run (lower), via `rbh mem` | sampled during the above | info | same |

Measured noise for planning: Speedometer on the 780, 4 runs per configuration: base 7.95-8.24 (3.6 % range), bmalloc 8.83-8.91 (0.9 %) *(measured, `perf780/evidence/results-780.txt`)*. On an arm64 VM, the same configuration gave 3.37-4.07 (19 %) *(measured, `build-vm/raster2-arm64/vm/sm-results.txt`, the `b*-fixed-*` rows)*.

A WebKit2 variant (`browser-wk2`, MiniBrowser or NetNegative) is possible later behind `has-webkit2`. Its results get `engine=webkit2` in the fingerprint and are never compared with WebKitLegacy results.

#### 5.4.7 Later: `storage` and `net`

- `storage`: a kit-native `fsbench` (C: sequential write+fsync and read of a 256 MiB file, create/stat/delete of 10 000 small files, directory listing) on a scratch directory whose volume and device the profile names. iozone/bonnie++ recipes exist (`ARCHITECTURES="all"`) as optional ports. Prereq: `has-scratch-volume`. The page cache must be dropped or the file sized beyond RAM; how to drop caches on Haiku is open.
- `net`: a kit-native `tcpbench` (C, client on target, server on host): throughput and request/response latency over the real NIC. Prereq `has-network` and a host-side peer. The host peer's own load is recorded. The `build-vm/tcpfix` scripts are correctness tests, not timing sources.

### 5.5 Patch area → suite mapping

The host suggests suites from the files a patch touches (`git diff --name-only base..candidate`). The user can override. Mapping derived from the `Source-*` worktrees present on 2026-12-16:

| Path glob | Example worktrees | Required suites | Recommended | A/B mode |
|---|---|---|---|---|
| `src/system/libroot/posix/string/**`, `src/system/libroot/posix/musl/string/**` | `Source-libroot-arm64-strcmp`, `-strchr`, `-strlen-memchr`, `-memcmp-strcpy` | cpu (libroot rows), libroot string tests (gate) | kernel, compile | overlay (libroot via LIBRARY_PATH, see Q12) |
| `src/system/libroot/posix/malloc/**` | `Source-malloc-no-refill-memset` | cpu (malloc rows) | compile, browser | overlay |
| `src/system/runtime_loader/**`, `build/jam/ArchitectureRules` (linker flags) | `Source-build-gnu-hash`, `Source-arm64-kernel-bsymbolic` | kernel (exec), compile | boot, draw | image |
| `src/system/kernel/arch/*/arch_int.cpp`, `arch_asm.S`, `arch_thread*`, syscall path | `Source-arm64-cpu-time`, `-fpsr-skip`, `-syscall-fp-light`, `-vm-relax-tlbi` | kernel | cpu, compile | image |
| `src/system/kernel/arch/*/VMSAv8TranslationMap.cpp`, `src/system/kernel/vm/**` | `Source-arm64-vm-access-flag`, `Source-vm-page-requeue`, `-vm-page-scrubber-pool`, `-madvise-split` | kernel (fork/exec), compile | browser (memory), boot | image |
| `src/system/kernel/arch/*/*system_time*`, `arch_real_time_clock`, timers | `Source-arm64-system-time` | all suites (timer changes move every duration); the clock cross-check (§6.2) is mandatory | — | image |
| `src/system/boot/**`, `src/kits/package/hpkg/**` (loader) | `Source-boot-timeline`, `-loader-boot-file-systems`, `-loader-hpkg-chunk-cache`, `-efi-arm64-quiet-memmap` | boot | — | image |
| `src/servers/app/**` (server side) | `Source-pr-raster2`, `Source-fix-light-hinting` | draw (+ exact gate) | browser | service swap (alternative app_server + restart; today done with a `user_launch` override and a reboot, `build-vm/raster2-arm64/vm/RESTORE.txt`) |
| `src/kits/interface/**`, `src/kits/app/**` (libbe client side) | `Source-pr-libbe` | draw | browser | overlay (libbe via LIBRARY_PATH, as `raster2-arm64/vm/sm.sh:3-4`) |
| `src/add-ons/kernel/busses/mmc/**`, `bus_managers/mmc/**`, `bus_managers/usb/**`, `busses/usb/**` | `Source-emmc2-dma`, `-emmc2-interrupts`, `-mmc-sd-high-speed`, `-usb-disk-dma-limit`, `-xhci-dma-window` | boot, storage (later) | compile | image |
| `src/system/kernel/fs/**` (VFS) | `Source-vfs-entry-cache-resize` | compile, storage (later) | boot | image |
| `src/add-ons/kernel/drivers/network/**` | `Source-rtwx`, `Source-brcmfmac-firmware` | net (later) | boot | image |
| `src/add-ons/kernel/drivers/graphics/**`, video | `Source-video-bcm2711` | draw | boot | image |
| WebKit trees (`WebKit-*`) | perf780 work | browser | — | overlay (WebKit libraries via LIBRARY_PATH, as `bench-a.sh:33-35`) |
| tests only, CI, docs | `Source-libroot-string-test`, `Source-fp-state-test`, `Source-ci-clang` | none (no performance claim) | — | — |
| anything else | — | smoke + quick of all suites | — | image |

### 5.6 Optional diagnosis add-on (R4)

`renkubench diag <suite> <bench> --tool <name>` runs one bench under a diagnosis tool (`profile`, `perf-review/sampler.cpp`, `strace`, as `build-vm/draw/dbench.sh` modes `wp`/`st` do). Rules:

- Separate run directory `diag/<runid>/`, separate `kind = "diag"` in `run.json`. The tool name goes into every row.
- Diagnosis output never appears in `results.jsonl`, never in a comparison, and never in the verdict section of a report. A report may link to it under "Diagnosis (not part of the measurement)".
- A missing diagnosis tool is never a reason for a run or a verdict to fail.

## 6. Measurement without profilers

### 6.1 Timing sources

| Source | Resolution | Use | Pitfalls |
|---|---|---|---|
| Host monotonic clock | ns | Boot timing, block durations, clock cross-check | Includes transport latency; only for things measured from outside |
| Target `CLOCK_MONOTONIC` via `rbh run`/`rbh now` | µs on Haiku (`system_time()`) | Every step duration | Wrong if the port's timer frequency is wrong (checked by §6.2). On arm64 `system_time` is the raw generic-timer count / CNTFRQ with no boot offset (`rpi4/bench/SPEC.md:116`), so only differences are used |
| Benchmark self-reports (ns/op, MB/s, lines/s, us/op) | benchmark-specific | Primary metrics | Only valid if the benchmark times itself with a wall clock. `memspeed.c` uses `times()`/`tms_utime` and printed "3.6 TB/s" under the CPU-time bug; the kit builds it with `walltimes.h` instead (`kit/BUILD.md`, `kit-src/walltimes.h`). Every new kit benchmark must be audited for CPU-time timing |
| `user_s`/`sys_s` (rusage, shell `time`) | µs | Recorded, info only | Untrusted under `arm64-cputime-as-system`; untrusted on any target until `rbh cputime-probe` passes |
| bash `$EPOCHREALTIME` | µs | Not used | Needs bash ≥ 5; ppc has 4.4 |
| `date +%s` | 1 s | Not used for durations | Wrong on RTC-less targets until time sync (`no-rtc`); perf780 used it for wall time (`bench-a.sh:31,53`) |
| `uptime` | — | Not used | Wrong on Pi (`uptime-wrong`) |
| `launch_roster log` | 1 s | Info only (ordering) | `rpi4/bench/SPEC.md:119` |

### 6.2 Clock cross-check

For every block, the host records its own monotonic time at start and end, and the target reports `rbh now` at both points. If `target_elapsed / host_elapsed` differs from 1 by more than 0.5 % *(estimate; a block lasts minutes, so transport latency of ~0.1 s is < 0.1 %)*, every row of the block is flagged `CLOCK_SKEW` and gets no verdict. This catches a wrong timer frequency on a new port, a guest clock that drifts against the host, and a timer patch that breaks timekeeping. Transport `manual` cannot do this check, so its rows carry `CLOCK_UNCHECKED`; a verdict still needs one checked block on each side.

### 6.3 Throttle detection with a kit-built sentinel

Today: `openssl speed -elapsed -seconds 3 -bytes 16384 sha256` before each group and at the end. Rows between two sentinels are flagged `THROTTLE_SUSPECT` if either bounding sentinel differs from the run's first one by more than 2 % (`parse.py:25,293-324`, `suite.sh:121-127`). openssl3 is not in the ppc repository list, and `-elapsed` is needed because of the CPU-time bug (`README.md:47`).

renkubench: `rbh sentinel` — a fixed-work, single-threaded, L1-resident loop (portable C SHA-256 over a 16 KiB buffer, compiled without ISA-specific crypto instructions), timed by `CLOCK_MONOTONIC`, reporting MB/s. Properties: in the kit for every arch, makes no libroot calls inside the timed loop (so a libroot patch cannot move it), and is identical for base and candidate. The drift rule stays the same, with the threshold from the profile.

Measured on the Pi: the openssl sentinel's maximum drift within a run was 0.03-0.35 % over 31 quick/full runs *(measured)*, so the 2 % threshold never fired. Recommendation: keep 2 % as the bare-metal default. Consider 1 % for the Pi once `rbh sentinel` has its own history. Run both sentinels side by side for the first 5 runs on each existing target to calibrate (Q11).

Optional advisory: `get_cpu_info()` has a `current_frequency` field (`OS.h:459`). If it is non-zero on a target, `rbh idle` records it per check. It never decides anything on its own, because many platforms report 0 or a nominal value.

### 6.4 Idle and contamination checks

- Before each suite: `rbh idle 2 --min <idle_min_pct>`, up to 6 tries 10 s apart; if it never reaches the threshold, the whole suite block is `CONTAMINATED` (as `suite.sh:59-70`).
- Before and after each rep: `rbh teams --match <foreign>`; up to 3 waits of 20 s before, retry up to 3 attempts after (as `suite.sh:85-112`).
- Quirk actions (blanker guard), crash detection via syslog lines and exit signal (as today).
- Host side for VMs: host load average before and after each block (`HOST_BUSY`), and the other VMs running on the host (Parallels: `prlctl list`; QEMU: process list) recorded in `host-state.json`.
- Uptime band: the runner records `rbh now` at run start (time since boot). The host assigns a band (e.g. `<10 min`, `10-60 min`, `>60 min`). Required to match for draw rows on the Pi (`draw-bimodal-by-uptime`). Image mode controls it anyway (each side starts after a reboot).

### 6.5 Interleaving and repeats

- Within a suite, reps run round-robin across benches (`suite.sh:131-145`) so slow drift spreads over all metrics.
- Benches whose noise is per process (physical page placement) use `processes = k` with min-of-k per rep: `alpha_min3` went from up to 18 % single-run spread to ≤ 5.6 % (`README.md:41`, `tools/alpha.sh:3-6`). Candidates for the same treatment, by within-run spread *(measured)*: 4-thread malloc rows, `memmove_1MiB`, `memset_64KiB`, ipcbench `plain_BBitmap_400x300_create/delete`.
- Benches with in-process noise use best-of-n passes inside one process (`libroot_bench`, `README.md:42`).
- Warm-up 20 s and settle 60 s as today (`suite.sh:197,214-215`); `rbh warm <s> <ncpu>` replaces the multi-threaded openssl warm-up.

## 7. A/B patch workflow

### 7.1 Campaign

`renkubench ab --target <id> --base <ref> --cand <ref> --mode overlay|service|image --tier quick|full --suites auto|<list>` creates a campaign `c-<hash>`. It:

1. Resolves both sides' identity (§7.4) and the changed-file list; suggests suites (§5.5).
2. Checks that the kit, suites and tier are the same for both sides.
3. Builds one plan per block and runs blocks in the alternation order below.
4. Writes `campaign.json`, all runs, and the report.

### 7.2 Overlay mode (no reboot)

For patches to userland shared libraries (libroot, libbe, WebKit libraries): the candidate libraries are pushed to `runs/<campaign>/B/lib/`, and every B plan line gets `LIBRARY_PATH=<that dir>:%A/lib:...` (the method of `build-vm/raster2-arm64/vm/sm.sh:2-4` and `perf780/tools/bench-a.sh:33-35`). A lines get the default path.

- Alternation: blocks `A B B A A B` within one boot (`README.md:84`). Each block runs the whole selected tier. Minimum 2 blocks per side, recommended 3.
- Proof of overlay: for one process per block, `rbh images <team>` lists the mapped images and their sha256 (generalizing `bench-a.sh:42`, which records the WebKit libraries via `listimage`). If the B process does not map the candidate library (or an A process maps it), the block fails with `OVERLAY_NOT_APPLIED`.
- Limits: anything loaded before the overlay (app_server, registrar, the kernel's own copies, programs started by launch_daemon) uses the system library. Overlay mode therefore only measures the client processes the plan starts. Whether `libroot.so` itself can be replaced via `LIBRARY_PATH` must be verified per target with the image proof above (Q12).

### 7.3 Image mode and service mode (reboot per block)

For kernel, loader, driver, server and whole-image changes:

- The profile's `hooks.select_image` makes side A or B the next boot (examples: copy a kernel file and keep the image, switch a `user_launch` override for app_server as in `raster2-arm64/vm/RESTORE.txt`, `prlctl` snapshot switch for a VM, or a manual reflash with a prompt). Guards run first (`efi-guard` on the Pi).
- Order: `A B B A A B` (3 blocks per side). Each block: reboot, settle, then the tier's suites; boot rows come from the same reboot.
- Minimum for verdicts: 2 blocks per side for suites, 3 reboots per side for `boot`. The Pi campaigns already worked like this (`k2-PA1, PB1, PB2, PA2, PA3`, `16a-A1, B1, A2, B2` in `results/`).
- Service mode is image mode for a single server binary when the target can restart that server without a reboot; otherwise it falls back to a reboot per block.

### 7.4 Identity of base and candidate

Recorded per side in `campaign.json` and per run in `run.json`:

| Field | Source |
|---|---|
| `git_rev`, `git_dirty_sha256` | Worktree of the side (`git rev-parse HEAD`; sha256 of `git diff HEAD` if dirty) |
| `build_id` | `HAIKU_REVISION`, `RENKUOS_BUILD` (as `kit/build-identity.txt`) |
| `image_sha256` | Host-side image file (`run.sh:29-34`) |
| `identity_files` | sha256 of each file in the profile's list, read **on the target** at run start (`suite.sh:158-159`) |
| `overlay_libs` | sha256 of each overlay library and the `rbh images` proof |
| `packages` | `ls /boot/system/packages` (`suite.sh:160`) and non-packaged lib dirs (`suite.sh:161`) |

The host computes the set of identity files that differ between A and B and prints it in the report ("Changed on target: kernel_arm64"). If a file differs that the patch should not touch (e.g. libbe differs for a kernel-only patch), or nothing differs, the campaign is marked `CONFOUNDED` or `NO_CHANGE` and no verdicts are given.

## 8. Statistics and verdicts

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
| V3 | ≥ 2 blocks per side (overlay or image alternation) | Finding 3 |
| V4 | \|gain\| > floor = max(2 × larger spread, 1 %, `calib_floor`) | Today's rule plus calibration (V8) |
| V5 | Pooled [min, max] ranges do not overlap | Today's rule |
| V6 | Block consistency: the gain has the same sign in every adjacent (A, B) block pair | Finding 2: a per-process outlier in one block cannot carry the verdict |
| V7 | No `THROTTLE_SUSPECT`, `CLOCK_SKEW`, `HOST_BUSY` in that suite on either side; the suite's correctness gate passed | §6.2, §6.3 |
| V8 | A calibration exists for this target fingerprint and suite: at least 2 A/A block pairs. `calib_floor` = 1.5 × the largest A/A \|gain\| of that metric. Metrics whose A/A within-run spread median exceeds 10 % become `info` on that target | Findings 2 and 4; makes thresholds per target instead of global |

Otherwise: `?` (above the floor but V5 or V6 fails), `~` (below the floor), or a refusal label (§8.4). The report also counts verdict-eligible metrics and states the calibration false-positive rate ("A/A: 0 of 120 eligible metrics flagged"), because with ~150 metrics some false calls are expected by chance.

### 8.4 Refuse-to-verdict conditions

| Condition | Output |
|---|---|
| Fingerprints differ (§8.6) | Whole comparison refused: `INCOMPARABLE: <field>` |
| `CONFOUNDED` or `NO_CHANGE` identity (§7.4) | All verdicts withheld |
| `OVERLAY_NOT_APPLIED` | Block discarded; if fewer than 2 blocks remain, withheld |
| Suite throttle/clock/host-busy flags | That suite: `THROTTLE` / `CLOCK` / `HOST_BUSY` |
| Correctness gate failed | That suite: `GATE_FAILED` |
| n < 3 or blocks < 2 | Metric: `n<3` / `blocks<2` |
| No calibration | Metric: `uncalibrated` (gain shown, no verdict) |
| VM `emulated` | Timing: `VM-EMULATED` (§8.5) |
| Tier differs between sides | Refused (iteration counts differ, `README.md:86`) |

### 8.5 VM rules (R2)

| `env` | Allowed | Floor | Labels |
|---|---|---|---|
| `bare-metal` | All rules above | §8.3 | `IMPROVEMENT`/`REGRESSION` |
| `vm-hw` | Verdicts with V1-V8, **plus** a floor of at least 5 % *(estimate; justification: arm64 VM Speedometer varied 19 % within one configuration vs 0.9-3.6 % on the 780, and PR #1125 reported "1.2-2x" on a loaded host, `build-arm64/pr2/PR-BODY.md:41`)*, **plus** `HOST_BUSY` must be absent, **plus** host facts identical for both sides | max(5 %, §8.3 floor) | `VM:IMPROVEMENT` / `VM:REGRESSION` / `VM:?` / `VM:~` |
| `vm-emulated` | No timing verdicts at all. Functional results only: ran, parsed, crash/no crash, gate pass/fail | — | `VM-EMULATED` |

VM results never appear in the same table as bare-metal results, and the report header says VM (§9.2). A PR body that contains only VM evidence says so in its first line.

### 8.6 Fingerprint and comparability

Two runs are comparable only if these match: `target_id`, `env` (incl. hypervisor, accel, host, vCPUs, RAM for VMs), `arch`, `kit_id`, suite versions, tier, `display` (draw), `engine` + JIT options (browser), `served_from` (browser), port binary versions used by the suite (7z, gcc), and every `compare_constraints` field of the active quirks (e.g. `uptime_band`). The only field allowed (and expected) to differ is the system under test (§7.4).

## 9. Output

### 9.1 Directory layout (host)

```
results/
  campaigns/c-<hash>/
    campaign.json            # sides, identities, changed files, order, mode, suites, tier
    report.md                # PR-ready Markdown (§9.2)
    report.txt               # fixed-width version (compare.py's non --md output)
    runs/<runid>/            # one per block
      run.json               # target fingerprint, identity, state, sentinel series, quirks, flags
      host-state.json        # host time, image, host load, VM facts
      plan.tsv               # what was asked
      ledger.tsv             # what the target did (raw from the target)
      raw/                   # raw stdout per step (raw from the target)
      state/                 # uname, sysinfo, screenmode, packages, hashes, ps at start (raw)
      results.jsonl          # host-parsed rows (§5.2)
      DONE
  calib/<target_id>/<suite>.json    # A/A calibration (§8.3 V8)
  history/<target_id>.jsonl         # one line per run: run id, campaign, side, identity, per-metric medians
```

`runid` = `<UTC timestamp>-<target_id>-<label>` (today `<UTC timestamp>-<label>`, `run.sh:23`).

### 9.2 PR-ready Markdown

Generated by `renkubench report c-<hash>`. Structure:

1. Header line: target, arch, machine, env. For VMs, the VM banner from §3.3.
2. "What was compared": base and candidate git revisions and build ids, mode (overlay/image), changed identity files, kit id, tier, blocks per side and order, campaign dates.
3. "Summary": counts of `IMPROVEMENT`/`REGRESSION`/`?`/`~`/withheld, the A/A calibration false-positive rate, and the list of significant rows (bench, metric, base median, candidate median, gain, verdict).
4. One table per suite (as `compare.py --md` today, `compare.py:157-162`) with n b/c, blocks b/c, medians, gain, spread b/c, verdict. Info-class rows go in a collapsed `<details>` block.
5. "Not measured": every `SKIP:*` with reason.
6. "Flags and limitations": throttle/contamination/crash counts per suite, active quirks and their effects (e.g. "user/sys CPU time not trusted on this kernel"), VM limiters.
7. "How to reproduce": the exact `renkubench ab ...` command and the kit id.
8. Optional "Diagnosis (not part of the measurement)" links (§5.6).

No absolute performance claims across targets. No numbers from runs outside the campaign.

### 9.3 Cross-run history

`history/<target_id>.jsonl` is appended after every run. `renkubench history <target> --metric <glob>` prints the medians over time with identities, so slow drift of a target (firmware, card wear, room temperature) shows up. History is never used for verdicts; it is used to pick calibration runs and to notice that a target changed, e.g. that the sentinel's typical value moved by more than its drift threshold, which prompts a new calibration.

## 10. Migration

| Existing piece | Fate |
|---|---|
| `rpi4/bench/tools/parse.py` parsers (`:45-226`) + `tests/test_parse.py` + fixtures | Reused as-is on the host (moved into `suites/*/parse.py` or one shared module). `cmd_rows`/`cmd_finalize` are replaced by the host collector |
| `rpi4/bench/compare.py` | Reused as the base of host-side compare; extended with V2-V8, blocks, VM rules, fingerprint check. `tests/test_compare.py` kept and extended |
| `rpi4/bench/tools/suite.sh` | Replaced by `rb/runner.sh` (POSIX sh) + `plan.tsv`. Its bench lists become `suites/{kernel,cpu,draw,compile}/suite.toml`. Lock path and conventions kept |
| `rpi4/bench/run.sh` | Replaced by the host driver. Hard-coded host name (default in `tools/efi-guard.sh:21` and the README), image name (`run.sh:20`), `/boot/home/bench` (`run.sh:21`) and `kernel_arm64` (`suite.sh:159`) move into the Pi's profile in `profiles/local/`. Boot mode logic (`run.sh:76-150`) becomes the `boot` suite's host part |
| `rpi4/bench/tools/efi-guard.sh` | Reused unchanged as a profile guard |
| `rpi4/bench/tools/alpha.sh`, `cc.sh` | `alpha.sh` replaced by `processes = 3`; `cc.sh` kept as a suite target script without its `time` wrapper |
| `rpi4/bench/kit/`, `kit-src/` | Become `kits/arm64/<kit_id>/` and `kits/build/arm64.sh`. Binaries reused (same sha256) |
| `rpi4/bench/results/` (~100 runs) | Imported read-only into `history/<pi4-target>.jsonl` with `schema:1` and `kit` = the current kit id. The A/A pairs listed in §8.2 seed `calib/<pi4-target>/` |
| openssl sentinel | Replaced by `rbh sentinel` after a side-by-side period (Q11) |
| `perf780/tools/bench-a.sh`, `queue-a.sh` | Patterns kept (lock, foreign guard, contamination retry, resumable queue). Replaced by the `browser` suite + runner |
| `perf780/tools/srv.py` | Replaced by `rbh httpd` (same `/__log`, `RESULTJSON[n]`, `POST /report` protocol, no live proxy). The shim JavaScript is reused in the page kit |
| `perf780/tools/score.py`, `jsscore.py` | Reused on the host |
| `perf780/tools/mem.py` | Replaced by `rbh mem` |
| `perf780/tools/prof.py`, `PROF=` mode of `bench-a.sh` | Becomes the diagnosis add-on (§5.6) |
| perf780's MiniBrowser (WebKit2) runs | Not comparable with the new WebKitLegacy browser suite. Kept as history only, or rerun as `browser-wk2` later |
| `build-vm/*/bench.sh` (timers, draw, media, libroot-build) | Patterns only (LIBRARY_PATH overlay, `bench.lock` wait loop). Not migrated |

## 11. Open questions

| # | Question | Recommendation |
|---|---|---|
| Q1 | May the **host** side use Python? Pro: `compare.py` and `parse.py` exist, are tested against real Pi fixtures, and need only the stdlib; Python 3 is easy to have on a Mac or Linux host. Con: two languages (sh on target, Python on host), a dependency on the host's Python version, and the host side can't run on a target-like machine without Python. Alternatives: a single static binary (Go or Swift), or POSIX sh + awk on the host too (poor fit for statistics and JSON) | **Resolved (user decision, 2026-12-16):** the host side uses Python 3, standard library only, minimum version pinned to 3.11 (for `tomllib`, Q2). The target side stays Python-free (R6) |
| Q2 | Profile and suite manifest format: TOML or JSON? | TOML (comments, readable). JSON only for machine-written files (`run.json`, `results.jsonl`) |
| Q3 | Browser driver: kit-built `wklrun` (fixed window, no session state, all arches with haikuwebkit) or WebPositive as shipped (x86 only, session/settings variance)? | `wklrun` as the primary driver; WebPositive as an optional, lower-trust variant on x86_64 |
| Q4 | Browser pages served from target loopback (`rbh httpd`) or from the host over the NIC? | Target loopback by default. Host serving only for targets whose loopback is broken; never compared with loopback runs |
| Q5 | Where does renkubench live? | **Resolved (user decision, 2026-12-16):** its own public GitHub repository, `Druware/renkubench`. The repository ships only example and template profiles; machine profiles with real host names or addresses live in an untracked local overlay (`profiles/local/`, listed in `.gitignore`), which the loader reads in addition to `profiles/*.toml` |
| Q6 | Default reps and blocks vs time budget: quick with n = 3 everywhere and 2 blocks per side is ~25-30 min per campaign on the Pi *(estimate)* | Accept it: quick campaign = 2 × 2 blocks; full only for PR evidence |
| Q7 | VM verdicts: allowed with a 5 % floor and `VM:` labels for hardware-virtualized VMs, or never? | Allow for `vm-hw` under §8.5; never for `vm-emulated` |
| Q8 | Require A/A calibration (2 pairs) per target and suite before the first verdict? Costs one extra campaign per target and after major target changes | Yes. Seed the Pi's calibration from the existing A/A runs |
| Q9 | PowerPC target and toolchain | **Resolved (user decision, 2026-12-16): deferred.** Out of scope for now; stub profile template and stub kit build script only (§12) |
| Q10 | RISC-V target (QEMU on Mac hosts is TCG-only; real board?) | **Resolved (user decision, 2026-12-16): deferred.** Out of scope for now; stub profile template and stub kit build script only (§12) |
| Q11 | Replace the openssl sentinel on existing targets right away, or run both for a calibration period? | Run both for 5 runs per target, then drop openssl |
| Q12 | Does `LIBRARY_PATH` really replace `libroot.so` for a started process on Haiku/RenkuOS? `README.md:85` claims it for libroot; the proven cases are libbe (`sm.sh`) and WebKit (`bench-a.sh`) | Verify once per target with the `rbh images` proof; fall back to image mode if it fails |
| Q13 | Should the default foreign list include `python3` (any interpreter process during a run counts as contamination)? | Yes, in line with R6 |
| Q14 | Uptime bands for the draw constraint: fixed bands (`<10 min`, `10-60`, `>60`) or "start within ±N min of the other side's start uptime"? | ±10 min, configurable per quirk; image mode gets it for free |
| Q15 | `wklrun` needs `haikuwebkit_devel` for each arch at kit build time; where does the arm64 package come from? | **Resolved (2026-12-16): already published, no action needed.** `haikuwebkit` and `haikuwebkit_devel` 1.10.0-6 are on the RenkuPorts arm64 repository and pinned in Source origin/main (`build/jam/repositories/RenkuPorts/arm64:14-15`, sha256 in `arm64.sha256:6-7`); the kit uses them (§4.4, §5.4.6). The local 1.10.0-3 hpkgs are stale and not used. Provenance note: the -6 packages are marked self-verified (single build client) on the repository server (per the server's package listing on 2026-12-16) |
| Q16 | Should the boot suite require serial capture on targets that have it, for a firmware/loader/kernel phase split? | Optional `has-serial-log` metrics; never required. Depends on the serial stub (§12) |
| Q17 | Is the serial transport needed earlier, for arm64/x86_64 bring-up (a new board or kernel whose network does not come up, or boot-phase timing on the Pi whose firmware already writes to the UART, `rpi4/bench/SPEC.md:121`)? | Keep it a stub. Implement it when an arm64/x86_64 target without working network has to be measured, or when Q16's phase split is wanted; `manual` covers the rare case meanwhile |

## 12. Deferred / stubs

Decision recorded 2026-12-16: initial scope is arm64 and x86_64 (bare metal and VMs) over `ssh` and `manual`. Everything below exists only as a placeholder. Enabling any of it is data or an isolated module, not a change to the core.

| Stub | Placeholder that exists | Behaviour while a stub | Trigger to enable | What enabling needs |
|---|---|---|---|---|
| riscv64 target | `profiles/_templates/riscv64.toml.stub` (§3.4) | Not loadable: ignored by the loader (`*.stub`, subdirectory) and refused by the driver (`status = "stub"`) | A real riscv64 board, or a decision to run functional-only QEMU (TCG) | Filled-in profile, real `kits/build/riscv64.sh`, a `smoke` run |
| ppc target | `profiles/_templates/ppc.toml.stub` (§3.4) | As above | A PowerPC machine (or `qemu-system-ppc` for functional runs) and a cross toolchain | Filled-in profile, real `kits/build/ppc.sh`, the `serial` transport (no sshd in the ppc repository), a `smoke` run |
| riscv64 kit build | `kits/build/riscv64.sh` (§4.2) | Prints "not yet supported (deferred, see SPEC §12)", exits 2, writes nothing | Same as the riscv64 target | Cross toolchain and base tree; expected kit items listed in §4.2 |
| ppc kit build | `kits/build/ppc.sh` (§4.2) | As above | Same as the ppc target | As above |
| `serial` transport | Design in §2.5; `rbh pack` subcommand | Driver refuses a profile with `transport.kind = "serial"` ("transport not yet supported") | Q17: an arm64/x86_64 target without working network, the Q16 boot-phase split, or ppc | Host console reader with per-line timestamps, here-document plan push, `rbh pack` framing and host reassembly |
| `vm-disk` transport | Design in §2.5 | Driver refuses `transport.kind = "vm-disk"` | A VM whose guest network does not work | A filesystem the guest mounts and the host can write and read (FAT preferred), boot-script hook |
| `reboot_to_marker_s` boot metric | §5.4.5 | Not planned unless the profile has `has-serial-log` and a non-stub serial transport | `serial` enabled | Per-target marker regex |
| Deferred columns in §4.4 | riscv64/ppc package availability | Reference only | Target enabled | Re-check against the current build repositories |

Design choices that were partly argued from ppc/riscv64 and stay in force, because they also serve arm64/x86_64 and fresh ports: POSIX `sh` runner without bash-5 features (§2.3), no interpreter on the target (R6), the kit-built sentinel instead of openssl (§6.3), and the transport interface that leaves room for `serial` and `vm-disk` (§2.5).

# qnxtest — one-command smoke test & scheduling-latency check for QNX 8.0

**Category:** Developer Tooling & Host Tools (QNX Global Hackathon)
**Target:** QNX 8.0.0, x86_64, QEMU (no hardware required)
**Toolchain:** QNX SDP 8.0 — `qcc`, `mkqnximage`, QEMU 8.2

QNX Everywhere made QNX 8.0 free for hobbyists and open-source developers —
but "does my program still work on QNX?" still means cross-compiling by
hand, assembling a bootable image, wrangling QEMU, and eyeballing a console.
**qnxtest turns that into one command:**

```console
$ ./qnxtest.sh
```

It cross-compiles two guest test programs, builds a bootable QNX 8.0 image
containing them, boots it in headless QEMU, runs the tests on the target,
and prints a CI-usable PASS/FAIL report (exit code 0/1). Bundled with the
functional self-test is a **scheduling-latency probe** written against
QNX-native APIs — the kind of measurement Linux tools like `cyclictest`
cannot give you for a QNX target.

In this codelab you will:

1. Install QNX SDP 8.0 headlessly and activate the free licence.
2. Run qnxtest end to end and read its report.
3. Learn how the image is assembled and how the guest run is driven over
   the serial console.
4. Learn how the latency probe measures wakeup jitter with `ClockCycles()`,
   `SIGEV_PULSE`/`MsgReceive()`, and real-time thread priorities.

**Time:** ~30 minutes (most of it is the one-time SDP install).

---

## Step 0 — Prerequisites

| Requirement | Notes |
|---|---|
| Linux host (x86_64) | Ubuntu 22.04/24.04 are officially supported SDP hosts |
| QEMU | `sudo apt install qemu-system-x86` — KVM is *not* required; emulation works |
| QNX SDP 8.0 | Free via QNX Everywhere, see Step 1 |
| A myQNX account | Free; the licence is personal and non-commercial |

> **About the licence.** The QNX Everywhere licence is a free, perpetual,
> single-user non-commercial licence for SDP 8.0. You request it, accept it,
> and *deploy* it to your own account at <https://www.qnx.com/getqnx> —
> this step is personal (it is a licence agreement in your name), so it
> cannot be delegated. It takes about 10 minutes in a browser.

## Step 1 — Install QNX SDP 8.0 (headless)

QNX documents a fully command-line install, designed for build servers.
In outline (full procedure: QNX Software Center docs, *"Unattended
installation on Linux or macOS"*):

1. Log in to qnx.com once with `curl` to obtain the myQNX auth cookie
   (`~/.qnx/myqnxcookies.auth`).
2. Download the QNX Software Center installer with that cookie and run it:
   `./qnx-setup-lin.run force-override disable-auto-start agree-to-license-terms ~/qnxinstall`
3. Sync and activate your deployed licence:
   `qnxsoftwarecenter_clt -syncLicenseKeys -activateAll`
4. Install the SDP 8.0 baseline (note the unit id — it is `com.qnx.qnx800`):
   `qnxsoftwarecenter_clt -cleanInstall -destination ~/qnx800 -installBaseline com.qnx.qnx800`

You do **not** need the optional ~20 GB "Quick Start" QEMU package —
qnxtest builds its own minimal image with `mkqnximage` (≈160 MB).

Verify the toolchain:

```console
$ source ~/qnx800/qnxsdp-env.sh
$ qcc -V gcc_ntox86_64 -v        # prints the QNX compiler driver info
$ mkqnximage --help | head -3    # the image builder is on PATH
```

## Step 2 — Get qnxtest and look around

```text
qnxtest/
├── qnxtest.sh          # the one command — compile → image → boot → report
├── src/
│   ├── selftest.c      # functional self-test (runs on the target)
│   └── latprobe.c      # QNX scheduling/IPC latency probe (runs on the target)
├── image/              # prepared mkqnximage project (local/ customization)
├── runs/               # per-run evidence: serial.log + report.txt
└── README.md           # this codelab
```

## Step 3 — Run it

```console
$ cd qnxtest
$ ./qnxtest.sh
```

What happens, in order:

1. **Compile.** Both guest programs are cross-compiled with
   `qcc -V gcc_ntox86_64 -O2 -static`. Static linking is deliberate: the
   minimal `mkqnximage` system has no dynamic loader path set up for
   `/system/bin`, and static binaries run anywhere.
2. **Image.** qnxtest writes two `mkqnximage` customization snippets
   (guest binaries into the SYSTEM partition; a startup hook) and rebuilds
   the image with `mkqnximage --build=all`.
3. **Boot.** QEMU starts headless with the serial console redirected to a
   log file. Note the boot style: QEMU loads the QNX image file system
   directly (`-kernel output/ifs.bin`) with the disk image attached —
   exactly how QNX's own `runimage` script does it.
4. **Run.** At the end of guest startup, `post_startup.sh` runs
   `/system/bin/selftest` and `/system/bin/latprobe`, bracketed by
   `=== QNXTEST_RUN_START ===` / `=== QNXTEST_RUN_COMPLETE ===` markers.
   No guest networking is needed — everything flows over the serial line.
5. **Report.** The host watches the serial log for the completion marker,
   stops QEMU, parses the structured output lines, and prints the report.
   Raw evidence is kept in `runs/<timestamp>/` (`serial.log`,
   `report.txt`, `image-build.log`).

A full run takes well under a minute on an emulated target.

## Step 4 — Read the report

Real output from a run on an emulated target (QEMU TCG, no KVM):

```text
================= qnxtest report =================
Run:        2026-12-01 14:29:07 UTC
Target:     QNX 8.0.0 x86_64 — QEMU (TCG emulation, 512 MiB, no KVM)
Toolchain:  qcc (gcc_ntox86_64), mkqnximage, static guest binaries
--------------------------------------------------
Self-test:  PASS  (SELFTEST_CHECKS 6/6 passed)
  CHECK uname PASS sysname=QNX release=8.0.0 machine=x86pc
  CHECK compute PASS sum=500000500000 fib40=102334155
  CHECK crc32 PASS crc32("123456789")=0xcbf43926 expect=0xcbf43926
  CHECK memory PASS bytes=1048576 pattern=i*31+7
  CHECK monotonic_clock PASS slept_ms=51
  CHECK pthread PASS worker_result=42 expect=42
--------------------------------------------------
Latency probe: ClockCycles @ 1490526073 cycles/s
  Timer pulse wakeup (period 2000000 ns, 500 samples):
    min 0 ns   avg 4390 ns   max 552942 ns   overruns 0
  IPC pulse delivery (2000 samples):
    min 9379 ns   avg 17318 ns   max 226983 ns
--------------------------------------------------
Result:     PASS
==================================================
```

The self-test verifies OS identity (`uname` → QNX 8.0.0), deterministic
computation, CRC-32 against the standard test vector, a 1 MiB memory
pattern, monotonic-clock behaviour, and a pthread create/join round-trip.

**Reading the latency numbers honestly.** These were measured *inside an
emulated guest on a shared host without KVM*, so the maxima (worst case
≈0.55 ms) mostly reflect host scheduling of the emulator, not QNX. The
averages — ≈4.4 µs timer wakeup, ≈17 µs pulse delivery — show the shape of
the result; on real hardware the same probe reports the target's true
jitter. The probe measures with the guest's own cycle counter, so its
methodology is identical on hardware and under emulation.

## Step 5 — Use it in CI

```console
$ ./qnxtest.sh; echo "exit=$?"
exit=0
```

Exit codes: `0` = PASS, `1` = a guest test failed, `2` = host-side error
(missing SDP, missing QEMU, image build failure, boot timeout). Point
`QNX_SDP` at a non-default SDP location, or tune the run with
`QNXTEST_BOOT_TIMEOUT` / `QNXTEST_RAM` if your CI host is slower.

Replacing the guest programs with your own is the intended extension:
drop a C file in `src/`, print `CHECK …` / `*_RESULT PASS|FAIL` lines,
and add it to the compile + startup-hook lists in `qnxtest.sh`.

---

## How it works

### The image

`image/` is a standard `mkqnximage` project for `--type=qemu --arch=x86_64`.
qnxtest customizes it through the supported snippet files in
`image/local/snippets/`:

- `system_files.custom` — adds the guest binaries to the SYSTEM partition.
  Inside the guest they appear as `/system/bin/selftest` and
  `/system/bin/latprobe`. (Files placed in the system partition are *not*
  visible through the union-mounted `/bin` — use the `/system/bin` path.)
- `post_start.custom` — commands appended to `post_startup.sh`, executed
  once at the end of system startup. This is what runs the tests and
  prints the completion marker the host waits for.

`mkqnximage` only rebuilds when options change, so qnxtest passes
`--build=all` to make sure snippet changes are always picked up.

### The QNX-specific APIs in the latency probe

`src/latprobe.c` uses no POSIX timers or signals for its measurements —
it is built from the mechanisms a QNX developer actually uses:

- **`ClockCycles()`** — reads the CPU cycle counter with near-zero
  overhead; the standard way to timestamp in QNX real-time code.
- **System page cycle rate** — `SYSPAGE_ENTRY(qtime)->cycles_per_sec`
  gives the exact counter frequency the kernel calibrated, used to convert
  cycles → nanoseconds without guessing the CPU speed.
- **Channels, connections, pulses** — `ChannelCreate()` /
  `ConnectAttach()` create the endpoint; the measuring thread blocks in
  **`MsgReceive()`**. QNX pulses are the kernel's lightweight async event
  primitive — no signal handlers, no queues in user space.
- **`timer_create(CLOCK_MONOTONIC)` + `SIGEV_PULSE`** — a kernel timer
  that delivers a pulse every 2 ms. Probe A timestamps each wakeup against
  the *scheduled* grid (phase-locked to the first pulse, so timer-arming
  overhead cancels) and reports min/avg/max lateness plus overruns.
- **`MsgSendPulse()`** — Probe B has a sender thread stamp `ClockCycles()`
  into a shared variable and pulse a receiver thread blocked in
  `MsgReceive()`; the difference is pure IPC wakeup latency.
- **Real-time priorities** — `pthread_setschedparam(..., SCHED_FIFO, ...)`
  runs the receiver at priority 50 and the measurer at 40, the way a real
  control application would be structured, so the numbers reflect
  priority-ordered scheduling rather than timeshare fairness.
- **`TimerTimeout()`** — bounds every blocking receive, so a broken timer
  can never hang the test (the host also enforces an overall boot
  timeout).

### Why serial, not SSH/network?

The `mkqnximage` QEMU profile can enable networking, but bridged
networking is unavailable in many CI containers (and was unavailable in
ours). The serial console is always there, needs no guest configuration,
and doubles as a complete boot log — better evidence than an SSH session.

## Troubleshooting

| Symptom | Fix |
|---|---|
| `You don't have a valid license for this product` from `qcc` | The licence is not activated, or the CLT activated it into a different home directory. Re-run `-syncLicenseKeys -activateAll` as the same user that compiles, and check `~/.qnx/license/` exists. |
| `mkqnximage` prints "Nothing to do" after editing snippets | It caches on options, not snippet contents — rebuild with `--build=all` (qnxtest.sh already does). |
| Guest says `cannot execute - No such file or directory` for your binary | Either it is dynamically linked (relink with `-static`) or you used the `/bin/...` path — system-partition files live at `/system/bin/...`. |
| QEMU produces an empty serial log | Boot with `-kernel output/ifs.bin` (per QNX's `runimage`), not by booting the disk image directly. |
| Boot timeout in CI | Raise `QNXTEST_BOOT_TIMEOUT`; emulated boots on loaded hosts can take minutes. |

## Licence

MIT — see `LICENSE`. The guest programs and host tool are original code
written for this project.

## Hackathon notes

- **QNX version:** 8.0.0 (SDP 8.0, baseline `com.qnx.qnx800`)
- **Target:** QEMU x86_64 (`qemu-system-x86_64` 8.2, TCG emulation, 512 MiB)
- **Toolchain:** `qcc` (`gcc_ntox86_64`), `mkqnximage`, bash host tool
- **Evidence:** `runs/20261201-142828/` contains the full serial boot log
  and report of a passing end-to-end run.

# oryon-tso

**Does Qualcomm's Oryon CPU have a hidden x86-style (TSO) memory-ordering mode, like Apple Silicon does?**

x86 programs assume *Total Store Order* (TSO): stores become visible in program order. Arm is weakly ordered.
An x86→Arm translator (Rosetta, Prism, FEX, Box64) must therefore either add ordering to almost every memory
access in software, or run on hardware that can switch to TSO. Apple chose hardware: a per-thread bit in
`ACTLR_EL1` puts an M-series core into TSO mode, and Rosetta 2 turns it on.

Qualcomm has said Oryon includes *"hardware accommodations for x86's unique memory store architecture"*, without
saying what they are. This repo investigates whether that means an Apple-style mode, using only public binaries,
public sources and a small, reusable test harness.

## TL;DR

| Question | Answer so far |
|---|---|
| Does Windows enable a TSO mode on Oryon? | **No evidence of it.** Neither the kernel nor Hyper-V writes any implementation-defined register, and no `ACTLR_EL1` write in the stack sets a fixed value. |
| How does Prism get x86 ordering? | In software: public reverse engineering reports a `dmb ishld` per translated block and acquire/release loads/stores. |
| So what is the "accommodation"? | Working hypothesis: **cheap ordering instructions** (`LDAPR`/`STLR`/`DMB`), not a mode. |
| Does the silicon have a mode nobody uses? | **Open.** It needs Oryon hardware running Linux. Everything needed to test it is in [`closing-the-question/`](closing-the-question/). |

Side finding: on Apple Silicon, **Docker Desktop's "Use Rosetta" option switches every vCPU of the Linux VM into
TSO mode**, including native arm64 code that Rosetta never touches ([details](docs/docker-rosetta.md)).

## What was done

### 1. A litmus test that can tell weak from TSO ([`litmus/`](litmus/))

Classic *message passing* (MP):

```
writer:  data = 1;  flag = 1;
reader:  r0 = flag; r1 = data;
```

`r0=1, r1=0` ("forbidden") is impossible under TSO and allowed on weak Arm. The harness runs millions of
instances, pins threads to distinct cores, keeps every variable on its own cache line, and checks the generated
assembly so that no barrier sneaks into the measured window. It builds on macOS, Linux and Windows, for arm64 and x64.

Validated on an Apple M3 Pro, where both halves of the experiment are available for free:

| Build (M3 Pro, macOS) | interleaved | forbidden |
|---|---|---|
| arm64, relaxed | 11 187 | **4 968** |
| arm64, acquire/release | 7 393 | 0 |
| x86-64 under Rosetta 2 (hardware TSO) | 8 746 | 0 |

So the test detects a weak core *and* detects TSO when the hardware provides it.

### 2. Static analysis of the Windows on Arm kernel and hypervisor ([`static-analysis/`](static-analysis/), [write-up](docs/windows-static-analysis.md))

If Windows used an Oryon TSO mode, the kernel would have to flip it on every context switch between emulated and
native threads. A scanner looked for every access to implementation-defined system registers (`op0=3, CRn=11/15`)
and to `ACTLR_EL1/EL2/EL12` in `ntoskrnl.exe` (24H2, 25H2-era and 26H1 builds), `hvaa64.exe` (Hyper-V) and
`securekernel.exe`.

- **Zero accesses to implementation-defined registers** in any of them.
- `ACTLR_EL1` is only ever *saved and restored* (power management), *virtualized per vCPU* (Hyper-V), or
  *read into the registry* at boot. No code writes a fixed, non-zero value. Hyper-V never touches `ACTLR_EL2`.
- One Qualcomm-specific quirk: the kernel **skips restoring `ACTLR_EL1`** when `MIDR_EL1` is exactly
  `0x510F0010` or `0x510F0020` (variant 0, revision 0 of Qualcomm parts `0x001`/`0x002`). The 24H2 RTM kernel
  also silently swallowed `msr ACTLR_EL1, xN` on those parts. This looks like an early-silicon erratum
  workaround. It matches the MIDR exactly, so it may not apply to production chips at all.

### 3. Public sources ([references](docs/references.md))

- Prism enforces x86 ordering with barriers and acquire/release instructions (REcon 2026 reverse-engineering
  paper). Microsoft's own docs describe the per-app "multi-core" emulation setting as controlling barriers.
- FEX measured fast `LRCPC` loads on Oryon and has never claimed a TSO mode.
- No public document describes an Oryon TSO mode or bit.

### 4. Verdict so far

Windows and Prism do not use a hardware TSO mode on Oryon, and nothing in the software stack even has the hooks
to do so. The simplest explanation of Qualcomm's "accommodations" is that ordering instructions are cheap on
Oryon. **Whether the silicon has an unused mode is still open.**

## Closing the question: help wanted

If you have a **Snapdragon X** (X Elite / X Plus / X2) machine, there are three tests, in increasing order of
effort. Each one narrows the question further. Results are very welcome as GitHub issues.

| # | Test | Needs | Answers |
|---|---|---|---|
| 1 | [`windows/run.ps1`](windows/) | Snapdragon X PC with Windows, no admin | Is native code weak on Oryon? What does the boot-time `ACTLR_EL1` look like (Windows stores it in the registry)? Does the kernel's MIDR skip apply to your chip? |
| 2 | [`bench/ordering_cost`](bench/) | Any Oryon machine (Windows or Linux) | Are `LDAPR`/`STLR`/`DMB` unusually cheap compared with other cores? This would back the "cheap instructions" hypothesis. |
| 3 | [`closing-the-question/`](closing-the-question/) | Oryon laptop running Linux, root | Sweeps `ACTLR_EL1` bits on two pinned cores and reruns the litmus after each one. A bit that makes "forbidden" drop to 0 *is* the TSO mode. |

Reference numbers from an Apple M3 Pro are included for each test.

## Repository layout

```
litmus/               MP litmus harness (C++), Makefile for macOS/Linux/Windows, raw results
windows/              run.ps1: system info + registry CPU register inventory + litmus, for Windows on Arm
bench/                ordering_cost: per-instruction cost of LDAPR/STLR/LDAR/DMB vs plain LDR/STR
static-analysis/      scan_sysregs.py (PE/ARM64 system-register scanner) and its output for each binary
closing-the-question/ actlr_probe kernel module (Linux), sweep.sh, test protocol
docs/                 Windows static analysis write-up, Docker/Rosetta finding, references
```

## Quick start

```sh
# macOS (Apple Silicon): native arm64 + x86-64 under Rosetta
cd litmus && make && ./mp_arm64_relaxed 20000 2000 && ./mp_x86_64_relaxed 20000 2000

# Linux arm64: pin writer to cpu 4, reader to cpu 5
cd litmus && make && ./mp_relaxed 20000 2000 4,5

# Windows on Arm: cross-build on macOS/Linux with llvm-mingw, then run windows/run.ps1 on the device
cd litmus && make win MINGW=/path/to/llvm-mingw/bin
```

## Limits and caveats

- A litmus result of **0 forbidden** only means something if the interleaving count is high. The harness prints both.
- Static analysis shows what Windows *does*, not what the silicon *can* do.
- On Windows (and probably on Snapdragon laptops running Linux) the OS runs under a hypervisor, so `ACTLR_EL1`
  writes may be trapped or virtualized. The Linux sweep reads every value back and checks that it persisted.
- The 26H1 static-analysis findings hold for the builds listed in the write-up. Later builds may differ.
- Third-party claims in [`docs/references.md`](docs/references.md) are marked by how well they were checked.

## License

MIT (see [`LICENSE`](LICENSE)), except `closing-the-question/actlr_probe/actlr_probe.c`, which is GPL-2.0 as
required for a Linux kernel module.

# Side finding: Docker's "Use Rosetta" switches the VM's vCPUs to TSO

**On Apple Silicon, enabling *"Use Rosetta for x86_64/amd64 emulation"* in Docker Desktop makes the Linux VM's
arm64 vCPUs run with TSO ordering, including native arm64 code that Rosetta never translates.**

The behaviour is not documented anywhere we found. It is consistent with Apple's Virtualization framework turning
on the TSO bit for every guest vCPU once Rosetta-for-Linux is configured, rather than only for translated
processes.

## Setup

- Apple M3 Pro, Docker Desktop 29.4.1, VMM = Apple Virtualization framework
- Alpine 3.20 arm64, kernel 6.12.76-linuxkit, 11 vCPUs, g++
- `mp_relaxed 20000 2000 0,1` (writer on vCPU 0, reader on vCPU 1; placement on different vCPUs in 100 % of rounds)
- Assembly checked: plain `ldr`/`str` in the window, no `dmb`. `acq_rel` uses `ldar`/`stlr`.
- Guest `MIDR_EL1` = `0x610F0000` (implementer `0x61`, Apple)

## A/B/A

| Run | Docker "Use Rosetta" | relaxed interleaved | relaxed forbidden | acq_rel forbidden |
|---|---|---|---|---|
| A  | ON  | 9 818 | **0** | 0 |
| B  | OFF | 5 287 | **185** (3.5 %) | 0 |
| A' | ON  | 9 821 | **0** | 0 |

At OFF's rate, run A should have shown about 340 forbidden outcomes. It showed 0, twice. With ON, binfmt
`rosetta` is registered (`/run/rosetta/rosetta`).

An x86-64 build of the same test, translated by Rosetta-for-Linux in the same VM, also gives 0 forbidden
(6 464 interleavings). That is expected, since the whole VM is already TSO.

Raw output: [`litmus/results/`](../litmus/results/) (`linux_docker_*`).

## Why it matters

- **For this project:** it gives a reproducible TSO-on/TSO-off switch on any Apple Silicon Mac. That validates
  the Linux build of the harness end to end, including the "TSO makes forbidden disappear" half, without Oryon hardware.
- **For everyone else:** native arm64 code in Docker on a Mac with Rosetta enabled runs with stronger ordering
  than on real Arm servers. Concurrency bugs that depend on weak ordering (missing barriers or acquires) **will not
  reproduce** there, and will show up on Graviton, Ampere, Cobalt… Turn the option off to test arm64
  concurrency code.

## Caveats

- One machine, one Docker version. Not checked against Apple documentation.
- The forbidden rate in the VM with Rosetta OFF (3.5 %) is much lower than on the macOS host (about 44 % of
  interleavings), probably because of vCPU scheduling. Use enough rounds.

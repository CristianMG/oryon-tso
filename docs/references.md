# References

Status legend:
- **checked**: the page was opened and the claim confirmed during this project.
- **desk research**: found during an automated literature search; the link and the claim have **not** been
  independently verified. Open the source before citing it.

## Qualcomm / Oryon

| Claim | Source | Status |
|---|---|---|
| Qualcomm describes "hardware accommodations for x86's unique memory store architecture" (June 2024 briefing). It never says mode, bit or register. | [AnandTech deep dive (Wayback)](https://web.archive.org/web/20240613210000/https://www.anandtech.com/show/21445/qualcomm-snapdragon-x-architecture-deep-dive/2) | desk research |
| Oryon-3: fast aligned `LRCPC` loads, coherent cache lines; heavy penalty on misaligned accesses. No TSO mode claimed. | [FEX: Scourge of emulation](https://fex-emu.com/Scourge-of-emulation/), [Chips and Cheese: Oryon 3](https://chipsandcheese.com/p/qualcomms-oryon-3-reaches-the-top) | desk research |
| Forum discussion of a possible Oryon TSO mode (speculative) | [RealWorldTech thread](https://www.realworldtech.com/forum/?threadid=218321) | desk research |

## Prism (Windows x64 emulation)

| Claim | Source | Status |
|---|---|---|
| "Fast" is the default multi-core setting; the multi-core setting controls how Prism uses memory barriers | [Microsoft Learn: Adjust emulation settings on Arm](https://learn.microsoft.com/windows/arm/apps-on-arm-program-compat-troubleshooter) | checked |
| How x86/x64 emulation works on Arm | [Microsoft Learn: How emulation works on Arm](https://learn.microsoft.com/windows/arm/apps-on-arm-x86-emulation) | checked |
| Prism reverse engineering (REcon 2026): each translated block starts with `dmb ishld`; about 25–27 % of memory ops are `LDAPR`/`STLR`-class; user-mode only | [reasoningsec/prism-internals](https://github.com/reasoningsec/prism-internals), [REcon 2026 talk](https://cfp.recon.cx/recon-2026/talk/V3THYR/) | desk research |

## Apple TSO mode (reference design)

| Claim | Source | Status |
|---|---|---|
| Apple's TSO bit is `ACTLR_EL1` bit 1; Linux support proposed as `prctl(PR_SET_MEM_MODEL)` (not mainline) | [LWN: Support the TSO memory model](https://lwn.net/Articles/969484/), [patch series](https://lists.infradead.org/pipermail/linux-arm-kernel/2024-April/919152.html), [Asahi `bits/220-tso`](https://github.com/AsahiLinux/linux/tree/bits/220-tso) | desk research |
| Asahi detects TSO support through `AIDR_EL1` | [apple_cpufeature.h (Asahi)](https://github.com/AsahiLinux/linux/blob/asahi/arch/arm64/include/asm/apple_cpufeature.h) | desk research |

## Tools

| What | Source |
|---|---|
| Winbindex (ARM64 index at `m417z.com/winbindex-data-arm64`) | [winbindex.m417z.com](https://winbindex.m417z.com/) |
| llvm-mingw (Windows cross toolchain used for the `.exe` builds) | [mstorsjo/llvm-mingw](https://github.com/mstorsjo/llvm-mingw) |
| herd/diy litmus tools (alternative harness) | [diy7 / litmus7](https://diy.inria.fr/) |

## Methodology background

- The MP (message passing) litmus test distinguishes TSO from weak ordering. The SB (store buffering) test does
  **not**, because its "relaxed" outcome is allowed under TSO too.
- Alglave, Maranget et al., *Herding cats* and the Arm memory model formalisation (diy/herd tools).

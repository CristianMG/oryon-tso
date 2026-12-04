# Static analysis: ACTLR_EL1 and implementation-defined registers in Windows on Arm

Goal: if Windows enabled an Oryon TSO mode, some kernel-mode code would have to write a system register, very
likely an implementation-defined one (`op0=3, CRn=11/15`) or `ACTLR_EL1`, which is where Apple keeps its TSO bit.
Kernel code would also have to switch it on context switches between emulated (x64) and native threads.

## Binaries

| Binary | Build | Source |
|---|---|---|
| `ntoskrnl.exe` | 28000.1 (26H1) | UUP ESD |
| `ntoskrnl.exe` | 26100.1742 (24H2 RTM) | Microsoft symbol server, located via Winbindex ARM64 |
| `ntoskrnl.exe` | 26100.9974 (25H2-era) | same |
| `ntoskrnl.exe` | 28000.3231 (26H1 servicing) | same |
| `hvaa64.exe` (Hyper-V) | 26H1 | UUP ESD (`professional_en-us.esd`, image 3) |
| `securekernel.exe` (VTL1) | 26H1 | same |

Winbindex indexes ARM64 binaries at a separate base:
`https://m417z.com/winbindex-data-arm64/by_filename_compressed/ntoskrnl.exe.json.gz`.
The symbol-server key is `timestamp` + `SizeOfImage` in hex.

## Method

[`static-analysis/scan_sysregs.py`](../static-analysis/scan_sysregs.py) linearly decodes every 32-bit word in the
executable sections of a PE image and reports `MSR`/`MRS` instructions that target:

- the implementation-defined space (`op0=3`, `CRn=11` or `CRn=15`), and
- `ACTLR_EL1`, `ACTLR_EL2`, `ACTLR_EL12`, `ACTLR_EL3` (architectural encodings, implementation-defined contents).

Hits are mapped to functions via `.pdata`. A linear sweep can decode literal pools as code, so every hit was
checked by disassembling around it (`objdump -d --start-address=…`). This removed one false positive in 26100.1742.
Function names come from the kernel's exported or public symbols.

Raw scanner output: [`static-analysis/scans/`](../static-analysis/scans/).

## Findings

1. **No implementation-defined register accesses** (`CRn=11/15`) in any of the six binaries.

2. **ntoskrnl writes `ACTLR_EL1` in exactly one place, a restore.** `KeRestoreProcessorState` reloads the saved
   processor control state (SCTLR, ACTLR, CPACR, TCR, TTBRx, MAIR, VBAR…). The matching save is unconditional
   (13 call sites, all power/idle/sleep paths). It saves the registers as they are, without changing any bit.

3. **…except on two Qualcomm MIDRs.** Just before the `ACTLR_EL1` write:

   ```
   mrs  x9, MIDR_EL1
   ldr  x8, =0xFFFFFFFFAEF0FFF0     ; -0x510F0010
   add  x8, x9, x8
   tst  x8, #0xFFFFFFFFFFFFFFEF     ; ignore bit 4 only
   b.eq skip_actlr_restore
   ```

   The restore is skipped only if `MIDR_EL1` is **exactly** `0x510F0010` or `0x510F0020`: implementer `0x51`
   (Qualcomm), variant 0, revision 0, part `0x001` (`QCOM_CPU_PART_ORYON_X1` in Linux) or `0x002`. Variant and
   revision are *not* masked, so a part that reports a non-zero variant or revision takes the normal path.
   The same check is present in 26100.1742, 26100.9974 and 28000.3231.

4. **24H2 RTM had an extra Oryon shim, removed later.** In 26100.1742 the trapped-instruction emulator
   recognizes `msr ACTLR_EL1, xN` (pattern `0xd5181020`, any `Rt`). Only on the two MIDRs above, it pretends
   the instruction succeeded and advances the PC by 4. Anything else raises `STATUS_ILLEGAL_INSTRUCTION`.
   The pattern is gone from 26100.9974 and from the 28000 builds. In 26100.1742 the same MIDR constant also
   selects a different `VBAR_EL1` during CPU feature init.

   Reading of 3 + 4: early Oryon silicon (variant 0 / revision 0) treated `ACTLR_EL1` writes specially (the
   write has side effects, or traps), and Windows works around it. This looks like an erratum workaround rather
   than a mode switch: it *avoids* writing the register and never sets a bit.

5. **The second ntoskrnl read is a boot-time inventory in the registry.** One function reads about 20 CPU
   registers (`ID_AA64*`, `MIDR`, `CTR`, `SCTLR`, `ACTLR`, `TTBR0`, `MAIR`, `ZCR`, `SMFR0`…) and writes each one
   as a `REG_QWORD` under `HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\<n>`, named after its compressed
   system-register encoding (`ACTLR_EL1` → `4081`, `MIDR_EL1` → `4000`). **On any Windows on Arm PC the
   boot-time `ACTLR_EL1` is readable without tools or privileges.** [`windows/run.ps1`](../windows/run.ps1)
   prints it.

6. **Hyper-V (`hvaa64.exe`) holds the only other `ACTLR_EL1` writes, all guest virtualization.**
   4 writes + 4 reads, zero implementation-defined accesses, zero `ACTLR_EL2`/`EL12` accesses:
   - per-vCPU world-switch save/restore;
   - a register get/set hypercall path (register id `0x4081` = `ACTLR_EL1`) and a VP-init path that also programs
     `VPIDR_EL2`/`VMPIDR_EL2` (guest MIDR/MPIDR virtualization);
   - a third get/set interface pair.

7. **A per-VP flag gates hardware write-through of `ACTLR_EL1`.** If a flag byte in the VP object is set, the
   guest value is written to the real register. Otherwise it is only stored in the emulated vCPU state (and one path
   rejects non-zero values). The flag comes from the VP creation flags. Which component, if any, ever sets it
   was not traced (the root-partition side lives in `hv.dll` / `winhv.sys` / `vid.sys`).

8. **`securekernel.exe`: one `ACTLR_EL1` read** (inventory), no writes.

## What this does and does not show

- Nothing in the kernel or hypervisor sets a fixed, non-zero `ACTLR_EL1` value, writes an implementation-defined
  register, or switches anything per thread. Windows cannot be using a per-thread hardware TSO mode the way macOS
  does.
- Under VBS, the kernel runs in the root partition, above Hyper-V's virtualization. `ACTLR_EL1` writes from
  the kernel may not reach hardware (finding 7). This weakens what the registry value can tell us, but it does
  not change the conclusion that Windows never tries.
- It says nothing about whether the silicon *has* such a mode. See [`closing-the-question/`](../closing-the-question/).

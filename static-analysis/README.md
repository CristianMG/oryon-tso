# scan_sysregs.py

Linear-sweep scanner for ARM64 PE images (`ntoskrnl.exe`, `hvaa64.exe`, drivers…). It reports `MSR`/`MRS` to
implementation-defined system registers (`op0=3, CRn=11/15`) and to `ACTLR_EL1/EL2/EL12/EL3`, and maps each hit
to its function through `.pdata`.

```sh
python3 scan_sysregs.py ntoskrnl.exe [--all] [--json out.json]
#   --all   report every op0=3 system-register access, not only IMP-DEF / ACTLR
```

A linear sweep decodes data in literal pools as instructions too, so check every hit with a disassembler
(`objdump -d --start-address=ADDR-0x40 --stop-address=ADDR+0x40 image.exe`). Nonsense neighbouring
instructions mean the hit is in a pool.

`scans/` holds the output for the binaries listed in [docs/windows-static-analysis.md](../docs/windows-static-analysis.md).
Microsoft binaries are not redistributed. Get them from a Windows ARM64 image or from the Microsoft symbol server
(via [Winbindex](https://winbindex.m417z.com/)).

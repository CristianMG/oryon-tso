# Windows on Arm test (`run.ps1`)

Read-only: no admin rights, no drivers, no setting changes. It works on any Windows on Arm PC. The interesting
target is a **Snapdragon X** (Oryon) machine.

## What it does

1. **System info:** OS build, model, CPU, hypervisor and VBS state.
2. **Boot-time CPU register inventory.** At boot the kernel stores about 20 CPU system registers in
   `HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\<n>` as `REG_QWORD` values named `CP <encoding>`
   (see [docs/windows-static-analysis.md](../docs/windows-static-analysis.md), finding 5). The script dumps them
   all and highlights:
   - `4000` = `MIDR_EL1`. Is it exactly `0x510F0010` / `0x510F0020` (the kernel's special case) or not?
   - `4081` = `ACTLR_EL1`. Is any implementation-defined bit set at boot?
3. **MP litmus** with the four builds (arm64 relaxed / acq_rel, x64 relaxed / acq_rel under Prism) on several core
   pairs plus unpinned, followed by a summary table.
4. **`ordering_cost`** ([`bench/`](../bench/)), if `bin/ordering_cost_arm64.exe` is present.

## Build the binaries (on macOS or Linux)

```sh
cd ../litmus && make win MINGW=/path/to/llvm-mingw/bin
cd ../bench  && make win MINGW=/path/to/llvm-mingw/bin    # optional: ordering_cost_arm64.exe
```

They end up in `windows/bin/` with a `SHA256SUMS` file. Copy the whole `windows/` folder to the Windows machine.

## Run

```powershell
powershell -ExecutionPolicy Bypass -File .\run.ps1
# options: -Rounds 5000  -Skew 2000  -Pairs "1,2","1,5"
```

The default pairs (`1,2 1,5 5,6 5,9 9,10`, where they exist) assume clusters of 4 logical CPUs, which matches the
X Elite (3 × 4). Output: `results_<COMPUTERNAME>_<timestamp>.txt` next to the script.

## Interpreting

| Observation | Meaning |
|---|---|
| arm64 relaxed: forbidden > 0 | native code sees a weak core; no machine-wide TSO |
| arm64 relaxed: 0 with many interleavings | something enables TSO machine-wide (very interesting!) |
| arm64 acq_rel: forbidden > 0 | harness bug; stop |
| x64 (Prism): 0 | expected either way: Prism adds ordering in software |
| `ACTLR_EL1` (`CP 4081`) = 0 | firmware sets no implementation-defined bit at boot |
| `ACTLR_EL1` ≠ 0 | note the bits: candidates for the Linux sweep |

Caveat: with VBS running, Windows runs in the root partition under Hyper-V, so the registry value is what the
root partition read. It is very likely the real register, but this has not been proven.

## Optional: Prism's multi-core setting

"Fast" is the default multi-core setting ([Microsoft Learn](https://learn.microsoft.com/windows/arm/apps-on-arm-program-compat-troubleshooter)).
To compare the stricter modes, copy `bin\mp_x86_64_relaxed.exe` to `bin\mp_x86_64_relaxed_prismsetting.exe`.
Then right-click it → Properties → Compatibility → *Change emulation settings*, choose a multi-core setting and rerun
the script: it picks the copy up automatically.

## Sharing results

Please open a GitHub issue with the results file (or just the Summary table plus the `CP 4000` / `CP 4081` lines),
the device model and the Windows build.

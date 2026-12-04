# Windows on ARM test: Snapdragon X (Oryon) or any other Arm64 Windows PC.
#   1. System info (OS build, CPU, VBS/hypervisor state).
#   2. Boot-time CPU register inventory from the registry (ACTLR_EL1 = "4081", MIDR_EL1 = "4000").
#   3. MP litmus: arm64 native and x64 under Prism, relaxed and acq_rel, on several core pairs.
#
# Read-only on the system: no admin, no drivers, no settings changes.
# Usage (from the folder that holds run.ps1 and bin\):
#   powershell -ExecutionPolicy Bypass -File .\run.ps1 [-Rounds 20000] [-Skew 2000] [-Pairs "1,2","1,5"]
# Output: results_<COMPUTERNAME>_<timestamp>.txt next to this script.

param(
    [int]$Rounds = 20000,
    [int]$Skew = 2000,
    [string[]]$Pairs = @()
)

$ErrorActionPreference = 'Continue'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$out = Join-Path $here "results_$($env:COMPUTERNAME)_$stamp.txt"

function Log([string]$s = '') { $s | Tee-Object -FilePath $out -Append }

Log "# oryon-tso Windows test  $stamp"
Log "rounds=$Rounds skew=$Skew"
Log ''

# ---------- 1. system info ----------
Log '## System'
$os = Get-CimInstance Win32_OperatingSystem
$ubr = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion' -ErrorAction SilentlyContinue).UBR
Log "OS: $($os.Caption) build $($os.BuildNumber).$ubr arch=$($os.OSArchitecture)"
$cs = Get-CimInstance Win32_ComputerSystem
Log "Model: $($cs.Manufacturer) $($cs.Model)  HypervisorPresent=$($cs.HypervisorPresent)"
foreach ($c in Get-CimInstance Win32_Processor) {
    Log "CPU: $($c.Name)  cores=$($c.NumberOfCores) logical=$($c.NumberOfLogicalProcessors)"
}
try {
    $dg = Get-CimInstance -Namespace root\Microsoft\Windows\DeviceGuard -ClassName Win32_DeviceGuard -ErrorAction Stop
    # VirtualizationBasedSecurityStatus: 0=off 1=enabled-not-running 2=running
    Log "VBS status=$($dg.VirtualizationBasedSecurityStatus) services running=$($dg.SecurityServicesRunning -join ',')"
} catch { Log "VBS: unavailable ($($_.Exception.Message))" }
Log "PROCESSOR_ARCHITECTURE=$env:PROCESSOR_ARCHITECTURE  PROCESSOR_IDENTIFIER=$env:PROCESSOR_IDENTIFIER"
Log ''

# ---------- 2. registry CPU register inventory ----------
# Windows on ARM stores per-CPU sysreg snapshots as REG_QWORD named "CP xxxx"
# (xxxx = compressed sysreg encoding). 4000 = MIDR_EL1, 4081 = ACTLR_EL1.
Log '## Registry CPU register inventory (HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor)'
$root = 'HKLM:\HARDWARE\DESCRIPTION\System\CentralProcessor'
$actlr = @{}
foreach ($k in Get-ChildItem $root -ErrorAction SilentlyContinue | Sort-Object { [int]$_.PSChildName }) {
    $n = $k.PSChildName
    $props = Get-ItemProperty $k.PSPath
    $names = $k.GetValueNames()
    $cp = $names | Where-Object { $_ -match '^CP' } | Sort-Object
    $id = $props.Identifier
    Log "cpu$n  Identifier='$id'  ProcessorNameString='$($props.ProcessorNameString)'"
    foreach ($v in $cp) {
        $val = $k.GetValue($v)
        $hex = if ($val -is [long] -or $val -is [int]) { '0x{0:X16}' -f [long]$val } else { "$val" }
        $tag = ''
        if ($v -match '4000$') { $tag = '  <-- MIDR_EL1' }
        if ($v -match '4081$') { $tag = '  <-- ACTLR_EL1'; $actlr[$n] = $hex }
        Log ("  {0,-10} {1}{2}" -f $v, $hex, $tag)
    }
    if (-not $cp) { Log '  (no CP* values)' }
}
Log ''
if ($actlr.Count -gt 0) {
    Log 'ACTLR_EL1 summary:'
    foreach ($kv in $actlr.GetEnumerator() | Sort-Object { [int]$_.Key }) { Log "  cpu$($kv.Key) = $($kv.Value)" }
} else {
    Log 'ACTLR_EL1 (4081) NOT found under CentralProcessor. Searching HKLM\HARDWARE\DESCRIPTION for *4081* ...'
    Get-ChildItem 'HKLM:\HARDWARE\DESCRIPTION' -Recurse -ErrorAction SilentlyContinue | ForEach-Object {
        $key = $_
        foreach ($v in $key.GetValueNames()) {
            if ($v -match '4081') {
                $val = $key.GetValue($v)
                Log ("  {0}\{1} = 0x{2:X16}" -f $key.Name, $v, [long]$val)
            }
        }
    }
}
Log ''

# ---------- 3. MP litmus ----------
$bin = Join-Path $here 'bin'
$nproc = [Environment]::ProcessorCount
if ($Pairs.Count -eq 0) {
    # Avoid cpu0 (interrupts). Assumes clusters of 4 logical CPUs (X Elite: 3x4; X2 Elite: larger).
    $cand = @('1,2', '1,5', '5,6', '5,9', '9,10')
    $Pairs = $cand | Where-Object { ($_ -split ',' | ForEach-Object { [int]$_ } | Measure-Object -Maximum).Maximum -lt $nproc }
}
Log "## MP litmus  (logical CPUs=$nproc, pairs: $($Pairs -join ' | ') + unpinned)"
Log 'Forbidden = r0=1 r1=0. Native arm64 relaxed > 0 => hardware is weak for native code (no global TSO).'
Log ''

$exes = @('mp_arm64_relaxed', 'mp_arm64_acqrel', 'mp_x86_64_relaxed', 'mp_x86_64_acqrel')
# Optional: a copy of the x64 relaxed binary with a non-default Prism multi-core setting (see README).
if (Test-Path (Join-Path $bin 'mp_x86_64_relaxed_prismsetting.exe')) { $exes += 'mp_x86_64_relaxed_prismsetting' }

$summary = @()
foreach ($e in $exes) {
    $path = Join-Path $bin "$e.exe"
    if (-not (Test-Path $path)) { Log "MISSING $path"; continue }
    foreach ($p in ($Pairs + @('-'))) {
        Log "### $e  pin=$p"
        $sw = [Diagnostics.Stopwatch]::StartNew()
        $txt = & $path $Rounds $Skew $p 2>&1 | Out-String
        $sw.Stop()
        Log $txt.TrimEnd()
        Log ("  exit={0} time={1:N1}s" -f $LASTEXITCODE, $sw.Elapsed.TotalSeconds)
        Log ''
        $f = if ($txt -match 'r0=1 r1=0 : (\d+)') { $Matches[1] } else { '?' }
        $i = if ($txt -match 'r0=0 r1=1 : (\d+)') { $Matches[1] } else { '?' }
        $summary += [pscustomobject]@{ binary = $e; pin = $p; interleaved = $i; forbidden = $f }
    }
}

# ---------- 4. optional: ordering instruction cost ----------
$oc = Join-Path $bin 'ordering_cost_arm64.exe'
if (Test-Path $oc) {
    Log '## ordering_cost (bench/): cost of LDAPR/STLR/DMB vs LDR/STR, pinned to cpu 1'
    Log ((& $oc 50 1 2>&1 | Out-String).TrimEnd())
    Log ''
}

Log '## Summary'

Log ($summary | Format-Table -AutoSize | Out-String).TrimEnd()
Log ''
Log "Done. Send back: $out"

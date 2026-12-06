<#
.SYNOPSIS
    Reproducible native Frame.exe DX12 / DXR / 500k-ops performance benchmark harness.
.DESCRIPTION
    Runs a standardized matrix of Frame.exe scenarios (500k VisBuf, Quad-View, Ortho,
    Wireframe, DXR Path Tracing, car.hash, and Ctrl+A + Delete 500k ops), captures
    hardware/driver/power-plan metadata, writes a JSON report under tests/results/,
    and prints a side-by-side comparison table against tests/perf-baseline-rtx3060.json.
#>
[CmdletBinding()]
param(
    [string]$ExePath = "",
    [string]$BaselinePath = "",
    [string]$OutputPath = "",
    [switch]$SaveBaseline,
    [switch]$Quick
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
[System.Threading.Thread]::CurrentThread.CurrentCulture = [System.Globalization.CultureInfo]::InvariantCulture
[System.Threading.Thread]::CurrentThread.CurrentUICulture = [System.Globalization.CultureInfo]::InvariantCulture

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot  = Split-Path -Parent $scriptDir

if (-not $ExePath)      { $ExePath      = Join-Path $repoRoot "Frame.exe" }
if (-not $BaselinePath) { $BaselinePath = Join-Path $scriptDir "perf-baseline-rtx3060.json" }

if (-not (Test-Path -LiteralPath $ExePath)) {
    Write-Error "Frame.exe not found at: $ExePath"
    exit 1
}

function Get-HardwareInfo {
    $cpu = $null
    $cs  = $null
    $os  = $null
    $gpus = @()
    try { $cpu = Get-CimInstance Win32_Processor | Select-Object -First 1 } catch {}
    try { $cs  = Get-CimInstance Win32_ComputerSystem | Select-Object -First 1 } catch {}
    try { $os  = Get-CimInstance Win32_OperatingSystem | Select-Object -First 1 } catch {}
    try {
        $rawGpus = @(Get-CimInstance Win32_VideoController)
        foreach ($g in $rawGpus) {
            $gpus += [ordered]@{
                name          = [string]$g.Name
                driverVersion = [string]$g.DriverVersion
                vramGb        = if ($g.AdapterRAM) { [math]::Round([double]$g.AdapterRAM / 1GB, 2) } else { 0 }
            }
        }
    } catch {}

    $powerPlan = ""
    try { $powerPlan = (& powercfg /getactivescheme 2>$null | Out-String).Trim() } catch {}

    $gitCommit = ""
    try { $gitCommit = (& git -C $repoRoot rev-parse --short HEAD 2>$null | Out-String).Trim() } catch {}

    $exeItem = Get-Item -LiteralPath $ExePath
    $exeHash = (Get-FileHash -LiteralPath $ExePath -Algorithm SHA256).Hash.ToLowerInvariant()

    return [ordered]@{
        timestampUtc      = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
        computerName      = $env:COMPUTERNAME
        gitCommit         = $gitCommit
        exePath           = $ExePath
        exeSizeBytes      = [int64]$exeItem.Length
        exeSha256         = $exeHash
        cpuName           = if ($cpu) { ([string]$cpu.Name).Trim() } else { "Unknown" }
        cpuCores          = if ($cpu) { [int]$cpu.NumberOfCores } else { 0 }
        cpuLogical        = if ($cpu) { [int]$cpu.NumberOfLogicalProcessors } else { 0 }
        cpuMaxClockMhz    = if ($cpu) { [int]$cpu.MaxClockSpeed } else { 0 }
        ramGb             = if ($cs)  { [math]::Round([double]$cs.TotalPhysicalMemory / 1GB, 1) } else { 0 }
        osCaption         = if ($os)  { ([string]$os.Caption).Trim() } else { "Windows" }
        osBuild           = if ($os)  { ([string]$os.BuildNumber).Trim() } else { "" }
        powerPlan         = $powerPlan
        gpus              = $gpus
        dx12Adapter       = ""
    }
}

function Invoke-BenchScenario {
    param(
        [string]$Id,
        [string]$Label,
        [string[]]$CliArgs
    )

    Write-Host ("  Running {0,-22} ..." -f $Id) -NoNewline
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $prevLoc = Get-Location
    try {
        Set-Location -LiteralPath $repoRoot
        $lines = @(& $ExePath @CliArgs 2>&1 | ForEach-Object { [string]$_ })
        $exitCode = $LASTEXITCODE
    } finally {
        Set-Location -LiteralPath $prevLoc
    }
    $sw.Stop()

    $res = [ordered]@{
        id              = $Id
        label           = $Label
        args            = ($CliArgs -join " ")
        exitCode        = $exitCode
        wallTimeSec     = [math]::Round($sw.Elapsed.TotalSeconds, 3)
        dx12Adapter     = ""
        objects         = 0
        instances       = 0
        resolution      = ""
        populateMs      = $null
        blasBuildMs     = $null
        avgGpuMs        = $null
        gpuFps          = $null
        avgCpuSubmitMs  = $null
        cpuFps          = $null
        drawnInstances  = $null
        visMeshlets     = $null
        dxrInfo         = ""
        passes          = [ordered]@{}
        ops             = $null
    }

    $passIndex = @{}
    foreach ($line in $lines) {
        if ($line -match '^\[DX12\] Adapter:\s*(.+)$') {
            $res.dx12Adapter = $Matches[1].Trim()
        } elseif ($line -match '^\[Scene\] Populated \d+ objects in ([0-9.]+) ms') {
            $res.populateMs = [double]$Matches[1]
        } elseif ($line -match '^\[DXR\] Built \d+ BLAS .* in ([0-9.]+) ms') {
            $res.blasBuildMs = [double]$Matches[1]
        } elseif ($line -match 'BENCHMARK \((\d+) OBJECTS / (\d+) INSTANCES @ (\d+x\d+)\)') {
            $res.objects    = [int]$Matches[1]
            $res.instances  = [int]$Matches[2]
            $res.resolution = $Matches[3]
        } elseif ($line -match '^Avg GPU frame:\s+([0-9.]+) ms \(([0-9.]+) GPU FPS\)') {
            $res.avgGpuMs = [double]$Matches[1]
            $res.gpuFps   = [double]$Matches[2]
        } elseif ($line -match '^Avg CPU submit:\s+([0-9.]+) ms') {
            $res.avgCpuSubmitMs = [double]$Matches[1]
            $res.cpuFps = if ($res.avgCpuSubmitMs -gt 0.001) { [math]::Round(1000.0 / $res.avgCpuSubmitMs, 1) } else { 0.0 }
        } elseif ($line -match '^Drawn instances:\s+(\d+) .*VisMeshlets=(\d+)') {
            $res.drawnInstances = [int]$Matches[1]
            $res.visMeshlets    = [int]$Matches[2]
        } elseif ($line -match '^DXR PathTracer:\s*(.+)$') {
            $res.dxrInfo = $Matches[1].Trim()
        } elseif ($line -match '^OpsBenchmark:\s+SelectAll\((\d+)\)=([0-9.]+) ms \(gpuFull=(\d+), dirty=(\d+)\) \| GizmoFirst=([0-9.]+) ms \| GizmoCached=([0-9.]+) ms \| FlashFirst=([0-9.]+) ms \| FlashCached=([0-9.]+) ms \| DeleteAll=([0-9.]+) ms \(ok=(\d+), rem=(\d+)\)') {
            $res.ops = [ordered]@{
                count         = [int]$Matches[1]
                selectAllMs   = [double]$Matches[2]
                gpuFull       = [int]$Matches[3]
                dirtySlots    = [int]$Matches[4]
                gizmoFirstMs  = [double]$Matches[5]
                gizmoCachedMs = [double]$Matches[6]
                flashFirstMs  = [double]$Matches[7]
                flashCachedMs = [double]$Matches[8]
                deleteAllMs   = [double]$Matches[9]
                ok            = [int]$Matches[10]
                remaining     = [int]$Matches[11]
            }
        } elseif ($line -match '^  ([A-Za-z0-9_]+)\s+([0-9.]+) ms$') {
            $pName = $Matches[1]
            $pMs   = [double]$Matches[2]
            if ($passIndex.ContainsKey($pName)) {
                $passIndex[$pName] = [int]$passIndex[$pName] + 1
                $res.passes["${pName}_$($passIndex[$pName])"] = $pMs
            } else {
                $passIndex[$pName] = 1
                $res.passes[$pName] = $pMs
            }
        }
    }

    if ($exitCode -ne 0 -or $null -eq $res.avgGpuMs) {
        Write-Host (" FAILED (exit={0})" -f $exitCode) -ForegroundColor Red
    } else {
        Write-Host (" GPU {0,6:F3} ms ({1,6:F1} FPS) | CPU {2,6:F3} ms" -f $res.avgGpuMs, $res.gpuFps, $res.avgCpuSubmitMs)
    }
    return $res
}

$f120 = if ($Quick) { 45 } else { 120 }
$f90  = if ($Quick) { 35 } else { 90 }
$f60  = if ($Quick) { 25 } else { 60 }
$f45  = if ($Quick) { 20 } else { 45 }

$scenarios = @(
    @{ id = "500k_default_orbit";   label = "500k Default Orbit";       cliArgs = @("--benchmark", "--frames=$f120") }
    @{ id = "500k_static_cam";      label = "500k Static Cam";          cliArgs = @("--benchmark", "--static-cam", "--frames=$f120") }
    @{ id = "500k_no_ui";           label = "500k No UI";               cliArgs = @("--benchmark", "--no-ui", "--frames=$f120") }
    @{ id = "500k_solid_lod";       label = "500k Solid + LOD";         cliArgs = @("--benchmark", "--solid", "--lod", "--frames=$f120") }
    @{ id = "500k_wireframe";       label = "500k Wireframe";           cliArgs = @("--benchmark", "--wire", "--frames=$f90") }
    @{ id = "500k_ortho_top";       label = "500k Ortho Top";           cliArgs = @("--benchmark", "--view=top", "--frames=$f90") }
    @{ id = "500k_ortho_right";     label = "500k Ortho Right";         cliArgs = @("--benchmark", "--view=right", "--frames=$f90") }
    @{ id = "500k_quad_view";       label = "500k Quad-View (4 panes)"; cliArgs = @("--benchmark", "--quad", "--frames=$f60") }
    @{ id = "500k_pathtrace";       label = "500k Path Tracing (DXR)";  cliArgs = @("--benchmark", "--render", "--frames=$f45") }
    @{ id = "10k_static_baseline";  label = "10k Static Baseline";      cliArgs = @("--benchmark", "--static-cam", "--count=10000", "--frames=$f120") }
    @{ id = "car_hash_solid";       label = "car.hash Solid+Iso";       cliArgs = @("--open=models\car.hash", "--benchmark", "--frames=$f90") }
    @{ id = "car_hash_pathtrace";   label = "car.hash Path Tracing";    cliArgs = @("--open=models\car.hash", "--benchmark", "--render", "--frames=$f45") }
    @{ id = "500k_ops_ctrl_a_del";  label = "500k Ctrl+A & Delete";     cliArgs = @("--benchmark-ops", "--static-cam", "--frames=35") }
)

$hw = Get-HardwareInfo
Write-Host ""
Write-Host "=== Frame.exe Native Performance Benchmark ==="
Write-Host ("Host:   {0} | Commit: {1} | Exe SHA256: {2}" -f $hw.computerName, $hw.gitCommit, $hw.exeSha256.Substring(0, 12))
Write-Host ("CPU:    {0} ({1}C/{2}T @ {3} MHz) | RAM: {4} GB" -f $hw.cpuName, $hw.cpuCores, $hw.cpuLogical, $hw.cpuMaxClockMhz, $hw.ramGb)
Write-Host ("Power:  {0}" -f $hw.powerPlan)
Write-Host ""

$results = @()
foreach ($sc in $scenarios) {
    $r = Invoke-BenchScenario -Id $sc.id -Label $sc.label -CliArgs $sc.cliArgs
    if (-not $hw.dx12Adapter -and $r.dx12Adapter) {
        $hw.dx12Adapter = $r.dx12Adapter
    }
    $results += $r
}

$report = [ordered]@{
    schemaVersion = 1
    hardware      = $hw
    quickMode     = [bool]$Quick
    scenarios     = $results
}

$resultsDir = Join-Path $scriptDir "results"
New-Item -ItemType Directory -Force -Path $resultsDir | Out-Null
if (-not $OutputPath) {
    $stamp = (Get-Date).ToString("yyyyMMdd-HHmmss")
    $safeHost = ($hw.computerName -replace '[^A-Za-z0-9_-]', '_')
    $OutputPath = Join-Path $resultsDir ("perf-{0}-{1}.json" -f $safeHost, $stamp)
}

$jsonText = $report | ConvertTo-Json -Depth 8
[System.IO.File]::WriteAllText($OutputPath, $jsonText, (New-Object System.Text.UTF8Encoding($false)))
Write-Host ""
Write-Host ("Saved report:   {0}" -f $OutputPath)

if ($SaveBaseline) {
    [System.IO.File]::WriteAllText($BaselinePath, $jsonText, (New-Object System.Text.UTF8Encoding($false)))
    Write-Host ("Saved baseline: {0}" -f $BaselinePath)
}

# Load baseline for side-by-side comparison
$baseById = @{}
$baseLabel = ""
if (Test-Path -LiteralPath $BaselinePath) {
    try {
        $baseObj = Get-Content -LiteralPath $BaselinePath -Raw | ConvertFrom-Json
        $baseLabel = if ($baseObj.hardware.dx12Adapter) { ($baseObj.hardware.dx12Adapter -split '\|')[0].Trim() } else { [string]$baseObj.hardware.computerName }
        foreach ($bs in $baseObj.scenarios) {
            $baseById[[string]$bs.id] = $bs
        }
    } catch {}
}

Write-Host ""
Write-Host ("=== Summary Table ({0}) ===" -f ($hw.dx12Adapter -split '\|')[0].Trim())
if ($baseLabel) {
    Write-Host ("Comparing against baseline: {0}" -f $baseLabel)
}
Write-Host ""
Write-Host "| Scenario | GPU ms | GPU FPS | CPU ms | vs Base GPU | vs Base CPU |"
Write-Host "|---|---:|---:|---:|---:|---:|"
foreach ($r in $results) {
    $gpuStr = if ($null -ne $r.avgGpuMs)       { "{0:F3}" -f $r.avgGpuMs }       else { "ERR" }
    $fpsStr = if ($null -ne $r.gpuFps)         { "{0:F1}" -f $r.gpuFps }         else { "ERR" }
    $cpuStr = if ($null -ne $r.avgCpuSubmitMs) { "{0:F3}" -f $r.avgCpuSubmitMs } else { "ERR" }
    $dGpu = "-"
    $dCpu = "-"
    if ($baseById.ContainsKey($r.id)) {
        $b = $baseById[$r.id]
        if ($null -ne $r.avgGpuMs -and $null -ne $b.avgGpuMs -and [double]$r.avgGpuMs -gt 0.001) {
            $ratioG = [double]$b.avgGpuMs / [double]$r.avgGpuMs
            $dGpu = "{0:F2}x" -f $ratioG
        }
        if ($null -ne $r.avgCpuSubmitMs -and $null -ne $b.avgCpuSubmitMs -and [double]$r.avgCpuSubmitMs -gt 0.001) {
            $ratioC = [double]$b.avgCpuSubmitMs / [double]$r.avgCpuSubmitMs
            $dCpu = "{0:F2}x" -f $ratioC
        }
    }
    Write-Host ("| {0} | {1} | {2} | {3} | {4} | {5} |" -f $r.label, $gpuStr, $fpsStr, $cpuStr, $dGpu, $dCpu)
}

$opsSc = $results | Where-Object { $_.id -eq "500k_ops_ctrl_a_del" } | Select-Object -First 1
if ($opsSc -and $opsSc.ops) {
    $o = $opsSc.ops
    Write-Host ""
    Write-Host "=== 500k Interactive Ops (Ctrl+A & Delete) ==="
    Write-Host ("Populate 500k: {0:F1} ms | BLAS build: {1:F1} ms" -f $opsSc.populateMs, $opsSc.blasBuildMs)
    Write-Host ("SelectAll({0}): {1:F3} ms (gpuFull={2}, dirty={3}) | Gizmo: {4:F3} ms -> {5:F3} ms cached | Flash: {6:F3} ms -> {7:F3} ms cached | DeleteAll: {8:F3} ms (rem={9})" -f `
        $o.count, $o.selectAllMs, $o.gpuFull, $o.dirtySlots, $o.gizmoFirstMs, $o.gizmoCachedMs, $o.flashFirstMs, $o.flashCachedMs, $o.deleteAllMs, $o.remaining)
    if ($baseById.ContainsKey("500k_ops_ctrl_a_del") -and $baseById["500k_ops_ctrl_a_del"].ops) {
        $bo = $baseById["500k_ops_ctrl_a_del"].ops
        $bp = $baseById["500k_ops_ctrl_a_del"]
        Write-Host ("vs Baseline:   Populate {0:F2}x | BLAS {1:F2}x | SelectAll {2:F2}x | DeleteAll {3:F2}x" -f `
            ([double]$bp.populateMs / [math]::Max([double]$opsSc.populateMs, 0.001)),
            ([double]$bp.blasBuildMs / [math]::Max([double]$opsSc.blasBuildMs, 0.001)),
            ([double]$bo.selectAllMs / [math]::Max([double]$o.selectAllMs, 0.001)),
            ([double]$bo.deleteAllMs / [math]::Max([double]$o.deleteAllMs, 0.001)))
    }
}

Write-Host ""
Write-Host "=== Key GPU Pass Breakdown (ms) ==="
foreach ($keyId in @("500k_default_orbit", "500k_pathtrace", "500k_wireframe", "500k_quad_view")) {
    $scRes = $results | Where-Object { $_.id -eq $keyId } | Select-Object -First 1
    if ($scRes -and $scRes.passes.Count -gt 0) {
        $pairs = @()
        foreach ($pk in $scRes.passes.Keys) {
            $val = [double]$scRes.passes[$pk]
            $bSuffix = ""
            if ($baseById.ContainsKey($keyId) -and $baseById[$keyId].passes -and ($baseById[$keyId].passes.PSObject.Properties.Name -contains $pk)) {
                $bv = [double]$baseById[$keyId].passes.$pk
                if ($val -gt 0.001) { $bSuffix = (" ({0:F2}x)" -f ($bv / $val)) }
            }
            $pairs += ("{0}={1:F3}{2}" -f $pk, $val, $bSuffix)
        }
        Write-Host ("  {0,-20}: {1}" -f $keyId, ($pairs -join ", "))
    }
}

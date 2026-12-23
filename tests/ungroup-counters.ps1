# Keep Windows counter discovery and collection out of timed API calls.
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class FrameCounters {
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool QueryProcessCycleTime(IntPtr process, out ulong cycles);
    public static ulong ReadCycles(IntPtr process) {
        ulong cycles;
        if (!QueryProcessCycleTime(process, out cycles))
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        return cycles;
    }
}
'@
$engines = [Diagnostics.PerformanceCounterCategory]::new('GPU Engine')
$memory = [Diagnostics.PerformanceCounterCategory]::new('GPU Process Memory')
function Get-FrameGpuSum($samples, $filter) {
    if ($null -eq $samples) { throw 'Missing Windows GPU performance counter' }
    $total = [long]0
    $matched = $false
    foreach ($key in $samples.Keys) {
        if ($key -match $filter) {
            $total += $samples[$key].Sample.RawValue
            $matched = $true
        }
    }
    if ($matched) { return $total }
}
while ($null -ne ($line = [Console]::ReadLine())) {
    $ids = [int[]]($line.Split(','))
    $filter = '^pid_(' + ($ids -join '|') + ')_'
    $running = $engines.ReadCategory()['running time']
    $usage = $memory.ReadCategory()
    $cpu = 0.0
    $cycles = [long]0
    $working = [long]0
    $privateBytes = [long]0
    foreach ($process in (Get-Process -Id $ids)) {
        $cpu += $process.TotalProcessorTime.TotalMilliseconds
        $cycles += [long][FrameCounters]::ReadCycles($process.Handle)
        $working += $process.WorkingSet64
        $privateBytes += $process.PrivateMemorySize64
    }
    $time = Get-FrameGpuSum $running $filter
    $vram = Get-FrameGpuSum $usage['dedicated usage'] $filter
    if ($null -eq $time -or $null -eq $vram) { throw 'Missing process GPU counters' }
    [Console]::WriteLine((@{
        cpuMs = $cpu
        cpuCycles = $cycles
        gpuEngineMs = $time / 10000.0
        workingSet = $working
        privateBytes = $privateBytes
        dedicated = $vram
        shared = Get-FrameGpuSum $usage['shared usage'] $filter
        processes = $ids.Length
    } | ConvertTo-Json -Compress))
}

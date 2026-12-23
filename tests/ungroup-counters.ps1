# Keep Windows counter discovery and collection out of timed API calls.
$ErrorActionPreference = 'Stop'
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
    $working = [long]0
    $privateBytes = [long]0
    foreach ($process in (Get-Process -Id $ids)) {
        $cpu += $process.TotalProcessorTime.TotalMilliseconds
        $working += $process.WorkingSet64
        $privateBytes += $process.PrivateMemorySize64
    }
    $time = Get-FrameGpuSum $running $filter
    $vram = Get-FrameGpuSum $usage['dedicated usage'] $filter
    if ($null -eq $time -or $null -eq $vram) { throw 'Missing process GPU counters' }
    [Console]::WriteLine((@{
        cpuMs = $cpu
        gpuEngineMs = $time / 10000.0
        workingSet = $working
        privateBytes = $privateBytes
        dedicated = $vram
        shared = Get-FrameGpuSum $usage['shared usage'] $filter
        processes = $ids.Length
    } | ConvertTo-Json -Compress))
}

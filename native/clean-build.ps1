# Drop compiler intermediates while keeping incremental configuration, test
# executables, linker evidence and the shipped editor. Run after builds finish.
[CmdletBinding(SupportsShouldProcess)]
param()
$ErrorActionPreference = 'Stop'
foreach ($folder in 'build','out') {
    $root = Join-Path $PSScriptRoot $folder
    if (!(Test-Path -LiteralPath $root -PathType Container)) { continue }
    if ((Get-Item -LiteralPath $root).Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
    foreach ($tree in Get-ChildItem -LiteralPath $root -Directory) {
        if ($tree.Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
        $log = Join-Path $tree.FullName '.ninja_log'
        if (!(Test-Path -LiteralPath $log -PathType Leaf)) { continue }
        if ((Get-Item -LiteralPath $log -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
        # Keep Ninja from writing this log during cleanup.
        try { $reader = [IO.StreamReader]::new([IO.File]::OpenRead($log)) }
        catch [IO.IOException] { Write-Warning "Skipping busy build $tree"; continue }
        try {
            $prefix = $tree.FullName + [IO.Path]::DirectorySeparatorChar
            $outputs = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
            while ($null -ne ($line = $reader.ReadLine())) {
                $name = $line.Split([char]9)[3]
                if ($name -notmatch '\.(obj|lib|o|a)$') { continue }
                $path = [IO.Path]::GetFullPath([IO.Path]::Combine($prefix, $name))
                if ($path.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) { [void]$outputs.Add($path) }
            }
            $items = Get-ChildItem -LiteralPath $tree.FullName -Recurse -Force
            if ($items | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }) { continue }
            $files = @($items | Where-Object { !$_.PSIsContainer -and $outputs.Contains($_.FullName) })
            if (!$files.Count) { continue }
            $mb = [math]::Round(($files | Measure-Object Length -Sum).Sum / 1MB)
            if ($PSCmdlet.ShouldProcess($tree.FullName, "Remove $($files.Count) compiler outputs ($mb MiB)")) {
                Remove-Item -LiteralPath $files.FullName -ErrorAction Stop
                Write-Output "Removed $mb MiB from $tree"
            }
        } finally { $reader.Dispose() }
    }
}

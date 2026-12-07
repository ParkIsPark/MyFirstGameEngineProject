[CmdletBinding()]
param([switch]$MeasureOnly)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$env:VK_ADD_LAYER_PATH = (Resolve-Path 'Tools/VulkanLayers32/bin').Path
$dir = '.superpowers/sdd/2026-12-07-engine-refactor-batch14-vulkan-v2/task3-evidence'
New-Item -ItemType Directory -Path $dir -Force | Out-Null
Add-Type -AssemblyName System.Drawing
$metrics = [System.Collections.Generic.List[string]]::new()
foreach ($thread in @(0,1)) {
    foreach ($mode in @('color','depth')) {
        $gl = "$dir/gl-thread$thread-$mode.png"
        Remove-Item -LiteralPath $gl -ErrorAction SilentlyContinue
        $glLog = "$dir/gl-thread$thread-$mode.log"
        $runArgs = @('--rhi=gl','--rhi-cube-compare',"--thread=$thread", "--output=$gl")
        if ($mode -eq 'depth') { $runArgs += '--depth' }
        $oldPreference = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
        & .\bin\Test.exe @runArgs *> $glLog
        $code = $LASTEXITCODE; $ErrorActionPreference = $oldPreference
        if ($code -ne 0 -or (Get-Content -LiteralPath $glLog -Raw) -match '\[Screenshot\] failed:') { throw "GL comparison failed: $glLog" }
        foreach ($device in @('auto','AMD')) {
            $vk = "$dir/$device-thread$thread-$mode.png"
            Remove-Item -LiteralPath $vk -ErrorAction SilentlyContinue
            $vkLog = "$dir/$device-thread$thread-$mode.log"
            $runArgs = @('--rhi=vulkan','--rhi-cube-compare',"--thread=$thread", "--output=$vk")
            if ($mode -eq 'depth') { $runArgs += '--depth' }
            if ($device -eq 'AMD') { $runArgs += '--device=AMD' }
            $ErrorActionPreference = 'Continue'; & .\bin\Test.exe @runArgs *> $vkLog
            $code = $LASTEXITCODE; $ErrorActionPreference = $oldPreference
            $text = Get-Content -LiteralPath $vkLog -Raw
            if ($code -eq 0 -and $text -match '(?m)^SKIP:') { Write-Host "$device thread=$thread $mode SKIP"; continue }
            if ($code -ne 0 -or $text -match '\[Screenshot\] failed:' -or $text -notmatch 'validation layer enabled' -or $text -notmatch 'success=1 validation=0') { throw "Vulkan comparison failed: $vkLog" }
            $left = [Drawing.Bitmap]::new((Resolve-Path $gl).Path)
            $right = [Drawing.Bitmap]::new((Resolve-Path $vk).Path)
            $diff = [Drawing.Bitmap]::new($left.Width, $left.Height)
            try {
                if ($left.Width -ne $right.Width -or $left.Height -ne $right.Height) { throw 'capture sizes differ' }
                $sums = @(0L,0L,0L,0L); $changed = 0; $max = 0; $visible = 0
                for ($y = 0; $y -lt $left.Height; ++$y) {
                    for ($x = 0; $x -lt $left.Width; ++$x) {
                        $a = $left.GetPixel($x,$y); $b = $right.GetPixel($x,$y)
                        $delta = @([Math]::Abs([int]$a.R-$b.R), [Math]::Abs([int]$a.G-$b.G), [Math]::Abs([int]$a.B-$b.B), [Math]::Abs([int]$a.A-$b.A))
                        if ($a.R -or $a.G -or $a.B) { ++$visible }
                        $pixelMax = 0
                        for ($c = 0; $c -lt 4; ++$c) { $sums[$c] += $delta[$c]; $pixelMax = [Math]::Max($pixelMax, $delta[$c]); $max = [Math]::Max($max, $delta[$c]) }
                        if ($pixelMax -gt 8) { ++$changed }
                        $diff.SetPixel($x,$y,[Drawing.Color]::FromArgb(255,[Math]::Min(255,$delta[0]*16),[Math]::Min(255,$delta[1]*16),[Math]::Min(255,$delta[2]*16)))
                    }
                }
                $diff.Save((Join-Path $root "$dir/diff-$device-thread$thread-$mode.png"), [Drawing.Imaging.ImageFormat]::Png)
                $pixels = $left.Width * $left.Height; $means = @($sums | ForEach-Object { [double]$_ / $pixels }); $ratio = [double]$changed / $pixels
                $line = "$device thread=$thread $mode meanRGBA=$($means -join ',') ratio_gt8=$ratio max=$max nonblack=$visible"
                $metrics.Add($line); Write-Host $line
                if ($visible -lt 1000) { throw 'comparison scene is unexpectedly empty' }
                if (-not $MeasureOnly -and (($means | Measure-Object -Maximum).Maximum -gt 0.05 -or $ratio -gt 0.001)) { throw "comparison exceeds thresholds: $line" }
            } finally { $left.Dispose(); $right.Dispose(); $diff.Dispose() }
        }
    }
}
[IO.File]::WriteAllLines((Join-Path $root "$dir/metrics.txt"), $metrics, [Text.UTF8Encoding]::new($false))

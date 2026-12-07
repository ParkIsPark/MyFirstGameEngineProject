[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$env:VK_ADD_LAYER_PATH = (Resolve-Path 'Tools/VulkanLayers32/bin').Path
$evidence = '.superpowers/sdd/2026-12-07-engine-refactor-batch13-vulkan-v1/task3-evidence'
New-Item -ItemType Directory -Path $evidence -Force | Out-Null
Add-Type -AssemblyName System.Drawing
$negativeLog = "$evidence/validation-selftest.log"
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& .\bin\Test.exe --rhi=vulkan --vulkan-validation-selftest *> $negativeLog
$negativeCode = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
$negativeOutput = Get-Content -LiteralPath $negativeLog -Raw
if ($negativeCode -ne 0 -or $negativeOutput -notmatch 'validation layer enabled' -or
    $negativeOutput -notmatch '\[Vulkan validation selftest\] validation=([1-9][0-9]*)') {
    throw "Validation negative control failed; see $negativeLog"
}
Write-Host "validation negative control PASS (count=$($Matches[1]))"
foreach ($device in @('auto', 'AMD')) {
    foreach ($thread in @(0, 1)) {
        $stem = "$device-thread$thread"
        $png = "$evidence/$stem.png"
        $log = "$evidence/$stem.log"
        $arguments = @('--rhi=vulkan', '--vulkan-smoke', "--thread=$thread", "--vk-capture=$png")
        if ($device -eq 'AMD') { $arguments += '--device=AMD' }
        $oldPreference = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        & .\bin\Test.exe @arguments *> $log
        $code = $LASTEXITCODE
        $ErrorActionPreference = $oldPreference
        $output = Get-Content -LiteralPath $log -Raw
        if ($code -ne 0 -or $output -notmatch 'validation layer enabled' -or
            $output -notmatch 'iconified=1' -or $output -notmatch 'restored=1' -or
            $output -notmatch 'frames=120 validation=0 capture=ok') { throw "$stem failed; see $log" }
        $image = [System.Drawing.Bitmap]::new((Resolve-Path $png).Path)
        try {
            $pixel = $image.GetPixel([int]($image.Width / 2), [int]($image.Height / 2))
            if ([Math]::Abs([int]$pixel.R - 63) -gt 1 -or [Math]::Abs([int]$pixel.G - 108) -gt 1 -or [Math]::Abs([int]$pixel.B - 149) -gt 1) { throw "$stem pixel $pixel" }
            Write-Host "$stem PASS $($image.Width)x$($image.Height) center=$($pixel.R),$($pixel.G),$($pixel.B)"
        } finally { $image.Dispose() }
    }
}
& (Join-Path $PSScriptRoot 'RunRHICubeComparison.ps1')
if (!$?) { throw 'RHI cube comparison failed' }
& (Join-Path $PSScriptRoot 'RunRHIGBufferComparison.ps1')
if (!$?) { throw 'RHI G-buffer comparison failed' }

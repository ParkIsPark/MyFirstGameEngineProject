[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$evidence = '.superpowers/sdd/batch2-plan9/sequence-test'
New-Item -ItemType Directory -Force -Path $evidence | Out-Null
$old = $env:VK_ADD_LAYER_PATH
function Capture([string]$backend, [string]$scene, [int]$thread, [bool]$copy, [string]$variant) {
    $kind = if ($copy) { 'copy' } elseif ($variant) { $variant } else { 'single' }
    $dir = Join-Path $evidence "$backend-$scene-t$thread-$kind"
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $arguments = @("--rhi=$backend", '--rhi-final-compare', "--scene=$scene", "--thread=$thread", "--output-dir=$dir")
    if ($backend -eq 'vulkan') { $arguments += '--device=NVIDIA' }
    if ($copy) { $arguments += '--test-postprocess-copy' }
    if ($variant) { $arguments += "--post-variant=$variant" }
    $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    try { & .\bin\Test.exe @arguments *> "$dir/capture.log"; $code = $LASTEXITCODE }
    finally { $ErrorActionPreference = $saved }
    $log = Get-Content -LiteralPath "$dir/capture.log" -Raw
    if ($code -ne 0 -or $log -notmatch '\[RHI final comparison\] PASS' -or
        $log -notmatch 'PostProcess\.Tonemap live' -or
        $log -match '(?m)^\s*\d+\s+(Present|Composite)\s+(live|culled)' -or
        ($copy -and $log -notmatch 'PostProcess\.TestCopy live') -or
        (!$copy -and $log -match 'PostProcess\.TestCopy live')) { throw "$backend $scene $kind failed; see $dir/capture.log" }
    return (Get-FileHash "$dir/final.bin").Hash
}
try {
    $env:VK_ADD_LAYER_PATH = (Resolve-Path 'Tools/VulkanLayers32/bin').Path
    foreach ($backend in @('gl', 'vulkan')) {
        $effectLog = Join-Path $evidence "$backend-effects.log"
        $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
        try {
            & .\bin\Test.exe "--rhi=$backend" --rhi-final-compare --scene=1 --thread=1 "--output-dir=$evidence/$backend-effects" --post-variant=effects *> $effectLog
            $code = $LASTEXITCODE
        } finally { $ErrorActionPreference = $saved }
        $log = Get-Content -LiteralPath $effectLog -Raw
        if ($code -ne 0 -or $log -notmatch '\[PostProcess effects\] PASS') { throw "Effect checks failed: $effectLog" }
        $off = [regex]::Match($log,'(?s)\[Effect\] bloom-off(.*?)\[Effect PASS\] bloom-off').Groups[1].Value
        if ($off -notmatch 'PostProcess.Tonemap live' -or $off -match 'PostProcess\.(Bloom|Histogram|EyeAdaptation|FXAA)' -or
            $log -notmatch 'PostProcess.Bloom.Up2 live') { throw "Unexpected effects graph: $effectLog" }
        if ($backend -eq 'gl') {
            if ([regex]::Matches($log, 'AutoHistogram requires Vulkan').Count -ne 1 -or
                $log -match 'PostProcess\.(Histogram|EyeAdaptation)') { throw "Invalid GL AutoHistogram fallback: $effectLog" }
        } elseif ($log -notmatch 'PostProcess.Histogram live' -or $log -notmatch 'PostProcess.EyeAdaptation live' -or
                  $log -notmatch 'EyeAdaptation first=.*transient extracted' -or $log -notmatch 'PreviousExposure first=.*external') {
            throw "Missing Vulkan exposure history: $effectLog"
        }
        $bloom = [regex]::Match($log,'(?s)\[Effect\] bloom-gray-suffix(.*?)\[Effect PASS\] bloom-gray-suffix').Groups[1].Value
        if ($bloom -notmatch '(?s)Filter\.GaussianBlur\.V live.*Filter\.Points live.*Bloom\.Setup live.*Tonemap live') {
            throw "Bloom must follow the complete HDR filter chain: $effectLog"
        }
        $fxaa = [regex]::Match($log,'(?s)\[Effect\] fxaa-neighbour(.*?)\[Effect PASS\] fxaa-neighbour').Groups[1].Value
        if ($fxaa -notmatch '(?s)PostProcess.Tonemap live.*PostProcess.FXAA live.*PostProcess.Filter.GaussianBlur.H live.*PostProcess.Filter.GaussianBlur.V live') {
            throw "Unexpected FXAA order: $effectLog"
        }
        $kernelLog = Join-Path $evidence "$backend-kernels.log"
        $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
        try {
            & .\bin\Test.exe "--rhi=$backend" --rhi-final-compare --scene=1 --thread=1 "--output-dir=$evidence" --post-variant=kernels *> $kernelLog
            $code = $LASTEXITCODE
        } finally { $ErrorActionPreference = $saved }
        $log = Get-Content -LiteralPath $kernelLog -Raw
        if ($code -ne 0 -or $log -notmatch '\[PostProcess kernels\] PASS') { throw "Kernel checks failed: $kernelLog" }
        foreach ($case in @('disabled','mixed','long','prefix','EV2ThresholdBox')) {
            $dump = [regex]::Match($log,"(?s)\[Kernel\] $case(.*?)\[Kernel PASS\] $case").Groups[1].Value
            $passes = [regex]::Matches($dump,'PostProcess\.([\w.]+) (live|culled)') | ForEach-Object { $_.Groups[1].Value }
            $expected = switch ($case) {
                'mixed' { 'Filter.GaussianBlur.H Filter.GaussianBlur.V Filter.Median Tonemap Filter.BoxBlur Filter.Emboss' }
                'prefix' { 'Filter.Points Filter.GaussianBlur.H Filter.GaussianBlur.V Tonemap' }
                'EV2ThresholdBox' { 'Filter.BoxBlur Tonemap' }
                default { 'Tonemap' }
            }
            if (($passes -join ' ') -ne $expected -or $dump -match 'PostProcess\.[\w.]+ culled') { throw "Unexpected $case graph: $kernelLog" }
        }
        Write-Host "$backend filter kernels and graph order PASS"
        foreach ($scene in @('1','4a','depth')) { foreach ($thread in @(0,1)) {
            $one = Capture $backend $scene $thread $false ''
            $two = Capture $backend $scene $thread $true ''
            if ($one -ne $two) { throw "$backend $scene t$thread single/copy differs" }
            Write-Host "$backend $scene t$thread single/copy byte-identical PASS"
        } }
        $baseline = Capture $backend '1' 0 $false ''
        foreach ($variant in @('contrast','saturation','vignette','fallback-exposure')) {
            $changed = Capture $backend '1' 0 $false $variant
            if ($changed -eq $baseline) { throw "$backend $variant did not change bytes" }
            Write-Host "$backend $variant changes output PASS"
        }
        $fallback = Capture $backend '1' 0 $false 'fallback-exposure'
        $world = Capture $backend '1' 0 $false 'world-exposure'
        if ($fallback -ne $world) { throw "$backend exposure fallback differs from explicit world value" }
        Write-Host "$backend exposure fallback PASS"
    }
} finally { $env:VK_ADD_LAYER_PATH = $old }

[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$evidence = '.superpowers/sdd/batch2-plan9/sequence-test'
New-Item -ItemType Directory -Force -Path $evidence | Out-Null
$old = $env:VK_ADD_LAYER_PATH
try {
    $env:VK_ADD_LAYER_PATH = (Resolve-Path 'Tools/VulkanLayers32/bin').Path
    foreach ($backend in @('gl', 'vulkan')) {
        foreach ($copy in @($false, $true)) {
            $kind = if ($copy) { 'copy' } else { 'single' }
            $dir = Join-Path $evidence "$backend-$kind"
            New-Item -ItemType Directory -Force -Path $dir | Out-Null
            $arguments = @("--rhi=$backend", '--rhi-final-compare', '--scene=1', '--thread=0', "--output-dir=$dir")
            if ($backend -eq 'vulkan') { $arguments += '--device=NVIDIA' }
            if ($copy) { $arguments += '--test-postprocess-copy' }
            $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
            try { & .\bin\Test.exe @arguments *> "$dir/capture.log"; $code = $LASTEXITCODE }
            finally { $ErrorActionPreference = $saved }
            $log = Get-Content -LiteralPath "$dir/capture.log" -Raw
            if ($code -ne 0 -or $log -notmatch '\[RHI final comparison\] PASS' -or
                $log -notmatch 'PostProcess\.Tonemap live' -or
                ($copy -and $log -notmatch 'PostProcess\.TestCopy live') -or
                (!$copy -and $log -match 'PostProcess\.TestCopy live')) { throw "$backend $kind failed; see $dir/capture.log" }
        }
        $one = (Get-FileHash "$evidence/$backend-single/final.bin").Hash
        $two = (Get-FileHash "$evidence/$backend-copy/final.bin").Hash
        if ($one -ne $two) { throw "$backend single/copy output differs: $one vs $two" }
        Write-Host "$backend single/copy byte-identical PASS ($one)"
    }
} finally { $env:VK_ADD_LAYER_PATH = $old }

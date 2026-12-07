[CmdletBinding()]
param([string[]]$Device=@('NVIDIA','AMD'))
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$evidence='.superpowers/sdd/2026-12-08-engine-refactor-batch17-vulkan-v5/editor-resize-smoke'
New-Item -ItemType Directory -Force -Path $evidence | Out-Null
$oldLayer=$env:VK_LAYER_PATH; $oldAdd=$env:VK_ADD_LAYER_PATH
try {
    $env:VK_ADD_LAYER_PATH=(Resolve-Path 'Tools/VulkanLayers32/bin').Path; $env:VK_LAYER_PATH=$env:VK_ADD_LAYER_PATH
    foreach($gpu in $Device) {
        $out=Join-Path $evidence $gpu; New-Item -ItemType Directory -Force -Path $out | Out-Null
        Remove-Item -LiteralPath (Join-Path $out 'editor.png') -ErrorAction SilentlyContinue
        $log=Join-Path $out 'capture.log'; $saved=$ErrorActionPreference; $ErrorActionPreference='Continue'
        try { & .\bin\Test.exe --rhi=vulkan --editor-resize-smoke --thread=1 "--device=$gpu" "--output-dir=$out" "--capture=$out/editor.png" *> $log; $code=$LASTEXITCODE } finally { $ErrorActionPreference=$saved }
        $text=Get-Content -LiteralPath $log -Raw
        if($code -ne 0 -or $text -match '\[Screenshot\] failed:'){throw "editor resize failed: $log"}
        if($text -match '(?m)^SKIP:'){Write-Host "$gpu SKIP"; continue}
        if($text -notmatch 'validation layer enabled' -or $text -notmatch '\[Editor comparison\] PASS validation=0' -or
           $text -notmatch '\[Editor resize\] panel-changes=10 iconified=1 restored=1' -or
           $text -notmatch '\[Editor resize\] framebuffer=\d+x\d+->\d+x\d+ minimized-frames=[1-9]\d*' -or
           $text -notmatch '\[Editor resize\] descriptors registered=(\d+) released=\1 live=0 pending=0' -or
           $text -match '\[Renderer\]') {throw "editor resize checks failed: $log"}
        Write-Host "$gpu editor resize PASS"
    }
} finally {$env:VK_LAYER_PATH=$oldLayer; $env:VK_ADD_LAYER_PATH=$oldAdd}

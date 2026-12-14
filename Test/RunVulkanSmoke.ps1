[CmdletBinding()]
param([switch]$RecordVulkanReferences, [switch]$TessellationOnly, [switch]$GLTessellationOnly,
    [string[]]$TessellationDevices = @('NVIDIA', 'AMD'))
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$env:VK_ADD_LAYER_PATH = (Resolve-Path 'Tools/VulkanLayers32/bin').Path
function Invoke-TessellationSuite([string]$gpu) {
    $backend = if ($gpu -eq 'gl') { 'gl' } else { 'vulkan' }
    $dir = Join-Path ([IO.Path]::GetTempPath()) 'renderer-tessellation-smoke'
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    $prefix = if ($gpu -eq 'gl') { "$dir/gl-auto" } else { "$dir/vulkan-$gpu" }
    $modes = @('original','off','plane','mip','sphere','cube','chart','obj','wall','point-phong')
    if ($backend -eq 'vulkan') { $modes += 'map','sun-phong','sun-pbr','point-pbr' }
    foreach ($mode in $modes) {
        $stem = "$prefix-$mode"
        $arguments = @("--rhi=$backend")
        if ($mode -match '^(sun|point)-(phong|pbr)$') {
            $arguments += '--ray-scene-capture',"--config=sun-$($Matches[2])","--tess-$($Matches[1])","--thread=$([int]($Matches[2] -eq 'pbr'))"
        } else {
            $arguments += '--rhi-gbuffer-compare','--scene=1',"--thread=$([int]($gpu -eq 'AMD'))"
            if ($mode -ne 'original') { $arguments += "--tess-$mode" }
        }
        if ($backend -eq 'vulkan') { $arguments += "--device=$gpu" }
        $arguments += "--output-dir=$stem"
        $old = $ErrorActionPreference
        try {
            $ErrorActionPreference = 'Continue'
            & .\bin\Test.exe @arguments *> "$stem.log"
            $code = $LASTEXITCODE
        } finally { $ErrorActionPreference = $old }
        $log = Get-Content "$stem.log" -Raw
        if ($log -match '(?m)^SKIP:') {
            throw "Tessellation $gpu $mode skipped, see $stem.log"
        }
        if ($code -ne 0 -or $log -notmatch 'PASS validation=0' -or
            ($backend -eq 'vulkan' -and $log -notmatch 'validation layer enabled')) {
            throw "Tessellation $gpu $mode failed, see $stem.log"
        }
        Write-Host "Tessellation $gpu $mode PASS"
        Get-Content "$stem.log" | Where-Object { $_ -match '^\[Tessellation|dispatches=' }
    }
    $files = @(Get-ChildItem "$prefix-original" -Filter '*.bin')
    if ($files.Count -ne 9) { throw "Missing $gpu G-buffer files" }
    foreach ($file in $files) {
        if ((Get-FileHash $file.FullName).Hash -ne (Get-FileHash "$prefix-off/$($file.Name)").Hash) {
            throw "Tessellation off mismatch in $gpu $($file.Name)"
        }
    }
    Write-Host "Tessellation $gpu off 9/9 identical"
}

$previousSync = $env:VK_LAYER_VALIDATE_SYNC
try {
    $env:VK_LAYER_VALIDATE_SYNC = '1'
    Invoke-TessellationSuite 'gl'
    if (!$GLTessellationOnly) {
        foreach ($device in $TessellationDevices) { Invoke-TessellationSuite $device }
    }
} finally { $env:VK_LAYER_VALIDATE_SYNC = $previousSync }
if ($GLTessellationOnly -or $TessellationOnly) { return }

$alphaRoot = Join-Path ([IO.Path]::GetTempPath()) 'renderer-translucency-smoke'
New-Item -ItemType Directory -Force -Path $alphaRoot | Out-Null
try {
    $env:VK_LAYER_VALIDATE_SYNC = '1'
    $old = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        & .\bin\Test.exe --rhi=gl --ray-scene-capture --config=alpha-phong-off --frames=3 "--output-dir=$alphaRoot/gl" *> "$alphaRoot/gl.log"
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $old }
    $log = Get-Content "$alphaRoot/gl.log" -Raw
    if ($code -ne 0 -or $log -notmatch 'PASS validation=0' -or
        [regex]::Matches($log, 'deprecated OpenGL skips forward translucency').Count -ne 1) {
        throw "GL translucency skip failed, see $alphaRoot/gl.log"
    }
    Write-Host 'Translucency GL skip and single warning PASS'
    foreach ($gpu in @('NVIDIA','AMD')) {
        $stem = Join-Path $alphaRoot "$gpu-glass-clear"
        $old = $ErrorActionPreference
        try {
            $ErrorActionPreference = 'Continue'
            & .\bin\Test.exe --rhi=vulkan --ray-scene-capture "--device=$gpu" --config=glass-clear --frames=1 "--output-dir=$stem" *> "$stem.log"
            $code = $LASTEXITCODE
        } finally { $ErrorActionPreference = $old }
        $log = Get-Content "$stem.log" -Raw
        if ($code -ne 0 -or $log -notmatch 'validation layer enabled' -or
            $log -notmatch 'PASS validation=0' -or $log -notmatch '\[Glass\] PASS') {
            throw "Glass $gpu opacity checks failed, see $stem.log"
        }
        # SHA-256 of the pre-P6 smooth sphere, NVIDIA 320x240 RGBA8.
        if ($gpu -eq 'NVIDIA' -and (Get-FileHash "$stem/scene.bin").Hash -ne
            '15CC92D95B3B9FE2EA5E13EB337B8FAC67A330075D7933E6E41F43FC1FCD5FE5') {
            throw "Default glass changed from pre-P6 smooth rendering, see $stem"
        }
        Write-Host "Glass $gpu opacity checks PASS"
        foreach ($mode in @('alpha-phong-off','alpha-phong-on','alpha-pbr-off','alpha-pbr-on')) {
            $stem = Join-Path $alphaRoot "$gpu-$mode"
            $old = $ErrorActionPreference
            try {
                $ErrorActionPreference = 'Continue'
                & .\bin\Test.exe --rhi=vulkan --ray-scene-capture "--device=$gpu" "--config=$mode" "--output-dir=$stem" *> "$stem.log"
                $code = $LASTEXITCODE
            } finally { $ErrorActionPreference = $old }
            $log = Get-Content "$stem.log" -Raw
            if ($code -ne 0 -or $log -notmatch 'validation layer enabled' -or
                $log -notmatch 'PASS validation=0' -or $log -notmatch '\[Translucency\] PASS' -or
                $log -notmatch 'RenderTranslucency') {
                throw "Translucency $gpu $mode failed, see $stem.log"
            }
            Write-Host "Translucency $gpu $mode PASS"
        }
    }
} finally { $env:VK_LAYER_VALIDATE_SYNC = $previousSync }

$pickRoot = Join-Path ([IO.Path]::GetTempPath()) ('renderer-picking-gate-' + [Guid]::NewGuid())
$previousPickDevice = $env:V7_READBACK_DEVICE
try {
    foreach ($pickDevice in @('NVIDIA','AMD')) {
        $env:V7_READBACK_DEVICE = $pickDevice
        $pickLog = Join-Path $pickRoot $pickDevice
        & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'RunStandaloneTests.ps1') -Name VulkanRHITest -LogDirectory $pickLog
        if ($LASTEXITCODE -ne 0) { throw "Picking test failed on $pickDevice; see $pickLog" }
        $pickOutput = Get-Content -Raw -LiteralPath (Join-Path $pickLog 'VulkanRHITest.run.log')
        if ($pickOutput -match '(?m)^SKIP:' -or $pickOutput -notmatch "(?m)^\[Vulkan\] device=.*$pickDevice" -or
            $pickOutput -notmatch '(?m)^Vulkan picking grid thread=1,' -or
            $pickOutput -notmatch '(?m)^Vulkan in-flight click superseded: PASS' -or
            $pickOutput -notmatch '(?m)^GL picking renderer=NVIDIA' -or
            $pickOutput -notmatch '(?m)^GL picking grid thread=1,' -or
            $pickOutput -notmatch '(?m)^GL in-flight click superseded: PASS') {
            throw "Picking test did not complete the requested backends and device; see $pickLog"
        }
        Write-Host "Picking $pickDevice Vulkan and NVIDIA GL thread-on PASS"
    }
} finally { $env:V7_READBACK_DEVICE = $previousPickDevice }

& (Join-Path $PSScriptRoot 'RunPostProcessSequenceTest.ps1')
if (!$?) { throw 'Post-process sequence test failed' }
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
        Remove-Item -LiteralPath $png -ErrorAction SilentlyContinue
        $log = "$evidence/$stem.log"
        $arguments = @('--rhi=vulkan', '--vulkan-smoke', "--thread=$thread", "--capture=$png")
        if ($device -eq 'AMD') { $arguments += '--device=AMD' }
        $oldPreference = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        & .\bin\Test.exe @arguments *> $log
        $code = $LASTEXITCODE
        $ErrorActionPreference = $oldPreference
        $output = Get-Content -LiteralPath $log -Raw
        if ($code -eq 0 -and $output -match '(?m)^SKIP:') { Write-Host "$stem SKIP"; continue }
        if ($code -ne 0 -or $output -match '\[Screenshot\] failed:' -or $output -notmatch 'validation layer enabled' -or
            $output -notmatch 'iconified=1' -or $output -notmatch 'restored=1' -or
            $output -notmatch 'frames=120 validation=0 capture=ok') { throw "$stem failed; see $log" }
        $image = [System.Drawing.Bitmap]::new((Resolve-Path $png).Path)
        try {
            $pixel = $image.GetPixel([int]($image.Width / 2), [int]($image.Height / 2))
            if ([Math]::Abs([int]$pixel.R - 13) -gt 1 -or [Math]::Abs([int]$pixel.G - 38) -gt 1 -or [Math]::Abs([int]$pixel.B - 77) -gt 1) { throw "$stem pixel $pixel" }
            Write-Host "$stem PASS $($image.Width)x$($image.Height) center=$($pixel.R),$($pixel.G),$($pixel.B)"
        } finally { $image.Dispose() }
    }
}
& (Join-Path $PSScriptRoot 'RunRHICubeComparison.ps1')
if (!$?) { throw 'RHI cube comparison failed' }
& (Join-Path $PSScriptRoot 'RunRHIGBufferComparison.ps1')
if (!$?) { throw 'RHI G-buffer comparison failed' }

& (Join-Path $PSScriptRoot 'RunRHIFinalComparison.ps1') -RecordVulkanReferences:$RecordVulkanReferences
if (!$?) { throw 'RHI final comparison failed' }
& (Join-Path $PSScriptRoot 'RunRHIRayComparison.ps1') -RecordVulkanReferences:$RecordVulkanReferences
if (!$?) { throw 'RHI ray comparison failed' }
& (Join-Path $PSScriptRoot 'RunRayBVH.ps1')
if (!$?) { throw 'Ray BVH comparison failed' }
& (Join-Path $PSScriptRoot 'RunMaterialMapChecks.ps1')
if (!$?) { throw 'Material map checks failed' }
& (Join-Path $PSScriptRoot 'RunPBRComparison.ps1') -RecordVulkanReferences:$RecordVulkanReferences
if (!$?) { throw 'PBR comparison failed' }
$rayEvidence='.superpowers/sdd/2026-12-08-engine-refactor-batch18-vulkan-v6/ray-counters'
New-Item -ItemType Directory -Force -Path $rayEvidence | Out-Null
$oldEnables=$env:VK_LAYER_ENABLES
$oldDisables=$env:VK_LAYER_DISABLES
$oldSync=$env:VK_LAYER_VALIDATE_SYNC
try {
    $env:VK_LAYER_ENABLES=$null
    $env:VK_LAYER_DISABLES=$null
    $env:VK_LAYER_VALIDATE_SYNC='1'
    foreach($device in @('NVIDIA','AMD')) {
        $log=Join-Path $rayEvidence "$device.log"
        $saved=$ErrorActionPreference; $ErrorActionPreference='Continue'
        try { & .\bin\Test.exe --rhi=vulkan --vulkan-ray-counters "--device=$device" *> $log; $code=$LASTEXITCODE }
        finally { $ErrorActionPreference=$saved }
        $output=Get-Content -LiteralPath $log -Raw
        if($code -eq 0 -and $output -match '(?m)^SKIP:') {Write-Host "ray counters $device SKIP"; continue}
        if($code -ne 0 -or $output -notmatch 'validation layer enabled' -or
           $output -notmatch '\[Vulkan ray counters\] PASS off-frames=120 instances=100 blas=1 after-edit=2 dispatches=8 validation=0 off-dispatches=0 backend=Vulkan')
            {throw "ray counters $device failed; see $log"}
        Write-Host "ray counters $device PASS"
    }
} finally {$env:VK_LAYER_ENABLES=$oldEnables; $env:VK_LAYER_DISABLES=$oldDisables; $env:VK_LAYER_VALIDATE_SYNC=$oldSync}
$gameEvidence='.superpowers/sdd/2026-12-07-engine-refactor-batch16-vulkan-v4/game-smoke'
New-Item -ItemType Directory -Force -Path $gameEvidence | Out-Null
$world=Join-Path ([IO.Path]::GetTempPath()) ('v4-game-smoke-'+[Guid]::NewGuid()+'.world')
Copy-Item -LiteralPath 'Test/Fixtures/RenderParityScene.world' -Destination $world
try {
    foreach($device in @('NVIDIA','AMD')) { foreach($thread in @(0,1)) {
        $stem="$device-thread$thread"; $log=Join-Path $gameEvidence "$stem.log"; $png=Join-Path $gameEvidence "$stem.png"
        Remove-Item -LiteralPath $png -ErrorAction SilentlyContinue
        $arguments=@('--rhi=vulkan','--game',$world,'--vk-game-smoke',"--thread=$thread","--device=$device","--capture=$png")
        $oldPreference=$ErrorActionPreference; $ErrorActionPreference='Continue'
        try { & .\bin\Test.exe @arguments *> $log; $code=$LASTEXITCODE } finally { $ErrorActionPreference=$oldPreference }
        $output=Get-Content -LiteralPath $log -Raw
        if($output -match '(?m)^SKIP:') { Write-Host "$stem SKIP"; continue }
        if($code -ne 0 -or $output -match '\[Screenshot\] failed:' -or $output -notmatch 'validation layer enabled' -or $output -notmatch 'iconified=1' -or
            $output -notmatch 'restored=1' -or $output -notmatch '\[Vulkan game smoke\] PASS frames=120.*validation=0 capture=ok') {
            throw "game $stem failed; see $log"
        }
        Write-Host "game $stem PASS"

        $uiEvidence = '.superpowers/sdd/plan12-game-ui/game-ui-smoke'
        New-Item -ItemType Directory -Force -Path $uiEvidence | Out-Null
        $uiLog = Join-Path $uiEvidence "$stem.log"
        $uiPng = Join-Path $uiEvidence "$stem.png"
        Remove-Item -LiteralPath $uiPng -ErrorAction SilentlyContinue
        $arguments = @('--rhi=vulkan','--game',$world,'--vk-game-ui-smoke',"--thread=$thread","--device=$device","--capture=$uiPng")
        $oldPreference = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try { & .\bin\Test.exe @arguments *> $uiLog; $code = $LASTEXITCODE } finally { $ErrorActionPreference = $oldPreference }
        $output = Get-Content -LiteralPath $uiLog -Raw
        if ($code -ne 0 -or $output -notmatch 'validation layer enabled' -or
            $output -notmatch 'iconified=1' -or $output -notmatch 'restored=1' -or
            $output -notmatch '\[Vulkan game smoke\] PASS frames=120.*validation=0 capture=ok' -or
            $output -notmatch '\[Game UI\] elements=13 batches=3 drawCalls=(\d+) textures=(\d+) viewportAndClear=1' -or
            [int]$Matches[1] -gt (1 + [int]$Matches[2])) { throw "game UI $stem failed; see $uiLog" }
        $scene = [System.Drawing.Bitmap]::new((Resolve-Path $png).Path)
        $hud = [System.Drawing.Bitmap]::new((Resolve-Path $uiPng).Path)
        try {
            function Assert-HudPixel([int]$x, [int]$y, [int]$r, [int]$g, [int]$b, [int]$tolerance = 2) {
                $pixel = $hud.GetPixel($x,$y)
                if ([Math]::Abs($pixel.R-$r) -gt $tolerance -or [Math]::Abs($pixel.G-$g) -gt $tolerance -or
                    [Math]::Abs($pixel.B-$b) -gt $tolerance) { throw "game UI $stem at ($x,$y) got $pixel expected $r,$g,$b" }
            }
            Assert-HudPixel 118 68 17 30 48
            Assert-HudPixel 72 72 245 251 255 # sampled heart
            foreach ($point in @(@(24,24),@(330,86),@(400,300))) {
                $x,$y = $point
                $reference = $scene.GetPixel($x,$y)
                Assert-HudPixel $x $y $reference.R $reference.G $reference.B 6
            }
            foreach ($fraction in @(0.6,0.7)) {
                $angle = 2*[Math]::PI*$fraction
                $x = [Math]::Floor(72+31*[Math]::Sin($angle))
                $y = [Math]::Floor(72-31*[Math]::Cos($angle))
                if ($fraction -lt 0.65) { Assert-HudPixel $x $y 72 232 184 }
                else { Assert-HudPixel $x $y 46 66 86 }
            }
            $partial = $false
            foreach ($x in 48..65) {
                foreach ($y in 48..60) {
                    $d = [Math]::Sqrt(($x-71.5)*($x-71.5)+($y-71.5)*($y-71.5))
                    $p = $hud.GetPixel($x,$y)
                    if ([Math]::Abs($d-24) -lt 0.5 -and $p.G -gt 32 -and $p.G -lt 115 -and
                        $p.B -gt 48 -and $p.B -lt 105) { $partial = $true }
                }
            }
            if (!$partial) { throw "game UI $stem circle has no partial coverage" }
            $textPixels = 0
            foreach ($x in 125..225) { foreach ($y in 45..72) {
                if ($hud.GetPixel($x,$y).R -gt 220) { ++$textPixels }
            } }
            $digits = 0
            foreach ($x in 180..210) { foreach ($y in 45..72) {
                if ($hud.GetPixel($x,$y).R -gt 220) { ++$digits }
            } }
            if ($digits -lt 20) { throw "game UI $stem incremental glyphs missing" }
            if ($textPixels -lt 100) { throw "game UI $stem glyphs missing" }
            Write-Host "game UI $stem PASS validation=0 capture=$uiPng"
        } finally { $hud.Dispose(); $scene.Dispose() }
    } }
} finally { Remove-Item -LiteralPath $world -ErrorAction Stop }

& (Join-Path $PSScriptRoot 'RunRHIEditorComparison.ps1') -RecordVulkanReferences:$RecordVulkanReferences
if (!$?) { throw 'RHI editor comparison failed' }
& (Join-Path $PSScriptRoot 'RunRHIEditorResizeSmoke.ps1')
if (!$?) { throw 'RHI editor resize smoke failed' }

# Real viewport events: point inside 9px wins over the origin gizmo;
# just outside, the gizmo wins. The drag delta is checked independently.
foreach($gpu in @('NVIDIA','AMD')) {
    $dest=Join-Path ([IO.Path]::GetTempPath()) ("renderer-landscape-input-"+$gpu)
    $log="$dest.log"; $oldPreference=$ErrorActionPreference; $ErrorActionPreference='Continue'
    try { & .\bin\Test.exe --rhi=vulkan --editor-compare --landscape-input-test --thread=0 "--device=$gpu" "--output-dir=$dest" *> $log; $code=$LASTEXITCODE }
    finally { $ErrorActionPreference=$oldPreference }
    $output=Get-Content -Raw -LiteralPath $log
    if($output -match '(?m)^SKIP:') { Write-Host "Landscape viewport $gpu SKIP"; continue }
    if($code -ne 0 -or $output -notmatch '\[Landscape viewport input\] corner/gizmo/radius/drag PASS' -or
       $output -notmatch '\[Editor comparison\] PASS validation=0' -or $output -notmatch 'validation layer enabled') {
        throw "Landscape viewport $gpu failed; see $log"
    }
    Write-Host "Landscape viewport $gpu PASS"
}

$pieDir=Join-Path ([IO.Path]::GetTempPath()) 'renderer-pie-ui-smoke'
New-Item -ItemType Directory -Path $pieDir -Force | Out-Null
$pieLog=Join-Path $pieDir 'pie.log'
$oldPreference=$ErrorActionPreference; $ErrorActionPreference='Continue'
try { & .\bin\Test.exe --rhi=vulkan --vk-editor-pie-ui-smoke "--capture=$pieDir/pie.png" *> $pieLog; $code=$LASTEXITCODE }
finally { $ErrorActionPreference=$oldPreference }
$output=Get-Content -Raw -LiteralPath $pieLog
if($code -ne 0 -or $output -notmatch '\[PIE UI smoke\] filtered click resize stop PASS validation=0') { throw "PIE UI smoke failed; see $pieLog" }
Write-Host "PIE UI smoke PASS validation=0 capture=$pieDir/pie.png"

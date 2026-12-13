param([string[]]$Devices=@('NVIDIA','AMD'), [switch]$ReferencesOnly)
$ErrorActionPreference='Stop'
$dir=Join-Path ([IO.Path]::GetTempPath()) 'renderer-ray-bvh'
Write-Host "BVH capture directory $dir"
function Capture-BVH($gpu, $name, $options) {
    $dst="$dir/t2-$gpu-$name"
    New-Item -Type Directory -Force -Path $dst | Out-Null
    $saved=$ErrorActionPreference
    try {
        $ErrorActionPreference='Continue'
        & .\bin\Test.exe --rhi=vulkan --ray-scene-capture "--device=$gpu" "--output-dir=$dst" @options *> "$dst/run.log"
        $code=$LASTEXITCODE
    } finally { $ErrorActionPreference=$saved }
    $log=Get-Content "$dst/run.log" -Raw
    if ($code -or $log -notmatch 'validation layer enabled' -or $log -notmatch '\[Ray capture\] PASS validation=0\b' -or $log -notmatch "device=.*$gpu") {
        throw "BVH capture failed ($code) at $dst/run.log"
    }
    Write-Host "$gpu $name" (($log -split "`n" | Where-Object {$_ -match '^\[(Ray (BVH|timing|shadow|relief|contact)|Tessellation crease)\]'}) -join ' ')
    return (Get-FileHash "$dst/scene.bin").Hash
}
Push-Location (Split-Path $PSScriptRoot)
$layer=$env:VK_LAYER_PATH
$add=$env:VK_ADD_LAYER_PATH
$sync=$env:VK_LAYER_VALIDATE_SYNC
try {
    $env:VK_LAYER_PATH=(Resolve-Path Tools/VulkanLayers32/bin).Path
    $env:VK_ADD_LAYER_PATH=$env:VK_LAYER_PATH
    $env:VK_LAYER_VALIDATE_SYNC='1'
    foreach ($gpu in $Devices) {
        foreach ($t in 0,1) {
            foreach ($variant in 'deterministic','stochastic') {
                foreach ($hdr in 0,1) {
                    $name="$variant-t$t-h$hdr"
                    $options=@("--config=$variant","--hdr=$hdr","--thread=$t")
                    if ($variant -eq 'deterministic') { $options+='--shadow-softness=0' }
                    else { $options+='--frames=4' }
                    $sah=Capture-BVH $gpu $name $options
                    $ref=".superpowers/baseline-p0b/ray/vk-$gpu-$name/scene.bin"
                    $changed=(Get-FileHash -LiteralPath $ref -ErrorAction Stop).Hash -ne $sah
                    if ($changed -or $name -like 'deterministic-*-h0') {
                        $brute=Capture-BVH $gpu "$name-brute" ($options+'--ray-brute')
                        if ($sah -ne $brute) { throw "SAH and brute force differ on $gpu $name" }
                    }
                    if ($changed) { throw "Reference differs on $gpu $name" }
                }
            }
        }
        if ($ReferencesOnly) { continue }
        foreach ($light in 'sun','point') {
            foreach ($model in 'phong','pbr') {
                $options=@("--config=sun-$model","--tess-$light",'--bvh-shadow')
                $null=Capture-BVH $gpu "$light-$model" $options
                $null=Capture-BVH $gpu "$light-$model-default" ($options+'--bvh-default')
                $null=Capture-BVH $gpu "$light-$model-control" ($options+'--ray-no-bake')
            }
        }
        $scene=@('--config=sun-pbr','--tess-sun')
        foreach ($case in 'cap','stress','mirror') {
            $null=Capture-BVH $gpu $case ($scene+"--bvh-$case")
        }
        $null=Capture-BVH $gpu 'moving' ($scene+@('--bvh-moving','--frames=100'))
    }
} finally {
    $env:VK_LAYER_PATH=$layer
    $env:VK_ADD_LAYER_PATH=$add
    $env:VK_LAYER_VALIDATE_SYNC=$sync
    Pop-Location
}

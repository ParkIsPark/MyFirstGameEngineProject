param([string[]]$Devices=@('NVIDIA','AMD'), [switch]$ReferencesOnly)
$ErrorActionPreference='Stop'
$dir=Join-Path ([IO.Path]::GetTempPath()) 'renderer-ray-bvh'
Write-Host "BVH capture directory $dir"
# SHA-256 of scene.bin. P7 changes stochastic GI only. Preserve the original
# isolated shadow/reflection hashes and the combined deterministic fixtures.
$rayHashes = @{
    'NVIDIA-shadow'     = '249307DF7515BC2C3459AFB2BA856030B3ACA912F4D1DFE5AC609F3C8EDD8652'
    'NVIDIA-reflection' = 'BFBA60ED416C2078F9A8D7F96500C186076A50533DE72AB056EDD7A903585B27'
    'AMD-shadow'        = '4A5E34BC74B3E406F2D68DC09C458FAD92FF0B38C70247009D1315A5D588A6B4'
    'AMD-reflection'    = 'DE21041661E7E5483253C365CCA3DB2522A162D604D2F5395D60846B5ED56640'
    'NVIDIA-gi-0'       = '6E9FD8B6EC91DF88D8850C7AB4E4397E39072C619693BADB8246DC4AFD10D457'
    'NVIDIA-gi-1'       = '859B216EB530B4912492903E740E26C1AB8BC1FD3A949229C60F46725E88A5A6'
    'AMD-gi-0'          = '6761187206D7EE82E95C0EBA19BA5480778545F22AF15CDE0BE3F0074842553A'
    'AMD-gi-1'          = 'D3F10357D52B869FC6AB1CFE074192C6450DA8A9BAD1C2E9362C4D8161201F05'
}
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
    if ($name -eq 'cornell' -and ($log -notmatch '\[Cornell\] PASS' -or $log -notmatch '\[Ray history\] PASS' -or
        $log -notmatch 'shadow motion mixed=' -or $log -notmatch 'NaN/Inf recovered' -or $log -notmatch 'mirror strafe fresh match')) {
        throw "GI history checks missing: $dst/run.log"
    }
    Write-Host "$gpu $name" (($log -split "`n" | Where-Object {$_ -match '^\[(Cornell|Ray (history|BVH|timing|shadow|relief|contact)|Tessellation crease)\]'}) -join ' ')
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
    if (!$ReferencesOnly) {
        $glDir = "$dir/p7-gl43"
        New-Item -Type Directory -Force -Path $glDir | Out-Null
        $saved=$ErrorActionPreference
        try {
            $ErrorActionPreference='Continue'
            & .\bin\Test.exe --rhi=gl --ray-scene-capture --config=cornell "--output-dir=$glDir" *> "$glDir/run.log"
            $code=$LASTEXITCODE
        } finally { $ErrorActionPreference=$saved }
        $glLog=Get-Content "$glDir/run.log" -Raw
        if ($code -or $glLog -notmatch '\[Cornell\] PASS' -or $glLog -notmatch 'shadow motion mixed=' -or
            $glLog -notmatch 'NaN/Inf recovered' -or $glLog -notmatch '\[Ray capture\] PASS') {
            throw "OpenGL compute GI checks failed: $glDir/run.log"
        }
        Write-Host 'GL 4.3 GI feedback and shadow reprojection PASS'
    }
    foreach ($gpu in $Devices) {
        foreach ($effect in 'shadow','reflection') {
            $hash = Capture-BVH $gpu $effect @('--config=deterministic','--shadow-softness=0',"--effect=$effect")
            if ($hash -ne $rayHashes["$gpu-$effect"]) { throw "$gpu $effect reference differs" }
        }
        foreach ($t in 0,1) {
            foreach ($variant in 'deterministic','stochastic') {
                foreach ($hdr in 0,1) {
                    $name="$variant-t$t-h$hdr"
                    $options=@("--config=$variant","--hdr=$hdr","--thread=$t")
                    if ($variant -eq 'deterministic') { $options+='--shadow-softness=0' }
                    else { $options+='--frames=4' }
                    $sah=Capture-BVH $gpu $name $options
                    $ref=".superpowers/baseline-p0b/ray/vk-$gpu-$name/scene.bin"
                    $expected = if ($variant -eq 'stochastic') { $rayHashes["$gpu-gi-$hdr"] }
                                else { (Get-FileHash -LiteralPath $ref -ErrorAction Stop).Hash }
                    $changed = $expected -ne $sah
                    if ($changed -or $name -like 'deterministic-*-h0') {
                        $brute=Capture-BVH $gpu "$name-brute" ($options+'--ray-brute')
                        if ($sah -ne $brute) { throw "SAH and brute force differ on $gpu $name" }
                    }
                    if ($changed) { throw "Reference differs on $gpu $name" }
                }
            }
        }
        if ($ReferencesOnly) { continue }
        $null=Capture-BVH $gpu 'cornell' @('--config=cornell')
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

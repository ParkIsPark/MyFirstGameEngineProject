param()
$ErrorActionPreference = 'Stop'
function Find-CMake {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $found = @(& $vswhere -products '*' -find 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' | Where-Object { $_ }) | Select-Object -First 1
        if ($found -and (Test-Path -LiteralPath $found)) { return $found }
    }
    $command = Get-Command cmake.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($command) { return $command.Source }
    throw 'CMake not found on PATH or in a Visual Studio installation.'
}
$tag = 'vulkan-sdk-1.4.363.0'
$sourceUrl = 'https://github.com/KhronosGroup/Vulkan-ValidationLayers.git'
$toolsRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../Tools'))
$realInstall = Join-Path $toolsRoot 'VulkanLayers32'
New-Item -ItemType Directory -Force -Path $toolsRoot | Out-Null
if ((Get-PSDrive -Name V -ErrorAction SilentlyContinue) -or [IO.Directory]::Exists('V:\')) { throw 'Drive V: is in use; free it before running this build.' }
& subst.exe V: $toolsRoot
if ($LASTEXITCODE -ne 0) { throw 'Could not map V: to Tools for short Win32 build paths.' }
try {
New-PSDrive -Name V -PSProvider FileSystem -Root 'V:\' -Scope Script | Out-Null
$work = 'V:/v13-layer-build'
$install = 'V:/VulkanLayers32'
$source = Join-Path $work 'downloads/Vulkan-ValidationLayers'
$deps = Join-Path $work 'downloads/dependencies'
$config = Join-Path $work 'config'
$build = Join-Path $work 'build'
$vsCmake = Find-CMake
$env:PATH = (Split-Path $vsCmake) + ';' + $env:PATH
$env:VULKAN_SDK = ''
New-Item -ItemType Directory -Force -Path (Split-Path $source), $deps, $config, $build, $install | Out-Null
if (-not (Test-Path -LiteralPath $source)) {
    & git clone --depth 1 --branch $tag $sourceUrl $source
    if ($LASTEXITCODE -ne 0) { throw 'ValidationLayers clone failed' }
}
$origin = (& git -C $source remote get-url origin).Trim()
$head = (& git -C $source rev-parse HEAD).Trim()
$tagHead = (& git -C $source rev-parse "$tag^{commit}").Trim()
if ($origin -ne $sourceUrl -or $head -ne $tagHead) { throw 'Existing source is not the requested official tag' }
if (@(& git -C $source status --porcelain).Count -ne 0) { throw 'ValidationLayers source has local changes' }

# 32-bit ValidationLayers does not use mimalloc. Filter out non-Khronos
# repositories, and skip upstream test-only dependencies; never modify the clone.
$known = Get-Content -Raw -Encoding UTF8 (Join-Path $source 'scripts/known_good.json') | ConvertFrom-Json
$known.repos = @($known.repos | Where-Object { $_.url -like 'https://github.com/KhronosGroup/*' })
[IO.File]::WriteAllText((Join-Path $config 'known_good.json'), ($known | ConvertTo-Json -Depth 100), (New-Object System.Text.UTF8Encoding($false)))
& py -3 (Join-Path $source 'scripts/update_deps.py') --known_good_dir $config --dir $deps --generator 'Visual Studio 17 2022' --arch win32 --config release --optional tests --skip-existing-install
if ($LASTEXITCODE -ne 0) { throw 'Official dependency update failed' }
& $vsCmake -S $source -B $build -G 'Visual Studio 17 2022' -A Win32 -C (Join-Path $deps 'helper.cmake') '-DUPDATE_DEPS=OFF' '-DBUILD_TESTS=OFF'
if ($LASTEXITCODE -ne 0) { throw 'ValidationLayers configure failed' }
# The 32-bit MSVC LTCG path fails with C1001 for this layer; compile Release
# without whole-program optimization while retaining the normal /O2 flags.
& $vsCmake --build $build --config Release --parallel 4 -- '/p:WholeProgramOptimization=false'
if ($LASTEXITCODE -ne 0) { throw 'ValidationLayers build failed' }
& $vsCmake --install $build --config Release --prefix $install
if ($LASTEXITCODE -ne 0) { throw 'ValidationLayers install failed' }
$layerDir = Join-Path $install 'bin'
foreach ($file in @('VkLayer_khronos_validation.dll', 'VkLayer_khronos_validation.json')) {
    if (-not (Test-Path -LiteralPath (Join-Path $layerDir $file))) { throw "Missing installed file $file" }
}
Write-Host "VK_ADD_LAYER_PATH=$(Join-Path $realInstall 'bin')"
} finally {
    Remove-PSDrive -Name V -Scope Script -ErrorAction SilentlyContinue
    & subst.exe V: /D
}

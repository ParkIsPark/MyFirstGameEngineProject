[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$work = Join-Path ([IO.Path]::GetTempPath()) ('editor-recovery-' + [guid]::NewGuid())
$project = Join-Path $work 'RecoveryGate'
$msbuild = 'C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe'
$vc = 'C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat'
New-Item -ItemType Directory -Path $work | Out-Null
try {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Scripts/GenerateProject.ps1') -Parent $work -Name RecoveryGate
    if ($LASTEXITCODE) { throw 'Project generation failed' }
    $actorHeader = Join-Path $project 'Source/SampleRotator.h'
    $actorSource = Join-Path $project 'Source/SampleRotator.cpp'
    $subsystemHeader = Join-Path $project 'Source/ScoreSubsystem.h'
    $moduleSource = Join-Path $project 'Source/GameModule.cpp'
    $text = [IO.File]::ReadAllText($actorHeader).Replace('void Tick(float dt) override;', 'void Tick(float dt) override; void EndPlay() override;')
    [IO.File]::WriteAllText($actorHeader, $text)
    $text = [IO.File]::ReadAllText($actorSource).Replace('    SetMesh(m);', '    SetRootComponent(m); SetMesh(m);') + "`n#include <cstdio>`nvoid ARotatingCube::EndPlay() { auto* s = GetWorld()->GetSubsystem<UScoreSubsystem>(); std::puts(s ? `"[Fixture] EndPlay subsystem alive`" : `"[Fixture] EndPlay subsystem missing`"); }`n"
    [IO.File]::WriteAllText($actorSource, $text)
    $text = [IO.File]::ReadAllText($subsystemHeader).Replace('void Tick(float dt) override;', 'bool ShouldCreateSubsystem(EWorldKind) const override { return true; } void Tick(float dt) override;')
    [IO.File]::WriteAllText($subsystemHeader, $text)
    $startupGuard = 'static int starts = 0; char flag[8] = {}; size_t len = 0; getenv_s(&len, flag, sizeof(flag), "RECOVERY_TEST_FAIL_RESTART"); if (len && ++starts == 2) throw std::runtime_error("previous module restart fixture");'
    $text = [IO.File]::ReadAllText($moduleSource).Replace('#include "SampleRotator.h"', "#include <cstdio>`n#include <cstdlib>`n#include <stdexcept>`n#include <memory>`n#include `"../UI/FWidgetApplication.h`"`n#include `"../UI/UButton.h`"`n#include `"SampleRotator.h`"`nstatic bool fixtureAlive = false; class UPreviousWidget : public UButton { public: ~UPreviousWidget() override { std::puts(fixtureAlive ? `"[Fixture] previous widget destroyed before shutdown`" : `"[Fixture] previous widget destroyed after shutdown`"); } };`n").Replace('    void Startup(FModuleRegistrar& registrar) override {', '    void Shutdown() override { fixtureAlive = false; std::puts("[Fixture] module shutdown"); }' + "`n" + '    void Startup(FModuleRegistrar& registrar) override { fixtureAlive = true; if (auto* viewport = registrar.EditorViewport()) viewport->AddToViewport(std::make_shared<UPreviousWidget>()); ' + $startupGuard)
    [IO.File]::WriteAllText($moduleSource, $text)
    $env:_CL_ = '/FS'
    & $msbuild (Join-Path $project 'RecoveryGate.sln') /m:1 /nr:false /p:Configuration=Editor /p:Platform=Win32 /v:quiet
    if ($LASTEXITCODE) { throw 'Editor build failed' }
    $includes = @((Join-Path $root 'include'), (Join-Path $root 'ThirdParty/Lua/5.4.9/src')) + @((Get-ChildItem (Join-Path $root 'Engine') -Directory -Recurse).FullName)
    $flags = ($includes | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
    foreach ($name in @('MissingEntry', 'ThrowStartup', 'ThrowRegistration', 'ThrowRestore', 'ThrowProxy')) {
        $source = Join-Path $root "Test/GameModuleHostFixtures/$name.cpp"
        $output = Join-Path $project "bin/$name.dll"
        $object = Join-Path $work "$name.obj"
        $command = "call `"$vc`" -arch=x86 >nul && cl /nologo /utf-8 /std:c++17 /EHsc /MDd /DENGINE_DLL_IMPORT /LD $flags `"$source`" /Fo:`"$object`" /Fe:`"$output`" `"$project\bin\EngineDll.lib`""
        & cmd.exe /d /c $command
        if ($LASTEXITCODE) { throw "Fixture $name build failed" }
    }
    $invalid = Join-Path $project 'bin/Invalid.dll'
    [IO.File]::WriteAllText($invalid, 'not a DLL')
    $env:VK_ADD_LAYER_PATH = (Resolve-Path (Join-Path $root 'Tools/VulkanLayers32/bin')).Path
    $env:VK_LAYER_VALIDATE_SYNC = '1'
    $out = Join-Path $work 'editor.out.log'; $err = Join-Path $work 'editor.err.log'
    $arguments = @('--rhi=vulkan', '--frames=90', '--auto-add-game=RotatingCube', "--auto-invalid-dll=$invalid", "--auto-missing-entry=$project/bin/MissingEntry.dll", "--auto-throw-startup=$project/bin/ThrowStartup.dll", "--auto-throw-registration=$project/bin/ThrowRegistration.dll")
    $process = Start-Process -FilePath (Join-Path $project 'bin/RecoveryGate-Editor.exe') -ArgumentList $arguments -WorkingDirectory $project -WindowStyle Hidden -RedirectStandardOutput $out -RedirectStandardError $err -PassThru
    $null = $process.Handle
    if (-not $process.WaitForExit(120000)) { $process.Kill(); $process.WaitForExit(); throw 'Editor recovery test timed out' }
    $body = (Get-Content -Raw -LiteralPath $out) + (Get-Content -Raw -LiteralPath $err)
    if ($process.ExitCode -ne 0 -or $body -notmatch '\[GameModule\] transaction failures PASS' -or
        [regex]::Matches($body, '(?m)^\[GameModule\] transaction .+ PASS\s*$').Count -ne 5 -or
        $body -notmatch '\[Fixture\] candidate widget destroyed before shutdown' -or $body -match 'widget destroyed after shutdown' -or
        $body -match 'EndPlay subsystem missing' -or
        $body.IndexOf('[Fixture] EndPlay subsystem alive') -lt 0 -or
        $body.IndexOf('[Fixture] module shutdown') -lt $body.IndexOf('[Fixture] EndPlay subsystem alive')) {
        Write-Host $body
        throw "Editor recovery test failed; exit $($process.ExitCode)"
    }
    Write-Host 'Editor module recovery: four failure modes preserve module, snapshot, selection and HUD configuration; EndPlay precedes module shutdown PASS'
    $restoreOut = Join-Path $work 'restore.out.log'; $restoreErr = Join-Path $work 'restore.err.log'
    $restoreArgs = @('--rhi=vulkan', '--frames=90', '--auto-add-game=RotatingCube', "--auto-throw-restore=$project/bin/ThrowRestore.dll")
    $restore = Start-Process -FilePath (Join-Path $project 'bin/RecoveryGate-Editor.exe') -ArgumentList $restoreArgs -WorkingDirectory $project -WindowStyle Hidden -RedirectStandardOutput $restoreOut -RedirectStandardError $restoreErr -PassThru
    $null = $restore.Handle
    if (-not $restore.WaitForExit(120000)) { $restore.Kill(); $restore.WaitForExit(); throw 'Editor restore exception test timed out' }
    $restoreBody = (Get-Content -Raw -LiteralPath $restoreOut) + (Get-Content -Raw -LiteralPath $restoreErr)
    if ($restore.ExitCode -ne 0 -or $restoreBody -notmatch '\[GameModule\] DLL exception restoration PASS' -or $restoreBody -notmatch '\[GameModule\] rollback viewport roots PASS' -or $restoreBody -notmatch '\[GameModule\] successful reload viewport roots PASS' -or $restoreBody -notmatch 'restore widget destroyed before shutdown' -or $restoreBody -match 'widget destroyed after shutdown') {
        Write-Host $restoreBody
        throw "Editor restore exception test failed; exit $($restore.ExitCode)"
    }
    Write-Host 'Editor module recovery: throwing world restore preserves snapshot, selection and HUD configuration PASS'
    $proxyOut = Join-Path $work 'proxy.out.log'; $proxyErr = Join-Path $work 'proxy.err.log'
    $proxyArgs = @('--rhi=vulkan', '--frames=90', '--auto-add-game=RotatingCube', "--auto-throw-restore=$project/bin/ThrowProxy.dll")
    $proxy = Start-Process -FilePath (Join-Path $project 'bin/RecoveryGate-Editor.exe') -ArgumentList $proxyArgs -WorkingDirectory $project -WindowStyle Hidden -RedirectStandardOutput $proxyOut -RedirectStandardError $proxyErr -PassThru
    $null=$proxy.Handle
    if(-not $proxy.WaitForExit(120000)) { $proxy.Kill(); $proxy.WaitForExit(); throw 'Editor proxy recovery test timed out' }
    $proxyBody=(Get-Content -Raw -LiteralPath $proxyOut)+(Get-Content -Raw -LiteralPath $proxyErr)
    if($proxy.ExitCode -ne 0 -or $proxyBody -notmatch 'DLL proxy fixture' -or $proxyBody -notmatch '\[GameModule\] DLL exception restoration PASS' -or $proxyBody -notmatch '\[GameModule\] rollback viewport roots PASS') { Write-Host $proxyBody; throw "Editor proxy recovery failed; exit $($proxy.ExitCode)" }
    Write-Host 'Editor module recovery: throwing scene proxy rolls back safely PASS'
    $inactiveOut = Join-Path $work 'inactive.out.log'; $inactiveErr = Join-Path $work 'inactive.err.log'
    $inactiveArgs = @('--rhi=vulkan', '--frames=90', '--auto-add-game=RotatingCube', '--auto-rollback-failure', "--auto-throw-startup=$project/bin/ThrowStartup.dll")
    $oldFlag = $env:RECOVERY_TEST_FAIL_RESTART
    try {
        $env:RECOVERY_TEST_FAIL_RESTART = '1'
        $inactive = Start-Process -FilePath (Join-Path $project 'bin/RecoveryGate-Editor.exe') -ArgumentList $inactiveArgs -WorkingDirectory $project -WindowStyle Hidden -RedirectStandardOutput $inactiveOut -RedirectStandardError $inactiveErr -PassThru
        $null = $inactive.Handle
        if (-not $inactive.WaitForExit(120000)) { $inactive.Kill(); $inactive.WaitForExit(); throw 'Inactive module test timed out' }
    } finally { $env:RECOVERY_TEST_FAIL_RESTART = $oldFlag }
    $inactiveBody = (Get-Content -Raw -LiteralPath $inactiveOut) + (Get-Content -Raw -LiteralPath $inactiveErr)
    if ($inactive.ExitCode -ne 0 -or $inactiveBody -notmatch '\[GameModule\] inactive recovery PASS' -or $inactiveBody -notmatch 'previous widget destroyed before shutdown' -or $inactiveBody -match 'widget destroyed after shutdown') {
        Write-Host $inactiveBody
        throw "Inactive module recovery test failed; exit $($inactive.ExitCode)"
    }
    Write-Host 'Editor module recovery: inactive module blocks identical retry and Play, preserves data and accepts changed DLL PASS'
    $hotReload = Join-Path $project 'bin/HotReload'
    if ((Test-Path -LiteralPath $hotReload) -and @(Get-ChildItem -LiteralPath $hotReload -File -Recurse -Force).Count) {
        throw 'HotReload copies remain after the failure and recovery runs'
    }
    Write-Host 'Editor module recovery: failed and prior HotReload copies cleaned PASS'
} finally {
    $resolved = (Resolve-Path -LiteralPath $work).Path
    $tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
    if (-not $resolved.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -or (Split-Path -Leaf $resolved) -notlike 'editor-recovery-*') { throw 'Unexpected test directory' }
    if (@(Get-ChildItem -LiteralPath $resolved -Force -Recurse | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }).Count) { throw 'Test directory contains a reparse point' }
    Remove-Item -LiteralPath $resolved -Recurse -ErrorAction Stop
}

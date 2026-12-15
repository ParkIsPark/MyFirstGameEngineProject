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
    $text = [IO.File]::ReadAllText($actorSource) + "`n#include <cstdio>`nvoid ARotatingCube::EndPlay() { auto* s = GetWorld()->GetSubsystem<UScoreSubsystem>(); std::puts(s ? `"[Fixture] EndPlay subsystem alive`" : `"[Fixture] EndPlay subsystem missing`"); }`n"
    [IO.File]::WriteAllText($actorSource, $text)
    $text = [IO.File]::ReadAllText($subsystemHeader).Replace('void Tick(float dt) override;', 'bool ShouldCreateSubsystem(EWorldKind) const override { return true; } void Tick(float dt) override;')
    [IO.File]::WriteAllText($subsystemHeader, $text)
    $text = [IO.File]::ReadAllText($moduleSource).Replace('#include "SampleRotator.h"', "#include <cstdio>`n#include `"SampleRotator.h`"").Replace('class FSampleGameModule : public IGameModule {', 'class FSampleGameModule : public IGameModule {').Replace('    void Startup(FModuleRegistrar& registrar) override {', '    void Shutdown() override { std::puts("[Fixture] module shutdown"); }' + "`n" + '    void Startup(FModuleRegistrar& registrar) override {')
    [IO.File]::WriteAllText($moduleSource, $text)
    $env:_CL_ = '/FS'
    & $msbuild (Join-Path $project 'RecoveryGate.sln') /m:1 /nr:false /p:Configuration=Editor /p:Platform=Win32 /v:quiet
    if ($LASTEXITCODE) { throw 'Editor build failed' }
    $includes = @((Join-Path $root 'include'), (Join-Path $root 'ThirdParty/Lua/5.4.9/src')) + @((Get-ChildItem (Join-Path $root 'Engine') -Directory -Recurse).FullName)
    $flags = ($includes | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
    foreach ($name in @('MissingEntry', 'ThrowStartup', 'ThrowRegistration', 'ThrowRestore')) {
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
    if ($restore.ExitCode -ne 0 -or $restoreBody -notmatch '\[GameModule\] DLL exception restoration PASS') {
        Write-Host $restoreBody
        throw "Editor restore exception test failed; exit $($restore.ExitCode)"
    }
    Write-Host 'Editor module recovery: throwing world restore preserves snapshot, selection and HUD configuration PASS'
} finally {
    $resolved = (Resolve-Path -LiteralPath $work).Path
    $tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
    if (-not $resolved.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -or (Split-Path -Leaf $resolved) -notlike 'editor-recovery-*') { throw 'Unexpected test directory' }
    if (@(Get-ChildItem -LiteralPath $resolved -Force -Recurse | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }).Count) { throw 'Test directory contains a reparse point' }
    Remove-Item -LiteralPath $resolved -Recurse -ErrorAction Stop
}

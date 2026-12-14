<#
Current reproducible standalone test recipe (run at repository root).
First build Engine.sln Debug|Win32 with /m:1 /nr:false and _CL_=/FS.
Run all: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1
Run one: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name RenderPerformanceInvariantTest
VS2022 Community + MSYS2 UCRT64 are the compiler locations used here.
LuaScriptInstanceTest additionally uses GNU import wrapping to test the real
Windows file-replacement race; all other sources link the real Debug Engine.lib.
Each standalone EXE has a 60-second watchdog. Logs use a unique temp directory
or -LogDirectory; artifacts always use a short temporary directory and are
removed on completion. No standalone main is added to Test.vcxproj.
#>
[CmdletBinding()]
param([string]$Name = '', [string]$LogDirectory = '',
    [ValidateSet('','ProcessStart','NonzeroExit','Timeout','AfterStart')][string]$FailureProbe = '')
$ErrorActionPreference = 'Stop'
function Invoke-NativeCompiler {
    param([string]$Executable, [string[]]$Arguments, [string]$LogPath, [switch]$Append)
    if (-not $Append) { [IO.File]::WriteAllText($LogPath, '') }
    $savedErrorAction = $ErrorActionPreference
    try {
        # Windows PowerShell 5.1 wraps native stderr as ErrorRecords. Do not let
        # those records throw before the native command's exit code is captured.
        $ErrorActionPreference = 'Continue'
        & $Executable @Arguments *>> $LogPath
        $compilerExitCode = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $savedErrorAction
    }
    return $compilerExitCode
}
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
if ($Name -and $Name -notmatch '^[A-Za-z0-9_]+$') { throw 'Name must be a test stem' }
if (-not $FailureProbe -and -not (Test-Path -LiteralPath 'bin/Engine.lib')) { throw 'Build Engine.sln Debug|Win32 first' }
if (-not $FailureProbe) {
    # COFF archives contain real x86 object members (4c 01); an import library
    # also contains version-zero import-object headers. Never run the matrix
    # against the Engine.dll import library by accident.
    $bytes = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath 'bin/Engine.lib').Path)
    if ($bytes.Length -lt 8 -or [Text.Encoding]::ASCII.GetString($bytes,0,8) -ne "!<arch>`n") { throw 'bin/Engine.lib is not a COFF archive' }
    $offset = 8; $objects = 0; $imports = 0
    while ($offset + 60 -le $bytes.Length) {
        $sizeText = [Text.Encoding]::ASCII.GetString($bytes,$offset+48,10).Trim()
        $size = 0
        if (-not [int]::TryParse($sizeText,[ref]$size) -or $size -lt 0 -or $offset + 60 + $size -gt $bytes.Length) { throw 'bin/Engine.lib has an invalid archive member' }
        $data = $offset + 60
        if ($size -ge 2 -and $bytes[$data] -eq 0x4c -and $bytes[$data+1] -eq 0x01) { ++$objects }
        if ($size -ge 56 -and $bytes[$data] -eq 0 -and $bytes[$data+1] -eq 0 -and $bytes[$data+2] -eq 0xff -and $bytes[$data+3] -eq 0xff -and $bytes[$data+4] -eq 2 -and $bytes[$data+5] -eq 0 -and $bytes[$data+6] -eq 0x4c -and $bytes[$data+7] -eq 1) { ++$objects }
        if ($size -ge 20 -and $bytes[$data] -eq 0 -and $bytes[$data+1] -eq 0 -and $bytes[$data+2] -eq 0xff -and $bytes[$data+3] -eq 0xff -and $bytes[$data+4] -eq 0 -and $bytes[$data+5] -eq 0) { ++$imports }
        $offset = $data + $size + ($size % 2)
    }
    if ($objects -eq 0 -or $imports -gt 0) { throw 'bin/Engine.lib is not a pure static x86 archive (import members detected or no object members)' }
}
if (-not $LogDirectory) { $LogDirectory = Join-Path ([IO.Path]::GetTempPath()) ('renderer-standalone-' + [Guid]::NewGuid()) }
$logRoot = [IO.Path]::GetFullPath($LogDirectory)
New-Item -ItemType Directory -Force -Path $logRoot | Out-Null
$temporaryRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$artifactRoot = Join-Path $temporaryRoot ('rt-tests-' + [Guid]::NewGuid())
New-Item -ItemType Directory -Path $artifactRoot | Out-Null
$forcedOffHeader = Join-Path $artifactRoot 'StandaloneRenderThreadOff.h'
$forcedOffSource = @'
#include "FConsoleManager.h"
#include "RenderingThread.h"
#include <cstdlib>
namespace {
struct FStandaloneRenderThreadOff {
    FStandaloneRenderThreadOff() {
        FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread", 1, "Render thread mode")->Set("0");
        if (IsRenderingThreadRunning()) std::abort();
    }
};
FStandaloneRenderThreadOff standaloneRenderThreadOff;
}
'@
[IO.File]::WriteAllText($forcedOffHeader, $forcedOffSource, [Text.UTF8Encoding]::new($false))
if (Test-Path -LiteralPath (Join-Path $root 'bin/Shaders')) {
    $shaderArtifacts = Join-Path $artifactRoot 'Shaders'
    New-Item -ItemType Directory -Path $shaderArtifacts | Out-Null
    Get-ChildItem -LiteralPath (Join-Path $root 'bin/Shaders') -Filter '*.spv' -File | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination $shaderArtifacts
    }
}
Write-Host 'Standalone engine-linked tests explicitly select render thread Off; the isolated Lua test has no render engine.'
$failures = 0
$oldPath = $env:Path
try {
[IO.File]::WriteAllText((Join-Path $logRoot 'runner-artifact.json'), (@{ ArtifactDirectory=$artifactRoot } | ConvertTo-Json))
$includes = @('include', 'ThirdParty/Lua/5.4.9/src', 'ThirdParty/sol2') + @((Get-ChildItem Engine -Directory -Recurse).FullName)
$includeFlags = ($includes | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
$tests = @(Get-ChildItem -LiteralPath Test -Filter '*.cpp' | Where-Object {
    $_.BaseName -ne 'main' -and (Get-Content -Raw -LiteralPath $_.FullName) -match '\bmain\s*\(' -and
    (-not $Name -or $_.BaseName -eq $Name)
} | Sort-Object Name)
if ($FailureProbe) { $tests = @([pscustomobject]@{ BaseName = 'FailureProbe' }) }
if ($tests.Count -eq 0) { throw 'No matching standalone tests' }
$env:Path = "$root\bin;C:\msys64\ucrt64\bin;$env:Path"
foreach ($test in $tests) {
    $stem = $test.BaseName
    $exe = Join-Path $artifactRoot ($stem + '.exe')
    $obj = Join-Path $artifactRoot ($stem + '.obj')
    $buildLog = Join-Path $logRoot ($stem + '.build.log')
    $compileExit = 0
    if ($FailureProbe) {
        # Safe test-only seam: no arbitrary command or source path is accepted.
        [IO.File]::WriteAllText($exe, 'owned executable artifact fixture')
        [IO.File]::WriteAllText($obj, 'owned compiler artifact fixture')
        [IO.File]::WriteAllText((Join-Path $artifactRoot 'probe.o'), 'owned Lua object fixture')
        [IO.File]::WriteAllText($buildLog, 'Failure probe bypasses compilation only.')
    } elseif ($stem -eq 'LuaScriptInstanceTest') {
        # Preserve GNU __imp_GetFinalPathNameByHandleW wrapping coverage.
        $luaFiles = Get-ChildItem ThirdParty/Lua/5.4.9/src -Filter '*.c' | Where-Object { $_.Name -notin @('lua.c', 'luac.c') }
        $luaObjects = @()
        foreach ($lua in $luaFiles) {
            $luaObj = Join-Path $artifactRoot ($lua.BaseName + '.o')
            $compileExit = Invoke-NativeCompiler -Executable 'C:/msys64/ucrt64/bin/gcc.exe' -LogPath $buildLog -Append -Arguments @(
                '-std=c17','-DLUA_USE_APICHECK','-I./ThirdParty/Lua/5.4.9/src','-c',$lua.FullName,'-o',$luaObj)
            if ($compileExit -ne 0) {
                [IO.File]::WriteAllText((Join-Path $logRoot ($stem + '.build.status.json')), (@{ ExitCode=$compileExit } | ConvertTo-Json))
                throw "Lua compile failed (exit $compileExit): $($lua.Name)"
            }
            $luaObjects += $luaObj
        }
        $cppArguments = @('-std=c++17','-Wall','-Wextra','-I./Engine/Script','-I./ThirdParty/Lua/5.4.9/src','-I./ThirdParty/sol2','-I./include',
            $test.FullName,'Engine/Script/FScriptPath.cpp','Engine/Script/FLuaBindingRegistry.cpp',
            'Engine/Script/UScriptSubsystem.cpp','Engine/Script/FLuaEventBus.cpp','Engine/Script/Bindings/LuaCoreBindings.cpp','Engine/Script/FLuaProperties.cpp','Engine/Script/FLuaRequire.cpp','Engine/Script/FLuaScriptCache.cpp','Engine/Script/FLuaScriptInstance.cpp') +
            $luaObjects + @('-Wl,--wrap=__imp_GetFinalPathNameByHandleW','-o',$exe)
        $compileExit = Invoke-NativeCompiler -Executable 'C:/msys64/ucrt64/bin/g++.exe' -Arguments $cppArguments -LogPath $buildLog -Append
    } else {
        $command = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" -arch=x86 >nul && cl /nologo /utf-8 /FS /std:c++17 /EHsc /MDd /DWIN32 /D_DEBUG ' + $includeFlags + ' /FI"' + $forcedOffHeader + '" "' + $test.FullName + '" /Fo:"' + $obj + '" /Fe:"' + $exe + '" bin\Engine.lib /link /OPT:NOREF,NOICF /LIBPATH:lib glew32.lib freeglut.lib glfw3dll.lib opengl32.lib glu32.lib assimp-vc143-mt.lib'
        $compileExit = Invoke-NativeCompiler -Executable 'cmd.exe' -Arguments @('/d','/c',$command) -LogPath $buildLog
    }
    [IO.File]::WriteAllText((Join-Path $logRoot ($stem + '.build.status.json')), (@{ ExitCode=$compileExit } | ConvertTo-Json))
    if ($compileExit -ne 0) {
        Write-Host "FAIL $stem compile=$compileExit"
        Get-Content $buildLog -Tail 12
        ++$failures
        continue
    }
    $start = New-Object System.Diagnostics.ProcessStartInfo
    $start.FileName = $exe
    $start.WorkingDirectory = $root
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WindowStyle = [System.Diagnostics.ProcessWindowStyle]::Hidden
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $timeout = 60000
    if ($FailureProbe -and $FailureProbe -ne 'ProcessStart') {
        $start.FileName = (Get-Command powershell.exe).Source
        $probeCode = '[Console]::Out.WriteLine("probe stdout"); [Console]::Error.WriteLine("probe stderr"); '
        if ($FailureProbe -eq 'NonzeroExit') { $probeCode += 'exit 7' }
        else { $probeCode += 'Start-Sleep -Seconds 30' }
        $start.Arguments = '-NoProfile -EncodedCommand ' + [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($probeCode))
        if ($FailureProbe -eq 'Timeout') { $timeout = 2000 }
    }
    $process = New-Object System.Diagnostics.Process
    $process.StartInfo = $start
    $started = $false
    $ownedId = 0
    $stdout = $null
    $stderr = $null
    $outText = ''
    $errText = ''
    $exitCode = 1
    $outcome = 'ProcessStart'
    try {
        if (-not $process.Start()) { throw 'Process.Start returned false' }
        $started = $true
        $ownedId = $process.Id
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        $outcome = 'AfterStart'
        if ($FailureProbe -eq 'AfterStart') { throw 'Injected exception after process start' }
        if (-not $process.WaitForExit($timeout)) {
            $exitCode = 124
            $outcome = 'Timeout'
            $errText = "Runner timeout after $timeout ms`n"
        } else {
            $exitCode = $process.ExitCode
            $outcome = if ($exitCode) { 'NonzeroExit' } else { 'Success' }
        }
    } catch {
        $errText += "Runner exception: $($_.Exception.Message)`n"
    } finally {
        try {
            if ($started) {
                if (-not $process.HasExited) { $process.Kill() } # Only this owned Process instance.
                if (-not $process.WaitForExit(10000)) { throw 'Owned process did not exit after termination' }
                if ($stdout -and $stdout.Wait(10000)) { $outText = $stdout.Result }
                elseif ($stdout) { throw 'stdout drain timed out' }
                if ($stderr -and $stderr.Wait(10000)) { $errText += $stderr.Result }
                elseif ($stderr) { throw 'stderr drain timed out' }
            }
        } catch {
            if ($exitCode -eq 0) { $exitCode = 1 }
            $errText += "Runner cleanup error: $($_.Exception.Message)`n"
        } finally {
            $process.Dispose()
            [IO.File]::WriteAllText((Join-Path $logRoot ($stem + '.run.log')), $outText)
            [IO.File]::WriteAllText((Join-Path $logRoot ($stem + '.run.err')), $errText)
            $status = @{ ExitCode=$exitCode; Outcome=$outcome; ProcessId=$ownedId; ArtifactDirectory=$artifactRoot }
            [IO.File]::WriteAllText((Join-Path $logRoot ($stem + '.status.json')), ($status | ConvertTo-Json))
        }
    }
    if ($exitCode -ne 0) { ++$failures }
    Write-Host "$stem compile=0 run=$exitCode"
    Get-Content (Join-Path $logRoot ($stem + '.run.log')) -Tail 2
}
Write-Host "Standalone matrix: $($tests.Count) sources, $failures failures. Evidence: $logRoot"
} catch {
    ++$failures
    $message = "Standalone runner failed: $($_.Exception.Message)"
    Write-Host $message
    [IO.File]::WriteAllText((Join-Path $logRoot 'runner-fatal.log'), $message)
} finally {
$env:Path = $oldPath
$resolvedArtifacts = (Resolve-Path -LiteralPath $artifactRoot).Path
if (-not $resolvedArtifacts.StartsWith($temporaryRoot, [StringComparison]::OrdinalIgnoreCase) -or
    (Split-Path -Leaf $resolvedArtifacts) -notlike 'rt-tests-*') { throw 'Unexpected artifact cleanup path' }
Remove-Item -LiteralPath $resolvedArtifacts -Recurse -Force
}
if ($failures) { exit 1 }

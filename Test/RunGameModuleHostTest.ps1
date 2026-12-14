$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$work = Join-Path $env:TEMP ('game-module-test-' + [guid]::NewGuid())
New-Item -ItemType Directory $work | Out-Null
$vc = 'C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat'
$includes = @((Join-Path $root 'include'),(Join-Path $root 'ThirdParty/Lua/5.4.9/src')) + @((Get-ChildItem (Join-Path $root 'Engine') -Directory -Recurse).FullName)
$flags = ($includes | ForEach-Object { '/I"' + $_ + '"' }) -join ' '
$fixture = Join-Path $root 'Test\GameModuleHostFixtures'
$commands = @(
  "cl /nologo /utf-8 /std:c++17 /EHsc /MDd /DENGINE_DLL_IMPORT /DTEST_LAYOUT_A /DTEST_VARIANT=`"`"`"A`"`"`" /LD $flags `"$fixture\TestGame.cpp`" /Fe:TestGameA.dll `"$root\bin\EngineDll.lib`"",
  "cl /nologo /utf-8 /std:c++17 /EHsc /MDd /DENGINE_DLL_IMPORT /DTEST_VARIANT=`"`"`"B`"`"`" /LD $flags `"$fixture\TestGame.cpp`" /Fe:TestGameB.dll `"$root\bin\EngineDll.lib`"",
  "cl /nologo /LD `"$fixture\MissingEntry.cpp`" /Fe:MissingEntry.dll",
  "cl /nologo /utf-8 /std:c++17 /EHsc /MDd /DENGINE_DLL_IMPORT /LD $flags `"$fixture\ThrowStartup.cpp`" /Fe:ThrowStartup.dll `"$root\bin\EngineDll.lib`"",
  "cl /nologo /utf-8 /std:c++17 /EHsc /MDd /DENGINE_DLL_IMPORT $flags `"$fixture\GameModuleHostTest.cpp`" /Fe:GameModuleHostTest.exe `"$root\bin\EngineDll.lib`""
)
try {
    Push-Location $work
    foreach ($command in $commands) {
        & cmd /d /c "call `"$vc`" -arch=x86 >nul && $command"
        if ($LASTEXITCODE) { throw "Compiler failed: $LASTEXITCODE" }
    }
    $badLog = Join-Path $work 'BadStaticRegistration.log'
    $badCommand = "cl /nologo /utf-8 /std:c++17 /EHsc /MDd /DENGINE_DLL_IMPORT /c $flags `"$fixture\BadStaticRegistration.cpp`""
    $oldError = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        & cmd /d /c "call `"$vc`" -arch=x86 >nul && $badCommand" *> $badLog
        $badExit = $LASTEXITCODE
    } finally { $ErrorActionPreference = $oldError }
    if ($badExit -eq 0 -or (Get-Content -LiteralPath $badLog -Raw) -notmatch 'Use FModuleRegistrar in IGameModule::Startup') { throw 'Static registration negative test failed' }
    Write-Host 'Static game DLL registration rejected: PASS'
    foreach ($badSource in @('BadSinkRegistration.cpp', 'BadLuaRegistration.cpp')) {
        $badCommand = "cl /nologo /utf-8 /std:c++17 /EHsc /MDd /DENGINE_DLL_IMPORT /c $flags `"$fixture\$badSource`""
        try {
            $ErrorActionPreference = 'Continue'
            & cmd /d /c "call `"$vc`" -arch=x86 >nul && $badCommand" *> $badLog
            $badExit = $LASTEXITCODE
        } finally { $ErrorActionPreference = $oldError }
        if ($badExit -eq 0) { throw "Unowned DLL registration unexpectedly compiled: $badSource" }
        Write-Host "Unowned DLL registration rejected: $badSource PASS"
    }
    $oldPath = $env:PATH
    $env:PATH = "$root\bin;$env:PATH"
    & .\GameModuleHostTest.exe (Join-Path $work 'TestGameA.dll') (Join-Path $work 'TestGameB.dll') (Join-Path $work 'MissingEntry.dll') (Join-Path $work 'ThrowStartup.dll')
    if ($LASTEXITCODE) { throw "Test failed: $LASTEXITCODE" }
} finally {
    if ($oldPath) { $env:PATH = $oldPath }
    Pop-Location
    $resolved = (Resolve-Path -LiteralPath $work).Path
    $tempRoot = [IO.Path]::GetFullPath($env:TEMP).TrimEnd('\') + '\'
    if (-not $resolved.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -or (Split-Path -Leaf $resolved) -notlike 'game-module-test-*') { throw 'Unexpected test directory' }
    Remove-Item -LiteralPath $resolved -Recurse -ErrorAction Stop
}



#requires -Version 5.1
<#
.SYNOPSIS
Builds SilentWriteChecker (C++) with MSVC cl.exe directly (no CMake/Ninja
required) and optionally builds + runs the test suite.

.DESCRIPTION
All build outputs stay below cpp\build. TEMP/TMP/TMPDIR are pinned to the
workspace TEMP folder; %TEMP% is never used.

.PARAMETER RunTests
Also builds cpp\build\tests.exe and runs it.

.PARAMETER Clean
Removes cpp\build before building.
#>
param(
    [switch]$RunTests,
    [switch]$Clean
)

$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
$temp = Join-Path $root 'TEMP'
$env:TEMP = $temp
$env:TMP = $temp
$env:TMPDIR = $temp
if (-not (Test-Path -LiteralPath $temp)) {
    New-Item -ItemType Directory -Path $temp -Force | Out-Null
}

$build = Join-Path $PSScriptRoot 'build'
if ($Clean -and (Test-Path -LiteralPath $build)) {
    Remove-Item -LiteralPath $build -Recurse -Force
}

function Find-VcTools {
    # Direct directory scan (no vswhere.exe: avoids spawning extra tooling that
    # could write outside the workspace TEMP folder).
    foreach ($base in @('C:\Program Files\Microsoft Visual Studio\2022', 'C:\Program Files (x86)\Microsoft Visual Studio\2022')) {
        if (-not (Test-Path -LiteralPath $base)) { continue }
        foreach ($edition in (Get-ChildItem -LiteralPath $base -Directory)) {
            $vcRoot = Join-Path $edition.FullName 'VC\Tools\MSVC'
            if (Test-Path -LiteralPath $vcRoot) {
                $candidate = Get-ChildItem -LiteralPath $vcRoot -Directory | Sort-Object Name -Descending | Select-Object -First 1
                if ($candidate) { return $candidate.FullName }
            }
        }
    }
    return $null
}

$vc = Find-VcTools
if (-not $vc) {
    Write-Error 'MSVC toolchain (VC\Tools\MSVC) not found.'
    exit 1
}
$cl = Join-Path $vc 'bin\Hostx64\x64\cl.exe'
if (-not (Test-Path -LiteralPath $cl)) {
    Write-Error "cl.exe not found at $cl"
    exit 1
}

$sdkBase = 'C:\Program Files (x86)\Windows Kits\10'
$sdkVer = Get-ChildItem -LiteralPath (Join-Path $sdkBase 'Include') -Directory |
    Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'um\windows.h') } |
    Sort-Object Name -Descending | Select-Object -First 1
if (-not $sdkVer) {
    Write-Error 'Windows SDK not found.'
    exit 1
}
$sdkInc = Join-Path $sdkBase "Include\$($sdkVer.Name)"
$sdkLib = Join-Path $sdkBase "Lib\$($sdkVer.Name)"

$env:INCLUDE = @(
    (Join-Path $vc 'include'),
    (Join-Path $sdkInc 'ucrt'),
    (Join-Path $sdkInc 'shared'),
    (Join-Path $sdkInc 'um'),
    (Join-Path $sdkInc 'winrt')
) -join ';'
$env:LIB = @(
    (Join-Path $vc 'lib\x64'),
    (Join-Path $sdkLib 'ucrt\x64'),
    (Join-Path $sdkLib 'um\x64')
) -join ';'

$rc = Join-Path $sdkBase "bin\$($sdkVer.Name)\x64\rc.exe"
if (-not (Test-Path -LiteralPath $rc)) {
    Write-Error "rc.exe not found at $rc"
    exit 1
}
$ico = Join-Path $root 'SWC.ico'
if (-not (Test-Path -LiteralPath $ico)) {
    Write-Error "icon not found at $ico"
    exit 1
}

$srcDir = Join-Path $PSScriptRoot 'src'
$appSources = @(
    'json.cpp', 'temp_path.cpp', 'util.cpp', 'log.cpp', 'config.cpp', 'wear.cpp',
    'alerts.cpp', 'win.cpp', 'collector.cpp', 'report.cpp', 'gui.cpp', 'main.cpp',
    'rolling.cpp', 'history.cpp', 'autostart.cpp', 'tray.cpp'
) | ForEach-Object { Join-Path $srcDir $_ }
$testSources = @(
    'json.cpp', 'temp_path.cpp', 'util.cpp', 'log.cpp', 'config.cpp', 'wear.cpp',
    'alerts.cpp', 'win.cpp', 'collector.cpp', 'report.cpp', 'gui.cpp',
    'rolling.cpp', 'history.cpp', 'autostart.cpp', 'tray.cpp'
) | ForEach-Object { Join-Path $srcDir $_ }
$testSources += Join-Path $PSScriptRoot 'tests\tests.cpp'

$common = @('/nologo', '/EHsc', '/std:c++20', '/W4', '/WX', '/O2', '/utf-8', '/DUNICODE', '/D_UNICODE',
            '/DWIN32_LEAN_AND_MEAN', '/DNOMINMAX', '/MT')
$libs = @('kernel32.lib', 'advapi32.lib', 'user32.lib', 'gdi32.lib', 'shell32.lib')

function Invoke-Cl([string[]]$arguments, [string]$label, [string]$rspName) {
    # A response file sidesteps PowerShell 5.1 native-argument quoting issues
    # with spaces in the workspace path. Every argument is quoted; option
    # paths use forward slashes. The file lives under cpp\build, never %TEMP%.
    New-Item -ItemType Directory -Path $build -Force | Out-Null
    $rsp = Join-Path $build $rspName
    $lines = foreach ($a in $arguments) {
        if ($a -match '[\s"]') {
            '"' + ($a -replace '"', '\"') + '"'
        } else {
            $a
        }
    }
    [System.IO.File]::WriteAllText($rsp, ($lines -join "`r`n") + "`r`n", (New-Object System.Text.ASCIIEncoding))
    Write-Host "== $label"
    & $cl "@$rsp"
    if ($LASTEXITCODE -ne 0) {
        Write-Error "$label failed with exit code $LASTEXITCODE"
        exit $LASTEXITCODE
    }
}

function To-ForwardSlashDir([string]$p) {
    return ($p -replace '\\', '/').TrimEnd('/') + '/'
}

New-Item -ItemType Directory -Path (Join-Path $build 'obj\app') -Force | Out-Null
$appExe = Join-Path $build 'silentwritechecker.exe'
$appObjDir = Join-Path $build 'obj\app'
$appRes = Join-Path $build 'app.res'
Write-Host '== rc app.rc'
Push-Location $srcDir
& $rc /nologo /fo $appRes 'app.rc'
$rcExit = $LASTEXITCODE
Pop-Location
if ($rcExit -ne 0) {
    Write-Error "rc.exe failed with exit code $rcExit"
    exit $rcExit
}
$appArgs = $common + @("/Fo$(To-ForwardSlashDir $appObjDir)", "/Fe$(($appExe -replace '\\', '/'))") + $appSources + @($appRes) + $libs
Invoke-Cl $appArgs 'build silentwritechecker.exe' 'app.rsp'
Write-Host "Built $appExe"

if ($RunTests) {
    New-Item -ItemType Directory -Path (Join-Path $build 'obj\tests') -Force | Out-Null
    $testExe = Join-Path $build 'tests.exe'
    $testObjDir = Join-Path $build 'obj\tests'
    $testArgs = $common + @("/Fo$(To-ForwardSlashDir $testObjDir)", "/Fe$(($testExe -replace '\\', '/'))") + $testSources + $libs
    Invoke-Cl $testArgs 'build tests.exe' 'tests.rsp'
    Write-Host '== run tests.exe'
    & $testExe
    if ($LASTEXITCODE -ne 0) {
        Write-Error "tests failed with exit code $LASTEXITCODE"
        exit $LASTEXITCODE
    }
}

Write-Host "MSVC: $vc"
Write-Host "Windows SDK: $($sdkVer.Name)"
Write-Host "TEMP: $env:TEMP"
exit 0

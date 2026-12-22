param(
    [string]$OutDir = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$srcDir = Join-Path $root 'src'
$testDir = $PSScriptRoot
$tests = @('test_ime_match.cpp', 'test_shift_predict.cpp')
if (-not $OutDir) {
    $OutDir = Join-Path $env:TEMP 'InputStatus-tests'
}
$exeDir = $OutDir
$objDir = Join-Path $OutDir 'obj'
if (Test-Path -LiteralPath $OutDir) {
    Remove-Item -LiteralPath $OutDir -Recurse -Force
}
New-Item -ItemType Directory -Path $objDir -Force | Out-Null

$vs = $null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (Test-Path -LiteralPath $vswhere) {
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null | Select-Object -First 1
    if ($vs) { $vs = $vs.Trim() }
}
if (-not $vs) {
    $cands = @(
        'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools',
        'C:\Program Files\Microsoft Visual Studio\2022\BuildTools',
        'C:\Program Files\Microsoft Visual Studio\2022\Community',
        'C:\Program Files (x86)\Microsoft Visual Studio\2022\Community'
    )
    foreach ($cand in $cands) {
        if (Test-Path -LiteralPath (Join-Path $cand 'VC\Auxiliary\Build\vcvars64.bat')) { $vs = $cand; break }
    }
}
if (-not $vs) {
    Write-Host 'ERROR: Visual Studio C++ Build Tools not found.'
    exit 2
}
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars)) {
    Write-Host ('ERROR: vcvars64.bat not found under ' + $vs)
    exit 2
}

$cmdFile = Join-Path $OutDir 'run-tests-last.cmd'
$lines = @(
    '@echo off',
    'setlocal',
    ('call "' + $vcvars + '" >nul 2>&1'),
    'if errorlevel 1 exit /b 2'
)
foreach ($t in $tests) {
    $base = [System.IO.Path]::GetFileNameWithoutExtension($t)
    $testExe = Join-Path $exeDir ($base + '.exe')
    $lines += ('cl /nologo /utf-8 /std:c++17 /EHsc /W3 /DUNICODE /D_UNICODE /DNOMINMAX /I"' + $srcDir + '" "' + (Join-Path $testDir $t) + '" /Fo"' + $objDir + '\\" /Fe"' + $testExe + '"')
    $lines += 'if errorlevel 1 exit /b 3'
    $lines += ('"' + $testExe + '"')
    $lines += 'if errorlevel 1 exit /b 4'
}
$lines += 'exit /b 0'
[System.IO.File]::WriteAllLines($cmdFile, [string[]]$lines, [System.Text.Encoding]::ASCII)

$arg = '"' + $cmdFile + '"'
& cmd.exe /d /c $arg
$exitCode = $LASTEXITCODE
if ($exitCode -eq 0) {
    Write-Host 'All InputStatus tests passed.'
    Remove-Item -LiteralPath $OutDir -Recurse -Force -ErrorAction SilentlyContinue
} else {
    Write-Host ('InputStatus tests failed; exit code ' + $exitCode)
    Write-Host ('Build artifacts kept at ' + $OutDir)
}
exit $exitCode

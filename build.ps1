param(
    [Parameter(Mandatory=$true)][string]$Root,
    [Parameter(Mandatory=$true)][string]$OutDir,
    [string]$ExeDir = ''
)
$ErrorActionPreference = 'Stop'
$Root = $Root.TrimEnd('\')
$OutDir = $OutDir.TrimEnd('\')
if ([string]::IsNullOrWhiteSpace($ExeDir)) { $ExeDir = $OutDir }
$ExeDir = $ExeDir.TrimEnd('\')
if (-not (Test-Path -LiteralPath $OutDir)) {
    New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
}
if (-not (Test-Path -LiteralPath $ExeDir)) {
    New-Item -ItemType Directory -Path $ExeDir -Force | Out-Null
}
$exe = Join-Path $ExeDir 'InputStatus.exe'
$srcDir = Join-Path $Root 'src'
$versionPath = Join-Path $Root 'VERSION'
if (-not (Test-Path -LiteralPath $versionPath)) {
    Write-Host 'ERROR: VERSION file not found.'
    exit 4
}
$versionItem = Get-Item -LiteralPath $versionPath
$version = (Get-Content -LiteralPath $versionPath -Raw -Encoding UTF8).Trim()
if (-not $version -or $version -notmatch '^[0-9A-Za-z][0-9A-Za-z._-]*$') {
    Write-Host ('ERROR: invalid VERSION content: ' + $version)
    exit 4
}
$sources = @('main.cpp','config.cpp','log.cpp','render.cpp','ime_uia.cpp')
$trackedExt = @('.cpp', '.h', '.rc', '.ico', '.png')
$allSrc = @(Get-ChildItem -LiteralPath $srcDir -File | Where-Object { $trackedExt -contains $_.Extension })

$needBuild = $true
if (Test-Path -LiteralPath $exe) {
    $exeItem = Get-Item -LiteralPath $exe
    $newest = ($allSrc | Measure-Object -Property LastWriteTimeUtc -Maximum).Maximum
    $scriptItem = Get-Item -LiteralPath $PSCommandPath
    $newest = @($newest, $scriptItem.LastWriteTimeUtc, $versionItem.LastWriteTimeUtc) | Sort-Object -Descending | Select-Object -First 1
    if ($exeItem.Length -gt 0 -and $exeItem.LastWriteTimeUtc -ge $newest) {
        $needBuild = $false
    }
}
if (-not $needBuild) { exit 0 }

Write-Host 'Building InputStatus (first run or source changed)...'
$versionHeader = Join-Path $OutDir 'inputstatus_version_generated.h'
$versionHeaderText = "#pragma once`r`n#define INPUTSTATUS_VERSION L`"$version`"`r`n"
[System.IO.File]::WriteAllText($versionHeader, $versionHeaderText, [System.Text.Encoding]::ASCII)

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
    Write-Host 'ERROR: Visual Studio with C++ Build Tools not found.'
    exit 2
}
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars)) {
    Write-Host ('ERROR: vcvars64.bat not found under ' + $vs)
    exit 2
}
$objDir = Join-Path $OutDir 'obj'
if (-not (Test-Path -LiteralPath $objDir)) {
    New-Item -ItemType Directory -Path $objDir -Force | Out-Null
}
$resFile = Join-Path $objDir 'app.res'
$srcList = ($sources | ForEach-Object { '"' + (Join-Path $srcDir $_) + '"' }) -join ' '
$cmdFile = Join-Path $OutDir 'build-last.cmd'
$lines = @(
    '@echo off',
    'setlocal',
    ('call "' + $vcvars + '" >nul 2>&1'),
    'if errorlevel 1 exit /b 1',
    ('if not exist "' + $objDir + '" mkdir "' + $objDir + '"'),
    ('pushd "' + $srcDir + '"'),
    ('rc /nologo /fo "' + $resFile + '" "app.rc"'),
    'set "RCERR=%ERRORLEVEL%"',
    'popd',
    'if not "%RCERR%"=="0" exit /b %RCERR%',
    ('cl /nologo /utf-8 /std:c++17 /O2 /MT /W3 /EHsc /DUNICODE /D_UNICODE /DNOMINMAX /I"' + $srcDir + '" /I"' + $OutDir + '" ' + $srcList + ' "' + $resFile + '" /Fo"' + $objDir + '\\" /Fe"' + $exe + '" /link /SUBSYSTEM:WINDOWS uiautomationcore.lib gdiplus.lib shcore.lib shell32.lib ole32.lib oleaut32.lib user32.lib gdi32.lib advapi32.lib'),
    'exit /b %ERRORLEVEL%'
)
[System.IO.File]::WriteAllLines($cmdFile, [string[]]$lines, [System.Text.Encoding]::ASCII)
$arg = '"' + $cmdFile + '"'
& cmd.exe /d /c $arg
if ($LASTEXITCODE -ne 0) {
    Write-Host ('Build failed (exit ' + $LASTEXITCODE + ').')
    exit $LASTEXITCODE
}
if (-not (Test-Path -LiteralPath $exe)) {
    Write-Host 'Build finished but exe not found.'
    exit 3
}
exit 0

#requires -Version 5.1
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
<#
.SYNOPSIS
  Builds jpegli (cjpegli.exe / djpegli.exe) and the pljpegli front-end
  pljpegli.exe for Windows x64 and packages them into .\dist (main: pljpegli)
  and .\dist-tools (upstream jpegli-tools, unofficial build).

.DESCRIPTION
  Requirements:
    * Visual Studio 2022 Build Tools (or VS 2022) with the C++ x64 toolchain
      and the bundled CMake + Ninja (both ship with the VS installer).
    * Git, PowerShell 5.1+.
  No NASM, vcpkg or system libraries are needed: libpng/zlib/highway/lcms/
  sjpeg come from the jpegli submodules, and libjpeg-turbo is built from its
  submodule as a static library.

.PARAMETER Clean
  Remove .\build, .\deps, .\dist and .\dist-tools before building.

.PARAMETER SkipTests
  Do not run the Python end-to-end tests after packaging.

.NOTES
  The version is read from the repository-root VERSION file (single source of
  truth). Use tools\release.ps1 to update the version and create a release tag.
#>
[CmdletBinding()]
param(
  [switch]$Clean,
  [switch]$SkipTests
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$jpegliSrc = Join-Path $root 'jpegli'
$depsDir = Join-Path $root 'deps'
$buildDir = Join-Path $root 'build'
$distDir = Join-Path $root 'dist'
$distToolsDir = Join-Path $root 'dist-tools'

# Version: single source of truth is the repository-root VERSION file.
$versionFile = Join-Path $root 'VERSION'
if (-not (Test-Path -LiteralPath $versionFile)) {
  Write-Host 'ERROR: VERSION file not found.' -ForegroundColor Red
  exit 1
}
$pljpegliVersion = ([System.IO.File]::ReadAllText($versionFile)).Trim()
if ($pljpegliVersion -notmatch '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?(\+[0-9A-Za-z.-]+)?$') {
  Write-Host "ERROR: invalid version '$pljpegliVersion' in VERSION (expected SemVer such as 0.2.0)" -ForegroundColor Red
  exit 1
}

function Write-Step([string]$msg) {
  Write-Host ''
  Write-Host "=== $msg ===" -ForegroundColor Cyan
}

function Fail([string]$msg) {
  Write-Host "ERROR: $msg" -ForegroundColor Red
  exit 1
}

# Verify VERSION / README.md / docs\build.md consistency before building.
$checkVersionScript = Join-Path $root 'tools\check-version.ps1'
if (-not (Test-Path -LiteralPath $checkVersionScript)) { Fail 'tools\check-version.ps1 not found.' }
& $checkVersionScript
if ($LASTEXITCODE -ne 0) { Fail 'version consistency check failed.' }

# Verify that the vendored common core matches its fixed-commit pin file.
$checkCommonScript = Join-Path $root 'common\pltools-common\tools\check-import.ps1'
if (-not (Test-Path -LiteralPath $checkCommonScript)) { Fail 'common core check-import.ps1 not found.' }
& $checkCommonScript
if ($LASTEXITCODE -ne 0) { Fail 'common core snapshot check failed.' }

# --- Locate Visual Studio Build Tools --------------------------------------
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { Fail 'vswhere.exe not found. Install Visual Studio 2022 Build Tools.' }
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { Fail 'No Visual Studio installation with the C++ x64 toolchain was found.' }
$vsPath = ($vsPath | Select-Object -First 1).Trim()
$vsDevCmd = Join-Path $vsPath 'Common7\Tools\VsDevCmd.bat'
$cmake = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
if (-not (Test-Path $cmake)) { $cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source }
if (-not (Test-Path $ninja)) { $ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source }
if (-not $cmake -or -not $ninja) { Fail 'cmake.exe / ninja.exe not found.' }
if (-not (Test-Path $vsDevCmd)) { Fail "VsDevCmd.bat not found at $vsDevCmd" }

Write-Host "Visual Studio : $vsPath"
Write-Host "CMake         : $cmake"
Write-Host "Ninja         : $ninja"
Write-Host "Version       : $pljpegliVersion"

function Invoke-DevStep {
  param([string]$Name, [string]$CommandLine)
  $bat = Join-Path $env:TEMP ("jpegli_build_step_" + [guid]::NewGuid().ToString('N') + ".bat")
  $log = Join-Path $buildDir "$Name.log"
  if (-not (Test-Path $buildDir)) { New-Item -ItemType Directory -Path $buildDir | Out-Null }
  $content = "@echo off`r`ncall `"$vsDevCmd`" -arch=x64 -host_arch=x64 -no_logo >nul 2>&1`r`nif errorlevel 1 exit /b 1`r`n$CommandLine`r`n"
  Set-Content -Path $bat -Value $content -Encoding OEM
  $prev = $ErrorActionPreference
  $ErrorActionPreference = 'Continue'
  try {
    & cmd.exe /d /c "`"$bat`"" *> $log
    $code = $LASTEXITCODE
  } finally {
    $ErrorActionPreference = $prev
    Remove-Item -Force -ErrorAction SilentlyContinue $bat
  }
  if ($code -ne 0) {
    Write-Host "--- last lines of $log ---" -ForegroundColor Yellow
    Get-Content $log -Tail 30 | ForEach-Object { Write-Host $_ }
    Fail "Step '$Name' failed with exit code $code"
  }
  Write-Host "  $Name : ok"
}

if ($Clean) {
  Write-Step 'Cleaning build/, deps/, dist/ and dist-tools/'
  foreach ($d in @($buildDir, $depsDir, $distDir, $distToolsDir)) {
    if (Test-Path $d) { Remove-Item -Recurse -Force $d }
  }
}
if (-not (Test-Path $buildDir)) { New-Item -ItemType Directory -Path $buildDir | Out-Null }

# --- 1. Submodules ----------------------------------------------------------
Write-Step '1/5 Preparing jpegli submodules'
if (-not (Test-Path (Join-Path $jpegliSrc 'CMakeLists.txt'))) {
  if (Test-Path (Join-Path $root '.git')) {
    Write-Host '  initializing jpegli submodule ...'
    & git -C $root submodule update --init --depth 1 --recommend-shallow jpegli
    if ($LASTEXITCODE -ne 0) { Fail 'git submodule update --init jpegli failed' }
  }
}
if (-not (Test-Path (Join-Path $jpegliSrc 'CMakeLists.txt'))) {
  Fail "jpegli source tree not found at $jpegliSrc. Run 'git submodule update --init --depth 1 jpegli' first."
}
$needed = @(
  'third_party/highway', 'third_party/lcms', 'third_party/skcms', 'third_party/libpng',
  'third_party/zlib', 'third_party/libjpeg-turbo', 'third_party/sjpeg'
)
$status = & git -C $jpegliSrc submodule status 2>&1
if ($LASTEXITCODE -ne 0) { Fail 'git submodule status failed' }
$missing = @()
foreach ($line in $status) {
  if ($line -match '^-') {
    $path = ($line -split '\s+')[1]
    if ($needed -contains $path) { $missing += $path }
  }
}
if ($missing.Count -gt 0) {
  Write-Host "  initializing: $($missing -join ', ')"
  & git -C $jpegliSrc submodule update --init --depth 1 --recommend-shallow @missing
  if ($LASTEXITCODE -ne 0) { Fail 'git submodule update failed' }
} else {
  Write-Host '  all required submodules are present'
}

# --- 2. libjpeg-turbo (static, used for JPEG input decoding in cjpegli) -----
Write-Step '2/5 Building libjpeg-turbo (static, for JPEG input support)'
$rootFwd = $root -replace '\\', '/'
$trimInclude = (Join-Path $root 'pljpegli\trim_paths.cmake') -replace '\\', '/'
# /d1trimfile keeps the builder's absolute source paths out of the binaries.
$trimArgs = "-DCMAKE_PROJECT_INCLUDE=`"$trimInclude`" -DPLJPEGLI_TRIM_ROOT=`"$rootFwd`""
$jpegTurboSrc = Join-Path $jpegliSrc 'third_party\libjpeg-turbo'
$jpegTurboBuild = Join-Path $buildDir 'deps\libjpeg-turbo'
$jpegTurboPrefix = (Join-Path $depsDir 'libjpeg-turbo') -replace '\\', '/'
$jpegTurboBuildFwd = $jpegTurboBuild -replace '\\', '/'
$jpegTurboSrcFwd = $jpegTurboSrc -replace '\\', '/'
Invoke-DevStep 'libjpeg-turbo-configure' ("`"$cmake`" -S `"$jpegTurboSrcFwd`" -B `"$jpegTurboBuildFwd`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninja`" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=`"$jpegTurboPrefix`" -DENABLE_SHARED=OFF -DENABLE_STATIC=ON -DWITH_SIMD=OFF -DWITH_TURBOJPEG=OFF -DWITH_TOOLS=OFF -DWITH_TESTS=OFF -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DCMAKE_POLICY_VERSION_MINIMUM=3.5 $trimArgs")
Invoke-DevStep 'libjpeg-turbo-build' ("`"$cmake`" --build `"$jpegTurboBuildFwd`" && `"$cmake`" --install `"$jpegTurboBuildFwd`"")

# --- 3. jpegli tools (cjpegli / djpegli) ------------------------------------
Write-Step '3/5 Building jpegli tools (cjpegli.exe / djpegli.exe)'
$jpegliBuild = Join-Path $buildDir 'jpegli'
$jpegliBuildFwd = $jpegliBuild -replace '\\', '/'
$jpegliSrcFwd = $jpegliSrc -replace '\\', '/'
$jpegLib = (Join-Path $jpegTurboPrefix 'lib/jpeg-static.lib') -replace '\\', '/'
$jpegInc = (Join-Path $jpegTurboPrefix 'include') -replace '\\', '/'
$cfg = @(
  "`"$cmake`" -S `"$jpegliSrcFwd`" -B `"$jpegliBuildFwd`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninja`"",
  '-DCMAKE_BUILD_TYPE=Release',
  '-DBUILD_TESTING=OFF',
  '-DJPEGLI_STATIC=ON',
  '-DJPEGLI_BUNDLE_LIBPNG=ON',
  '-DJPEGLI_ENABLE_DOXYGEN=OFF',
  '-DJPEGLI_ENABLE_MANPAGES=OFF',
  '-DJPEGLI_ENABLE_JNI=OFF',
  '-DJPEGLI_ENABLE_BENCHMARK=OFF',
  '-DJPEGLI_ENABLE_DEVTOOLS=OFF',
  '-DJPEGLI_ENABLE_FUZZERS=OFF',
  '-DJPEGLI_ENABLE_OPENEXR=OFF',
  '-DJPEGLI_ENABLE_SJPEG=ON',
  '-DJPEGLI_ENABLE_SKCMS=OFF',
  # Use libpng's prebuilt pnglibconf.h even when awk is installed on the
  # builder (jpegli's bundled libpng AWK generation path does not pass the
  # real zlib include directory and fails on some CMake/MSVC combinations).
  '-DAWK=FALSE',
  "-DJPEG_LIBRARY=`"$jpegLib`"",
  "-DJPEG_LIBRARY_RELEASE=`"$jpegLib`"",
  "-DJPEG_INCLUDE_DIR=`"$jpegInc`"",
  "-DCMAKE_PREFIX_PATH=`"$jpegTurboPrefix`"",
  '-DCMAKE_POLICY_VERSION_MINIMUM=3.5',
  $trimArgs
) -join ' '
Invoke-DevStep 'jpegli-configure' $cfg
Invoke-DevStep 'jpegli-build' ("`"$cmake`" --build `"$jpegliBuildFwd`" --target cjpegli djpegli --parallel")

# --- 4. pljpegli (PhotoLab-compatible front-end) ----------------------------
Write-Step '4/5 Building pljpegli.exe (front-end)'
$wrapperSrc = (Join-Path $root 'pljpegli') -replace '\\', '/'
$wrapperBuild = (Join-Path $buildDir 'pljpegli') -replace '\\', '/'
Invoke-DevStep 'pljpegli-configure' ("`"$cmake`" -S `"$wrapperSrc`" -B `"$wrapperBuild`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninja`" -DCMAKE_BUILD_TYPE=Release -DJPEGLI_ROOT=`"$jpegliSrcFwd`" -DJPEGLI_BUILD=`"$jpegliBuildFwd`" -DCMAKE_POLICY_VERSION_MINIMUM=3.5 $trimArgs")
Invoke-DevStep 'pljpegli-build' ("`"$cmake`" --build `"$wrapperBuild`" --parallel")

# --- 5. Package dist/ (main) and dist-tools/ (upstream tools) ----------------
Write-Step '5/5 Packaging dist/ and dist-tools/'

# Upstream jpegli information for the jpegli-tools zip.
$jpegliCommit = (& git -C $jpegliSrc rev-parse HEAD 2>$null | Select-Object -First 1)
$jpegliShort = (& git -C $jpegliSrc rev-parse --short=8 HEAD 2>$null | Select-Object -First 1)
$jpegliDate = (& git -C $jpegliSrc show -s --format=%cs HEAD 2>$null | Select-Object -First 1)
if (-not $jpegliCommit) { $jpegliCommit = 'unknown' }
if (-not $jpegliShort) { $jpegliShort = 'unknown' }
if (-not $jpegliDate) { $jpegliDate = 'unknown' }
$jpegliCmake = Get-Content (Join-Path $jpegliSrc 'lib\CMakeLists.txt') -Raw
if ($jpegliCmake -match 'set\(JPEGLI_MAJOR_VERSION\s+(\d+)\)') { $vMajor = $Matches[1] } else { $vMajor = '0' }
if ($jpegliCmake -match 'set\(JPEGLI_MINOR_VERSION\s+(\d+)\)') { $vMinor = $Matches[1] } else { $vMinor = '0' }
if ($jpegliCmake -match 'set\(JPEGLI_PATCH_VERSION\s+(\d+)\)') { $vPatch = $Matches[1] } else { $vPatch = '0' }
$jpegliVersion = "$vMajor.$vMinor.$vPatch"

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText((Join-Path $buildDir 'jpegli-version.txt'), "$jpegliVersion-$jpegliShort", $utf8NoBom)

function Copy-RequiredFile {
  param([string]$Source, [string]$DestDir, [string]$Name)
  if (-not (Test-Path $Source)) { Fail "Missing file: $Source" }
  Copy-Item $Source (Join-Path $DestDir $Name) -Force
}

foreach ($d in @($distDir, $distToolsDir)) {
  if (Test-Path $d) { Remove-Item -Recurse -Force $d }
  New-Item -ItemType Directory -Path $d | Out-Null
  New-Item -ItemType Directory -Path (Join-Path $d 'licenses') | Out-Null
}

$docsSrc = Join-Path $root 'docs'
if (-not (Test-Path $docsSrc)) { Fail "Missing docs directory: $docsSrc" }

# --- Main zip: pljpegli only ---
Copy-RequiredFile (Join-Path $buildDir 'pljpegli\pljpegli.exe') $distDir 'pljpegli.exe'
Copy-RequiredFile (Join-Path $root 'pljpegli\pljpegli.ini') $distDir 'pljpegli.ini'
Copy-RequiredFile (Join-Path $root 'README.md') $distDir 'README.md'
Copy-RequiredFile (Join-Path $root 'LICENSE') $distDir 'LICENSE'
Copy-RequiredFile (Join-Path $root 'common\pltools-common\LICENSE') (Join-Path $distDir 'licenses') 'LICENSE.pltools-common'
Copy-RequiredFile (Join-Path $root 'THIRD_PARTY_NOTICES.md') $distDir 'THIRD_PARTY_NOTICES.md'
Copy-Item $docsSrc (Join-Path $distDir 'docs') -Recurse -Force

# pljpegli.exe links only jpegli + Highway.
$mainLicenses = @(
  @((Join-Path $jpegliSrc 'LICENSE'), 'jpegli-LICENSE'),
  @((Join-Path $jpegliSrc 'PATENTS'), 'jpegli-PATENTS'),
  @((Join-Path $jpegliSrc 'third_party\highway\LICENSE'), 'LICENSE.highway')
)
foreach ($l in $mainLicenses) {
  Copy-RequiredFile $l[0] (Join-Path $distDir 'licenses') $l[1]
}

# Verify that the packaged executable reports the version from VERSION.
$versionOut = (& (Join-Path $distDir 'pljpegli.exe') --version | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or -not $versionOut.StartsWith("pljpegli $pljpegliVersion ")) {
  Fail "binary version check failed: expected 'pljpegli $pljpegliVersion ...', got '$versionOut'"
}

# --- jpegli-tools zip: upstream cjpegli/djpegli (unofficial build) ---
Copy-RequiredFile (Join-Path $jpegliBuild 'tools\cjpegli.exe') $distToolsDir 'cjpegli.exe'
Copy-RequiredFile (Join-Path $jpegliBuild 'tools\djpegli.exe') $distToolsDir 'djpegli.exe'
Copy-RequiredFile (Join-Path $docsSrc 'jpegli-tools.md') $distToolsDir 'README.md'
Copy-RequiredFile (Join-Path $root 'LICENSE') $distToolsDir 'LICENSE'
Copy-RequiredFile (Join-Path $root 'THIRD_PARTY_NOTICES.md') $distToolsDir 'THIRD_PARTY_NOTICES.md'

$versionText = @"
jpegli-tools (unofficial Windows x64 build)

Upstream project : google/jpegli
Upstream version : $jpegliVersion
Upstream commit  : $jpegliCommit
Upstream date    : $jpegliDate
Source           : https://github.com/google/jpegli/tree/$jpegliCommit
Built with       : pljpegli $pljpegliVersion build.ps1 (unmodified upstream source)

This is an UNOFFICIAL build and is not affiliated with, sponsored by, or
endorsed by Google LLC. "jpegli" is the name of Google's upstream project.
License texts are in the licenses\ directory; see THIRD_PARTY_NOTICES.md.
"@
[System.IO.File]::WriteAllText((Join-Path $distToolsDir 'VERSION.txt'), ($versionText -replace "`r`n", "`n") + "`n", $utf8NoBom)

$toolLicenses = @(
  @((Join-Path $jpegliSrc 'LICENSE'), 'jpegli-LICENSE'),
  @((Join-Path $jpegliSrc 'PATENTS'), 'jpegli-PATENTS'),
  @((Join-Path $jpegliSrc 'third_party\highway\LICENSE'), 'LICENSE.highway'),
  @((Join-Path $jpegliSrc 'third_party\lcms\LICENSE'), 'LICENSE.lcms'),
  @((Join-Path $jpegliSrc 'third_party\sjpeg\COPYING'), 'LICENSE.sjpeg'),
  @((Join-Path $jpegliSrc 'third_party\libpng\LICENSE'), 'libpng-LICENSE'),
  @((Join-Path $jpegliSrc 'third_party\zlib\LICENSE'), 'zlib-LICENSE'),
  @((Join-Path $jpegliSrc 'third_party\libjpeg-turbo\LICENSE.md'), 'libjpeg-turbo-LICENSE.md'),
  @((Join-Path $jpegliSrc 'third_party\libjpeg-turbo\README.ijg'), 'libjpeg-turbo-README.ijg'),
  @((Join-Path $jpegliSrc 'third_party\apngdis\LICENSE'), 'LICENSE.apngdis'),
  @((Join-Path $jpegliSrc 'third_party\skcms\LICENSE'), 'skcms-LICENSE')
)
foreach ($l in $toolLicenses) {
  Copy-RequiredFile $l[0] (Join-Path $distToolsDir 'licenses') $l[1]
}

Write-Host ''
Write-Host '  dist\ (main: pljpegli)'
Get-ChildItem $distDir -File | Sort-Object Name | ForEach-Object {
  Write-Host ("    {0,-24} {1,12:N0} bytes" -f $_.Name, $_.Length)
}
Write-Host ("    licenses/                {0} files" -f (Get-ChildItem (Join-Path $distDir 'licenses')).Count)
Write-Host '  dist-tools\ (jpegli-tools, unofficial)'
Get-ChildItem $distToolsDir -File | Sort-Object Name | ForEach-Object {
  Write-Host ("    {0,-24} {1,12:N0} bytes" -f $_.Name, $_.Length)
}
Write-Host ("    licenses/                {0} files" -f (Get-ChildItem (Join-Path $distToolsDir 'licenses')).Count)
Write-Host ("  jpegli-tools version string: {0}-{1} (unofficial)" -f $jpegliVersion, $jpegliShort)
Write-Host ("  pljpegli version: {0}" -f $pljpegliVersion)

# --- Optional tests ----------------------------------------------------------
if (-not $SkipTests) {
  $venvPy = Join-Path $root '.venv\Scripts\python.exe'
  if (Test-Path $venvPy) {
    Write-Step 'Running tests'
    if (-not (Test-Path (Join-Path $root 'tests\data\photo_srgb_16.tif'))) {
      Write-Host '  generating tests/data ...'
      & $venvPy (Join-Path $root 'tests\make_testdata.py')
      if ($LASTEXITCODE -ne 0) { Fail 'tests\make_testdata.py failed' }
    }
    & $venvPy (Join-Path $root 'tests\run_tests.py')
    if ($LASTEXITCODE -ne 0) { Fail 'tests failed' }
  } else {
    Write-Host '(.venv not found: skipping Python tests)'
    Write-Host '  To run tests: python -m venv .venv; .\.venv\Scripts\python.exe -m pip install -r tests\requirements.txt; .\build.ps1'
  }
}

# --- Keep the jpegli submodule clean -----------------------------------------
# zlib's CMake renames third_party/zlib/zconf.h to zconf.h.included during the
# jpegli configure step. Restore it so the submodule worktree stays clean.
$zlibDir = Join-Path $jpegliSrc 'third_party\zlib'
if ((Test-Path (Join-Path $zlibDir '.git')) -and
    (Test-Path (Join-Path $zlibDir 'zconf.h.included')) -and
    -not (Test-Path (Join-Path $zlibDir 'zconf.h'))) {
  & git -C $zlibDir checkout -- zconf.h 2>$null
  if ($LASTEXITCODE -eq 0) {
    Remove-Item (Join-Path $zlibDir 'zconf.h.included') -Force -ErrorAction SilentlyContinue
  }
}

Write-Host ''
Write-Host "Build complete. Binaries are in: $distDir" -ForegroundColor Green

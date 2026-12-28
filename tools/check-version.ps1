#requires -Version 5.1
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
<#
.SYNOPSIS
  Verifies that VERSION, README.md and docs\build.md agree on the version.

.DESCRIPTION
  Run without arguments for the source consistency check used by build.ps1
  and the CI workflow. Use -Tag on a tag build to also verify the tag name.
  Use -Tag ... -RequireHeadTag after tools\release.ps1 has created the tag.

.PARAMETER Tag
  Expected git tag name (for example v0.3.0). Must equal "v" + VERSION.

.PARAMETER RequireHeadTag
  With -Tag, also verify that HEAD is exactly tagged with that tag.
#>
[CmdletBinding()]
param(
  [string]$Tag = '',
  [switch]$RequireHeadTag
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$tool = 'pljpegli'
$errors = New-Object System.Collections.Generic.List[string]

function Add-VersionError([string]$msg) {
  $script:errors.Add($msg)
}

$versionFile = Join-Path $root 'VERSION'
$version = ''
if (-not (Test-Path -LiteralPath $versionFile)) {
  Add-VersionError 'VERSION file not found'
} else {
  $version = ((Get-Content -Raw -LiteralPath $versionFile) -replace "`r`n", "`n").Trim()
}
$semver = '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?(\+[0-9A-Za-z.-]+)?$'
if ($version -notmatch $semver) {
  Add-VersionError "VERSION does not contain a valid SemVer string: '$version'"
}

function Get-SingleVersionMatch([string]$text, [string]$pattern, [string]$what) {
  $m = [regex]::Matches($text, $pattern)
  if ($m.Count -ne 1) {
    Add-VersionError "$what must match exactly once (found $($m.Count))"
    return $null
  }
  return $m[0].Groups[1].Value
}

$readmePath = Join-Path $root 'README.md'
if (-not (Test-Path -LiteralPath $readmePath)) {
  Add-VersionError 'README.md not found'
} else {
  $readme = [System.IO.File]::ReadAllText($readmePath, [System.Text.Encoding]::UTF8)
  $readmeVersion = Get-SingleVersionMatch $readme `
    '\*\*バージョン:\s*([0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?(?:\+[0-9A-Za-z.-]+)?)\*\*' `
    'README.md version line (**バージョン: X**)'
  if ($null -ne $readmeVersion -and $readmeVersion -ne $version) {
    Add-VersionError "README.md version '$readmeVersion' does not match VERSION '$version'"
  }
}

$docsPath = Join-Path $root 'docs\build.md'
if (-not (Test-Path -LiteralPath $docsPath)) {
  Add-VersionError 'docs\build.md not found'
} else {
  $docs = [System.IO.File]::ReadAllText($docsPath, [System.Text.Encoding]::UTF8)
  $docsVersion = Get-SingleVersionMatch $docs `
    '現在のバージョン:\s*\*\*([0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?(?:\+[0-9A-Za-z.-]+)?)\*\*' `
    'docs/build.md current version line (現在のバージョン: **X**)'
  if ($null -ne $docsVersion -and $docsVersion -ne $version) {
    Add-VersionError "docs/build.md version '$docsVersion' does not match VERSION '$version'"
  }
}

if ($Tag) {
  $expected = "v$version"
  if ($Tag -ne $expected) {
    Add-VersionError "tag '$Tag' does not match VERSION '$version' (expected '$expected')"
  }
  if ($RequireHeadTag) {
    $git = Get-Command git -ErrorAction SilentlyContinue
    if (-not $git) {
      Add-VersionError 'git not found (required for -RequireHeadTag)'
    } else {
      $prev = $ErrorActionPreference
      $ErrorActionPreference = 'Continue'
      try {
        $out = & git -C $root describe --tags --exact-match HEAD 2>$null
        $code = $LASTEXITCODE
      } finally {
        $ErrorActionPreference = $prev
      }
      $headTag = ($out | Select-Object -First 1)
      if ($code -ne 0 -or -not $headTag) {
        Add-VersionError "HEAD does not have an exact version tag (expected '$expected')"
      } elseif ($headTag.Trim() -ne $expected) {
        Add-VersionError "HEAD is tagged '$($headTag.Trim())' instead of '$expected'"
      }
    }
  }
} elseif ($RequireHeadTag) {
  Add-VersionError '-RequireHeadTag requires -Tag'
}

if ($errors.Count -gt 0) {
  foreach ($e in $errors) {
    Write-Host "version check: ERROR: $e" -ForegroundColor Red
  }
  exit 1
}
Write-Host "version check: OK ($tool $version)"
exit 0

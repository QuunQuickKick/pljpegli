#requires -Version 5.1
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
<#
.SYNOPSIS
  Updates VERSION and docs, builds/tests, commits and tags a release.

.DESCRIPTION
  Run this script only when a version update has been explicitly requested.
  The default is local-only: nothing is pushed unless -Push is given.

  1. Checks that the working tree is clean and the current branch is main.
  2. Computes the new version, updates VERSION, README.md and docs\build.md.
  3. Runs tools\check-version.ps1 and a full .\build.ps1 (build + tests).
  4. Commits the three files as "Release v<version>" and creates the
     annotated tag "v<version>".
  5. With -Push (and an "origin" remote), pushes main and the tag; pushing
     the tag triggers the GitHub Actions release workflow when the repository
     is published on GitHub.

.PARAMETER Bump
  patch, minor or major. Only allowed when the current VERSION is not a
  pre-release version.

.PARAMETER Version
  Explicit new version (SemVer, for example 0.3.0 or 0.3.0-beta.1).
  Mutually exclusive with -Bump. A leading "v" is accepted.

.PARAMETER Push
  Push main and the new tag to origin after the local release commit/tag.
#>
[CmdletBinding()]
param(
  [ValidateSet('patch', 'minor', 'major')]
  [string]$Bump = '',
  [string]$Version = '',
  [switch]$Push
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$tool = 'pljpegli'
$semver = '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?(\+[0-9A-Za-z.-]+)?$'

function Invoke-Git {
  param([Parameter(ValueFromRemainingArguments = $true)][string[]]$GitArgs)
  $prev = $ErrorActionPreference
  $ErrorActionPreference = 'Continue'
  try {
    $out = & git -C $root @GitArgs 2>&1
    $code = $LASTEXITCODE
  } finally {
    $ErrorActionPreference = $prev
  }
  return [pscustomobject]@{
    Code = $code
    Output = (($out | ForEach-Object { "$_" }) -join "`n").Trim()
  }
}

function Stop-Release([string]$msg) {
  Write-Host "ERROR: $msg" -ForegroundColor Red
  exit 1
}

if (($Bump -and $Version) -or (-not $Bump -and -not $Version)) {
  Stop-Release 'specify exactly one of -Bump patch|minor|major or -Version X.Y.Z'
}

if ((Invoke-Git --version).Code -ne 0) { Stop-Release 'git not found' }
$inside = Invoke-Git rev-parse --is-inside-work-tree
if ($inside.Code -ne 0 -or $inside.Output -ne 'true') {
  Stop-Release 'not inside a git repository'
}
$branch = Invoke-Git rev-parse --abbrev-ref HEAD
if ($branch.Code -ne 0 -or $branch.Output -ne 'main') {
  Stop-Release "releases must be created from branch 'main' (current: '$($branch.Output)')"
}
$status = Invoke-Git status --porcelain
if ($status.Code -ne 0 -or $status.Output) {
  if ($status.Output) { Write-Host $status.Output }
  Stop-Release 'working tree is not clean; commit or stash changes first'
}
if ($Push) {
  $remote = Invoke-Git remote get-url origin
  if ($remote.Code -ne 0 -or -not $remote.Output) {
    Stop-Release "-Push was given but no 'origin' remote is configured"
  }
}

$versionFile = Join-Path $root 'VERSION'
if (-not (Test-Path -LiteralPath $versionFile)) { Stop-Release 'VERSION file not found' }
$current = ([System.IO.File]::ReadAllText($versionFile)).Trim()
if ($current -notmatch $semver) { Stop-Release "current VERSION is invalid: '$current'" }

function ConvertTo-SemVer([string]$v) {
  if ($v -notmatch '^([0-9]+)\.([0-9]+)\.([0-9]+)(?:-([0-9A-Za-z.-]+))?(?:\+[0-9A-Za-z.-]+)?$') {
    throw "invalid SemVer: $v"
  }
  return [pscustomobject]@{
    Major = [int]$Matches[1]
    Minor = [int]$Matches[2]
    Patch = [int]$Matches[3]
    Pre = $Matches[4]
  }
}

function Compare-SemVer([string]$a, [string]$b) {
  $pa = ConvertTo-SemVer $a
  $pb = ConvertTo-SemVer $b
  foreach ($name in 'Major', 'Minor', 'Patch') {
    if ($pa.$name -lt $pb.$name) { return -1 }
    if ($pa.$name -gt $pb.$name) { return 1 }
  }
  if (-not $pa.Pre -and -not $pb.Pre) { return 0 }
  if (-not $pa.Pre) { return 1 }
  if (-not $pb.Pre) { return -1 }
  $ia = $pa.Pre.Split('.')
  $ib = $pb.Pre.Split('.')
  $max = [Math]::Max($ia.Length, $ib.Length)
  for ($i = 0; $i -lt $max; $i++) {
    if ($i -ge $ia.Length) { return -1 }
    if ($i -ge $ib.Length) { return 1 }
    $x = $ia[$i]
    $y = $ib[$i]
    $xn = $x -match '^[0-9]+$'
    $yn = $y -match '^[0-9]+$'
    if ($xn -and $yn) {
      $dx = [long]$x
      $dy = [long]$y
      if ($dx -lt $dy) { return -1 }
      if ($dx -gt $dy) { return 1 }
    } elseif ($xn) {
      return -1
    } elseif ($yn) {
      return 1
    } else {
      $c = [string]::CompareOrdinal($x, $y)
      if ($c -lt 0) { return -1 }
      if ($c -gt 0) { return 1 }
    }
  }
  return 0
}

$newVersion = ''
if ($Version) {
  $newVersion = $Version.Trim()
  if ($newVersion.StartsWith('v') -or $newVersion.StartsWith('V')) {
    $newVersion = $newVersion.Substring(1)
  }
  if ($newVersion -notmatch $semver) {
    Stop-Release "invalid version '$Version' (expected SemVer such as 0.3.0 or 0.3.0-beta.1)"
  }
} else {
  $cur = ConvertTo-SemVer $current
  if ($cur.Pre) {
    Stop-Release "current VERSION '$current' is a pre-release; use -Version explicitly"
  }
  switch ($Bump) {
    'major' { $newVersion = "$($cur.Major + 1).0.0" }
    'minor' { $newVersion = "$($cur.Major).$($cur.Minor + 1).0" }
    'patch' { $newVersion = "$($cur.Major).$($cur.Minor).$($cur.Patch + 1)" }
  }
}
if ((Compare-SemVer $newVersion $current) -le 0) {
  Stop-Release "new version '$newVersion' must be greater than current VERSION '$current'"
}
$tag = "v$newVersion"
if ((Invoke-Git show-ref --verify --quiet "refs/tags/$tag").Code -eq 0) {
  Stop-Release "tag '$tag' already exists"
}

Write-Host "Releasing $tool $current -> $newVersion (tag $tag)"

function Update-VersionText([string]$relativePath, [string]$pattern, [string]$description) {
  $path = Join-Path $root $relativePath
  if (-not (Test-Path -LiteralPath $path)) { throw "$relativePath not found" }
  $text = [System.IO.File]::ReadAllText($path, [System.Text.Encoding]::UTF8)
  $m = [regex]::Matches($text, $pattern)
  if ($m.Count -ne 1) {
    throw "$description must match exactly once in $relativePath (found $($m.Count))"
  }
  $replacement = '${1}' + $newVersion + '${2}'
  $updated = [regex]::Replace($text, $pattern, $replacement)
  [System.IO.File]::WriteAllText($path, $updated, (New-Object System.Text.UTF8Encoding($false)))
}

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
$committed = $false
try {
  [System.IO.File]::WriteAllText($versionFile, "$newVersion`n", $utf8NoBom)
  Update-VersionText 'README.md' `
    '(\*\*バージョン:\s*)[0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?(?:\+[0-9A-Za-z.-]+)?(\*\*)' `
    'README.md version line'
  Update-VersionText 'docs\build.md' `
    '(現在のバージョン:\s*\*\*)[0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?(?:\+[0-9A-Za-z.-]+)?(\*\*)' `
    'docs/build.md current version line'

  $checkScript = Join-Path $root 'tools\check-version.ps1'
  & $checkScript
  if ($LASTEXITCODE -ne 0) { throw 'version consistency check failed' }

  $buildScript = Join-Path $root 'build.ps1'
  & $buildScript
  if ($LASTEXITCODE -ne 0) { throw "build.ps1 failed (exit code $LASTEXITCODE)" }

  $add = Invoke-Git add -- VERSION README.md docs/build.md
  if ($add.Code -ne 0) { throw "git add failed: $($add.Output)" }
  $commit = Invoke-Git commit -m "Release $tag"
  if ($commit.Code -ne 0) { throw "git commit failed: $($commit.Output)" }
  $committed = $true
  $tagResult = Invoke-Git tag -a $tag -m "$tool $tag"
  if ($tagResult.Code -ne 0) { throw "git tag failed: $($tagResult.Output)" }

  & $checkScript -Tag $tag -RequireHeadTag
  if ($LASTEXITCODE -ne 0) { throw 'post-tag version check failed' }
} catch {
  Write-Host "ERROR: $($_.Exception.Message)" -ForegroundColor Red
  if (-not $committed) {
    Write-Host 'Restoring working tree changes (VERSION, README.md, docs\build.md).'
    $restore = Invoke-Git checkout -- VERSION README.md docs/build.md
    if ($restore.Code -ne 0) {
      Write-Host "WARNING: could not restore files: $($restore.Output)" -ForegroundColor Yellow
    }
  } else {
    Write-Host "NOTE: the commit and tag step for $tag already started; inspect 'git log' and 'git tag' before retrying." -ForegroundColor Yellow
  }
  exit 1
}

if ($Push) {
  $pushMain = Invoke-Git push origin main
  if ($pushMain.Code -ne 0) {
    Stop-Release "git push origin main failed: $($pushMain.Output)"
  }
  $pushTag = Invoke-Git push origin "refs/tags/$tag"
  if ($pushTag.Code -ne 0) {
    Stop-Release "git push origin $tag failed: $($pushTag.Output)"
  }
  Write-Host "Pushed main and $tag. GitHub Actions will build and publish the release."
} else {
  Write-Host "Created local commit and tag $tag. Nothing was pushed."
  Write-Host 'To publish later (only when instructed):'
  Write-Host '  git push origin main'
  Write-Host "  git push origin $tag"
}
exit 0

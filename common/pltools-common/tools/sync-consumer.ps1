# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
<#
.SYNOPSIS
  Vendors a fixed commit of the pltools common core into a consumer repository.

.DESCRIPTION
  Exports the requested commit with `git archive`, replaces the vendored
  snapshot and writes a pin file containing the commit, version and SHA-256 of
  every file. Run this from the canonical plcommon repository after committing
  a change there. The consumer working tree is modified but not committed.

  Example (from the plcommon repository):
    .\tools\sync-consumer.ps1 -ConsumerRoot ..\plavif

  Then build and test the consumer and commit the snapshot + pin file update
  together.
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)]
  [string]$ConsumerRoot,
  [string]$Source = '',
  [string]$Ref = 'HEAD',
  [string]$SnapshotRelative = 'common\pltools-common'
)

$ErrorActionPreference = 'Stop'
if (-not $Source) { $Source = Split-Path -Parent $PSScriptRoot }

function Fail([string]$msg) {
  Write-Host "ERROR: $msg" -ForegroundColor Red
  exit 1
}

$Source = [System.IO.Path]::GetFullPath($Source)
$ConsumerRoot = [System.IO.Path]::GetFullPath($ConsumerRoot)
if (-not (Test-Path -LiteralPath $Source -PathType Container)) {
  Fail "common core source repository not found: $Source"
}
if (-not (Test-Path -LiteralPath $ConsumerRoot -PathType Container)) {
  Fail "consumer repository not found: $ConsumerRoot"
}
if (-not (Test-Path -LiteralPath (Join-Path $ConsumerRoot '.git'))) {
  Fail "consumer is not a git working tree: $ConsumerRoot"
}

$refSpec = "${Ref}^{commit}"
$commit = $null
try {
  $commit = & git -C $Source rev-parse --verify $refSpec 2>$null
} catch {
  $commit = $null
}
if ($LASTEXITCODE -ne 0 -or -not $commit) { Fail "cannot resolve commit '$Ref' in $Source" }
$commit = ([string]$commit).Trim()

$dirty = (& git -C $Source status --porcelain)
if ($LASTEXITCODE -ne 0) { Fail 'git status failed in the common core repository' }
if ($dirty) {
  Write-Host 'WARNING: the common core working tree has uncommitted changes; only the committed tree is exported.' -ForegroundColor Yellow
}

$snapshotDir = [System.IO.Path]::GetFullPath((Join-Path $ConsumerRoot $SnapshotRelative))
$commonDir = Split-Path -Parent $snapshotDir
$leaf = Split-Path -Leaf $snapshotDir
$pinFile = Join-Path $commonDir ($leaf + '.pin.json')

$tmpDir = Join-Path ([System.IO.Path]::GetTempPath()) (
  'pltools-common-sync-' + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tmpDir | Out-Null
$zip = Join-Path $tmpDir 'snapshot.zip'
$extract = Join-Path $tmpDir 'snapshot'

try {
  & git -C $Source archive --format=zip --output=$zip $commit
  if ($LASTEXITCODE -ne 0) { Fail 'git archive failed' }
  Expand-Archive -LiteralPath $zip -DestinationPath $extract -Force

  if (-not (Test-Path -LiteralPath (Join-Path $extract 'CMakeLists.txt'))) {
    Fail 'exported tree does not look like the pltools common core'
  }
  $version = ((Get-Content -Raw -LiteralPath (Join-Path $extract 'VERSION')) -replace "`r`n", "`n").Trim()

  $repoUrl = ''
  $remotes = @(& git -C $Source remote)
  if ($LASTEXITCODE -eq 0 -and ($remotes -contains 'origin')) {
    $origin = & git -C $Source remote get-url origin
    if ($LASTEXITCODE -eq 0 -and $origin) { $repoUrl = ([string]$origin).Trim() }
  }

  $files = New-Object System.Collections.Generic.List[object]
  $rootFull = [System.IO.Path]::GetFullPath($extract).TrimEnd('\')
  foreach ($file in Get-ChildItem -LiteralPath $rootFull -Recurse -File -Force) {
    $rel = $file.FullName.Substring($rootFull.Length + 1).Replace('\', '/')
    $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $files.Add([pscustomobject]@{ path = $rel; sha256 = $hash })
  }
  $sorted = $files | Sort-Object -Property path

  $pin = [ordered]@{
    schema = 1
    project = 'pltools-common'
    version = $version
    commit = $commit
    repository = $repoUrl
    files = @($sorted)
  }

  if (-not (Test-Path -LiteralPath $commonDir)) {
    New-Item -ItemType Directory -Path $commonDir | Out-Null
  }
  if (Test-Path -LiteralPath $snapshotDir) {
    Remove-Item -LiteralPath $snapshotDir -Recurse -Force
  }
  Copy-Item -LiteralPath $extract -Destination $snapshotDir -Recurse
  $json = $pin | ConvertTo-Json -Depth 4
  [System.IO.File]::WriteAllText($pinFile, $json + "`r`n", (New-Object System.Text.UTF8Encoding($false)))

  & (Join-Path $snapshotDir 'tools\check-import.ps1') -SnapshotDir $snapshotDir -PinFile $pinFile
  if ($LASTEXITCODE -ne 0) { Fail 'verification of the new snapshot failed' }
  Write-Host "  vendored $version @ $commit into $snapshotDir"
  Write-Host "  pin file: $pinFile"
} finally {
  Remove-Item -LiteralPath $tmpDir -Recurse -Force -ErrorAction SilentlyContinue
}
exit 0

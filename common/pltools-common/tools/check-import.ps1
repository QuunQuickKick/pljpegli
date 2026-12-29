# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
<#
.SYNOPSIS
  Verifies that a vendored pltools common core snapshot matches its pin file.

.DESCRIPTION
  Checks the commit recorded in the pin file, every listed file's SHA-256 and
  that the snapshot contains no unlisted files. Run this from a tool build or
  release script. Exits non-zero on any mismatch.
#>
[CmdletBinding()]
param(
  [string]$SnapshotDir = '',
  [string]$PinFile = ''
)

$ErrorActionPreference = 'Stop'

if (-not $SnapshotDir) { $SnapshotDir = Split-Path -Parent $PSScriptRoot }
if (-not $PinFile) {
  $parent = Split-Path -Parent $SnapshotDir
  $leaf = Split-Path -Leaf $SnapshotDir
  $PinFile = Join-Path $parent ($leaf + '.pin.json')
}

if (-not (Test-Path -LiteralPath $SnapshotDir -PathType Container)) {
  Write-Host "ERROR: common core snapshot directory not found: $SnapshotDir" -ForegroundColor Red
  exit 1
}
if (-not (Test-Path -LiteralPath $PinFile -PathType Leaf)) {
  Write-Host "ERROR: common core pin file not found: $PinFile" -ForegroundColor Red
  exit 1
}

try {
  $pin = Get-Content -Raw -LiteralPath $PinFile | ConvertFrom-Json
} catch {
  Write-Host "ERROR: cannot parse common core pin file: $_" -ForegroundColor Red
  exit 1
}

$errors = New-Object System.Collections.Generic.List[string]
if ($pin.schema -ne 1) {
  $errors.Add("unsupported pin schema '$($pin.schema)'")
}
if ($pin.project -ne 'pltools-common') {
  $errors.Add("unexpected project '$($pin.project)'")
}
if (-not ($pin.commit -match '^[0-9a-f]{40}([0-9a-f]{24})?$')) {
  $errors.Add("invalid commit '$($pin.commit)'")
}
if ($pin.version -notmatch '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?(\+[0-9A-Za-z.-]+)?$') {
  $errors.Add("invalid version '$($pin.version)'")
}

$snapshotRoot = [System.IO.Path]::GetFullPath($SnapshotDir).TrimEnd('\', '/')
$expected = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::Ordinal)
if ($null -ne $pin.files) {
  foreach ($entry in @($pin.files)) {
    $rel = [string]$entry.path
    if ([string]::IsNullOrEmpty($rel) -or $rel.StartsWith('/') -or $rel.StartsWith('\') -or
        $rel.Contains(':') -or $rel.Split(@('/', '\')) -contains '..') {
      $errors.Add("invalid file path in pin: '$rel'")
      continue
    }
    $relUnix = $rel.Replace('\', '/')
    if (-not $expected.Add($relUnix)) {
      $errors.Add("duplicate file in pin: '$relUnix'")
      continue
    }
    $full = [System.IO.Path]::GetFullPath((Join-Path $snapshotRoot $relUnix))
    if (-not $full.StartsWith($snapshotRoot + [System.IO.Path]::DirectorySeparatorChar)) {
      $errors.Add("file escapes the snapshot: '$relUnix'")
      continue
    }
    if (-not (Test-Path -LiteralPath $full -PathType Leaf)) {
      $errors.Add("missing file: '$relUnix'")
      continue
    }
    $hash = (Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($hash -ne ([string]$entry.sha256).ToLowerInvariant()) {
      $errors.Add("hash mismatch: '$relUnix'")
    }
  }
} else {
  $errors.Add('pin file has no files list')
}

foreach ($file in Get-ChildItem -LiteralPath $snapshotRoot -Recurse -File -Force) {
  $rel = $file.FullName.Substring($snapshotRoot.Length + 1).Replace('\', '/')
  if (-not $expected.Contains($rel)) {
    $errors.Add("unexpected file in snapshot: '$rel'")
  }
}

if ($errors.Count -gt 0) {
  foreach ($e in $errors) { Write-Host "ERROR: $e" -ForegroundColor Red }
  Write-Host "Common core snapshot check failed ($($errors.Count) error(s))." -ForegroundColor Red
  exit 1
}

Write-Host "  common core: $($pin.version) @ $($pin.commit) ($($expected.Count) files verified)"
exit 0

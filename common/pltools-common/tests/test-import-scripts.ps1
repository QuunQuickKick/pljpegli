# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
<#
.SYNOPSIS
  Tests tools/sync-consumer.ps1 and tools/check-import.ps1 in a temporary
  consumer repository.

.DESCRIPTION
  Uses only temporary directories and never modifies the working tree.
  Run from the plcommon repository after committing the changes to test.
#>
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$syncScript = Join-Path $root 'tools\sync-consumer.ps1'
$checkScript = Join-Path $root 'tools\check-import.ps1'
$powershell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
$failures = 0

function Check([bool]$condition, [string]$message) {
  if ($condition) {
    Write-Host "ok  $message"
  } else {
    Write-Host "FAIL $message" -ForegroundColor Red
    $script:failures++
  }
}

function Run-Script([string]$path, [string[]]$arguments) {
  & $powershell -NoProfile -ExecutionPolicy Bypass -File $path @arguments | Out-Host
  return $LASTEXITCODE
}

$tempBase = Join-Path ([System.IO.Path]::GetTempPath()) (
  'pltools-common-import-test-' + [System.Guid]::NewGuid().ToString('N'))
$consumer = Join-Path $tempBase 'consumer'
$snapshot = Join-Path $consumer 'common\pltools-common'
$pinFile = Join-Path $consumer 'common\pltools-common.pin.json'

try {
  New-Item -ItemType Directory -Path $consumer -Force | Out-Null
  & git -C $consumer init -q
  if ($LASTEXITCODE -ne 0) { throw 'git init failed' }

  # Normal sync and verification.
  $code = Run-Script $syncScript @('-ConsumerRoot', $consumer, '-Source', $root, '-Ref', 'HEAD')
  Check ($code -eq 0) 'sync succeeds'
  Check (Test-Path -LiteralPath $snapshot -PathType Container) 'snapshot directory exists'
  Check (Test-Path -LiteralPath $pinFile -PathType Leaf) 'pin file exists'
  Check (-not (Test-Path -LiteralPath (Join-Path $snapshot '.github'))) 'repository-only .github is not vendored'
  $code = Run-Script $checkScript @('-SnapshotDir', $snapshot, '-PinFile', $pinFile)
  Check ($code -eq 0) 'check passes after sync'

  $pin = Get-Content -Raw -LiteralPath $pinFile | ConvertFrom-Json
  Check ($pin.project -eq 'pltools-common') 'pin project is correct'
  Check ($pin.files.Count -gt 5) 'pin lists the snapshot files'
  $pinText = Get-Content -Raw -LiteralPath $pinFile
  Check ($pinText -notmatch '[A-Za-z]:\\' -and $pinText -notmatch '\\\\') 'pin contains no absolute paths'
  Check (($pin.repository -eq '') -or
         ([string]$pin.repository -match '^(https://|ssh://|git@)[^\s]+$')) 'pin repository is empty or a public URL'

  # Modified file must be detected.
  Add-Content -LiteralPath (Join-Path $snapshot 'README.md') -Value 'tamper'
  $code = Run-Script $checkScript @('-SnapshotDir', $snapshot, '-PinFile', $pinFile)
  Check ($code -ne 0) 'modified file is rejected'

  # Extra file must be detected.
  $code = Run-Script $syncScript @('-ConsumerRoot', $consumer, '-Source', $root, '-Ref', 'HEAD')
  Check ($code -eq 0) 're-sync succeeds'
  Set-Content -LiteralPath (Join-Path $snapshot 'extra.txt') -Value 'extra'
  $code = Run-Script $checkScript @('-SnapshotDir', $snapshot, '-PinFile', $pinFile)
  Check ($code -ne 0) 'unexpected extra file is rejected'

  # Path traversal in the pin must be rejected.
  $code = Run-Script $syncScript @('-ConsumerRoot', $consumer, '-Source', $root, '-Ref', 'HEAD')
  Check ($code -eq 0) 'second re-sync succeeds'
  $pin = Get-Content -Raw -LiteralPath $pinFile | ConvertFrom-Json
  $pin.files[0].path = '../escape.txt'
  [System.IO.File]::WriteAllText($pinFile, ($pin | ConvertTo-Json -Depth 4) + "`n",
                                 (New-Object System.Text.UTF8Encoding($false)))
  $code = Run-Script $checkScript @('-SnapshotDir', $snapshot, '-PinFile', $pinFile)
  Check ($code -ne 0) 'path traversal in pin is rejected'

  # Unsafe destination must be rejected without touching files outside.
  $outside = Join-Path $tempBase 'outside'
  $code = Run-Script $syncScript @('-ConsumerRoot', $consumer, '-Source', $root,
                                   '-Ref', 'HEAD', '-SnapshotRelative', '..\outside')
  Check ($code -ne 0) 'snapshot path escaping the consumer is rejected'
  Check (-not (Test-Path -LiteralPath $outside)) 'rejected destination is not created'

  # A local filesystem origin must never be copied into the pin file.
  $clone = Join-Path $tempBase 'source-clone'
  & git clone -q $root $clone
  if ($LASTEXITCODE -ne 0) { throw 'git clone failed' }
  & git -C $clone remote set-url origin $root
  if ($LASTEXITCODE -ne 0) { throw 'git remote set-url failed' }
  $consumer2 = Join-Path $tempBase 'consumer2'
  New-Item -ItemType Directory -Path $consumer2 -Force | Out-Null
  & git -C $consumer2 init -q
  $code = Run-Script $syncScript @('-ConsumerRoot', $consumer2, '-Source', $clone, '-Ref', 'HEAD')
  Check ($code -eq 0) 'sync from a local clone succeeds'
  $pin2Path = Join-Path $consumer2 'common\pltools-common.pin.json'
  if (Test-Path -LiteralPath $pin2Path) {
    $pin2 = Get-Content -Raw -LiteralPath $pin2Path | ConvertFrom-Json
    Check ([string]$pin2.repository -eq '') 'local origin path is not recorded in the pin'
    $pin2Text = Get-Content -Raw -LiteralPath $pin2Path
    Check ($pin2Text -notmatch '[A-Za-z]:\\') 'pin from local clone has no absolute path'
  } else {
    Check $false 'pin file for local clone exists'
  }

  # A public https origin is recorded and accepted by the check script.
  & git -C $clone remote set-url origin 'https://github.com/example/pltools-common.git'
  if ($LASTEXITCODE -ne 0) { throw 'git remote set-url (https) failed' }
  $consumer3 = Join-Path $tempBase 'consumer3'
  New-Item -ItemType Directory -Path $consumer3 -Force | Out-Null
  & git -C $consumer3 init -q
  $code = Run-Script $syncScript @('-ConsumerRoot', $consumer3, '-Source', $clone, '-Ref', 'HEAD')
  Check ($code -eq 0) 'sync with a public https origin succeeds'
  $pin3Path = Join-Path $consumer3 'common\pltools-common.pin.json'
  if (Test-Path -LiteralPath $pin3Path) {
    $pin3 = Get-Content -Raw -LiteralPath $pin3Path | ConvertFrom-Json
    Check ([string]$pin3.repository -eq 'https://github.com/example/pltools-common.git') 'public https origin is recorded'
    $code = Run-Script $checkScript @('-SnapshotDir', (Join-Path $consumer3 'common\pltools-common'),
                                      '-PinFile', $pin3Path)
    Check ($code -eq 0) 'check accepts the recorded public origin'
  } else {
    Check $false 'pin file for public origin exists'
  }
} finally {
  Remove-Item -LiteralPath $tempBase -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures -ne 0) {
  Write-Host "$failures import script test(s) failed" -ForegroundColor Red
  exit 1
}
Write-Host 'all import script tests passed'
exit 0

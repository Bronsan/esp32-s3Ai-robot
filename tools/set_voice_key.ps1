# Write the SiliconFlow key into the device-local, git-ignored header.
# The key is read with a hidden prompt; this script never prints it and never
# writes a log.  Only a length bucket is reported.
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$paths = @(
  (Join-Path $root 'firmware\stage8b_direct_probe\voice_secrets.h'),
  (Join-Path $root 'firmware\stage7k_home_status\voice_secrets.h')
)

$secure = Read-Host -AsSecureString 'SiliconFlow API key (hidden)'
$b = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
try {
  $key = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($b)
} finally {
  [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($b)
}

if ([string]::IsNullOrWhiteSpace($key)) {
  Write-Output '[key] empty; nothing written'
  exit 1
}
if ($key -match '["\\\r\n\t]') {
  Write-Output '[key] contains a quote, backslash or control character; nothing written'
  exit 1
}

$content = @"
#pragma once

// LOCAL SECRET - git-ignored.  Never print, screenshot, log, or commit.
#define SILICONFLOW_API_KEY "$key"
"@

foreach ($path in $paths) {
  [System.IO.File]::WriteAllText($path, $content, (New-Object System.Text.UTF8Encoding($false)))
}
$bucket = if ($key.Length -lt 40) { 'short' } elseif ($key.Length -lt 80) { 'normal' } else { 'long' }
Write-Output ("[key] written=2 targets=stage8b,stage7k length_bucket=" + $bucket)

$key = ''
$secure = $null
[GC]::Collect()

# Download the official esp-sr 2.6.2 component archive into a dedicated folder.
# The archive is large (~182 MB); it contains the model data and movemodel.py.
$ErrorActionPreference = 'Stop'

$root = Join-Path (Split-Path -Parent $PSScriptRoot) 'third_party\esp-sr-2.6.2'
New-Item -ItemType Directory -Force -Path $root | Out-Null
$out = Join-Path $root 'esp-sr-2.6.2.tgz'
$url = 'https://components.espressif.com/api/downloads/?object_type=component&object_id=86102050-98f4-46d7-b16f-60758804f658'

Write-Output ("[download] start " + (Get-Date -Format "HH:mm:ss"))
& curl.exe --ssl-no-revoke -L --fail --retry 3 --retry-delay 3 --connect-timeout 20 --max-time 3600 -o $out $url
if ($LASTEXITCODE -ne 0) { throw ("curl failed exit=" + $LASTEXITCODE) }

$f = Get-Item -LiteralPath $out
Write-Output ("[download] ok path=" + $f.FullName + " bytes=" + $f.Length)
Get-FileHash -Algorithm SHA256 -LiteralPath $out | ForEach-Object {
  Write-Output ("[sha256] " + $_.Hash.ToLower())
}

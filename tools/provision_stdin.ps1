param(
  [string]$Port = 'COM4',
  [int]$Baud = 115200,
  [int]$WaitSeconds = 35
)

# Same protocol as provision_wifi.ps1, but the SSID and password arrive on
# stdin (line 1 = SSID, line 2 = password) so they never appear on a command
# line or in the console.  Only device output is echoed; credentials are
# never printed or written to disk.
$ErrorActionPreference = 'Stop'

$ssid = [Console]::In.ReadLine()
$pass = [Console]::In.ReadLine()
if ([string]::IsNullOrEmpty($ssid)) { Write-Output '[provision] empty SSID; cancelled'; exit 1 }
if ($null -eq $pass) { $pass = '' }

$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$sp.ReadTimeout = 500
$sp.NewLine = "`n"
$sp.Encoding = [System.Text.Encoding]::UTF8

function Read-Until([string]$needle, [int]$seconds) {
  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  while ($sw.ElapsedMilliseconds -lt ($seconds * 1000)) {
    try {
      $line = $sp.ReadLine()
      Write-Output $line
      if ($line -like "*$needle*") { return $true }
    } catch [System.TimeoutException] {
    }
  }
  return $false
}

try {
  try { $sp.DtrEnable = $false; $sp.RtsEnable = $false } catch {}
  $sp.Open()
  Start-Sleep -Milliseconds 300

  $ready = $false
  for ($i = 0; $i -lt 12 -and -not $ready; $i++) {
    $sp.WriteLine('prov')
    $ready = Read-Until 'PROV ready=1' 5
  }
  if (-not $ready) {
    Write-Output '[provision] device did not answer; is the 7K firmware running on this port?'
    exit 1
  }

  $sp.WriteLine($ssid)
  if (-not (Read-Until 'PROV ssid_received=1' 10)) {
    Write-Output '[provision] device did not accept the SSID line'
    exit 1
  }

  $sp.WriteLine($pass)

  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  $done = $false
  $ok = $false
  while ($sw.ElapsedMilliseconds -lt ($WaitSeconds * 1000)) {
    try {
      $line = $sp.ReadLine()
      Write-Output $line
      if ($line -like 'PROV ok=1*') { $ok = $true }
      if ($line -like 'PROV done=1*') { $done = $true; break }
    } catch [System.TimeoutException] {
    }
  }
  $ssid = ''
  $pass = ''
  [GC]::Collect()

  if ($done -and $ok) {
    Write-Output '[provision] connected and saved to NVS'
  } else {
    Write-Output '[provision] connect did not succeed; old credentials remain'
    exit 1
  }
} finally {
  if ($sp.IsOpen) { $sp.Close() }
  $sp.Dispose()
}

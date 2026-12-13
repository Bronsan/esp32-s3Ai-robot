param(
  [string]$Port = 'COM4',
  [int]$Baud = 115200
)

# Local-only Wi-Fi provisioning for the stage8b probe.  The SSID and password
# are read with hidden prompts and sent over USB serial; this script never
# prints them and never writes them to a log file.  The probe stores them in
# NVS only after a successful association.
$ErrorActionPreference = 'Stop'

function Unmask([Security.SecureString]$s) {
  $b = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($s)
  try { return [Runtime.InteropServices.Marshal]::PtrToStringBSTR($b) }
  finally { [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($b) }
}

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
  # Collect the credentials before opening the port: the device only waits
  # 120 s per line, and a hidden prompt can sit unanswered much longer.
  $ssidSecure = Read-Host -AsSecureString 'Wi-Fi SSID (hidden)'
  $ssid = Unmask $ssidSecure
  if ([string]::IsNullOrEmpty($ssid)) {
    Write-Output '[provision] empty SSID; cancelled'
    exit 1
  }
  $passSecure = Read-Host -AsSecureString 'Wi-Fi password (hidden; empty = open network)'
  $pass = Unmask $passSecure

  try { $sp.DtrEnable = $false; $sp.RtsEnable = $false } catch {}
  $sp.Open()
  Start-Sleep -Milliseconds 300

  # The probe may still be in its 30 s SNTP wait; retry `prov` until it answers.
  $ready = $false
  for ($i = 0; $i -lt 12 -and -not $ready; $i++) {
    $sp.WriteLine('prov')
    $ready = Read-Until 'PROV ready=1' 5
  }
  if (-not $ready) {
    Write-Output '[provision] probe did not answer; is the 7K firmware running on this port?'
    exit 1
  }

  $sp.WriteLine($ssid)
  if (-not (Read-Until 'PROV ssid_received=1' 10)) {
    Write-Output '[provision] probe did not accept the SSID line'
    exit 1
  }

  $sp.WriteLine($pass)

  # Expected: PROV ok=1 ip=... rssi=... saved=1 then PROV done=1 ok=1
  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  $done = $false
  while ($sw.ElapsedMilliseconds -lt 30000) {
    try {
      $line = $sp.ReadLine()
      Write-Output $line
      if ($line -like 'PROV ok=1*') { $done = $true }
      if ($line -like 'PROV done=1*') { break }
    } catch [System.TimeoutException] {
    }
  }
  $ssid = ''
  $pass = ''
  $ssidSecure = $null
  $passSecure = $null
  [GC]::Collect()

  if ($done) {
    Write-Output '[provision] connected and saved to NVS'
  } else {
    Write-Output '[provision] connect did not succeed; old credentials remain'
    exit 1
  }
} finally {
  if ($sp.IsOpen) { $sp.Close() }
  $sp.Dispose()
}

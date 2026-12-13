param(
  [string]$Port = 'COM4',
  [int]$Baud = 115200,
  [int]$Attempts = 10,
  [string]$OutFile = 'logs/stage8b_asr_retry.log',
  [string]$ProbeCommand = 'asr',
  [string]$SuccessPattern = '*ASR text=*'
)

# Repeatedly ask the stage8b probe to run $ProbeCommand until a success line
# arrives (ASR text for `asr`, TTS code=200 for `round`).  Each attempt opens a
# fresh 5 s wake window; silent attempts produce CAPTURE speech=0 locally and
# never call the cloud.  The log contains only probe output (no credentials).
$ErrorActionPreference = 'Stop'

$full = [System.IO.Path]::GetFullPath((Join-Path (Get-Location) $OutFile))
$dir = [System.IO.Path]::GetDirectoryName($full)
if (!(Test-Path -LiteralPath $dir)) {
  New-Item -ItemType Directory -Path $dir | Out-Null
}

$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$sp.ReadTimeout = 500
$sp.NewLine = "`n"
$sp.Encoding = [System.Text.Encoding]::UTF8

$writer = $null
$ok = $false
try {
  try { $sp.DtrEnable = $false; $sp.RtsEnable = $false } catch {}
  $sp.Open()
  Start-Sleep -Milliseconds 250

  $writer = New-Object System.IO.StreamWriter($full, $false, [System.Text.Encoding]::UTF8)
  $writer.AutoFlush = $true
  $writer.WriteLine("=== asr_retry port=$Port cmd=$ProbeCommand attempts=$Attempts start=$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') ===")

  for ($n = 1; $n -le $Attempts -and -not $ok; $n++) {
    $line = "--- attempt $n/$Attempts $(Get-Date -Format 'HH:mm:ss') ---"
    $writer.WriteLine($line)
    Write-Output $line

    $sp.WriteLine($ProbeCommand)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $attemptDone = $false
    while ($sw.ElapsedMilliseconds -lt 45000 -and -not $attemptDone) {
      try {
        $line = $sp.ReadLine()
      } catch [System.TimeoutException] {
        continue
      }
      $writer.WriteLine($line)
      Write-Output $line
      if ($line -like $SuccessPattern) { $ok = $true; $attemptDone = $true }
      elseif ($line -like '*ERR code=*') { $attemptDone = $true }
    }
    if (-not $ok) { Start-Sleep -Milliseconds 800 }
  }
} finally {
  if ($writer) {
    $writer.WriteLine("=== asr_retry ok=$([int]$ok) end=$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') ===")
    $writer.Dispose()
  }
  if ($sp.IsOpen) { $sp.Close() }
  $sp.Dispose()
}

if ($ok) { Write-Output '[asr] success'; exit 0 }
Write-Output '[asr] no transcript after all attempts'
exit 1

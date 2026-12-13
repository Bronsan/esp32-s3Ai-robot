param(
  [string]$Port = 'COM4',
  [int]$Baud = 115200,
  [int]$Seconds = 600,
  [string]$OutFile = 'logs/stage7j_run.log',
  [switch]$Reset
)

# Live serial capture for a manual walkthrough.  Unlike serial_capture.ps1 this
# streams each line to disk with AutoFlush, so the log can be inspected while
# the user is still touching the screen.  -Reset pulses RTS once at the start;
# without it the board keeps running.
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
try {
  try { $sp.DtrEnable = $false; $sp.RtsEnable = $false } catch {}
  $sp.Open()
  Start-Sleep -Milliseconds 200

  if ($Reset) {
    # RTS -> EN, DTR kept high so GPIO0 is not pulled low.
    $sp.DtrEnable = $false
    $sp.RtsEnable = $true
    Start-Sleep -Milliseconds 150
    $sp.RtsEnable = $false
  }

  $writer = New-Object System.IO.StreamWriter($full, $true, [System.Text.Encoding]::UTF8)
  $writer.AutoFlush = $true
  $header = "=== capture port=$Port baud=$Baud start=$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') ==="
  $writer.WriteLine($header)
  Write-Output $header

  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  while ($sw.ElapsedMilliseconds -lt ($Seconds * 1000)) {
    try {
      $line = $sp.ReadLine()
      $writer.WriteLine($line)
      Write-Output $line
    } catch [System.TimeoutException] {
      # keep listening until the deadline
    }
  }
  $footer = "=== capture end=$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') ==="
  $writer.WriteLine($footer)
  Write-Output $footer
  Write-Output ("[saved] " + $full)
} finally {
  if ($writer) { $writer.Dispose() }
  if ($sp.IsOpen) { $sp.Close() }
  $sp.Dispose()
}

param(
  [string]$Port = 'COM4',
  [int]$Baud = 115200,
  [string]$Command = 'net',
  [int]$DelaySeconds = 0,
  [int]$Seconds = 30,
  [string]$OutFile = 'logs/stage8b_probe.log'
)

# Send one serial line to the probe and stream the reply to disk.  DTR/RTS are
# both held low so opening the port does not reset the board.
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
  Start-Sleep -Milliseconds 250

  $writer = New-Object System.IO.StreamWriter($full, $true, [System.Text.Encoding]::UTF8)
  $writer.AutoFlush = $true
  $header = "=== send port=$Port cmd=$Command start=$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') ==="
  $writer.WriteLine($header)
  Write-Output $header

  if ($DelaySeconds -gt 0) {
    $dw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($dw.ElapsedMilliseconds -lt ($DelaySeconds * 1000)) {
      try {
        $line = $sp.ReadLine()
        $writer.WriteLine($line)
        Write-Output $line
      } catch [System.TimeoutException] {
        # keep waiting; boot lines are still being captured
      }
    }
  }

  $sp.WriteLine($Command)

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
  $footer = "=== send end=$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') ==="
  $writer.WriteLine($footer)
  Write-Output $footer
  Write-Output ("[saved] " + $full)
} finally {
  if ($writer) { $writer.Dispose() }
  if ($sp.IsOpen) { $sp.Close() }
  $sp.Dispose()
}

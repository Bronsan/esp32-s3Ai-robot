param(
  [string]$Port = 'COM4',
  [int]$Baud = 115200,
  [int]$Seconds = 10,
  [string]$OutFile = ''
)

$ErrorActionPreference = 'Stop'
$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$sp.ReadTimeout = 500
$sp.NewLine = "`n"
$sp.Encoding = [System.Text.Encoding]::UTF8

try {
  $sp.Open()
  Start-Sleep -Milliseconds 200

  # Reset the board: RTS -> EN (low then release), DTR -> GPIO0 kept high.
  $sp.DtrEnable = $false
  $sp.RtsEnable = $true
  Start-Sleep -Milliseconds 150
  $sp.RtsEnable = $false

  $lines = New-Object System.Collections.Generic.List[string]
  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  while ($sw.ElapsedMilliseconds -lt ($Seconds * 1000)) {
    try {
      $line = $sp.ReadLine()
      $lines.Add($line)
      Write-Output $line
    } catch [System.TimeoutException] {
      # keep listening until the deadline
    }
  }

  if ($OutFile) {
    $lines | Set-Content -LiteralPath $OutFile -Encoding UTF8
    Write-Output ("[saved] " + $OutFile)
  }
} finally {
  if ($sp.IsOpen) { $sp.Close() }
  $sp.Dispose()
}

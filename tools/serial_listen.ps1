param(
  [string]$Port = 'COM4',
  [int]$Baud = 115200,
  [int]$Seconds = 60,
  [Parameter(Mandatory = $true)][string]$OutFile
)

# Read-only serial capture: never toggles DTR/RTS, so the board keeps running
# and the page on screen is not disturbed.  Lines go to OutFile (UTF-8) and to
# stdout.
$ErrorActionPreference = 'Stop'
$enc = New-Object System.Text.UTF8Encoding($false)
$sw = [System.IO.StreamWriter]::new($OutFile, $false, $enc)
$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$sp.ReadTimeout = 500
$sp.NewLine = "`n"
$sp.Encoding = [System.Text.Encoding]::UTF8

try {
  $sp.Open()
  Start-Sleep -Milliseconds 100
  $sw.WriteLine("# listen_start " + (Get-Date -Format "yyyy-MM-dd HH:mm:ss"))
  $sw.Flush()
  $swTimer = [System.Diagnostics.Stopwatch]::StartNew()
  while ($swTimer.ElapsedMilliseconds -lt ($Seconds * 1000)) {
    try {
      $line = $sp.ReadLine()
      $sw.WriteLine($line)
      $sw.Flush()
    } catch [System.TimeoutException] {
    }
  }
  $sw.WriteLine("# listen_end")
} finally {
  if ($sp.IsOpen) { $sp.Close() }
  $sw.Close()
  $sp.Dispose()
}

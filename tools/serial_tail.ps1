# Append COM4 output to a log until Ctrl-C; never resets the board.
# Used to keep a voice round recorded while the user interacts with the screen.
param(
  [string]$Port = 'COM4',
  [int]$Baud = 115200,
  [Parameter(Mandatory = $true)][string]$OutFile,
  [switch]$Reset
)

$ErrorActionPreference = 'Stop'
$enc = New-Object System.Text.UTF8Encoding($false)
$sw = [System.IO.StreamWriter]::new($OutFile, $true, $enc)
$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$sp.ReadTimeout = 500
$sp.Encoding = [System.Text.Encoding]::UTF8

try {
  $sp.Open()
  if ($Reset) {
    # RTS drives EN on this board; DTR low keeps GPIO0 high so it boots flash.
    $sp.DtrEnable = $false
    $sp.RtsEnable = $true
    Start-Sleep -Milliseconds 150
    $sp.RtsEnable = $false
    Start-Sleep -Milliseconds 100
  }
  $sw.WriteLine("# tail_start " + (Get-Date -Format "yyyy-MM-dd HH:mm:ss"))
  $sw.Flush()
  Write-Output ("[tail] " + $Port + " -> " + $OutFile + " (Ctrl-C to stop)")
  while ($true) {
    try {
      $line = $sp.ReadLine()
      $sw.WriteLine($line)
      $sw.Flush()
    } catch [System.TimeoutException] {
      # keep waiting; the board may be quiet between status lines
    }
  }
} finally {
  if ($sp.IsOpen) { $sp.Close() }
  $sw.Close()
}

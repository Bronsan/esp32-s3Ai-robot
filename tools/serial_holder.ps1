# Diagnostic: list processes whose command line mentions the serial tools or a
# common serial consumer, and test whether COM4 can be opened right now.
$ErrorActionPreference = 'Stop'

try {
  $p = New-Object System.IO.Ports.SerialPort 'COM4', 115200, 'None', 8, 'One'
  $p.Open()
  Write-Output 'COM4 open=1'
  $p.Close()
  $p.Dispose()
} catch {
  Write-Output ('COM4 open=0 reason=' + $_.Exception.Message)
}

$patterns = 'serial_|COM4|arduino|putty|esptool|python'
Get-CimInstance Win32_Process | ForEach-Object {
  if ($_.CommandLine -and $_.CommandLine -match $patterns -and $_.ProcessId -ne $PID) {
    Write-Output ('pid={0} name={1}' -f $_.ProcessId, $_.Name)
    Write-Output ('  cmd=' + $_.CommandLine)
  }
}

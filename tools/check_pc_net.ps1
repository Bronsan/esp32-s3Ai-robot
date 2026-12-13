$ErrorActionPreference = 'Stop'

# Diagnostic only: report whether this PC can reach TCP 443 and whether a
# Wi-Fi adapter is up.  Never print the SSID or any credential.
$tcp = Test-NetConnection -ComputerName api.siliconflow.cn -Port 443 -InformationLevel Quiet -WarningAction SilentlyContinue
Write-Output ("pc_tcp443=" + [int]$tcp)

$wifi = Get-NetAdapter | Where-Object { $_.PhysicalMediaType -like '*802.11*' }
foreach ($a in $wifi) {
  Write-Output ("wifi_adapter=" + $a.Status)
}

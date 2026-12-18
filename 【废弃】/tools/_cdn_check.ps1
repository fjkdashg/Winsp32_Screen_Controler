$tmp = Join-Path $env:TEMP '_cdn_check.bin'
Invoke-WebRequest -Uri 'https://cdn.jsdelivr.net/gh/fjkdashg/Winsp32_Screen_Controler@v17.1.4/firmware/Winsp32_Screen_Controler_v17.1.4_ota.bin' -OutFile $tmp -UseBasicParsing -TimeoutSec 60
$local = Get-FileHash 'f:\WorkBuddy_Project\display-auto-rotate\firmware\Winsp32_Screen_Controler_v17.1.4_ota.bin' -Algorithm SHA256
$cdn = Get-FileHash $tmp -Algorithm SHA256
Write-Output ("cdn size: " + (Get-Item $tmp).Length)
Write-Output ("local sha: " + $local.Hash)
Write-Output ("cdn   sha: " + $cdn.Hash)
Write-Output ("match: " + ($local.Hash -eq $cdn.Hash))
Remove-Item $tmp -Force

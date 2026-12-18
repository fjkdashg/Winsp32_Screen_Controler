# 验证 Windows 是否认出 HID 传感器
# 用法：插上板子后，在 PowerShell 里执行
#   powershell -ExecutionPolicy Bypass -File .\check_windows_sensor.ps1

Write-Host "`n=== 1. 传感器类设备 ===" -ForegroundColor Cyan
$sensors = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
    Where-Object { $_.Class -eq 'Sensor' }
if ($sensors) {
    $sensors | Format-Table Status, FriendlyName, InstanceId -AutoSize
} else {
    Write-Host "  未发现任何 Sensor 类设备" -ForegroundColor Yellow
}

Write-Host "`n=== 2. 本工程的 HID 设备（VID_303A PID_1001）===" -ForegroundColor Cyan
$hid = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
    Where-Object { $_.InstanceId -like '*VID_303A*PID_1001*' }
if ($hid) {
    $hid | Format-Table Status, Class, FriendlyName, InstanceId -AutoSize
} else {
    Write-Host "  未发现 VID_303A / PID_1001 设备" -ForegroundColor Yellow
    Write-Host "  检查：用的是板子的 Type-C 口吗？线是数据线而不是纯充电线吗？" -ForegroundColor DarkGray
}

Write-Host "`n=== 3. 传感器服务 ===" -ForegroundColor Cyan
Get-Service SensorService, SensorDataService -ErrorAction SilentlyContinue |
    Format-Table Name, Status, StartType -AutoSize

Write-Host "`n=== 4. 自动旋转注册表 ===" -ForegroundColor Cyan
$ar = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\AutoRotation'
if (Test-Path -LiteralPath $ar) {
    Get-ItemProperty -LiteralPath $ar |
        Select-Object Enable, SlateEnable, LastOrientation, SensorPresent |
        Format-List
    if (-not (Get-ItemProperty -LiteralPath $ar).PSObject.Properties.Name.Contains('SensorPresent')) {
        Write-Host "  注意：SensorPresent 值不存在 —— 系统当前不认为本机有方向传感器" -ForegroundColor Yellow
    }
} else {
    Write-Host "  AutoRotation 键不存在（这台机器可能被判定为不支持旋转）" -ForegroundColor Yellow
}

Write-Host "`n=== 5. 机器形态 ===" -ForegroundColor Cyan
Get-CimInstance -ClassName Win32_ComputerSystem -ErrorAction SilentlyContinue |
    Select-Object Manufacturer, Model, PCSystemType | Format-List
Get-CimInstance -ClassName Win32_SystemEnclosure -ErrorAction SilentlyContinue |
    Select-Object ChassisTypes | Format-List

Write-Host "`n提示：PCSystemType=2(Mobile) 且 ChassisTypes=10(Notebook) 时，" -ForegroundColor DarkGray
Write-Host "Windows 往往认为这是笔记本、不需要自动旋转。" -ForegroundColor DarkGray
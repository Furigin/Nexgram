# Останавливает мост, запущенный через start_ayugram_bridge.ps1
$pidFile = Join-Path $PSScriptRoot "data\bridge.pid"
if (Test-Path $pidFile) {
    $bridgePid = Get-Content $pidFile
    Stop-Process -Id $bridgePid -ErrorAction SilentlyContinue
    Remove-Item $pidFile
    Write-Host "Мост остановлен (PID $bridgePid)"
} else {
    Write-Host "Мост не запущен"
}

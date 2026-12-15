# Запускает мост Discord <-> Telegram (если он ещё не запущен), а потом AyuGram.
# Мост работает в свёрнутом окне и НЕ закрывается вместе с AyuGram:
# так сообщения из Discord продолжают приходить в Telegram на телефон.
# Остановить мост: закрыть его окно или запустить stop_bridge.ps1.

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$dataDir = Join-Path $root "data"
$pidFile = Join-Path $dataDir "bridge.pid"
New-Item -ItemType Directory -Force $dataDir | Out-Null

# --- Читаем AYUGRAM_PATH из .env ---
$envFile = Join-Path $root ".env"
if (-not (Test-Path $envFile)) {
    Write-Host "Нет файла .env — скопируй .env.example в .env и заполни (см. README.md)" -ForegroundColor Red
    Read-Host "Enter — выход"; exit 1
}
$ayugram = (Get-Content $envFile -Encoding UTF8 |
    Where-Object { $_ -match '^\s*AYUGRAM_PATH\s*=' } |
    Select-Object -First 1) -replace '^\s*AYUGRAM_PATH\s*=\s*', ''
$ayugram = $ayugram.Trim().Trim('"')

# --- Python: берём из .venv проекта, если есть ---
$python = Join-Path $root ".venv\Scripts\python.exe"
if (-not (Test-Path $python)) { $python = "python" }

# --- Мост уже запущен? ---
$running = $false
if (Test-Path $pidFile) {
    $oldPid = Get-Content $pidFile -ErrorAction SilentlyContinue
    if ($oldPid -and (Get-Process -Id $oldPid -ErrorAction SilentlyContinue)) { $running = $true }
}

if ($running) {
    Write-Host "Мост уже работает (PID $oldPid)"
} else {
    $p = Start-Process -FilePath $python -ArgumentList "`"$root\bridge.py`"" `
        -WorkingDirectory $root -WindowStyle Minimized -PassThru
    $p.Id | Set-Content $pidFile
    Write-Host "Мост запущен (PID $($p.Id)), окно свёрнуто"
}

# --- Запускаем AyuGram ---
if ($ayugram -and (Test-Path $ayugram)) {
    Start-Process -FilePath $ayugram
} else {
    Write-Host "Не нашёл AyuGram по пути из .env: '$ayugram'" -ForegroundColor Yellow
    Read-Host "Enter — выход"
}

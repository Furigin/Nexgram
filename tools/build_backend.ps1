# Собирает бэкенд Discord в отдельную программу (PyInstaller, папка с exe),
# чтобы Nexgram работал без установленного Python.
#
# Запуск из папки проекта:
#   powershell -ExecutionPolicy Bypass -File tools\build_backend.ps1
#
# Результат: nexgram_backend\nexgram_backend.exe рядом с Nexgram.exe
# (по умолчанию C:\TBuild\tdesktop\out\Release\nexgram_backend).

param(
    [string]$Target = "C:\TBuild\tdesktop\out\Release"
)

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$python = Join-Path $root ".venv\Scripts\python.exe"
$work = Join-Path $env:TEMP "nexgram_backend_build"

& $python -m pip install -q pyinstaller
if ($LASTEXITCODE -ne 0) { throw "Не удалось установить PyInstaller" }

# --console: бэкенд общается через stdin/stdout, окна у него нет и так
#            (Nexgram запускает его скрытым процессом).
# --collect-all: у discord.py-self и curl_cffi есть файлы данных и нативные библиотеки.
& $python -m PyInstaller `
    --noconfirm --clean --onedir --console `
    --name nexgram_backend `
    --distpath (Join-Path $work "dist") `
    --workpath (Join-Path $work "build") `
    --specpath $work `
    --collect-all discord `
    --collect-all curl_cffi `
    --hidden-import discord_login `
    --hidden-import message_store `
    --hidden-import profile_sync `
    --hidden-import plugins `
    --paths $root `
    (Join-Path $root "discord_backend.py")
if ($LASTEXITCODE -ne 0) { throw "PyInstaller завершился с ошибкой" }

$dest = Join-Path $Target "nexgram_backend"
if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
Copy-Item -Recurse (Join-Path $work "dist\nexgram_backend") $dest
Write-Host "Готово: $dest\nexgram_backend.exe"

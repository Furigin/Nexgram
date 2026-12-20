# Сборка форка AyuGram на этом компе — заметки

Исходники: `C:\TBuild\tdesktop`, ветка `discord` (и ветка `discord` в подмодуле `cmake`).
Библиотеки: `C:\TBuild\Libraries\win64`, инструменты: `C:\TBuild\ThirdParty`.

## Окружение
Всё собирается **только** через `C:\TBuild\build_env.cmd`:
- компилятор MSVC **14.44** (VS Build Tools 2022, нужен компонент ATL/MFC);
- `VSLANG=1033` — английский вывод компилятора (нужен английский языковой пакет VS);
- из PATH убраны `C:\msys64\mingw64\bin` и `C:\Program Files\Git\mingw64\bin`.

## Команды
```bat
call C:\TBuild\build_env.cmd
cd /d C:\TBuild
tdesktop\Telegram\build\prepare\win.bat silent          :: библиотеки (один раз)
cd /d C:\TBuild\tdesktop\Telegram
C:\TBuild\tdesktop\Telegram\configure.bat x64 -D TDESKTOP_API_ID=2040 -D TDESKTOP_API_HASH=b18441a1ff607e10a989891a5462e627
cmake --build C:\TBuild\tdesktop\out --config Release --target Telegram --parallel 2
```
Результат: `C:\TBuild\tdesktop\out\Release\Nexgram.exe` (форк переименован в Nexgram).
В этом окружении cmd не ищет программы в текущей папке, поэтому `.bat` вызываем по полному пути.

## Грабли (и как их обошли)
| Проблема | Причина | Решение |
|---|---|---|
| FFmpeg: `cl.exe is unable to create an executable` | configure FFmpeg ищет «Microsoft» в начале строки, а вывод компилятора русский | английский языковой пакет + `VSLANG=1033` |
| Qt: ошибки в `C:\msys64\mingw64\include\stdio.h` | CMake нашёл zstd из MSYS2 через PATH | убрать MinGW из PATH (в `build_env.cmd`) |
| Rust: `serde = "=1.0.229"` is yanked | версию отозвали из crates.io | в `Libraries\win64\wallet-engine\Cargo.toml` заменено на `=1.0.230` (**локальная правка**, пропадёт, если этап wallet-engine пересоберётся) |
| Диск: 15 МБ на каждый .obj в Release | символы встроены в каждый .obj (`/Z7`) | Release без отладочных символов (подмодуль `cmake`, ветка `discord`) |
| `PDB API call failed, error code '12'` | общий PDB проекта Telegram упёрся в лимит формата (EC_LIMIT) | то же: Release без символов |

## ⚠️ Нельзя удалять `.obj` в `Libraries\win64`
Qt (плагины и ресурсы в `Qt-6.12.0\plugins\...\objects-*` и `lib\objects-*`) и WebRTC (`tg_owt\out\CMakeFiles\...`)
подключают часть своих `.obj` **напрямую**: их CMake-файлы ссылаются на них.
Безопасно удалять только `.pch` и `.ilk` в папке сборки Qt (`qt_6.12.0`).
Если `.obj` всё же удалены, их можно точечно пересобрать ninja в папке сборки библиотеки
(`ninja -f build-<Config>.ninja <путь к .obj>`) и скопировать в установленный Qt.

## Место на диске
Нужно около 60–70 ГБ: библиотеки ~25 ГБ (после чистки .pch), сборка AyuGram Release ~8–10 ГБ.

## Бэкенд Discord
- Обычный режим: `nexgram_backend\nexgram_backend.exe` рядом с `Nexgram.exe`.
  Собирается командой (из папки проекта):
  ```powershell
  powershell -ExecutionPolicy Bypass -File tools\build_backend.ps1
  ```
- Режим разработки: `discord.json` рядом с `Nexgram.exe` (python + путь к `discord_backend.py`).
  Сейчас лежит отключённым как `discord.json.dev` — переименуй обратно, чтобы отлаживать Python-код без пересборки exe.
- Данные бэкенда: `tdata\discord` (нумерация чатов, зашифрованный токен `discord_token.bin`, кэш).
- Вход в Discord: Настройки → Discord → «Войти по QR» (или «По токену»). Токен хранится через Windows DPAPI.

# Nexgram

Неофициальный клиент Telegram для Windows — форк [AyuGram](https://github.com/AyuGram/AyuGramDesktop)
(который сам основан на [Telegram Desktop](https://github.com/telegramdesktop/tdesktop)).

## Что умеет Nexgram

- **Профиль, который видят друзья с Nexgram**: готовые и случайные стили в один клик, коллекция
  «Мои стили», которыми можно делиться файлом, анимированные обложки, рамки аватарки, ночной стиль, обложка, GIF-аватарка,
  имя и символы, палитра цветов, эмодзи-статус, подарки в витрине, HTML-карточка,
  «Слушает сейчас» с обложкой трека (Яндекс Музыка, Spotify, YouTube).
- **WhatsApp в отдельном окне**: официальный WhatsApp Web, вход по QR-коду, уведомления,
  счётчик новых сообщений в меню.
- **Discord двумя способами**: официальный сайт в окне (без риска) или чаты прямо в списке
  Telegram (см. предупреждение ниже).
- **Свой фон для отдельного чата**: картинка или градиент, можно сохранить в файл.
- Заметки о людях, плагины на Python, своя иконка, обновления через релизы.

## Безопасность аккаунтов

- **Telegram.** Nexgram — неофициальный клиент на Telegram API. Из AyuGram убраны функции, которые
  запрещают [правила Telegram API](https://core.telegram.org/api/terms): режим призрака, сохранение
  удалённых и исчезающих сообщений, скрытие официальной рекламы, обход запрета на копирование и
  пересылку, «локальный Premium». Оформление рисуется только в Nexgram, на серверы Telegram не уходит.
- **WhatsApp и «Discord в окне»** — обычные сайты в окне браузера (WebView2). Nexgram не пишет
  за тебя и не читает переписку.
- **Чаты Discord в списке Telegram** нарушают правила Discord: аккаунт могут заблокировать навсегда.
  Способ выключен по умолчанию, перед входом нужно подтвердить, что ты понимаешь риск.
- Токен Discord хранится зашифрованным (Windows DPAPI).
- Плагины — обычный код с полным доступом к компьютеру. Ставь только свои или проверенные.

## Установка

Скачай `Nexgram-x.y.z-x64-setup.exe` из [Releases](../../releases) и запусти.
Ставится в `%APPDATA%\Nexgram`, права администратора не нужны.

## Исходники

- ветка `main` — клиент (C++/Qt), изменения помечены `[Nexgram]` / `[Discord fork]`,
  основной код в `Telegram/SourceFiles/discord` и `Telegram/SourceFiles/nexgram`;
- ветка `backend` — Python-бэкенд Discord и сервер синхронизации оформлений (Cloudflare Worker);
- ветка `cmake` — подмодуль `cmake` с правками для сборки под Windows.

Сборка — как у Telegram Desktop / AyuGram (см. их инструкции),
установщик — `Telegram/build/nexgram_setup.iss` (Inno Setup 6).

Перед раздачей своей сборки получи **свой** `api_id` на https://my.telegram.org и впиши его в
`Telegram/SourceFiles/nexgram/nexgram_api_local.h` (образец рядом, файл не попадает в git).

Лицензия — GPL-3.0, как у Telegram Desktop и AyuGram.

---

## Благодарности

Nexgram построен на [AyuGram Desktop](https://github.com/AyuGram/AyuGramDesktop) (Radolyn Labs) и
[Telegram Desktop](https://github.com/telegramdesktop/tdesktop). Спасибо их авторам.
Библиотеки, которые используют эти проекты, перечислены в их репозиториях.

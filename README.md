# Nexgram

Неофициальный клиент Telegram для Windows — форк [AyuGram](https://github.com/AyuGram/AyuGramDesktop)
(который сам основан на [Telegram Desktop](https://github.com/telegramdesktop/tdesktop)).

## Что добавляет Nexgram

- **Чаты Discord прямо в списке чатов**, как обычные: личка и группы, история, ответы,
  реакции, редактирование, голосовые и кружочки, стикеры, файлы, кастомные эмодзи,
  поиск, статусы «в сети» и «играет в …». Отдельная папка «Discord».
- **Оформление профиля, которое видят пользователи Nexgram**: своё имя и символы после него,
  цвета (палитра), эмодзи-статус, узоры, обложка шапки, GIF-аватарка, HTML-карточка,
  подарки в витрине, «Сейчас слушает» с обложкой трека (Яндекс Музыка, Spotify и т.д.).
  Только внутри Nexgram — на серверы Telegram ничего не уходит.
- **Свой фон для отдельного чата** (картинка или градиент), экспорт/импорт `.nexchat`.
- **Заметки о пользователях**, **плагины на Python**, своя иконка приложения.
- **Обновления** через релизы этого репозитория.

## Установка

Скачай `Nexgram-x.y.z-x64-setup.exe` из [Releases](../../releases) и запусти.
Ставится в `%APPDATA%\Nexgram`, права администратора не нужны.

## Важно

- Вход в Discord идёт под твоим аккаунтом (self-bot) — это нарушает правила Discord,
  есть риск блокировки аккаунта Discord. Nexgram ограничивает частоту запросов, но риск не нулевой.
- Токен Discord хранится зашифрованным (Windows DPAPI) и никуда не отправляется.
- Плагины — это обычный код с полным доступом к компьютеру. Ставь только свои или проверенные.

## Исходники

- ветка `main` — клиент (C++/Qt), изменения помечены `[Nexgram]` / `[Discord fork]`,
  основной код в `Telegram/SourceFiles/discord` и `Telegram/SourceFiles/nexgram`;
- ветка `backend` — Python-бэкенд Discord и сервер синхронизации оформлений (Cloudflare Worker);
- ветка `cmake` — подмодуль `cmake` с правками для сборки под Windows.

Сборка — как у Telegram Desktop / AyuGram (см. `docs/building-win-x64.md`),
установщик — `Telegram/build/nexgram_setup.iss` (Inno Setup 6).

Лицензия — GPL-3.0, как у Telegram Desktop и AyuGram.

---

# AyuGram

![AyuGram Logo](.github/AyuGram.png) ![AyuChan](.github/AyuChan.png)

[ English  |   [Русский](README-RU.md) ]

## Features

- Full ghost mode (flexible)
- Messages history
- Anti-recall
- Font customization
- Streamer mode
- Local Telegram Premium
- Translator
- Media preview & quick reaction on force click (macOS)
- Enhanced appearance

And many more. Check out our [Documentation](https://docs.ayugram.one/desktop/).

<h3>
  <details>
    <summary>Preview</summary>
    <table>
      <tr>
        <td><img src='.github/demos/demo1.png' width='268' alt='Preferences'></td>
        <td><img src='.github/demos/demo2.png' width='268' alt='AyuGram Options'></td>
        <td><img src='.github/demos/demo3.png' width='268' alt='Message Filters'></td>
      </tr>
      <tr>
        <td><img src='.github/demos/demo4.png' width='268' alt='Appearance'></td>
        <td><img src='.github/demos/demo5.png' width='268' alt='Chats'></td>
      </tr>
    </table>
  </details>
</h3>

## Downloads

### Windows

#### Official

You can download prebuilt Windows binary from [Releases tab](https://github.com/AyuGram/AyuGramDesktop/releases) or from
the [Telegram channel](https://t.me/AyuGramReleases).

#### Winget

```bash
winget install RadolynLabs.AyuGramDesktop
```

#### Scoop

```bash
scoop bucket add extras
scoop install ayugram
```

#### Self-built

Follow [official guide](https://github.com/AyuGram/AyuGramDesktop/blob/dev/docs/building-win.md) if you want to
build by yourself.

### macOS

#### Official

You can download prebuilt macOS package from [Releases tab](https://github.com/AyuGram/AyuGramDesktop/releases).

#### Homebrew

```bash
brew install --cask ayugram
```

### Arch Linux

#### From source (recommended)

Install `ayugram-desktop` from [AUR](https://aur.archlinux.org/packages/ayugram-desktop).

#### Prebuilt binaries

Install `ayugram-desktop-bin` from [AUR](https://aur.archlinux.org/packages/ayugram-desktop-bin).

Note: these binaries aren't officially maintained by us.

### NixOS

#### Flake (recommended)

Install `ayugram-desktop` from [ndfined-crp/ayugram-desktop](https://github.com/ndfined-crp/ayugram-desktop)

#### Nixpkgs

Install `ayugram-desktop` from [nixpkgs](https://search.nixos.org/packages?channel=unstable&show=ayugram-desktop)

### ALT Linux

[Sisyphus](https://packages.altlinux.org/en/sisyphus/srpms/ayugram-desktop/)

### Gentoo Linux

See [this repository](https://codeberg.org/OverLessArtem/ayugram-ebuild-gentoo) for installation manual.

### Void Linux
See [this repository](https://codeberg.org/OverLessArtem/ayugram-template-void) for installation manual.

### EPM

`epm play ayugram`

### Fedora

From [RPM Fusion](https://admin.rpmfusion.org/pkgdb/package/free/ayugram-desktop/) repository.

```bash
dnf install ayugram-desktop
```

### Any other Linux distro

Flatpak: https://github.com/0FL01/AyuGramDesktop-flatpak

Or follow the [official guide](https://github.com/AyuGram/AyuGramDesktop/blob/dev/docs/building-linux.md).

## Donation

Enjoy using **AyuGram**? Consider sending us a tip!

[Here's available methods.](https://docs.ayugram.one/donate/)

## Credits

### Telegram clients

- [Telegram Desktop](https://github.com/telegramdesktop/tdesktop)
- [Kotatogram](https://github.com/kotatogram/kotatogram-desktop)
- [64Gram](https://github.com/TDesktop-x64/tdesktop)
- [Forkgram](https://github.com/forkgram/tdesktop)

### Libraries used

- [JSON for Modern C++](https://github.com/nlohmann/json)
- [SQLite](https://github.com/sqlite/sqlite)
- [sqlite_orm](https://github.com/fnc12/sqlite_orm)
- [androidx sources](https://github.com/androidx/androidx)

### Icons

- [Solar Icon Set](https://www.figma.com/community/file/1166831539721848736)

### Bots

- [TelegramDB](https://t.me/tgdatabase) for username lookup by ID (until closing free inline mode at 2 April 2026)

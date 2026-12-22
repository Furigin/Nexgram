-- База сервера синхронизации Nexgram (Cloudflare D1). Можно запускать повторно.
CREATE TABLE IF NOT EXISTS styles (
  id      INTEGER PRIMARY KEY,   -- Telegram ID
  json    TEXT NOT NULL,         -- оформление профиля
  updated INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS status (
  id      INTEGER PRIMARY KEY,   -- Telegram ID
  text    TEXT NOT NULL,         -- «Исполнитель — Трек»
  cover   TEXT NOT NULL,         -- JPEG в base64 или пусто
  expires INTEGER NOT NULL
);
-- Подтверждённые входы: появляются, только когда человек нажал кнопку в боте.
CREATE TABLE IF NOT EXISTS logins (
  nonce   TEXT PRIMARY KEY,
  id      INTEGER NOT NULL,
  expires INTEGER NOT NULL
);
-- Ключ подписи (создаётся сам) и данные о привязанном боте.
CREATE TABLE IF NOT EXISTS meta (
  key   TEXT PRIMARY KEY,
  value TEXT NOT NULL
);

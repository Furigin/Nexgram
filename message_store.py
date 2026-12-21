"""
Локальная база сообщений Discord для Nexgram (SQLite, файл messages.db в папке
данных бэкенда).

Зачем:
  * меньше запросов к Discord: историю отдаём с диска, у Discord спрашиваем
    только то, чего в базе нет (новые или более старые сообщения);
  * поиск по всей загруженной переписке;
  * архив переписки у тебя на компе.

Каждое сообщение хранится в том же виде, в каком уходит в AyuGram (JSON),
плюс отдельные колонки для выборок: номер чата n, наш id, snowflake Discord,
дата и текст в нижнем регистре для поиска.
"""

import json
import sqlite3
import threading
from pathlib import Path


class MessageStore:
    def __init__(self, path: Path):
        self._lock = threading.Lock()
        self._db = sqlite3.connect(str(path), check_same_thread=False)
        self._db.execute("PRAGMA journal_mode=WAL")
        self._db.execute("""
            CREATE TABLE IF NOT EXISTS messages (
                n          INTEGER NOT NULL,   -- номер чата (как в протоколе)
                id         INTEGER NOT NULL,   -- наш id сообщения (51 бит)
                discord_id INTEGER NOT NULL,   -- snowflake Discord
                date       INTEGER NOT NULL,
                text_lower TEXT    NOT NULL,   -- для поиска
                data       TEXT    NOT NULL,   -- сообщение целиком (JSON)
                PRIMARY KEY (n, id)
            )""")
        self._db.commit()

    # --- запись -----------------------------------------------------------------

    def save(self, n: int, msg: dict) -> None:
        """Сохранить или обновить сообщение."""
        with self._lock:
            self._db.execute(
                "INSERT OR REPLACE INTO messages VALUES (?, ?, ?, ?, ?, ?)",
                (n, int(msg["id"]), int(msg.get("discord_id") or 0), int(msg.get("date") or 0),
                 (msg.get("text") or "").lower(), json.dumps(msg, ensure_ascii=False)))
            self._db.commit()

    def save_many(self, n: int, messages: list) -> None:
        with self._lock:
            self._db.executemany(
                "INSERT OR REPLACE INTO messages VALUES (?, ?, ?, ?, ?, ?)",
                [(n, int(m["id"]), int(m.get("discord_id") or 0), int(m.get("date") or 0),
                  (m.get("text") or "").lower(), json.dumps(m, ensure_ascii=False))
                 for m in messages])
            self._db.commit()

    def delete(self, n: int, msg_id: int) -> None:
        with self._lock:
            self._db.execute("DELETE FROM messages WHERE n = ? AND id = ?", (n, msg_id))
            self._db.commit()

    def update(self, n: int, msg_id: int, **fields) -> None:
        """Поменять поля сохранённого сообщения (например, reactions)."""
        msg = self.get(n, msg_id)
        if msg is not None:
            msg.update(fields)
            self.save(n, msg)

    # --- чтение -----------------------------------------------------------------

    def get(self, n: int, msg_id: int) -> dict | None:
        with self._lock:
            row = self._db.execute(
                "SELECT data FROM messages WHERE n = ? AND id = ?", (n, msg_id)).fetchone()
        return json.loads(row[0]) if row else None

    def latest(self, n: int, limit: int) -> list:
        """Последние limit сообщений чата, от старых к новым."""
        with self._lock:
            rows = self._db.execute(
                "SELECT data FROM messages WHERE n = ? ORDER BY id DESC LIMIT ?",
                (n, limit)).fetchall()
        return [json.loads(r[0]) for r in reversed(rows)]

    def before(self, n: int, before_id: int, limit: int) -> list:
        """limit сообщений перед before_id, от старых к новым."""
        with self._lock:
            rows = self._db.execute(
                "SELECT data FROM messages WHERE n = ? AND id < ? ORDER BY id DESC LIMIT ?",
                (n, before_id, limit)).fetchall()
        return [json.loads(r[0]) for r in reversed(rows)]

    def after(self, n: int, after_id: int, limit: int) -> list:
        """limit сообщений после after_id, от старых к новым."""
        with self._lock:
            rows = self._db.execute(
                "SELECT data FROM messages WHERE n = ? AND id > ? ORDER BY id ASC LIMIT ?",
                (n, after_id, limit)).fetchall()
        return [json.loads(r[0]) for r in rows]

    def newest_id(self, n: int) -> int:
        with self._lock:
            row = self._db.execute(
                "SELECT MAX(id) FROM messages WHERE n = ?", (n,)).fetchone()
        return int(row[0] or 0)

    def search(self, query: str, limit: int = 50, n: int | None = None) -> list:
        """Поиск по тексту (без учёта регистра). [(n, msg)], от новых к старым."""
        pattern = "%" + query.lower().replace("\\", "\\\\").replace("%", "\\%").replace("_", "\\_") + "%"
        sql = "SELECT n, data FROM messages WHERE text_lower LIKE ? ESCAPE '\\'"
        args: list = [pattern]
        if n is not None:
            sql += " AND n = ?"
            args.append(n)
        sql += " ORDER BY id DESC LIMIT ?"
        args.append(limit)
        with self._lock:
            rows = self._db.execute(sql, args).fetchall()
        return [(r[0], json.loads(r[1])) for r in rows]

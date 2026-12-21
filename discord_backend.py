"""
Бэкенд Discord для форка AyuGram.

AyuGram сам запускает этот скрипт (QProcess) и общается с ним через stdin/stdout:
одна строка JSON = одно сообщение. Наружу ничего не открывается — ни портов,
ни именованных каналов, поговорить с бэкендом может только запустивший его AyuGram.

Запуск:
    python discord_backend.py            # настоящий Discord (токен из .env)
    python discord_backend.py --fake     # тестовый режим без Discord: эхо-собеседник

Протокол описан в docs/fork-design.md.

ВАЖНО: stdout — только для протокола. Все логи идут в stderr и data/backend.log.
"""

import asyncio
import base64
import json
import re

import aiohttp
import logging
import os
import sys
import threading
import time
from pathlib import Path

from dotenv import load_dotenv

PROTOCOL_VERSION = 1

# Папка программы: у собранного exe (PyInstaller) — где лежит exe, у скрипта — где скрипт.
BASE_DIR = (Path(sys.executable).parent if getattr(sys, "frozen", False)
            else Path(__file__).resolve().parent)


def _data_dir_from_args() -> Path:
    """--data <папка>: Nexgram передаёт tdata/discord. Без аргумента — ./data."""
    if "--data" in sys.argv:
        i = sys.argv.index("--data")
        if i + 1 < len(sys.argv):
            return Path(sys.argv[i + 1])
    return BASE_DIR / "data"


DATA_DIR = _data_dir_from_args()
CACHE_DIR = DATA_DIR / "cache"          # аватарки и вложения
CHANNELS_FILE = DATA_DIR / "channels.json"
DATA_DIR.mkdir(parents=True, exist_ok=True)
CACHE_DIR.mkdir(exist_ok=True)

# Переезд со старого места (./data рядом со скриптом): нумерация чатов и токен,
# чтобы чаты в Nexgram не задвоились и не пришлось входить заново.
_OLD_DATA = BASE_DIR / "data"
if _OLD_DATA.resolve() != DATA_DIR.resolve():
    for _name in ("channels.json", "discord_token.bin"):
        if (_OLD_DATA / _name).exists() and not (DATA_DIR / _name).exists():
            (DATA_DIR / _name).write_bytes((_OLD_DATA / _name).read_bytes())

# --- stdout забираем себе, чтобы никакой print() из библиотек не сломал протокол ---
_proto_out = sys.stdout.buffer
sys.stdout = sys.stderr

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(name)s: %(message)s",
    handlers=[
        logging.StreamHandler(sys.stderr),
        logging.FileHandler(DATA_DIR / "backend.log", encoding="utf-8"),
    ],
)
logging.getLogger("discord").setLevel(logging.WARNING)
log = logging.getLogger("backend")

DISCORD_EPOCH_MS = 1420070400000


# --- Протокол ------------------------------------------------------------------

_write_lock = threading.Lock()


def send(obj: dict) -> None:
    """Отправить сообщение в AyuGram (одна строка JSON)."""
    line = json.dumps(obj, ensure_ascii=False) + "\n"
    with _write_lock:
        try:
            _proto_out.write(line.encode("utf-8"))
            _proto_out.flush()
        except OSError:
            pass  # AyuGram уже закрылся — писать некуда, это нормально


def start_stdin_reader(loop: asyncio.AbstractEventLoop, handler) -> None:
    """
    Читаем stdin в отдельном потоке: асинхронное чтение stdin на Windows
    работает плохо. Каждая строка передаётся в handler внутри event loop.
    Когда AyuGram закрывается, stdin закрывается — и бэкенд завершается сам.
    """
    def worker():
        for raw in sys.stdin.buffer:
            line = raw.decode("utf-8", errors="replace").strip()
            if not line:
                continue
            try:
                msg = json.loads(line)
            except json.JSONDecodeError:
                log.warning("Битая строка от AyuGram: %r", line[:200])
                continue
            asyncio.run_coroutine_threadsafe(handler(msg), loop)
        log.info("stdin закрыт — AyuGram завершился, выходим")
        loop.call_soon_threadsafe(loop.stop)

    threading.Thread(target=worker, daemon=True, name="stdin").start()


# --- Номера каналов ---------------------------------------------------------------

class ChannelNumbers:
    """
    Каждому каналу Discord выдаём постоянный маленький номер n (1, 2, 3...).
    Из него AyuGram делает ID фейкового собеседника, поэтому номер не должен
    меняться между запусками (иначе слетят настройки чатов). Храним в channels.json.
    """

    def __init__(self, path: Path):
        self.path = path
        self.by_channel: dict[str, int] = {}
        if path.exists():
            self.by_channel = json.loads(path.read_text(encoding="utf-8"))
        self.by_n = {n: ch for ch, n in self.by_channel.items()}

    def get(self, channel_id: int | str) -> int:
        key = str(channel_id)
        if key not in self.by_channel:
            n = max(self.by_n, default=0) + 1
            self.by_channel[key] = n
            self.by_n[n] = key
            tmp = self.path.with_suffix(".tmp")
            tmp.write_text(json.dumps(self.by_channel, indent=2), encoding="utf-8")
            tmp.replace(self.path)
        return self.by_channel[key]

    def channel(self, n: int) -> str | None:
        return self.by_n.get(n)


def local_id(snowflake: int) -> int:
    """
    ID сообщения для AyuGram. Snowflake Discord (~2^60) не помещается в диапазон
    серверных ID Telegram (< 2^56), поэтому берём время в мс (39 бит) и счётчик
    (12 бит): 51 бит, порядок по времени сохраняется. Биты воркера/процесса
    отбрасываем — совпадение в одном ЛС в одну миллисекунду практически невозможно.
    """
    return ((snowflake >> 22) << 12) | (snowflake & 0xFFF)


def snowflake_date(snowflake: int) -> int:
    """Unix-время (секунды) из snowflake."""
    return ((snowflake >> 22) + DISCORD_EPOCH_MS) // 1000


# --- Тестовый режим без Discord ------------------------------------------------------

async def run_fake() -> None:
    """Один фейковый собеседник, отвечает эхом. Для отладки форка без Discord."""
    numbers = ChannelNumbers(DATA_DIR / "channels_fake.json")
    n = numbers.get("fake-1")
    history: list[dict] = []
    counter = 0

    def make_msg(text: str, out: bool) -> dict:
        nonlocal counter
        counter += 1
        ms = int(time.time() * 1000) - DISCORD_EPOCH_MS
        return {
            "id": (ms << 12) | (counter & 0xFFF),
            "discord_id": str(counter),
            "out": out,
            "author_id": "me" if out else "fake-1",
            "author_name": "Вы" if out else "Тестовый собеседник",
            "text": text,
            "date": int(time.time()),
            "attachments": [],
        }

    history.append(make_msg("Привет! Я тестовый собеседник из бэкенда. Напиши мне что-нибудь.", False))

    async def handle(msg: dict):
        t = msg.get("type")
        if t == "hello":
            send({"type": "ready", "version": PROTOCOL_VERSION, "me": {"id": "me", "name": "Тест"}})
            send({"type": "chats", "chats": [{
                "n": n, "channel_id": "fake-1", "name": "Тестовый собеседник",
                "is_group": False, "avatar_path": None,
                "last_message": history[-1],
            }]})
        elif t == "history":
            send({"type": "history", "n": msg["n"], "messages": history[-msg.get("limit", 50):]})
        elif t == "send":
            mine = make_msg(msg.get("text", ""), True)
            history.append(mine)
            send({"type": "sent", "nonce": msg.get("nonce"), "id": mine["id"],
                  "discord_id": mine["discord_id"], "date": mine["date"]})
            # Команды для проверки форка без Discord:
            #   /edit   — собеседник редактирует своё последнее сообщение
            #   /delete — собеседник удаляет своё последнее сообщение
            text = msg.get("text", "").strip()
            theirs = [m for m in history if not m["out"]]
            if text in ("/edit", "/delete") and theirs:
                last = theirs[-1]
                await asyncio.sleep(1)
                if text == "/edit":
                    last["text"] = last["text"] + " (изменено)"
                    send({"type": "edited", "n": msg["n"], "msg": last})
                else:
                    history.remove(last)
                    send({"type": "deleted", "n": msg["n"], "id": last["id"]})
                return
            send({"type": "typing", "n": msg["n"], "author_name": "Тестовый собеседник"})
            await asyncio.sleep(1)
            files = msg.get("files") or []
            echo = make_msg("Эхо: " + msg.get("text", "")
                            + (f" (+ файлов: {len(files)})" if files else ""), False)
            history.append(echo)
            send({"type": "message", "n": msg["n"], "msg": echo})
        elif t == "read":
            pass
        elif t == "search":
            q = (msg.get("query") or "").lower()
            found = [m for m in reversed(history) if q and q in m["text"].lower()]
            send({"type": "search_results", "query": msg.get("query"),
                  "results": [{"n": n, "msg": m} for m in found[:50]]})
        elif t == "profile":
            send({"type": "profile", "n": msg["n"], "username": "test_user",
                  "bio": "Тестовый собеседник из бэкенда.", "mutual_guilds": ["Тестовый сервер"]})
        elif t == "edit":
            for m in history:
                if m["id"] == msg.get("id") and m["out"]:
                    m["text"] = msg.get("text", "")
                    send({"type": "edited", "n": msg["n"], "msg": m})
        elif t == "react":
            # Собеседник «ставит» такую же реакцию в ответ: видно счётчик 2.
            emojis = msg.get("emojis") or []
            send({"type": "reactions", "n": msg["n"], "id": msg.get("id"),
                  "reactions": [{"emoji": e, "count": 2, "me": True} for e in emojis]})

    loop = asyncio.get_running_loop()
    start_stdin_reader(loop, handle)
    log.info("Тестовый режим запущен (канал n=%d)", n)
    await asyncio.Event().wait()


# --- Настоящий Discord ----------------------------------------------------------------

async def run_client(token: str, attach) -> None:
    """
    Работа с Discord под токеном. attach(handle, client) регистрирует
    обработчик команд от AyuGram и сам клиент (нужен для выхода).
    """
    import discord  # импорт здесь, чтобы тестовый режим работал и без библиотеки
    from message_store import MessageStore

    numbers = ChannelNumbers(CHANNELS_FILE)
    store = MessageStore(DATA_DIR / "messages.db")

    from plugins import Plugins

    async def plugin_send(n: int, text: str):
        ch = await channel_by_n(n)
        if ch is not None and text:
            sent = await ch.send(text)
            full = await to_msg(sent)
            store.save(n, full)
            send({"type": "message", "n": n, "msg": full})

    plugins = Plugins(DATA_DIR.parent / "nexgram" / "plugins", plugin_send)
    plugins.load_all()
    client = discord.Client()

    # Отметки о прочтении (ack). Частые ack — самый заметный признак self-bot,
    # и Discord/Cloudflare за них банит (429, Cloudflare 1015). Поэтому:
    #  - по умолчанию выключено (DISCORD_SYNC_READ=1 в .env — включить);
    #  - если включено: копим, шлём не раньше чем через READ_DELAY секунд,
    #    по одному каналу за раз с паузой, только последнее сообщение;
    #  - при любом 429 — выключаем на READ_BAN_PAUSE секунд.
    sync_read = os.getenv("DISCORD_SYNC_READ", "0").strip() == "1"
    READ_DELAY = 10
    READ_GAP = 3
    READ_BAN_PAUSE = 15 * 60
    read_pending: dict[int, int] = {}       # n -> последний прочитанный local id
    read_acked: dict[int, int] = {}         # n -> что уже отправили
    read_state = {"task": None, "paused_until": 0.0}

    # Истории запрашиваем по одной с паузой: при старте AyuGram просит
    # сразу 15 историй, и залп из 15 запросов к Discord — лишний риск.
    history_lock = asyncio.Lock()
    HISTORY_GAP = 1.0

    typing_sent: dict[int, float] = {}  # n -> когда последний раз слали «печатает»
    REACTION_GAP = 0.5                    # пауза между запросами реакций (лимиты Discord)
    profile_cache: dict[int, tuple] = {}  # n -> (время, ответ)
    PROFILE_TTL = 3600
    TYPING_GAP = 8
    ready = asyncio.Event()
    # «Слушает …», пришедшее до подключения к Discord: ставим после on_ready.
    pending_listening: list[str] = []
    # nonce отправленных из AyuGram сообщений: их on_message не пересылаем обратно
    pending_nonces: dict[int, str] = {}
    # local id -> snowflake (для подгрузки истории «до сообщения X»)
    known_ids: dict[int, int] = {}

    def is_dm(channel) -> bool:
        return isinstance(channel, (discord.DMChannel, discord.GroupChannel))

    def channel_name(channel) -> str:
        if isinstance(channel, discord.DMChannel):
            return channel.recipient.display_name if channel.recipient else "Discord"
        if channel.name:
            return channel.name
        return ", ".join(u.display_name for u in channel.recipients[:3]) or "Группа"

    async def avatar_path(channel) -> str | None:
        """Скачивает аватарку в кэш (один раз) и возвращает путь к файлу."""
        try:
            if isinstance(channel, discord.DMChannel) and channel.recipient:
                asset, key = channel.recipient.display_avatar, f"u{channel.recipient.id}"
            elif isinstance(channel, discord.GroupChannel) and channel.icon:
                asset, key = channel.icon, f"g{channel.id}"
            else:
                return None
            path = CACHE_DIR / f"avatar_{key}_{asset.key}.png"
            if not path.exists():
                path.write_bytes(await asset.with_format("png").with_size(160).read())
            return str(path)
        except Exception as e:
            log.warning("Аватарка не скачалась: %s", e)
            return None

    EMOJI_RE = re.compile(r"<(a?):(\w{2,32}):(\d{15,21})>")

    async def send_voice_message(ch, path: str, voice: dict, nonce: str, reference):
        """
        Настоящее голосовое Discord (с плеером и волной), а не файл:
          1. POST /channels/{id}/attachments — получить адрес для загрузки;
          2. PUT файла по этому адресу;
          3. POST сообщения с флагом IS_VOICE_MESSAGE (8192), длительностью и волной.
        """
        from discord.http import Route
        data = Path(path).read_bytes()
        upload = await client.http.request(
            Route("POST", "/channels/{channel_id}/attachments", channel_id=ch.id),
            json={"files": [{"filename": "voice-message.ogg", "file_size": len(data), "id": "0"}]})
        att = upload["attachments"][0]
        async with aiohttp.ClientSession() as http:
            async with http.put(att["upload_url"], data=data,
                                headers={"Content-Type": "audio/ogg"}) as r:
                if r.status >= 300:
                    raise RuntimeError(f"загрузка голосового: HTTP {r.status}")
        # Волна Telegram: ~100 значений 0..31 -> Discord: до 256 байт 0..255.
        tg = [max(0, min(31, int(v))) for v in (voice.get("waveform") or [])] or [0]
        count = min(256, max(len(tg), 1))
        wave = bytes(tg[i * len(tg) // count] * 255 // 31 for i in range(count))
        payload = {
            "flags": 8192,
            "nonce": nonce,
            "attachments": [{
                "id": "0",
                "filename": "voice-message.ogg",
                "uploaded_filename": att["upload_filename"],
                "duration_secs": float(voice.get("duration") or 1.0),
                "waveform": base64.b64encode(wave).decode(),
            }],
        }
        if reference is not None:
            payload["message_reference"] = {"message_id": str(reference.message_id),
                                            "channel_id": str(ch.id)}
        result = await client.http.request(
            Route("POST", "/channels/{channel_id}/messages", channel_id=ch.id), json=payload)
        return discord.Message(state=client._connection, channel=ch, data=result)

    async def custom_emoji(text: str) -> tuple[str, list]:
        """
        Кастомные эмодзи Discord <:name:id> -> текст ":name:" + пометка, где
        картинка (смещения в UTF-16, как считает Qt). Картинки — с CDN Discord
        (не API), кэшируются навсегда.
        """
        entities, out, pos = [], [], 0
        utf16 = 0
        for m in EMOJI_RE.finditer(text):
            before = text[pos:m.start()]
            out.append(before)
            utf16 += len(before.encode("utf-16-le")) // 2
            name, emoji_id = m.group(2), m.group(3)
            path = CACHE_DIR / f"emoji_{emoji_id}.png"
            if not path.exists():
                try:
                    path.write_bytes(await client.http.get_from_cdn(
                        f"https://cdn.discordapp.com/emojis/{emoji_id}.png?size=64"))
                except Exception:
                    path = None
            alt = f":{name}:"
            out.append(alt)
            if path is not None and path.exists():
                entities.append({"offset": utf16, "length": len(alt), "emoji_id": emoji_id})
            utf16 += len(alt)
            pos = m.end()
        out.append(text[pos:])
        return "".join(out), entities

    async def to_msg(message, download: bool = True) -> dict:
        """
        Сообщение Discord -> формат протокола.
        download=True: вложения скачиваются в кэш (для новых сообщений).
        download=False: только ссылка (для истории, чтобы не качать сотни файлов).
        """
        attachments = []
        for att in message.attachments:
            mime = att.content_type or ""
            item = {"name": att.filename, "url": att.url, "mime": mime, "size": att.size}
            is_voice = att.is_voice_message()
            if is_voice:
                item["kind"] = "voice"
                item["duration"] = int(att.duration or 0)
                item["waveform"] = list(base64.b64decode(att.waveform)) if att.waveform else []
            elif mime.startswith("image/"):
                item["kind"] = "image"
            elif mime.startswith("video/"):
                item["kind"] = "video"
            else:
                item["kind"] = "file"
            path = CACHE_DIR / f"{message.id}_{att.filename}"
            # Что качаем:
            #  - картинки (до 8 МБ) и голосовые — всегда, даже для истории;
            #  - остальное (видео, файлы до 25 МБ) — только для новых сообщений,
            #    в истории будет ссылка (иначе при запуске качались бы гигабайты).
            small_always = (item["kind"] == "image" and att.size <= 8 * 1024 * 1024) or is_voice
            fits = att.size <= 25 * 1024 * 1024
            try:
                if ((download and fits) or small_always) and not path.exists():
                    path.write_bytes(await att.read())
                if path.exists():
                    item["path"] = str(path)
            except Exception as e:
                log.warning("Вложение %s не скачалось: %s", att.filename, e)
            attachments.append(item)
        text = message.content
        for st in message.stickers:
            fmt = getattr(st.format, "name", "")
            if fmt in ("png", "apng", "gif"):
                ext = "gif" if fmt == "gif" else "png"
                path = CACHE_DIR / f"sticker_{st.id}.{ext}"
                try:
                    if not path.exists():
                        path.write_bytes(await st.read())
                    attachments.append({"path": str(path), "name": f"{st.name}.{ext}",
                                        "mime": f"image/{ext}", "size": path.stat().st_size,
                                        "sticker": True})
                    continue
                except Exception as e:
                    log.warning("Стикер %s не скачался: %s", st.name, e)
            text += f"\n[стикер: {st.name}]"  # lottie и всё, что не скачалось
        text, emoji = await custom_emoji(text)
        lid = local_id(message.id)
        known_ids[lid] = message.id
        reply = message.reference.message_id if message.reference else None
        reactions = reactions_of(message)
        return {
            "id": lid,
            "discord_id": str(message.id),
            "out": message.author.id == client.user.id,
            "author_id": str(message.author.id),
            "author_name": message.author.display_name,
            "text": text,
            "date": int(message.created_at.timestamp()),
            "attachments": attachments,
            "reply_to": local_id(reply) if reply else None,
            "reactions": reactions,
            "emoji": emoji,
        }

    def reactions_of(message) -> list:
        """Реакции сообщения: только обычные эмодзи (кастомные Discord-эмодзи
        Telegram показать не может)."""
        return [{"emoji": str(r.emoji), "count": r.count, "me": bool(r.me)}
                for r in message.reactions if not r.is_custom_emoji()]

    async def message_by_id(ch, sf: int):
        """Сообщение из кэша discord.py, а если его там нет — с сервера Discord."""
        cached = client._connection._get_message(sf)
        return cached if cached is not None else await ch.fetch_message(sf)

    async def channel_by_n(n: int):
        """Канал по номеру. Старых ЛС может не быть в памяти — тогда догружаем."""
        cid = numbers.channel(n)
        if not cid:
            return None
        ch = client.get_channel(int(cid))
        if ch is None:
            try:
                ch = await client.fetch_channel(int(cid))
            except Exception as e:
                log.warning("Канал %s не найден: %s", cid, e)
                return None
        return ch

    async def chat_info(ch) -> dict:
        """Имя, тип и аватарка чата — шлём вместе с сообщением, чтобы AyuGram мог
        создать чат с собеседником, которого не было в стартовом списке."""
        return {"name": channel_name(ch), "is_group": isinstance(ch, discord.GroupChannel),
                "avatar_path": await avatar_path(ch)}

    async def send_chats():
        chats = []
        # Сортируем по последнему сообщению (по snowflake), берём 50 свежих
        channels = sorted(
            (c for c in client.private_channels if is_dm(c)),
            key=lambda c: c.last_message_id or 0, reverse=True,
        )[:50]
        for ch in channels:
            chats.append({
                "n": numbers.get(ch.id),
                "channel_id": str(ch.id),
                "name": channel_name(ch),
                "is_group": isinstance(ch, discord.GroupChannel),
                "avatar_path": await avatar_path(ch),
                # Текст последнего сообщения не грузим (50 запросов к Discord подряд
                # выглядят как бот) — только время, AyuGram догрузит историю сам.
                "last_message_date": snowflake_date(ch.last_message_id) if ch.last_message_id else 0,
            })
        send({"type": "chats", "chats": chats})

    async def set_listening(text: str):
        activity = None
        if text:
            artist, _, title = text.partition(" — ")
            activity = discord.Activity(type=discord.ActivityType.listening,
                                        name=title or text, state=artist if title else None)
        await client.change_presence(activity=activity)

    @client.event
    async def on_ready():
        log.info("Discord: вошёл как %s (синхронизация прочтения: %s)",
                 client.user, "вкл" if sync_read else "выкл")
        send({"type": "account", "state": "logged_in", "name": client.user.display_name})
        ready.set()
        if pending_listening:
            try:
                await set_listening(pending_listening.pop())
            except Exception as e:
                log.warning("Не удалось поставить статус «слушает»: %s", e)
        # Статусы — после списка чатов (номера чатов к этому моменту есть).
        asyncio.get_running_loop().call_later(5, push_all_presences)

    @client.event
    async def on_message(message):
        if not is_dm(message.channel):
            return
        if message.type not in (discord.MessageType.default, discord.MessageType.reply):
            return
        if message.nonce is not None and pending_nonces.pop(str(message.nonce), None) is not None:
            return  # это мы отправили из AyuGram, ответ уже ушёл как "sent"
        n = numbers.get(message.channel.id)
        full = await to_msg(message)
        store.save(n, full)
        send({"type": "message", "n": n, "chat": await chat_info(message.channel), "msg": full})
        await plugins.on_discord_message(n, full)

    async def flush_reads():
        """Отправляет накопленные отметки о прочтении — медленно и по одной."""
        await asyncio.sleep(READ_DELAY)
        while read_pending:
            if time.time() < read_state["paused_until"]:
                read_pending.clear()
                return
            n, up_to = read_pending.popitem()
            sf = known_ids.get(up_to)
            ch = await channel_by_n(n)
            # У групповых ЛС в discord.py-self нет get_partial_message — пропускаем
            if not sf or not isinstance(ch, discord.DMChannel):
                continue
            try:
                await ch.get_partial_message(sf).ack()
                read_acked[n] = up_to
            except discord.HTTPException as e:
                if e.status == 429:
                    read_state["paused_until"] = time.time() + READ_BAN_PAUSE
                    read_pending.clear()
                    log.warning("Discord ограничил запросы (429) — отметки о прочтении "
                                "выключены на %d мин", READ_BAN_PAUSE // 60)
                    return
                log.warning("ack не удался: %s", e)
            await asyncio.sleep(READ_GAP)

    @client.event
    async def on_message_edit(before, after):
        if not is_dm(after.channel) or before.content == after.content:
            return
        n = numbers.get(after.channel.id)
        full = await to_msg(after, download=False)
        store.save(n, full)
        send({"type": "edited", "n": n, "msg": full})

    @client.event
    async def on_raw_message_delete(payload):
        ch = client.get_channel(payload.channel_id)
        if ch is None or not is_dm(ch):
            return
        n = numbers.get(ch.id)
        store.delete(n, local_id(payload.message_id))
        send({"type": "deleted", "n": n, "id": local_id(payload.message_id)})

    async def send_reactions(message):
        n, lid, reactions = numbers.get(message.channel.id), local_id(message.id), reactions_of(message)
        store.update(n, lid, reactions=reactions)
        send({"type": "reactions", "n": n, "id": lid, "reactions": reactions})

    @client.event
    async def on_reaction_add(reaction, user):
        if is_dm(reaction.message.channel):
            await send_reactions(reaction.message)

    @client.event
    async def on_reaction_remove(reaction, user):
        if is_dm(reaction.message.channel):
            await send_reactions(reaction.message)

    @client.event
    async def on_raw_reaction_add(payload):
        await raw_reaction(payload)

    @client.event
    async def on_raw_reaction_remove(payload):
        await raw_reaction(payload)

    async def raw_reaction(payload):
        # Сообщения из кэша обрабатывают on_reaction_add/remove (там реакции
        # уже обновлены). Здесь — только старые сообщения, которых нет в кэше.
        if client._connection._get_message(payload.message_id) is not None:
            return
        ch = client.get_channel(payload.channel_id)
        if ch is None or not is_dm(ch):
            return
        try:
            await send_reactions(await ch.fetch_message(payload.message_id))
        except Exception as e:
            log.warning("Не удалось получить реакции: %s", e)

    # --- Статусы собеседников: «в сети», «играет в …» -----------------------
    # Discord сам присылает статусы друзей и тех, с кем открыта личка
    # (on_presence_update с Relationship), отдельных запросов не нужно.
    presence_sent: dict[int, tuple] = {}

    def activity_text(activities) -> str:
        custom = ""
        for a in activities or ():
            try:
                if isinstance(a, discord.Spotify):
                    return f"🎵 Слушает: {a.artist} — {a.title}"
                if isinstance(a, discord.CustomActivity):
                    emoji = a.emoji if a.emoji and not a.emoji.is_custom_emoji() else ""
                    custom = f"💬 {emoji} {a.name or ''}".replace("  ", " ").strip()
                    continue
                name = getattr(a, "name", "") or ""
                kind = getattr(a, "type", None)
                if kind == discord.ActivityType.playing and name:
                    return f"🎮 Играет в {name}"
                if kind == discord.ActivityType.listening:
                    track = " — ".join(x for x in (getattr(a, "state", None),
                                                    getattr(a, "details", None)) if x)
                    return f"🎵 Слушает: {track or name}"
                if kind == discord.ActivityType.streaming and name:
                    return f"📺 Стримит: {name}"
                if kind == discord.ActivityType.watching and name:
                    return f"👀 Смотрит: {name}"
                if kind == discord.ActivityType.competing and name:
                    return f"🏆 Соревнуется: {name}"
            except Exception:
                continue
        return custom if custom != "💬" else ""

    def dm_number_of(user_id: int) -> int | None:
        for ch in client.private_channels:
            if isinstance(ch, discord.DMChannel) and ch.recipient and ch.recipient.id == user_id:
                return numbers.by_channel.get(str(ch.id))  # без выдачи новых номеров
        return None

    def push_presence(user_id: int, status, activities, initial: bool = False):
        n = dm_number_of(user_id)
        if not n:
            return
        value = (str(status or "offline"), activity_text(activities))
        if presence_sent.get(n) == value:
            return
        presence_sent[n] = value
        send({"type": "presence", "n": n, "status": value[0], "activity": value[1],
              "initial": initial})

    def push_all_presences():
        for rel in client.relationships:
            push_presence(rel.user.id, getattr(rel, "status", None),
                          getattr(rel, "activities", ()), initial=True)

    @client.event
    async def on_presence_update(before, after):
        # Участники серверов приходят тем же событием — берём только друзей
        # и «неявные» связи (Relationship), иначе будут дубли.
        if isinstance(after, discord.Relationship):
            push_presence(after.user.id, after.status, after.activities)

    @client.event
    async def on_typing(channel, user, when):
        if not is_dm(channel) or user.id == client.user.id:
            return
        send({"type": "typing", "n": numbers.get(channel.id), "author_name": user.display_name})

    async def handle(msg: dict):
        t = msg.get("type")
        try:
            if t == "hello":
                await ready.wait()
                send({"type": "ready", "version": PROTOCOL_VERSION,
                      "me": {"id": str(client.user.id), "name": client.user.display_name}})
                await send_chats()

            elif t == "history":
                n = msg["n"]
                limit = min(int(msg.get("limit", 50)), 100)
                ok_types = (discord.MessageType.default, discord.MessageType.reply)

                async def fetch(**kwargs) -> list:
                    """Запрос к Discord (по одному за раз, с паузой) + сохранение в базу."""
                    ch = await channel_by_n(n)
                    if ch is None:
                        return []
                    async with history_lock:
                        got = [m async for m in ch.history(**kwargs)]
                        await asyncio.sleep(HISTORY_GAP)
                    got.sort(key=lambda m: m.id)  # от старых к новым
                    result = [await to_msg(m, download=False) for m in got if m.type in ok_types]
                    store.save_many(n, result)
                    return result

                def to_sf(local: int) -> int:
                    return known_ids.get(local) or (((local >> 12) << 22) | (local & 0xFFF))

                extra = {}
                if msg.get("around_id"):
                    # Переход к сообщению: половина до, половина после.
                    target = int(msg["around_id"])
                    half = limit // 2
                    older = store.before(n, target + 1, half + 1)
                    newer = store.after(n, target, half)
                    if not older or older[-1]["id"] != target:
                        fetched = await fetch(limit=limit, around=discord.Object(id=to_sf(target)))
                        older = [m for m in fetched if m["id"] <= target]
                        newer = [m for m in fetched if m["id"] > target]
                    result = older + newer
                    extra = {"around_id": target,
                             "at_top": len(older) <= half,
                             "at_bottom": bool(result) and result[-1]["id"] >= store.newest_id(n)}
                elif msg.get("after_id"):
                    # Прокрутка вниз после перехода: сначала база, потом Discord.
                    after = int(msg["after_id"])
                    result = store.after(n, after, limit)
                    if len(result) < limit:
                        sf = int(result[-1]["discord_id"]) if result else to_sf(after)
                        newer = await fetch(limit=limit - len(result), after=discord.Object(id=sf))
                        result = result + [m for m in newer if not result or m["id"] > result[-1]["id"]]
                    extra = {"after_id": after, "at_bottom": len(result) < limit}
                elif msg.get("before_id"):
                    # Прокрутка вверх: сначала база, Discord — если там кончилось.
                    result = store.before(n, msg["before_id"], limit)
                    if len(result) < limit:
                        oldest = result[0] if result else None
                        if oldest is not None:
                            sf = int(oldest["discord_id"])
                        else:
                            sf = known_ids.get(msg["before_id"]) or (
                                ((msg["before_id"] >> 12) << 22) | (msg["before_id"] & 0xFFF))
                        older = await fetch(limit=limit - len(result), before=discord.Object(id=sf))
                        result = older + result
                else:
                    # Открытие чата: если последнее в базе = последнее в Discord —
                    # ни одного запроса. Иначе догружаем только новое.
                    result = store.latest(n, limit)
                    ch = await channel_by_n(n)
                    last_sf = int(result[-1]["discord_id"]) if result else 0
                    if not result:
                        result = await fetch(limit=limit)
                    elif ch is not None and (ch.last_message_id or 0) > last_sf:
                        newer = await fetch(limit=100, after=discord.Object(id=last_sf))
                        result = (result + newer)[-limit:] if len(newer) < 100 \
                            else await fetch(limit=limit)
                for m in result:
                    known_ids[m["id"]] = int(m["discord_id"])
                send({"type": "history", "n": n, "messages": result, **extra})

            elif t == "profile":
                # Профиль собеседника — когда его открывают в AyuGram, с кэшем
                # на час (один запрос к Discord на человека).
                n = msg["n"]
                cached = profile_cache.get(n)
                if cached and time.time() - cached[0] < PROFILE_TTL:
                    send(cached[1])
                    return
                ch = await channel_by_n(n)
                if not isinstance(ch, discord.DMChannel) or ch.recipient is None:
                    return
                user = ch.recipient
                result = {"type": "profile", "n": n, "username": user.name,
                          "bio": "", "mutual_guilds": []}
                try:
                    profile = await client.fetch_user_profile(user.id, with_mutual_friends=False)
                    result["bio"] = profile.display_bio or profile.bio or ""
                    result["mutual_guilds"] = [
                        mg.guild.name for mg in (profile.mutual_guilds or [])
                        if mg.guild is not None][:10]
                except discord.HTTPException as e:
                    log.warning("Профиль не загрузился: %s", e)
                profile_cache[n] = (time.time(), result)
                send(result)

            elif t == "search":
                # Поиск по локальной базе (вся загруженная переписка).
                query = (msg.get("query") or "").strip()
                found = store.search(query, limit=int(msg.get("limit", 50)),
                                     n=msg.get("n")) if len(query) >= 2 else []
                results = []
                for fn, fm in found:
                    cid = numbers.channel(fn)
                    ch = client.get_channel(int(cid)) if cid else None
                    results.append({"n": fn, "msg": fm,
                                    "chat": ({"name": channel_name(ch),
                                              "is_group": isinstance(ch, discord.GroupChannel)}
                                             if ch is not None else None)})
                send({"type": "search_results", "query": query,
                      "n": msg.get("n"), "results": results})

            elif t == "send" and not msg.get("files") and not msg.get("_checked"):
                # Команда плагина («.ping») — в Discord не уходит, отвечает плагин.
                reply = await plugins.handle_command(msg["n"], (msg.get("text") or "").strip())
                if reply is not None:
                    send({"type": "sent", "nonce": msg.get("nonce"), "error": "plugin_command"})
                    if reply:
                        await plugin_send(msg["n"], reply)
                    return
                await handle({**msg, "files": [], "_checked": True})

            elif t == "send":
                ch = await channel_by_n(msg["n"])
                if ch is None:
                    send({"type": "sent", "nonce": msg.get("nonce"), "error": "no_channel"})
                    return
                # Свой nonce для Discord: по нему on_message узнает наше же сообщение
                dc_nonce = str(int(time.time() * 1000) - DISCORD_EPOCH_MS << 22)
                pending_nonces[dc_nonce] = msg.get("nonce")
                files = [discord.File(p, filename="voice-message.ogg" if msg.get("voice") else None)
                         for p in msg.get("files", [])]
                reference = None
                if msg.get("reply_to"):
                    sf = known_ids.get(msg["reply_to"])
                    if sf:
                        reference = discord.MessageReference(
                            message_id=sf, channel_id=ch.id, fail_if_not_exists=False)
                voice = msg.get("voice")
                if isinstance(voice, dict) and len(msg.get("files") or []) == 1:
                    for f in files:
                        f.close()
                    files = []
                    sent = await send_voice_message(
                        ch, msg["files"][0], voice, dc_nonce, reference)
                else:
                    sent = await ch.send(msg.get("text") or None, files=files or None,
                                         nonce=dc_nonce, reference=reference)
                for f in files:
                    f.close()
                full = await to_msg(sent)
                store.save(msg["n"], full)
                send({"type": "sent", "nonce": msg.get("nonce"), "id": full["id"],
                      "discord_id": full["discord_id"], "date": full["date"], "msg": full})

            elif t == "edit":
                ch = await channel_by_n(msg["n"])
                sf = known_ids.get(msg.get("id"))
                if ch is not None and sf:
                    target = await message_by_id(ch, sf)
                    await target.edit(content=msg.get("text", ""))

            elif t == "react":
                # Приходит весь мой набор реакций — добавляем/убираем разницу.
                ch = await channel_by_n(msg["n"])
                sf = known_ids.get(msg.get("id"))
                if ch is None or not sf:
                    return
                target = await message_by_id(ch, sf)
                current = {str(r.emoji) for r in target.reactions
                           if r.me and not r.is_custom_emoji()}
                wanted = set(msg.get("emojis") or [])
                for emoji in wanted - current:
                    await target.add_reaction(emoji)
                    await asyncio.sleep(REACTION_GAP)
                for emoji in current - wanted:
                    await target.remove_reaction(emoji, client.user)
                    await asyncio.sleep(REACTION_GAP)

            elif t == "nex_plugins":
                if msg.get("reload"):
                    plugins.load_all()
                send({"type": "nex_plugins", "folder": str(plugins.folder),
                      "plugins": plugins.report})

            elif t == "nex_now_playing":
                text = (msg.get("text") or "").strip()[:120]
                if not ready.is_set():
                    pending_listening[:] = [text]  # до подключения — отложим
                else:
                    await set_listening(text)

            elif t == "typing":
                # Не чаще раза в TYPING_GAP секунд на канал: индикатор в Discord
                # и так держится ~10 секунд.
                n = msg["n"]
                now = time.time()
                if now - typing_sent.get(n, 0) < TYPING_GAP:
                    return
                typing_sent[n] = now
                ch = await channel_by_n(n)
                if ch is not None:
                    await ch.typing()

            elif t == "read":
                if not sync_read or time.time() < read_state["paused_until"]:
                    return
                n, up_to = msg["n"], msg.get("up_to_id") or 0
                if up_to <= max(read_pending.get(n, 0), read_acked.get(n, 0)):
                    return  # это уже прочитано — повторно не шлём
                read_pending[n] = up_to
                if read_state["task"] is None or read_state["task"].done():
                    read_state["task"] = asyncio.create_task(flush_reads())

            else:
                log.warning("Неизвестный тип сообщения от AyuGram: %s", t)
        except Exception as e:
            log.exception("Ошибка при обработке %s", t)
            if t == "send":
                send({"type": "sent", "nonce": msg.get("nonce"), "error": str(e)})

    attach(handle, client)
    await client.start(token)


async def run_discord() -> None:
    """
    Аккаунт Discord: вход по QR или по вставленному токену, выход.
    Пока не вошли — живём в состоянии «не вошёл» и ждём команду от AyuGram.
    """
    import discord
    from discord_login import LoginError, TokenStore, qr_login
    from profile_sync import ProfileSync

    store = TokenStore(DATA_DIR / "discord_token.bin")
    sync = ProfileSync(DATA_DIR, send)  # оформления профилей Nexgram

    # Токен из .env (старый способ) переносим в зашифрованное хранилище.
    load_dotenv(BASE_DIR / ".env")
    env_token = os.getenv("DISCORD_TOKEN", "").strip()
    if env_token and not store.load():
        store.save(env_token)
        log.warning("Токен из .env перенесён в зашифрованное хранилище — "
                    "строку DISCORD_TOKEN из .env можно удалить")

    state = {"handler": None, "client": None, "hello": False,
             "client_task": None, "login_task": None, "account": "logged_out"}

    def set_account(value: str, name: str | None = None):
        state["account"] = value
        send({"type": "account", "state": value, **({"name": name} if name else {})})

    def attach(handle, client):
        state["handler"], state["client"] = handle, client
        if state["hello"]:  # AyuGram поздоровался раньше, чем мы вошли
            asyncio.create_task(handle({"type": "hello"}))

    def start_client(token: str):
        async def runner():
            set_account("connecting")
            try:
                await run_client(token, attach)
            except discord.LoginFailure:
                store.clear()
                send({"type": "login_error", "error": "bad_token"})
            except Exception as e:
                log.exception("Discord-клиент упал: %s", e)
                send({"type": "login_error", "error": "connection"})
            finally:
                state["handler"] = state["client"] = None
                set_account("logged_out")
        state["client_task"] = asyncio.create_task(runner())

    async def stop_client():
        if state["client"] is not None:
            await state["client"].close()
        if state["client_task"] is not None:
            await asyncio.gather(state["client_task"], return_exceptions=True)

    async def do_qr_login():
        try:
            token = await qr_login(
                on_qr=lambda url: send({"type": "login_qr", "url": url}),
                on_scanned=lambda name: send({"type": "login_scanned", "name": name}))
        except LoginError as e:
            send({"type": "login_error", "error": str(e)})
            return
        except asyncio.CancelledError:
            return
        except Exception as e:
            log.exception("QR-вход не удался: %s", e)
            send({"type": "login_error", "error": "connection"})
            return
        store.save(token)
        start_client(token)

    async def dispatch(msg: dict):
        t = msg.get("type")
        if await sync.handle(msg):
            return  # синхронизация оформлений работает и без входа в Discord
        if t == "hello":
            state["hello"] = True
        if t == "account":
            send({"type": "account", "state": state["account"]})
        elif t == "login_qr":
            if state["login_task"] and not state["login_task"].done():
                state["login_task"].cancel()
            state["login_task"] = asyncio.create_task(do_qr_login())
        elif t == "login_cancel":
            if state["login_task"]:
                state["login_task"].cancel()
        elif t == "login_token":
            token = (msg.get("token") or "").strip().strip('"')
            if token:
                await stop_client()
                store.save(token)
                start_client(token)
        elif t == "logout":
            # Забываем токен на этом компе. Сам вход в аккаунт Discord
            # остаётся в списке устройств — его можно завершить в настройках Discord.
            await stop_client()
            store.clear()
            set_account("logged_out")
        elif state["handler"] is not None:
            await state["handler"](msg)
        elif t == "hello":
            set_account(state["account"])

    loop = asyncio.get_running_loop()
    start_stdin_reader(loop, dispatch)
    token = store.load()
    if token:
        start_client(token)
    else:
        log.info("Discord: не выполнен вход — ждём входа из AyuGram")
    await asyncio.Event().wait()


def main():
    fake = "--fake" in sys.argv
    log.info("Бэкенд Discord запущен (%s), протокол v%d", "тест" if fake else "Discord", PROTOCOL_VERSION)
    try:
        asyncio.run(run_fake() if fake else run_discord())
    except RuntimeError as e:
        # loop.stop() из потока stdin при закрытии AyuGram — штатный выход
        if "Event loop stopped" not in str(e):
            raise
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()

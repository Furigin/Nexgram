"""
Мост Discord <-> Telegram (только личка).

Как это работает:
  * Каждый личный чат Discord (ЛС или групповое ЛС) = отдельная маленькая
    группа в Telegram: в ней только ты и твой бот.
  * Пришло сообщение в Discord -> бот пишет его в нужную группу Telegram.
  * Ты пишешь в эту группу в Telegram -> сообщение уходит в Discord
    с твоего аккаунта.

Три подключения в одном процессе:
  tg_user  - твой аккаунт Telegram (создаёт группы и читает твои сообщения в них)
  tg_bot   - бот Telegram (публикует входящие сообщения из Discord)
  discord  - твой аккаунт Discord (через discord.py-self)

Все секреты берутся из .env (см. .env.example). Сессии и база соответствий
лежат в папке data/ — её нельзя никому отдавать и коммитить.
"""

import asyncio
import io
import json
import logging
import os
import sys
from pathlib import Path

import discord
from dotenv import load_dotenv
from telethon import TelegramClient, events, types, utils
from telethon.tl.functions.messages import CreateChatRequest, EditChatPhotoRequest

# --- Пути и настройки ---------------------------------------------------------

BASE_DIR = Path(__file__).resolve().parent
DATA_DIR = BASE_DIR / "data"
DATA_DIR.mkdir(exist_ok=True)
MAPPING_FILE = DATA_DIR / "mapping.json"

load_dotenv(BASE_DIR / ".env")


def require_env(name: str) -> str:
    """Берёт переменную из .env и падает с понятной ошибкой, если её нет."""
    value = os.getenv(name, "").strip()
    if not value:
        sys.exit(f"[ошибка] В .env не заполнено {name}. Смотри .env.example и README.md")
    return value


TG_API_ID = int(require_env("TG_API_ID"))
TG_API_HASH = require_env("TG_API_HASH")
TG_BOT_TOKEN = require_env("TG_BOT_TOKEN")
DISCORD_TOKEN = require_env("DISCORD_TOKEN")

# Приписка к названию группы в Telegram, например «Вася (Discord)»
TITLE_SUFFIX = os.getenv("TITLE_SUFFIX", " (Discord)")

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(name)s: %(message)s",
    handlers=[
        logging.StreamHandler(sys.stdout),
        logging.FileHandler(DATA_DIR / "bridge.log", encoding="utf-8"),
    ],
)
# Библиотеки очень болтливые — оставляем от них только предупреждения
logging.getLogger("telethon").setLevel(logging.WARNING)
logging.getLogger("discord").setLevel(logging.WARNING)
log = logging.getLogger("bridge")


# --- База соответствий «канал Discord <-> группа Telegram» -------------------

class Mapping:
    """
    Хранит пары {id канала Discord: id группы Telegram} в data/mapping.json.
    id группы хранится в «помеченном» виде Telethon (отрицательное число),
    его можно прямо передавать в send_message.
    """

    def __init__(self, path: Path):
        self.path = path
        self.dc_to_tg: dict[int, int] = {}
        if path.exists():
            raw = json.loads(path.read_text(encoding="utf-8"))
            self.dc_to_tg = {int(k): int(v) for k, v in raw.items()}
        self.tg_to_dc = {v: k for k, v in self.dc_to_tg.items()}

    def add(self, dc_channel_id: int, tg_chat_id: int) -> None:
        self.dc_to_tg[dc_channel_id] = tg_chat_id
        self.tg_to_dc[tg_chat_id] = dc_channel_id
        # Пишем во временный файл и подменяем — чтобы не сломать базу при вылете
        tmp = self.path.with_suffix(".tmp")
        tmp.write_text(json.dumps(self.dc_to_tg, indent=2), encoding="utf-8")
        tmp.replace(self.path)


mapping = Mapping(MAPPING_FILE)

# --- Клиенты -------------------------------------------------------------------

tg_user = TelegramClient(str(DATA_DIR / "tg_user"), TG_API_ID, TG_API_HASH)
tg_bot = TelegramClient(str(DATA_DIR / "tg_bot"), TG_API_ID, TG_API_HASH)
dc = discord.Client()

# id сообщений, которые мост сам отправил в Discord. Нужны, чтобы не
# пересылать их обратно в Telegram (иначе будет эхо).
sent_by_bridge: set[int] = set()

# Блокировки на каждый канал Discord: чтобы два сообщения подряд от нового
# собеседника не создали две группы.
create_locks: dict[int, asyncio.Lock] = {}

bot_username: str = ""


# --- Вспомогательное -----------------------------------------------------------

def channel_title(channel) -> str:
    """Название для группы в Telegram по каналу Discord."""
    if isinstance(channel, discord.DMChannel):
        user = channel.recipient
        name = user.display_name if user else "Discord"
    elif isinstance(channel, discord.GroupChannel):
        if channel.name:
            name = channel.name
        else:
            name = ", ".join(u.display_name for u in channel.recipients[:3]) or "Группа"
    else:
        name = getattr(channel, "name", None) or "Discord"
    # Telegram ограничивает название группы 128 символами
    return (name + TITLE_SUFFIX)[:128]


async def channel_avatar(channel) -> bytes | None:
    """Аватарка собеседника (для ЛС) или иконка группового ЛС."""
    try:
        if isinstance(channel, discord.DMChannel) and channel.recipient:
            asset = channel.recipient.display_avatar
        elif isinstance(channel, discord.GroupChannel) and channel.icon:
            asset = channel.icon
        else:
            return None
        return await asset.with_format("png").with_size(256).read()
    except Exception as e:  # аватарка не критична — просто пропускаем
        log.warning("Не удалось скачать аватарку: %s", e)
        return None


async def get_or_create_tg_chat(channel) -> int:
    """Возвращает id группы Telegram для канала Discord, при необходимости создаёт."""
    if channel.id in mapping.dc_to_tg:
        return mapping.dc_to_tg[channel.id]

    lock = create_locks.setdefault(channel.id, asyncio.Lock())
    async with lock:
        # Пока ждали блокировку, группу мог создать соседний вызов
        if channel.id in mapping.dc_to_tg:
            return mapping.dc_to_tg[channel.id]

        title = channel_title(channel)
        bot_entity = await tg_user.get_input_entity(bot_username)
        result = await tg_user(CreateChatRequest(users=[bot_entity], title=title))
        # Свежие версии Telegram возвращают InvitedUsers, старые — сразу Updates
        updates = getattr(result, "updates", result)
        chat = updates.chats[0]
        tg_chat_id = utils.get_peer_id(types.PeerChat(chat.id))

        avatar = await channel_avatar(channel)
        if avatar:
            try:
                uploaded = await tg_user.upload_file(avatar, file_name="avatar.png")
                await tg_user(EditChatPhotoRequest(
                    chat_id=chat.id,
                    photo=types.InputChatUploadedPhoto(file=uploaded),
                ))
            except Exception as e:
                log.warning("Не удалось поставить аватарку группе: %s", e)

        mapping.add(channel.id, tg_chat_id)
        log.info("Создана группа «%s» для канала Discord %s", title, channel.id)
        return tg_chat_id


# --- Discord -> Telegram -------------------------------------------------------

@dc.event
async def on_ready():
    log.info("Discord: вошёл как %s", dc.user)


@dc.event
async def on_message(message: discord.Message):
    # Работаем только с личкой: ЛС и групповые ЛС
    if not isinstance(message.channel, (discord.DMChannel, discord.GroupChannel)):
        return
    # Служебные сообщения (звонки, «добавил в группу» и т.п.) пропускаем
    if message.type not in (discord.MessageType.default, discord.MessageType.reply):
        return
    # Это сообщение мы сами отправили из Telegram — не гоняем по кругу
    if message.id in sent_by_bridge:
        sent_by_bridge.discard(message.id)
        return

    tg_chat_id = await get_or_create_tg_chat(message.channel)

    # Подпись автора:
    #  - своё сообщение, отправленное прямо из Discord, помечаем «Вы»
    #  - в групповых ЛС подписываем имя отправителя
    #  - в обычном ЛС подпись не нужна: в группе и так один собеседник
    if message.author.id == dc.user.id:
        prefix = "🗣 Вы (из Discord): "
    elif isinstance(message.channel, discord.GroupChannel):
        prefix = f"{message.author.display_name}: "
    else:
        prefix = ""

    text = message.content
    if message.stickers:
        text += "".join(f"\n[стикер: {s.name}]" for s in message.stickers)
    text = (prefix + text).strip()

    try:
        if message.attachments:
            # Каждое вложение отдельным сообщением, текст — подписью к первому
            for i, att in enumerate(message.attachments):
                data = io.BytesIO(await att.read())
                data.name = att.filename  # Telethon берёт тип файла из имени
                caption = text if i == 0 else ""
                await tg_bot.send_file(tg_chat_id, data, caption=caption)
        elif text:
            await tg_bot.send_message(tg_chat_id, text, link_preview=False)
    except Exception:
        log.exception("Не удалось переслать сообщение из Discord в Telegram")


# --- Telegram -> Discord -------------------------------------------------------

@tg_user.on(events.NewMessage(outgoing=True))
async def on_tg_outgoing(event: events.NewMessage.Event):
    """Ты написал что-то в Telegram. Если это группа-мост — шлём в Discord."""
    dc_channel_id = mapping.tg_to_dc.get(event.chat_id)
    if dc_channel_id is None:
        return  # обычный чат Telegram, не наш

    # Служебные события группы (смена названия, фото и т.п.) пропускаем
    if isinstance(event.message, types.MessageService):
        return

    channel = dc.get_channel(dc_channel_id)
    if channel is None:
        try:
            channel = await dc.fetch_channel(dc_channel_id)
        except Exception:
            log.exception("Не нашёл канал Discord %s", dc_channel_id)
            return

    text = event.raw_text or None
    try:
        if event.message.media and event.file:
            data = await tg_user.download_media(event.message, file=bytes)
            name = event.file.name or f"file{event.file.ext or ''}"
            sent = await channel.send(text, file=discord.File(io.BytesIO(data), filename=name))
        elif text:
            sent = await channel.send(text)
        else:
            return
        sent_by_bridge.add(sent.id)
    except Exception:
        log.exception("Не удалось отправить сообщение в Discord")
        await event.reply("⚠️ Не удалось отправить в Discord, подробности в data/bridge.log")


# --- Запуск --------------------------------------------------------------------

async def main():
    global bot_username

    # При первом запуске Telethon спросит номер телефона и код входа прямо в консоли.
    # Код вводишь только ты — он нигде не сохраняется, в data/ остаётся только сессия.
    await tg_user.start()
    await tg_bot.start(bot_token=TG_BOT_TOKEN)

    me = await tg_user.get_me()
    bot_me = await tg_bot.get_me()
    bot_username = bot_me.username
    log.info("Telegram: аккаунт %s, бот @%s", me.first_name, bot_username)
    log.info("Связанных чатов: %d", len(mapping.dc_to_tg))

    # Все три подключения работают параллельно; если одно упадёт — падает всё,
    # и это видно в логе (лучше, чем тихо работающий наполовину мост).
    await asyncio.gather(
        dc.start(DISCORD_TOKEN),
        tg_user.run_until_disconnected(),
        tg_bot.run_until_disconnected(),
    )


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        log.info("Мост остановлен")

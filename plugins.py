"""
Плагины Nexgram на Python.

Плагин — файл *.py в папке tdata/nexgram/plugins (рядом с данными Nexgram).
Файлы, начинающиеся с «_», не загружаются (так плагин можно выключить).

ВНИМАНИЕ: плагин — это обычный код с полным доступом к компьютеру.
Ставь только те, которым доверяешь (или которые написал сам).

Как написать плагин:

    NAME = "Пинг"                  # название (необязательно)

    def setup(nx):                 # вызывается при загрузке
        @nx.command("ping")        # в Discord-чате напиши ".ping"
        async def ping(chat, args):
            return "pong!"         # ответ уйдёт в этот чат (или None)

        @nx.on_discord_message     # каждое входящее сообщение Discord
        async def incoming(chat, msg):
            if "привет" in msg["text"].lower():
                await nx.send(chat, "И тебе привет!")

    nx.storage — словарь, сохраняется между запусками (у каждого плагина свой).
    nx.log("текст") — запись в лог.
"""

import importlib.util
import json
import logging
import traceback
from pathlib import Path

log = logging.getLogger("plugins")

COMMAND_PREFIX = "."


class PluginApi:
    def __init__(self, name: str, storage_path: Path, sender):
        self.name = name
        self._storage_path = storage_path
        self._sender = sender
        self.storage = {}
        if storage_path.exists():
            try:
                self.storage = json.loads(storage_path.read_text(encoding="utf-8"))
            except Exception:
                self.storage = {}
        self.commands = {}
        self.message_handlers = []

    def command(self, name: str):
        def register(func):
            self.commands[name.lower()] = func
            return func
        return register

    def on_discord_message(self, func):
        self.message_handlers.append(func)
        return func

    async def send(self, chat: int, text: str):
        await self._sender(chat, text)

    def log(self, text: str):
        log.info("[%s] %s", self.name, text)

    def save(self):
        self._storage_path.write_text(json.dumps(self.storage, ensure_ascii=False), encoding="utf-8")


class Plugins:
    def __init__(self, folder: Path, sender):
        self.folder = folder
        self.folder.mkdir(parents=True, exist_ok=True)
        self.sender = sender            # async (chat n, text) -> отправить в Discord
        self.loaded: list[PluginApi] = []
        self.report: list[dict] = []    # для окна «Плагины» в Nexgram

    def load_all(self):
        self.loaded, self.report = [], []
        for path in sorted(self.folder.glob("*.py")):
            if path.name.startswith("_"):
                self.report.append({"file": path.name, "name": path.stem, "state": "disabled"})
                continue
            try:
                spec = importlib.util.spec_from_file_location(f"nexgram_plugin_{path.stem}", path)
                module = importlib.util.module_from_spec(spec)
                spec.loader.exec_module(module)
                name = getattr(module, "NAME", path.stem)
                api = PluginApi(name, self.folder / f"{path.stem}.storage.json", self.sender)
                if hasattr(module, "setup"):
                    module.setup(api)
                self.loaded.append(api)
                self.report.append({"file": path.name, "name": name, "state": "ok",
                                    "commands": sorted(api.commands)})
                log.info("Плагин загружен: %s", name)
            except Exception:
                error = traceback.format_exc(limit=3)
                self.report.append({"file": path.name, "name": path.stem, "state": "error",
                                    "error": error[-600:]})
                log.warning("Плагин %s не загрузился:\n%s", path.name, error)

    async def handle_command(self, chat: int, text: str) -> str | None:
        """
        Если text — команда плагина («.ping арг»), выполняет её и возвращает
        ответ (или ""), иначе None — тогда сообщение уходит в Discord как обычно.
        """
        if not text.startswith(COMMAND_PREFIX) or len(text) < 2:
            return None
        name, _, args = text[len(COMMAND_PREFIX):].partition(" ")
        for api in self.loaded:
            func = api.commands.get(name.lower())
            if func is None:
                continue
            try:
                result = await func(chat, args.strip())
                api.save()
                return result or ""
            except Exception:
                log.warning("Команда %s плагина %s упала:\n%s", name, api.name,
                            traceback.format_exc(limit=3))
                return f"⚠️ Плагин «{api.name}»: ошибка в команде .{name}"
        return None

    async def on_discord_message(self, chat: int, msg: dict):
        for api in self.loaded:
            for func in api.message_handlers:
                try:
                    await func(chat, msg)
                except Exception:
                    log.warning("Плагин %s упал на сообщении:\n%s", api.name,
                                traceback.format_exc(limit=3))
            if api.message_handlers:
                api.save()

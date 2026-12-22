"""
Синхронизация оформлений профилей Nexgram с сервером (Cloudflare Worker,
tools/nexgram-sync-worker).

Команды от AyuGram (Nexgram):
  nex_sync_status            -> nex_sync_state
  nex_sync_login {server}    -> nex_sync_link {url}, потом nex_sync_state
  nex_sync_logout            -> nex_sync_state
  nex_publish {style}        -> (молча) PUT /profile
  nex_fetch {ids}            -> nex_styles {styles: {id: style}}

Адрес сервера — в sync.json, ключ доступа — зашифрован DPAPI (sync_key.bin).
"""

import asyncio
import json
import logging
from pathlib import Path

import aiohttp

from discord_login import TokenStore

log = logging.getLogger("sync")

POLL_INTERVAL = 2      # секунд между проверками, нажат ли Start
POLL_TIMEOUT = 600     # столько ждём нажатия Start
FETCH_BATCH = 100      # сервер отдаёт до 100 оформлений за запрос

# Общий сервер Nexgram: подставляется в окно подключения. Пока пользователь сам
# не нажал «Подключить», туда ничего не отправляется.
DEFAULT_SERVER = "https://nexgram-sync.ruslanyik8.workers.dev"

# Ответы сервера на попытку входа -> что показать.
LOGIN_ERRORS = {
    "no_bot": "на сервере ещё не задан токен бота",
    "bad_bot_token": "у сервера неверный токен бота",
    "webhook_failed": "сервер не смог привязать бота",
}


class ProfileSync:
    def __init__(self, data_dir: Path, send):
        self.send = send
        self.config_path = data_dir / "sync.json"
        self.keys = TokenStore(data_dir / "sync_key.bin")
        # Своё оформление хранит сам Nexgram, рядом с нашей папкой данных.
        self.profiles_path = data_dir.parent / "nexgram" / "profiles.json"
        self.last_track = ("", "")
        self.config = {}
        if self.config_path.exists():
            try:
                self.config = json.loads(self.config_path.read_text(encoding="utf-8"))
            except Exception:
                self.config = {}
        self.login_task = None

    @property
    def server(self) -> str:
        return (self.config.get("server") or "").rstrip("/")

    def _save_config(self):
        self.config_path.write_text(json.dumps(self.config), encoding="utf-8")

    def _state(self, state: str, **extra):
        self.send({"type": "nex_sync_state", "state": state,
                   "server": self.server or DEFAULT_SERVER,
                   "user_id": self.config.get("user_id", ""), **extra})

    def status(self):
        if not (self.server or DEFAULT_SERVER):
            self._state("no_server")
        elif self.server and self.keys.load():
            self._state("logged_in")
        else:
            self._state("logged_out")

    async def handle(self, msg: dict) -> bool:
        """True, если команда наша."""
        t = msg.get("type")
        if t == "nex_sync_status":
            self.status()
        elif t == "nex_sync_login":
            server = (msg.get("server") or self.server or DEFAULT_SERVER).strip().rstrip("/")
            if server and not server.startswith("https://"):
                self._state("error", error="адрес должен начинаться с https://")
                return True
            if server:
                self.config["server"] = server
                self._save_config()
            if not self.server:
                self._state("no_server")
                return True
            if self.login_task and not self.login_task.done():
                self.login_task.cancel()
            self.login_task = asyncio.create_task(self._login())
        elif t == "nex_sync_logout":
            self.keys.clear()
            self.config.pop("user_id", None)
            self._save_config()
            self.status()
        elif t == "nex_publish":
            await self._publish(msg.get("style") or {})
        elif t == "nex_fetch":
            await self._fetch([str(i) for i in (msg.get("ids") or [])])
        elif t == "nex_now_playing":
            # Трек — на сервер (если подключён), но сообщение идёт дальше:
            # его же обрабатывает Discord (статус «Слушает»).
            self.last_track = ((msg.get("text") or "").strip()[:120],
                               str(msg.get("cover") or "")[:22000])
            asyncio.create_task(self._status(*self.last_track))
            return False
        else:
            return False
        return True

    async def _status(self, text: str, cover: str = ""):
        key = self.keys.load()
        if not self.server or not key:
            return
        try:
            async with aiohttp.ClientSession() as http:
                async with http.put(self.server + "/status", data=json.dumps({"now_playing": text, "cover": cover}),
                                    headers={"Authorization": "Bearer " + key}) as r:
                    if r.status != 200:
                        log.warning("Синхронизация: статус -> HTTP %s", r.status)
        except Exception as e:
            log.warning("Синхронизация: статус не отправился: %s", e)

    async def _login(self):
        try:
            async with aiohttp.ClientSession() as http:
                async with http.post(self.server + "/auth/start") as r:
                    data = await r.json(content_type=None)
                if data.get("error"):
                    self._state("error", error=LOGIN_ERRORS.get(data["error"], data["error"]))
                    return
                nonce, url = data["nonce"], data["url"]
                self.send({"type": "nex_sync_link", "url": url})
                self._state("waiting")
                waited = 0
                while waited < POLL_TIMEOUT:
                    await asyncio.sleep(POLL_INTERVAL)
                    waited += POLL_INTERVAL
                    async with http.get(self.server + "/auth/check", params={"nonce": nonce}) as r:
                        data = await r.json(content_type=None)
                    if data.get("state") == "ok":
                        self.keys.save(data["key"])
                        self.config["user_id"] = data["user_id"]
                        self._save_config()
                        self._state("logged_in")
                        await self._publish_current()
                        return
                    if data.get("error"):
                        self._state("error", error="код устарел, нажми «Подключить» ещё раз")
                        return
                self._state("error", error="не дождались нажатия Start")
        except asyncio.CancelledError:
            raise
        except Exception as e:
            log.warning("Синхронизация: вход не удался: %s", e)
            self._state("error", error="сервер недоступен")

    async def _publish_current(self):
        """Сразу после входа: оформление могли настроить ещё до подключения."""
        try:
            saved = json.loads(self.profiles_path.read_text(encoding="utf-8"))
            # own_active — с учётом ночного стиля (Nexgram 0.7 и новее).
            own = saved.get("own_active") or saved.get("own") or {}
        except (OSError, ValueError):
            own = {}
        if own and own != {"v": 1}:
            await self._publish(own)
        if self.last_track[0]:
            await self._status(*self.last_track)

    async def _publish(self, style: dict):
        key = self.keys.load()
        if not self.server or not key:
            return
        try:
            async with aiohttp.ClientSession() as http:
                method = http.delete if not style or style == {"v": 1} else http.put
                kwargs = {} if method == http.delete else {"data": json.dumps(style)}
                async with method(self.server + "/profile",
                                  headers={"Authorization": "Bearer " + key}, **kwargs) as r:
                    if r.status != 200:
                        log.warning("Синхронизация: публикация -> HTTP %s", r.status)
        except Exception as e:
            log.warning("Синхронизация: публикация не удалась: %s", e)

    async def _fetch(self, ids: list):
        if not self.server or not ids:
            return
        styles, status, covers = {}, {}, {}
        try:
            async with aiohttp.ClientSession() as http:
                queue = list(ids)
                while queue:
                    chunk, queue = queue[:FETCH_BATCH], queue[FETCH_BATCH:]
                    async with http.get(self.server + "/profiles",
                                        params={"ids": ",".join(chunk)}) as r:
                        # Ошибка сервера — не «оформлений нет»: иначе сотрём то, что уже видно.
                        r.raise_for_status()
                        data = await r.json(content_type=None)
                    # Не влезшие в ответ — ещё раз (защита от зацикливания: их должно стать меньше).
                    left = [i for i in data.get("next") or [] if i in chunk]
                    if len(left) < len(chunk):
                        queue += left
                    styles.update(data.get("styles") or {})
                    status.update(data.get("status") or {})
                    covers.update(data.get("covers") or {})
        except Exception as e:
            log.warning("Синхронизация: загрузка оформлений не удалась: %s", e)
            return
        # Пустые тоже шлём: пользователь мог убрать оформление.
        self.send({"type": "nex_styles", "styles": {i: styles.get(i, {}) for i in ids},
                   "status": {i: status.get(i, "") for i in ids},
                   "covers": {i: covers.get(i, "") for i in ids}})

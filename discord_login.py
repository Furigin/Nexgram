"""
Вход в Discord для Nexgram: по QR-коду (как в веб-версии Discord) и хранение
токена в зашифрованном виде.

QR-вход (remote auth, протокол v2):
  1. Создаём пару ключей RSA-2048, отправляем публичный ключ шлюзу Discord.
  2. Шлюз проверяет, что приватный ключ у нас (nonce_proof), и даёт «отпечаток».
  3. Показываем QR https://discord.com/ra/<отпечаток>, человек сканирует его
     приложением Discord на телефоне и подтверждает вход.
  4. Шлюз отдаёт «билет», меняем его на токен — токен приходит зашифрованным
     нашим ключом, расшифровать его можем только мы.
Пароль нигде не вводится. Если Discord попросит капчу — сообщаем об ошибке
(обходить капчу мы не будем), остаётся запасной вариант: вставить токен.

Хранение токена: Windows DPAPI (CryptProtectData) — файл data/discord_token.bin
можно расшифровать только под этой же учётной записью Windows на этом компе.
"""

import asyncio
import base64
import ctypes
import ctypes.wintypes
import hashlib
import json
import logging
import random
from pathlib import Path

import aiohttp
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa

log = logging.getLogger("login")

GATEWAY_URL = "wss://remote-auth-gateway.discord.gg/?v=2"
LOGIN_URL = "https://discord.com/api/v9/users/@me/remote-auth/login"
ORIGIN = "https://discord.com"


# --- Шифрование токена (Windows DPAPI) -------------------------------------------

class _Blob(ctypes.Structure):
    _fields_ = [("cbData", ctypes.wintypes.DWORD),
                ("pbData", ctypes.POINTER(ctypes.c_char))]


def _blob(data: bytes) -> _Blob:
    buf = ctypes.create_string_buffer(data, len(data))
    return _Blob(len(data), ctypes.cast(buf, ctypes.POINTER(ctypes.c_char)))


def _dpapi(data: bytes, protect: bool) -> bytes:
    crypt32 = ctypes.windll.crypt32
    kernel32 = ctypes.windll.kernel32
    src, dst = _blob(data), _Blob()
    func = crypt32.CryptProtectData if protect else crypt32.CryptUnprotectData
    # описание, энтропия, reserved, prompt — не нужны; 0x1 = без UI
    if not func(ctypes.byref(src), None, None, None, None, 0x1, ctypes.byref(dst)):
        raise OSError("DPAPI: не удалось " + ("зашифровать" if protect else "расшифровать"))
    try:
        return ctypes.string_at(dst.pbData, dst.cbData)
    finally:
        kernel32.LocalFree(dst.pbData)


class TokenStore:
    """Токен Discord в зашифрованном файле."""

    def __init__(self, path: Path):
        self.path = path

    def load(self) -> str | None:
        if not self.path.exists():
            return None
        try:
            return _dpapi(self.path.read_bytes(), protect=False).decode("utf-8")
        except Exception as e:
            log.warning("Сохранённый токен не расшифровался: %s", e)
            return None

    def save(self, token: str) -> None:
        tmp = self.path.with_suffix(".tmp")
        tmp.write_bytes(_dpapi(token.encode("utf-8"), protect=True))
        tmp.replace(self.path)

    def clear(self) -> None:
        self.path.unlink(missing_ok=True)


# --- QR-вход ----------------------------------------------------------------------

class LoginError(Exception):
    pass


async def qr_login(on_qr, on_scanned) -> str:
    """
    Полный QR-вход. on_qr(url) — показать QR, on_scanned(name) — QR отсканирован,
    ждём подтверждения на телефоне. Возвращает токен или бросает LoginError.
    """
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    oaep = padding.OAEP(mgf=padding.MGF1(hashes.SHA256()), algorithm=hashes.SHA256(), label=None)

    def decrypt(b64: str) -> bytes:
        return key.decrypt(base64.b64decode(b64), oaep)

    spki = key.public_key().public_bytes(
        serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
    my_fingerprint = base64.urlsafe_b64encode(hashlib.sha256(spki).digest()).decode().rstrip("=")

    async with aiohttp.ClientSession() as http:
        async with http.ws_connect(GATEWAY_URL, headers={"Origin": ORIGIN}, heartbeat=None) as ws:
            heartbeat_task = None

            async def heartbeat(interval_ms: int):
                await asyncio.sleep(random.random() * interval_ms / 1000)
                while True:
                    await ws.send_json({"op": "heartbeat"})
                    await asyncio.sleep(interval_ms / 1000)

            try:
                async for raw in ws:
                    if raw.type != aiohttp.WSMsgType.TEXT:
                        break
                    msg = json.loads(raw.data)
                    op = msg.get("op")
                    if op == "hello":
                        heartbeat_task = asyncio.create_task(heartbeat(msg["heartbeat_interval"]))
                        await ws.send_json({"op": "init",
                                            "encoded_public_key": base64.b64encode(spki).decode()})
                    elif op == "nonce_proof":
                        nonce = decrypt(msg["encrypted_nonce"])
                        await ws.send_json({"op": "nonce_proof",
                                            "nonce": base64.urlsafe_b64encode(nonce).decode().rstrip("=")})
                    elif op == "pending_remote_init":
                        if msg.get("fingerprint") != my_fingerprint:
                            log.warning("Отпечаток ключа не совпал — продолжаем по присланному")
                        on_qr(f"https://discord.com/ra/{msg['fingerprint']}")
                    elif op == "pending_ticket":
                        # id:discriminator:avatar:username
                        payload = decrypt(msg["encrypted_user_payload"]).decode("utf-8")
                        on_scanned(payload.split(":", 3)[-1])
                    elif op == "pending_login":
                        return await _exchange_ticket(http, msg["ticket"], decrypt)
                    elif op == "cancel":
                        raise LoginError("cancelled")
            finally:
                if heartbeat_task:
                    heartbeat_task.cancel()
            code = ws.close_code
    raise LoginError("expired" if code == 4003 else f"closed_{code}")


async def _exchange_ticket(http: aiohttp.ClientSession, ticket: str, decrypt) -> str:
    headers = {"Origin": ORIGIN, "Content-Type": "application/json"}
    async with http.post(LOGIN_URL, json={"ticket": ticket}, headers=headers) as resp:
        data = await resp.json(content_type=None)
    if "encrypted_token" in data:
        return decrypt(data["encrypted_token"]).decode("utf-8")
    if "captcha_key" in data or "captcha_sitekey" in data:
        # Капчу не обходим: пусть человек попробует позже или вставит токен.
        raise LoginError("captcha")
    log.warning("Discord не отдал токен: %s", {k: data[k] for k in list(data)[:3]})
    raise LoginError("no_token")

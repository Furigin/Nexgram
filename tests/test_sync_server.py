"""
Сквозной тест синхронизации: настоящий ProfileSync + worker.js, запущенный
локально (wrangler dev, база во временной папке). Telegram заменён заглушкой.

Запуск:  .venv\\Scripts\\python.exe tests\\test_sync_server.py
В интернет (Cloudflare, Telegram) ничего не отправляет.
"""
import asyncio
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import aiohttp
from aiohttp import web

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
import profile_sync  # noqa: E402

WORKER = ROOT / "tools" / "nexgram-sync-worker"
PORT, TG_PORT = 8791, 8792
URL = f"http://127.0.0.1:{PORT}"
NPX = shutil.which("npx")
profile_sync.POLL_INTERVAL = 0.2

calls = []  # что сервер отправил в «Telegram»


async def fake_telegram(request):
    method = request.path.rsplit("/", 1)[-1]
    calls.append((method, await request.json()))
    return web.json_response({"ok": True, "result": {"username": "test_bot"}})


def last(method):
    return next(body for name, body in reversed(calls) if name == method)


async def login(http, sync, sent, user_id):
    """Весь путь входа: ссылка -> Start -> кнопка «Да, это я» -> ключ."""
    task = asyncio.create_task(sync._login())
    while not any(m["type"] == "nex_sync_link" for m in sent):
        assert not task.done(), sent
        await asyncio.sleep(0.05)
    link = next(m["url"] for m in sent if m["type"] == "nex_sync_link")
    assert link.startswith("https://t.me/test_bot?start="), link
    nonce = link.split("start=")[1]
    head = {"X-Telegram-Bot-Api-Secret-Token": last("setWebhook")["secret_token"]}
    who = {"id": user_id}

    async def hook(update, headers=head):
        async with http.post(URL + "/tg", json=update, headers=headers) as r:
            return r.status

    press = {"callback_query": {"id": "1", "from": who, "data": nonce,
                                "message": {"message_id": 5, "chat": who}}}
    assert await hook(press, {}) == 403, "вебхук без подписи должен отклоняться"
    assert await hook({"message": {"from": who, "text": "/start " + nonce}}) == 200
    await asyncio.sleep(0.6)
    assert not task.done(), "одного Start мало, нужна кнопка"
    assert last("sendMessage")["reply_markup"]["inline_keyboard"][0][0]["callback_data"] == nonce
    assert await hook(press) == 200
    await asyncio.wait_for(task, 10)
    assert sent[-1]["state"] == "logged_in" and sent[-1]["user_id"] == str(user_id), sent[-1]
    async with http.get(URL + "/auth/check", params={"nonce": nonce}) as r:
        assert (await r.json())["state"] == "waiting", "код должен быть одноразовым"


async def scenario(tmp: Path):
    async with aiohttp.ClientSession() as http:
        for _ in range(150):
            try:
                async with http.get(URL + "/") as r:
                    assert await r.json() == {"ok": True, "bot": True}
                    break
            except aiohttp.ClientError:
                await asyncio.sleep(0.2)
        else:
            raise RuntimeError("wrangler dev не запустился")

        def client(name, own):
            data = tmp / name / "discord"
            data.mkdir(parents=True)
            (tmp / name / "nexgram").mkdir()
            (tmp / name / "nexgram" / "profiles.json").write_text(
                # Публиковаться должен активный стиль (ночью это не own).
                json.dumps({"own": {"v": 1, "name": "дневной"}, "own_active": own}),
                encoding="utf-8")
            sent = []
            sync = profile_sync.ProfileSync(data, sent.append)
            sync.config["server"] = URL
            return sync, sent

        async def fetch(sync, sent, ids):
            sent.clear()
            await sync._fetch(ids)
            return sent[-1] if sent else None

        # Оформление и трек, заданные ДО подключения, публикуются сразу после входа.
        style = {"v": 1, "name": "Тест ⚡", "card_html": '<b>"x"</b>\n'}
        a, a_sent = client("a", style)
        a.last_track = ("Артист — Трек", "QUJD")
        await login(http, a, a_sent, 111)
        b, b_sent = client("b", {})
        got = await fetch(b, b_sent, ["111", "222"])
        assert got["styles"] == {"111": style, "222": {}}, got
        assert got["status"]["111"] == "Артист — Трек" and got["covers"]["111"] == "QUJD", got
        print("вход, публикация, трек: OK")

        # Чужим или поддельным ключом ничего не поменять.
        key = a.keys.load()
        for bad in ("", "222." + key.split(".")[1], key[:-1] + ("0" if key[-1] != "0" else "1")):
            async with http.put(URL + "/profile", data="{}",
                                headers={"Authorization": "Bearer " + bad}) as r:
                assert r.status == 401, bad
        head = {"Authorization": "Bearer " + key}
        for body, code in (("{broken", 400), ("[1]", 400), ('{"a":"' + "x" * 1700000 + '"}', 413)):
            async with http.put(URL + "/profile", data=body, headers=head) as r:
                assert r.status == code, (body[:10], r.status)
        assert (await fetch(b, b_sent, ["111"]))["styles"]["111"] == style
        print("чужие ключи и битые данные отклоняются: OK")

        # Четыре тяжёлых профиля (по 1,5 МБ) не влезают в один ответ — приходят все.
        await login(http, b, b_sent, 222)
        big = {"v": 1, "cover": "A" * 1_500_000}
        users = {"111": a, "222": b}
        for uid in ("333", "444"):
            users[uid], sent = client(uid, {})
            await login(http, users[uid], sent, int(uid))
        await asyncio.gather(*(u._publish(big) for u in users.values()))
        got = await fetch(b, b_sent, [*users, "555"])
        assert all(got["styles"][u] == big for u in users) and got["styles"]["555"] == {}
        print("тяжёлые профили частями: OK")

        # Убрали трек и оформление.
        await a._status("")
        await a._publish({"v": 1})
        got = await fetch(b, b_sent, ["111"])
        assert got["styles"]["111"] == {} and got["status"]["111"] == "", got
        print("удаление: OK")


async def main():
    app = web.Application()
    app.router.add_post("/{tail:.*}", fake_telegram)
    runner = web.AppRunner(app)
    await runner.setup()
    await web.TCPSite(runner, "127.0.0.1", TG_PORT).start()

    tmp = Path(tempfile.mkdtemp(prefix="nexsync"))
    state = ["--persist-to", str(tmp / "db")]
    subprocess.run([NPX, "--yes", "wrangler", "d1", "execute", "nexgram", "--local",
                    "--file", "schema.sql", *state], cwd=WORKER, check=True,
                   stdout=subprocess.DEVNULL)
    log = open(tmp / "wrangler.log", "wb")
    server = subprocess.Popen(
        [NPX, "--yes", "wrangler", "dev", "--local", "--ip", "127.0.0.1", "--port", str(PORT),
         "--var", "BOT_TOKEN:test", "--var", f"TELEGRAM_API:http://127.0.0.1:{TG_PORT}", *state],
        cwd=WORKER, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
    try:
        await scenario(tmp)
        print("OK")
    except BaseException:
        print((tmp / "wrangler.log").read_text(encoding="utf-8", errors="replace")[-3000:])
        raise
    finally:
        # npx запускает дерево процессов — закрываем его целиком.
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(server.pid)], capture_output=True)
        log.close()
        await runner.cleanup()
        shutil.rmtree(tmp, ignore_errors=True)


asyncio.run(main())

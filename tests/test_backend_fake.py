"""
Проверка протокола discord_backend.py в тестовом режиме (--fake):
делаем то же, что делает форк AyuGram, и сверяем ответы.

Запуск из папки проекта:
    .venv\\Scripts\\python.exe tests\\test_backend_fake.py
"""
import json
import subprocess
import sys
from pathlib import Path

BACKEND = Path(__file__).resolve().parent.parent / "discord_backend.py"

p = subprocess.Popen([sys.executable, str(BACKEND), "--fake"], stdin=subprocess.PIPE,
                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)


def send(obj):
    p.stdin.write((json.dumps(obj, ensure_ascii=False) + "\n").encode())
    p.stdin.flush()


def recv():
    obj = json.loads(p.stdout.readline().decode("utf-8"))
    print("<-", obj["type"], json.dumps(obj, ensure_ascii=False)[:120])
    return obj


send({"type": "hello", "version": 1})
assert recv()["type"] == "ready"
chats = recv()
assert chats["type"] == "chats"
n = chats["chats"][0]["n"]

send({"type": "history", "n": n, "limit": 20})
h = recv()
assert h["type"] == "history" and len(h["messages"]) >= 1

send({"type": "send", "n": n, "text": "проверка", "nonce": "abc"})
s = recv()
assert s["type"] == "sent" and s["nonce"] == "abc" and s["id"] > h["messages"][-1]["id"]
t = recv()
assert t["type"] == "typing"
e = recv()
assert e["type"] == "message" and e["msg"]["text"] == "Эхо: проверка"
assert e["msg"]["id"] < (1 << 56), "id не влезает в серверный диапазон Telegram"

p.stdin.close()  # AyuGram закрылся -> бэкенд должен завершиться сам
p.wait(timeout=10)
assert p.returncode == 0
print("OK")

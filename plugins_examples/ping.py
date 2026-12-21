"""Пример плагина Nexgram: команды .ping и .roll, автоответ на «привет»."""
import random

NAME = "Пример: пинг и кубик"


def setup(nx):
    @nx.command("ping")
    async def ping(chat, args):
        return "pong! 🏓"

    @nx.command("roll")
    async def roll(chat, args):
        sides = int(args) if args.isdigit() and int(args) > 1 else 6
        result = random.randint(1, sides)
        nx.storage["rolls"] = nx.storage.get("rolls", 0) + 1
        return f"🎲 {result} (из {sides}, всего бросков: {nx.storage['rolls']})"

    @nx.on_discord_message
    async def greet(chat, msg):
        if not msg.get("out") and msg.get("text", "").strip().lower() == "привет":
            nx.log(f"поздоровались в чате {chat}")

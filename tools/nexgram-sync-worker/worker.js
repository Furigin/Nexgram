// Сервер синхронизации оформлений Nexgram (Cloudflare Worker).
//
// Хранит только оформления профилей: KV "style:<telegram id>" -> JSON.
// Менять можно только своё: владение Telegram-аккаунтом подтверждается через
// бота (человек жмёт Start по ссылке с одноразовым кодом), после чего сервер
// выдаёт ключ = id + HMAC(id). Сам Telegram-аккаунт сервер не трогает.
//
// Переменные окружения (wrangler):
//   NEXGRAM        — KV namespace
//   BOT_TOKEN      — секрет: токен бота от @BotFather
//   BOT_USERNAME   — имя бота без @ (в wrangler.toml)
//   HMAC_SECRET    — секрет: длинная случайная строка
//
// API:
//   POST /auth/start              -> { nonce, url }
//   GET  /auth/check?nonce=...    -> { state: "waiting" } | { state: "ok", user_id, key }
//   PUT  /profile   (Bearer key)  -> сохранить своё оформление (JSON, до 300 КБ)
//   DELETE /profile (Bearer key)  -> удалить своё оформление
//   PUT  /status    (Bearer key)  -> «сейчас играет» { now_playing, cover } (15 минут)
//   GET  /profiles?ids=1,2,3      -> { styles, status, covers }  (до 100 id)
//   POST /tg/<HMAC_SECRET>        -> вебхук Telegram (Start от пользователя)
//   GET  /setup?secret=<HMAC_SECRET> -> один раз: привязать вебхук бота

const MAX_STYLE = 1600 * 1024; // аватарка, обложка и GIF-аватарка в base64
const MAX_IDS = 100;
const NONCE_TTL = 600; // 10 минут на нажатие Start

const json = (data, status = 200) => new Response(JSON.stringify(data), {
  status,
  headers: { "content-type": "application/json; charset=utf-8" },
});

async function hmac(secret, text) {
  const key = await crypto.subtle.importKey(
    "raw", new TextEncoder().encode(secret),
    { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
  const sig = await crypto.subtle.sign("HMAC", key, new TextEncoder().encode(text));
  return [...new Uint8Array(sig)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

function randomToken(bytes = 16) {
  const data = crypto.getRandomValues(new Uint8Array(bytes));
  return [...data].map((b) => b.toString(16).padStart(2, "0")).join("");
}

// Ключ: "<id>.<hmac>". Возвращает id или null.
async function checkKey(env, request) {
  const auth = request.headers.get("authorization") || "";
  const key = auth.replace(/^Bearer\s+/i, "");
  const [id, sig] = key.split(".");
  if (!/^\d{1,20}$/.test(id || "") || !sig) return null;
  const expected = await hmac(env.HMAC_SECRET, "user:" + id);
  return sig === expected ? id : null;
}

async function telegram(env, method, body) {
  return fetch(`https://api.telegram.org/bot${env.BOT_TOKEN}/${method}`, {
    method: "POST",
    headers: { "content-type": "application/json" },
    body: JSON.stringify(body),
  });
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    const path = url.pathname;

    if (path === "/auth/start" && request.method === "POST") {
      const nonce = randomToken();
      await env.NEXGRAM.put("nonce:" + nonce, "waiting", { expirationTtl: NONCE_TTL });
      return json({ nonce, url: `https://t.me/${env.BOT_USERNAME}?start=${nonce}` });
    }

    if (path === "/auth/check" && request.method === "GET") {
      const nonce = url.searchParams.get("nonce") || "";
      if (!/^[0-9a-f]{32}$/.test(nonce)) return json({ error: "bad_nonce" }, 400);
      const value = await env.NEXGRAM.get("nonce:" + nonce);
      if (value === null) return json({ error: "expired" }, 404);
      if (value === "waiting") return json({ state: "waiting" });
      await env.NEXGRAM.delete("nonce:" + nonce); // одноразовый
      const key = value + "." + await hmac(env.HMAC_SECRET, "user:" + value);
      return json({ state: "ok", user_id: value, key });
    }

    if (path === "/profile" && (request.method === "PUT" || request.method === "DELETE")) {
      const id = await checkKey(env, request);
      if (!id) return json({ error: "unauthorized" }, 401);
      if (request.method === "DELETE") {
        await env.NEXGRAM.delete("style:" + id);
        return json({ ok: true });
      }
      const text = await request.text();
      if (text.length > MAX_STYLE) return json({ error: "too_large" }, 413);
      try {
        const style = JSON.parse(text);
        if (typeof style !== "object" || style === null || Array.isArray(style)) throw 0;
      } catch {
        return json({ error: "bad_json" }, 400);
      }
      await env.NEXGRAM.put("style:" + id, text);
      return json({ ok: true });
    }

    if (path === "/status" && request.method === "PUT") {
      // «Сейчас играет»: маленькая отдельная запись, живёт 15 минут.
      const id = await checkKey(env, request);
      if (!id) return json({ error: "unauthorized" }, 401);
      const body = await request.json().catch(() => ({}));
      const text = String(body.now_playing || "").slice(0, 120);
      // Обложка трека: маленький JPEG в base64 (до ~16 КБ).
      const cover = String(body.cover || "");
      const coverOk = cover.length > 0 && cover.length <= 22000
        && /^[A-Za-z0-9+/=]+$/.test(cover);
      if (text) {
        await env.NEXGRAM.put("status:" + id, text, { expirationTtl: 900 });
        if (coverOk) {
          await env.NEXGRAM.put("cover:" + id, cover, { expirationTtl: 900 });
        } else {
          await env.NEXGRAM.delete("cover:" + id);
        }
      } else {
        await env.NEXGRAM.delete("status:" + id);
        await env.NEXGRAM.delete("cover:" + id);
      }
      return json({ ok: true });
    }

    if (path === "/profiles" && request.method === "GET") {
      const ids = (url.searchParams.get("ids") || "")
        .split(",").filter((x) => /^\d{1,20}$/.test(x)).slice(0, MAX_IDS);
      const styles = {};
      const status = {};
      const covers = {};
      await Promise.all(ids.map(async (id) => {
        const [text, playing, cover] = await Promise.all([
          env.NEXGRAM.get("style:" + id),
          env.NEXGRAM.get("status:" + id),
          env.NEXGRAM.get("cover:" + id),
        ]);
        if (text) styles[id] = JSON.parse(text);
        if (playing) status[id] = playing;
        if (playing && cover) covers[id] = cover;
      }));
      return json({ styles, status, covers });
    }

    if (path === "/tg/" + env.HMAC_SECRET && request.method === "POST") {
      const update = await request.json().catch(() => ({}));
      const message = update.message || {};
      const text = message.text || "";
      const from = message.from || {};
      const match = text.match(/^\/start\s+([0-9a-f]{32})$/);
      if (match && from.id) {
        const pending = await env.NEXGRAM.get("nonce:" + match[1]);
        if (pending === "waiting") {
          await env.NEXGRAM.put("nonce:" + match[1], String(from.id), { expirationTtl: NONCE_TTL });
          await telegram(env, "sendMessage", {
            chat_id: from.id,
            text: "Готово! Nexgram подключён к синхронизации оформления. Можно вернуться в приложение.",
          });
        } else {
          await telegram(env, "sendMessage", {
            chat_id: from.id, text: "Код устарел. Нажми «Подключить» в Nexgram ещё раз.",
          });
        }
      } else if (from.id) {
        await telegram(env, "sendMessage", {
          chat_id: from.id,
          text: "Это бот синхронизации оформления Nexgram. Подключение — из настроек Nexgram.",
        });
      }
      return json({ ok: true });
    }

    if (path === "/setup" && request.method === "GET") {
      if (url.searchParams.get("secret") !== env.HMAC_SECRET) return json({ error: "forbidden" }, 403);
      const hook = `${url.origin}/tg/${env.HMAC_SECRET}`;
      const result = await telegram(env, "setWebhook", { url: hook, allowed_updates: ["message"] });
      return json(await result.json());
    }

    return json({ error: "not_found" }, 404);
  },
};

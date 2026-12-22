// Сервер синхронизации оформлений Nexgram (Cloudflare Worker + база D1).
//
// Хранит только оформления профилей и «сейчас слушает». Менять можно только
// своё: человек подтверждает свой Telegram через бота, после чего сервер
// выдаёт ключ "<id>.<подпись>". К самому аккаунту Telegram доступа нет.
//
// Настройка: база DB (schema.sql) и секрет BOT_TOKEN. Ключ подписи, имя бота
// и привязку бота сервер делает сам при первом входе.
//
// API:
//   GET  /                        -> { ok, bot }  (bot: задан ли токен)
//   POST /auth/start              -> { nonce, url }
//   GET  /auth/check?nonce=...    -> { state: "waiting" } | { state: "ok", user_id, key }
//   PUT  /profile   (Bearer key)  -> сохранить своё оформление (JSON)
//   DELETE /profile (Bearer key)  -> удалить своё оформление
//   PUT  /status    (Bearer key)  -> { now_playing, cover }, живёт 15 минут
//   GET  /profiles?ids=1,2,3      -> { styles, status, covers, next }  (до 100 id)
//        next — id, которые не влезли в ответ: их надо запросить ещё раз
//   POST /tg                      -> вебхук Telegram

const MAX_STYLE = 1600 * 1024;       // строка в D1 — не больше 2 МБ
const MAX_RESPONSE = 4 * 1024 * 1024; // оформлений в одном ответе
const MAX_IDS = 100;
const LOGIN_TTL = 600;               // 10 минут на подтверждение в боте
const STATUS_TTL = 900;

const now = () => Math.floor(Date.now() / 1000);

const raw = (text, status = 200) => new Response(text, {
  status,
  headers: { "content-type": "application/json; charset=utf-8" },
});
const json = (data, status = 200) => raw(JSON.stringify(data), status);

const hex = (bytes) => [...new Uint8Array(bytes)]
  .map((b) => b.toString(16).padStart(2, "0")).join("");

// --- Подписи ---------------------------------------------------------------

// Ключ подписи создаётся один раз и лежит в базе. INSERT OR IGNORE — чтобы
// два одновременных первых запроса не сделали два разных ключа.
let secretCache = null;
async function secret(env) {
  if (!secretCache) {
    const fresh = hex(crypto.getRandomValues(new Uint8Array(32)));
    await env.DB.prepare("INSERT OR IGNORE INTO meta (key, value) VALUES ('secret', ?1)")
      .bind(fresh).run();
    secretCache = await getMeta(env, "secret");
  }
  return secretCache;
}

async function getMeta(env, key) {
  return env.DB.prepare("SELECT value FROM meta WHERE key = ?1").bind(key).first("value");
}

async function sign(env, text) {
  const key = await crypto.subtle.importKey(
    "raw", new TextEncoder().encode(await secret(env)),
    { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
  return hex(await crypto.subtle.sign("HMAC", key, new TextEncoder().encode(text)));
}

// Сравнение без утечки по времени.
function same(a, b) {
  if (a.length !== b.length) return false;
  let diff = 0;
  for (let i = 0; i < a.length; i++) diff |= a.charCodeAt(i) ^ b.charCodeAt(i);
  return diff === 0;
}

// Ключ пользователя "<id>.<подпись>" -> id или null.
async function checkKey(env, request) {
  const key = (request.headers.get("authorization") || "").replace(/^Bearer\s+/i, "");
  const [id, sig] = key.split(".");
  if (!/^\d{1,15}$/.test(id || "") || !sig) return null;
  return same(sig, await sign(env, "user:" + id)) ? Number(id) : null;
}

// Одноразовый код входа: 24 hex случайных + 8 hex времени + 16 hex подписи.
// Подписан, поэтому в базу до подтверждения ничего не пишем.
async function makeNonce(env) {
  const body = hex(crypto.getRandomValues(new Uint8Array(12)))
    + (now() + LOGIN_TTL).toString(16).padStart(8, "0");
  return body + (await sign(env, "nonce:" + body)).slice(0, 16);
}

async function checkNonce(env, nonce) {
  if (!/^[0-9a-f]{48}$/.test(nonce)) return false;
  const body = nonce.slice(0, 32);
  return parseInt(body.slice(24), 16) > now()
    && same(nonce.slice(32), (await sign(env, "nonce:" + body)).slice(0, 16));
}

// --- Бот -------------------------------------------------------------------

async function telegram(env, method, body = {}) {
  const api = env.TELEGRAM_API || "https://api.telegram.org"; // подмена — для тестов
  const response = await fetch(`${api}/bot${env.BOT_TOKEN}/${method}`, {
    method: "POST",
    headers: { "content-type": "application/json" },
    body: JSON.stringify(body),
  });
  return response.json();
}

// Узнаёт имя бота и привязывает его к этому серверу. Повторно — только если
// сменился токен или адрес сервера. Возвращает имя бота.
async function ensureBot(env, origin) {
  const mark = await sign(env, "bot:" + origin + ":" + env.BOT_TOKEN);
  const saved = JSON.parse((await getMeta(env, "bot")) || "{}");
  if (saved.mark === mark) return saved.username;

  const me = await telegram(env, "getMe");
  if (!me.ok) throw new Error("bad_bot_token");
  const hook = await telegram(env, "setWebhook", {
    url: origin + "/tg",
    secret_token: await sign(env, "webhook"),
    allowed_updates: ["message", "callback_query"],
  });
  if (!hook.ok) throw new Error("webhook_failed");
  await env.DB.prepare("INSERT OR REPLACE INTO meta (key, value) VALUES ('bot', ?1)")
    .bind(JSON.stringify({ mark, username: me.result.username })).run();
  return me.result.username;
}

async function onTelegram(env, update) {
  const message = update.message;
  if (message?.from?.id) {
    const nonce = (message.text || "").match(/^\/start\s+([0-9a-f]{48})$/)?.[1];
    if (!nonce) {
      await telegram(env, "sendMessage", {
        chat_id: message.from.id,
        text: "Это бот синхронизации оформления Nexgram. Подключение — из настроек Nexgram.",
      });
    } else if (!await checkNonce(env, nonce)) {
      await telegram(env, "sendMessage", {
        chat_id: message.from.id,
        text: "Код устарел. Нажми «Подключить» в Nexgram ещё раз.",
      });
    } else {
      // Отдельная кнопка — чтобы чужую ссылку нельзя было подсунуть одним Start.
      await telegram(env, "sendMessage", {
        chat_id: message.from.id,
        text: "Подключить Nexgram к твоему оформлению профиля?\n\n"
          + "Если ты сам не нажимал «Подключить» в Nexgram, а ссылку тебе прислали — "
          + "не подтверждай: тот, кто её прислал, сможет менять твоё оформление.",
        reply_markup: { inline_keyboard: [[{ text: "Да, это я", callback_data: nonce }]] },
      });
    }
    return;
  }

  const query = update.callback_query;
  if (query?.from?.id) {
    const ok = await checkNonce(env, query.data || "");
    if (ok) {
      await env.DB.batch([
        env.DB.prepare("DELETE FROM logins WHERE expires < ?1").bind(now()),
        env.DB.prepare("INSERT OR IGNORE INTO logins (nonce, id, expires) VALUES (?1, ?2, ?3)")
          .bind(query.data, query.from.id, now() + LOGIN_TTL),
      ]);
    }
    const text = ok
      ? "Готово! Nexgram подключён, можно вернуться в приложение."
      : "Код устарел. Нажми «Подключить» в Nexgram ещё раз.";
    await telegram(env, "answerCallbackQuery", { callback_query_id: query.id });
    if (query.message) {
      await telegram(env, "editMessageText", {
        chat_id: query.message.chat.id, message_id: query.message.message_id, text,
      });
    }
  }
}

// --- Оформления ------------------------------------------------------------

async function getProfiles(env, ids) {
  const list = JSON.stringify(ids);
  const [sizes, statuses] = await env.DB.batch([
    env.DB.prepare("SELECT id, length(json) AS size FROM styles"
      + " WHERE id IN (SELECT value FROM json_each(?1))").bind(list),
    env.DB.prepare("SELECT id, text, cover FROM status"
      + " WHERE id IN (SELECT value FROM json_each(?1)) AND expires > ?2").bind(list, now()),
  ]);

  // Сколько оформлений влезет в ответ; остальные клиент попросит ещё раз.
  const take = [];
  const next = [];
  let total = 0;
  for (const { id, size } of sizes.results) {
    if (take.length && total + size > MAX_RESPONSE) {
      next.push(String(id));
    } else {
      take.push(id);
      total += size;
    }
  }
  const styles = take.length
    ? (await env.DB.prepare("SELECT id, json FROM styles"
        + " WHERE id IN (SELECT value FROM json_each(?1))").bind(JSON.stringify(take)).all()).results
    : [];

  const status = {};
  const covers = {};
  for (const row of statuses.results) {
    status[row.id] = row.text;
    if (row.cover) covers[row.id] = row.cover;
  }
  // Оформления уже проверены при записи — вставляем текстом, без разбора:
  // на бесплатном тарифе у запроса мало процессорного времени.
  const body = styles.map((row) => `"${row.id}":${row.json}`).join(",");
  return raw(`{"styles":{${body}},"status":${JSON.stringify(status)},`
    + `"covers":${JSON.stringify(covers)},"next":${JSON.stringify(next)}}`);
}

async function putProfile(env, id, request) {
  const bytes = await request.arrayBuffer();
  if (bytes.byteLength > MAX_STYLE) return json({ error: "too_large" }, 413);
  const text = new TextDecoder().decode(bytes);
  if (!text.startsWith("{")) return json({ error: "bad_json" }, 400);
  // Правильность JSON проверяет сама база.
  const { valid } = await env.DB.prepare("SELECT json_valid(?1) AS valid").bind(text).first();
  if (!valid) return json({ error: "bad_json" }, 400);
  await env.DB.prepare("INSERT OR REPLACE INTO styles (id, json, updated) VALUES (?1, ?2, ?3)")
    .bind(id, text, now()).run();
  return json({ ok: true });
}

async function putStatus(env, id, request) {
  const body = (await request.json().catch(() => null)) || {};
  const text = String(body.now_playing || "").slice(0, 120);
  let cover = String(body.cover || "");
  if (cover.length > 22000 || !/^[A-Za-z0-9+/=]*$/.test(cover)) cover = "";
  if (text) {
    await env.DB.prepare("INSERT OR REPLACE INTO status (id, text, cover, expires)"
      + " VALUES (?1, ?2, ?3, ?4)").bind(id, text, cover, now() + STATUS_TTL).run();
  } else {
    await env.DB.prepare("DELETE FROM status WHERE id = ?1").bind(id).run();
  }
  return json({ ok: true });
}

// --- Маршруты --------------------------------------------------------------

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    const route = request.method + " " + url.pathname;

    if (route === "GET /") return json({ ok: true, bot: Boolean(env.BOT_TOKEN) });

    if (route === "GET /profiles") {
      const ids = (url.searchParams.get("ids") || "")
        .split(",").filter((x) => /^\d{1,15}$/.test(x)).slice(0, MAX_IDS).map(Number);
      return getProfiles(env, ids);
    }

    if (route === "POST /auth/start") {
      if (!env.BOT_TOKEN) return json({ error: "no_bot" }, 503);
      try {
        const username = await ensureBot(env, url.origin);
        const nonce = await makeNonce(env);
        return json({ nonce, url: `https://t.me/${username}?start=${nonce}` });
      } catch (e) {
        return json({ error: e.message }, 503);
      }
    }

    if (route === "GET /auth/check") {
      const nonce = url.searchParams.get("nonce") || "";
      if (!await checkNonce(env, nonce)) return json({ error: "expired" }, 404);
      // Удаление и чтение одним запросом: код срабатывает ровно один раз.
      const id = await env.DB.prepare("DELETE FROM logins WHERE nonce = ?1 RETURNING id")
        .bind(nonce).first("id");
      if (!id) return json({ state: "waiting" });
      return json({ state: "ok", user_id: String(id), key: id + "." + await sign(env, "user:" + id) });
    }

    if (["PUT /profile", "DELETE /profile", "PUT /status"].includes(route)) {
      const id = await checkKey(env, request);
      if (!id) return json({ error: "unauthorized" }, 401);
      if (route === "PUT /profile") return putProfile(env, id, request);
      if (route === "PUT /status") return putStatus(env, id, request);
      await env.DB.prepare("DELETE FROM styles WHERE id = ?1").bind(id).run();
      return json({ ok: true });
    }

    if (route === "POST /tg" && env.BOT_TOKEN) {
      const token = request.headers.get("x-telegram-bot-api-secret-token") || "";
      if (!same(token, await sign(env, "webhook"))) return json({ error: "forbidden" }, 403);
      await onTelegram(env, await request.json());
      return json({ ok: true });
    }

    return json({ error: "not_found" }, 404);
  },
};

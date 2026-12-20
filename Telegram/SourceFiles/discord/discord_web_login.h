// Nexgram: вход в Discord через настоящую страницу discord.com/login
// во встроенном браузере (WebView2). Почту, пароль, 2FA и капчу человек
// вводит сам на странице Discord; после входа Nexgram забирает токен сессии
// (заголовок Authorization запросов страницы) и передаёт бэкенду.
#pragma once

namespace Discord {

// Открыть окно входа (или поднять уже открытое).
void OpenWebLogin();

} // namespace Discord

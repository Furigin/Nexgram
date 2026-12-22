// Nexgram: официальные веб-версии мессенджеров в своём окне.
//
// Это обычный браузер (WebView2 = движок Edge) с одной страницей:
// web.whatsapp.com или discord.com. Nexgram ничего не читает и не отправляет
// за пользователя, поэтому это то же самое, что открыть сайт в браузере, —
// в отличие от «ботов на аккаунте», за которые мессенджеры банят.
// Единственное, что берём, — число из заголовка вкладки: «(3) WhatsApp».
//
// Вход хранится в tdata/nexgram/web/<имя>. Закрытое окно прячется и
// продолжает показывать уведомления, пока запущен Nexgram.
#pragma once

namespace Nexgram {

enum class WebApp {
	WhatsApp,
	Discord,
};

void OpenWebApp(WebApp app);

// WhatsApp без окна сразу после запуска Nexgram — чтобы приходили
// уведомления. По умолчанию выключено: браузер занимает память.
[[nodiscard]] bool WebAppsInBackground();
void SetWebAppsInBackground(bool enabled);
void ScheduleWebAppsInBackground();

// Выйти: закрыть окно и стереть данные входа с этого компьютера.
void ForgetWebApp(WebApp app);

[[nodiscard]] bool WebAppUsed(WebApp app); // хоть раз открывали
[[nodiscard]] rpl::producer<int> WebAppUnreadValue(WebApp app);

} // namespace Nexgram

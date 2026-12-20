// Nexgram: вход в Discord через discord.com. См. discord_web_login.h.
#include "discord/discord_web_login.h"

#include "discord/discord_backend.h"
#include "base/event_filter.h"
#include "settings.h"
#include "ui/rp_widget.h"
#include "webview/webview_embed.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

namespace Discord {
namespace {

// Скрипт выполняется до загрузки страницы. Discord после входа шлёт запросы
// к своему API с заголовком Authorization = токен сессии — ловим первый такой
// и отправляем в Nexgram. Больше скрипт ничего не трогает.
const auto kCaptureScript = QByteArray(R"JS((function(){
 if (window !== window.top) return;
 var sent = false;
 function report(value) {
  if (sent || typeof value !== 'string' || value.length < 20) return;
  sent = true;
  window.external.invoke(JSON.stringify({ type: 'token', token: value }));
 }
 var setHeader = XMLHttpRequest.prototype.setRequestHeader;
 XMLHttpRequest.prototype.setRequestHeader = function(name, value) {
  if (name && String(name).toLowerCase() === 'authorization') report(value);
  return setHeader.apply(this, arguments);
 };
 var originalFetch = window.fetch;
 window.fetch = function(input, init) {
  try {
   var h = init && init.headers;
   var v = !h ? null
    : (typeof Headers !== 'undefined' && h instanceof Headers)
    ? h.get('Authorization')
    : (h.Authorization || h.authorization);
   if (v) report(v);
  } catch (e) {}
  return originalFetch.apply(this, arguments);
 };
})();)JS");

struct LoginWindow {
	std::unique_ptr<Ui::RpWidget> window;
	std::unique_ptr<Webview::Window> webview;
};
std::unique_ptr<LoginWindow> Current;

void CloseLater() {
	crl::on_main([] { Current = nullptr; });
}

} // namespace

void OpenWebLogin() {
	if (Current) {
		Current->window->raise();
		Current->window->activateWindow();
		return;
	}
	auto result = std::make_unique<LoginWindow>();
	const auto window = (result->window = std::make_unique<Ui::RpWidget>(
		nullptr)).get();
	window->setWindowFlags(Qt::Window);
	window->setWindowTitle(u"Nexgram — вход в Discord"_q);
	window->resize(480, 760);

	// Отдельное хранилище браузера для Discord (куки входа живут тут).
	result->webview = std::make_unique<Webview::Window>(
		window,
		Webview::WindowConfig{
			.storageId = {
				.path = cWorkingDir() + u"tdata/discord_webview"_q,
				.token = QByteArray::fromHex(
					"6e65786772616d646973636f72640001"),
			},
			.allowThirdPartyCookies = true,
		});
	const auto webview = result->webview.get();
	if (!webview->valid()) {
		LOG(("Discord: WebView2 is not available for web login."));
		return;
	}
	window->sizeValue() | rpl::on_next([=](QSize size) {
		if (const auto widget = webview->widget()) {
			widget->setGeometry(QRect(QPoint(), size));
		}
	}, window->lifetime());

	webview->setMessageHandler([=](const QJsonDocument &message) {
		const auto object = message.object();
		if (object.value(u"type"_q).toString() != u"token"_q) {
			return;
		}
		const auto token = object.value(u"token"_q).toString().trimmed();
		if (token.isEmpty()) {
			return;
		}
		LOG(("Discord: web login finished, passing session to backend."));
		Backend::Instance().send(QJsonObject{
			{ u"type"_q, u"login_token"_q },
			{ u"token"_q, token },
		});
		CloseLater();
	});
	// Окно закрыли крестиком — просто убираем его.
	base::install_event_filter(window, [](not_null<QEvent*> e) {
		if (e->type() == QEvent::Close) {
			CloseLater();
		}
		return base::EventFilterResult::Continue;
	});

	webview->init(kCaptureScript);
	webview->navigate(u"https://discord.com/login"_q);
	window->show();
	Current = std::move(result);
}

} // namespace Discord

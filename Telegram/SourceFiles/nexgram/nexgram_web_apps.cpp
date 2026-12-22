// Nexgram: веб-версии мессенджеров. См. nexgram_web_apps.h.
#include "nexgram/nexgram_web_apps.h"

#include "base/platform/win/base_windows_co_task_mem.h"
#include "base/platform/win/base_windows_winrt.h"
#include "base/platform/win/wrl/wrl_implements_h.h"
#include "base/call_delayed.h"
#include "core/application.h"
#include "nexgram/nexgram_options.h"
#include "settings.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "window/window_controller.h"

#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QRegularExpression>
#include <QtGui/QDesktopServices>
#include <QtGui/QScreen>

#include <wrl/event.h>
#include <WebView2.h>

namespace Nexgram {
namespace {

struct Info {
	QString id;       // папка с данными
	QString title;
	QString url;
	QStringList hosts; // сайты, которые открываются внутри окна
};

[[nodiscard]] const Info &InfoFor(WebApp app) {
	static const auto kWhatsApp = Info{
		u"whatsapp"_q,
		u"WhatsApp"_q,
		u"https://web.whatsapp.com/"_q,
		{ u"whatsapp.com"_q },
	};
	static const auto kDiscord = Info{
		u"discord"_q,
		u"Discord"_q,
		u"https://discord.com/app"_q,
		{ u"discord.com"_q },
	};
	return (app == WebApp::WhatsApp) ? kWhatsApp : kDiscord;
}

[[nodiscard]] QString DataFolder(WebApp app) {
	return QDir(cWorkingDir()
		+ u"tdata/nexgram/web/"_q
		+ InfoFor(app).id).absolutePath();
}

[[nodiscard]] bool IsOwnSite(WebApp app, const QString &url) {
	const auto parsed = QUrl(url);
	const auto host = parsed.host().toLower();
	return (parsed.scheme() == u"about"_q)
		|| ((parsed.scheme() == u"https"_q)
			&& ranges::any_of(InfoFor(app).hosts, [&](const QString &own) {
				return (host == own) || host.endsWith('.' + own);
			}));
}

void OpenInBrowser(const QString &url) {
	const auto scheme = QUrl(url).scheme();
	if (scheme == u"https"_q || scheme == u"http"_q) {
		QDesktopServices::openUrl(QUrl(url));
	}
}

[[nodiscard]] QString FromWide(const base::CoTaskMemString &value) {
	return value ? QString::fromWCharArray(value.data()) : QString();
}

class WebWindow final : public Ui::RpWidget {
public:
	explicit WebWindow(WebApp app);
	~WebWindow();

	// Отдельно от конструктора: WebView2 может ответить сразу же, а ответ
	// ищет окно в Windows — оно должно там уже быть.
	void create();
	void reveal();
	[[nodiscard]] rpl::producer<int> unreadValue() const {
		return _unread.value();
	}

private:
	void attach(ICoreWebView2Controller *controller);
	void subscribe();
	void fail(const QString &text);
	void updateBounds();

	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void moveEvent(QMoveEvent *e) override;
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;
	void changeEvent(QEvent *e) override;
	void closeEvent(QCloseEvent *e) override;

	const WebApp _app;
	QString _text = u"Загружается…"_q;
	rpl::variable<int> _unread = 0;
	winrt::com_ptr<ICoreWebView2Controller> _controller;
	winrt::com_ptr<ICoreWebView2> _view;

};

base::flat_map<WebApp, std::unique_ptr<WebWindow>> Windows;
rpl::event_stream<WebApp> Created;

[[nodiscard]] WebWindow *Find(WebApp app) {
	const auto i = Windows.find(app);
	return (i != end(Windows)) ? i->second.get() : nullptr;
}

WebWindow::WebWindow(WebApp app) : RpWidget(nullptr), _app(app) {
	setWindowFlags(Qt::Window);
	setWindowTitle(InfoFor(app).title + u" — Nexgram"_q);
	setMinimumSize(480, 480);

	// По центру того экрана, где сейчас Nexgram.
	const auto active = Core::App().activeWindow();
	const auto screen = active
		? active->widget()->screen()
		: QGuiApplication::primaryScreen();
	const auto area = screen->availableGeometry();
	const auto size = QSize(1100, 760).boundedTo(area.size() * 0.9);
	setGeometry(QRect(
		area.center() - QPoint(size.width() / 2, size.height() / 2),
		size));
	createWinId();
}

WebWindow::~WebWindow() {
	if (_controller) {
		_controller->Close();
	}
}

void WebWindow::create() {
	const auto folder = QDir::toNativeSeparators(DataFolder(_app));
	QDir().mkpath(folder);
	const auto app = _app;
	const auto hwnd = reinterpret_cast<HWND>(winId());

	// Ответы приходят позже, окна к тому моменту может уже не быть —
	// поэтому каждый раз ищем его заново.
	const auto result = CreateCoreWebView2EnvironmentWithOptions(
		nullptr,
		folder.toStdWString().c_str(),
		nullptr,
		Microsoft::WRL::Callback<
			ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler
		>([=](HRESULT hr, ICoreWebView2Environment *environment) -> HRESULT {
			const auto window = Find(app);
			if (!window) {
				return S_OK;
			} else if (FAILED(hr) || !environment) {
				window->fail(u"Не получилось запустить браузер WebView2."_q);
				return S_OK;
			}
			environment->CreateCoreWebView2Controller(
				hwnd,
				Microsoft::WRL::Callback<
					ICoreWebView2CreateCoreWebView2ControllerCompletedHandler
				>([=](HRESULT hr, ICoreWebView2Controller *controller)
						-> HRESULT {
					if (const auto window = Find(app)) {
						if (FAILED(hr) || !controller) {
							window->fail(u"Не получилось открыть страницу."_q);
						} else {
							window->attach(controller);
						}
					} else if (controller) {
						controller->Close();
					}
					return S_OK;
				}).Get());
			return S_OK;
		}).Get());
	if (FAILED(result)) {
		fail(u"В Windows нет компонента WebView2."_q);
	}
}

void WebWindow::attach(ICoreWebView2Controller *controller) {
	_controller.copy_from(controller);
	if (FAILED(_controller->get_CoreWebView2(_view.put())) || !_view) {
		fail(u"Не получилось открыть страницу."_q);
		return;
	}
	auto settings = winrt::com_ptr<ICoreWebView2Settings>();
	if (SUCCEEDED(_view->get_Settings(settings.put())) && settings) {
		settings->put_AreDevToolsEnabled(FALSE);
		settings->put_IsStatusBarEnabled(FALSE);
	}
	subscribe();
	updateBounds();
	_controller->put_IsVisible(isVisible() ? TRUE : FALSE);
	_view->Navigate(InfoFor(_app).url.toStdWString().c_str());
}

void WebWindow::subscribe() {
	const auto app = _app;
	auto token = EventRegistrationToken();

	// «(3) WhatsApp» -> 3 непрочитанных.
	_view->add_DocumentTitleChanged(
		Microsoft::WRL::Callback<
			ICoreWebView2DocumentTitleChangedEventHandler
		>([=](ICoreWebView2 *view, IUnknown*) -> HRESULT {
			auto title = base::CoTaskMemString();
			const auto window = Find(app);
			if (window && SUCCEEDED(view->get_DocumentTitle(title.put()))) {
				static const auto kCount = QRegularExpression(
					u"^\\((\\d+)\\)"_q);
				const auto match = kCount.match(FromWide(title));
				window->_unread = match.hasMatch()
					? match.captured(1).toInt()
					: 0;
			}
			return S_OK;
		}).Get(),
		&token);

	// Внутри окна — только сам мессенджер, чужие ссылки идут в браузер.
	_view->add_NavigationStarting(
		Microsoft::WRL::Callback<
			ICoreWebView2NavigationStartingEventHandler
		>([=](
				ICoreWebView2*,
				ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
			auto uri = base::CoTaskMemString();
			if (SUCCEEDED(args->get_Uri(uri.put()))) {
				const auto url = FromWide(uri);
				if (!IsOwnSite(app, url)) {
					args->put_Cancel(TRUE);
					auto clicked = BOOL(FALSE);
					args->get_IsUserInitiated(&clicked);
					if (clicked) {
						OpenInBrowser(url);
					}
				}
			}
			return S_OK;
		}).Get(),
		&token);
	_view->add_NewWindowRequested(
		Microsoft::WRL::Callback<
			ICoreWebView2NewWindowRequestedEventHandler
		>([=](
				ICoreWebView2*,
				ICoreWebView2NewWindowRequestedEventArgs *args) -> HRESULT {
			auto uri = base::CoTaskMemString();
			auto clicked = BOOL(FALSE);
			args->put_Handled(TRUE);
			args->get_IsUserInitiated(&clicked);
			if (clicked && SUCCEEDED(args->get_Uri(uri.put()))) {
				OpenInBrowser(FromWide(uri));
			}
			return S_OK;
		}).Get(),
		&token);
	_view->add_NavigationCompleted(
		Microsoft::WRL::Callback<
			ICoreWebView2NavigationCompletedEventHandler
		>([=](
				ICoreWebView2*,
				ICoreWebView2NavigationCompletedEventArgs *args) -> HRESULT {
			auto success = BOOL(FALSE);
			args->get_IsSuccess(&success);
			LOG(("Nexgram: web app %1 %2.").arg(
				InfoFor(app).id,
				success ? u"loaded"_q : u"failed to load"_q));
			return S_OK;
		}).Get(),
		&token);
	_view->add_ProcessFailed(
		Microsoft::WRL::Callback<
			ICoreWebView2ProcessFailedEventHandler
		>([=](
				ICoreWebView2 *view,
				ICoreWebView2ProcessFailedEventArgs *args) -> HRESULT {
			auto kind = COREWEBVIEW2_PROCESS_FAILED_KIND();
			args->get_ProcessFailedKind(&kind);
			if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
				// Браузер умер целиком: в следующий раз откроем заново.
				crl::on_main([=] { Windows.remove(app); });
			} else if (kind
				== COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) {
				view->Reload();
			}
			return S_OK;
		}).Get(),
		&token);
}

void WebWindow::fail(const QString &text) {
	LOG(("Nexgram: web app %1 failed: %2").arg(InfoFor(_app).id, text));
	_text = text + u"\nОткрываю сайт в обычном браузере."_q;
	update();
	OpenInBrowser(InfoFor(_app).url);
}

void WebWindow::reveal() {
	if (isMinimized()) {
		showNormal();
	}
	show();
	raise();
	activateWindow();
}

void WebWindow::updateBounds() {
	if (_controller) {
		auto rect = RECT();
		GetClientRect(reinterpret_cast<HWND>(winId()), &rect);
		_controller->put_Bounds(rect);
	}
}

void WebWindow::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(rect(), st::windowBg);
	p.setPen(st::windowSubTextFg);
	p.setFont(st::normalFont);
	p.drawText(rect(), Qt::AlignCenter, _text);
}

void WebWindow::resizeEvent(QResizeEvent *e) {
	updateBounds();
}

void WebWindow::moveEvent(QMoveEvent *e) {
	if (_controller) {
		_controller->NotifyParentWindowPositionChanged();
	}
}

void WebWindow::showEvent(QShowEvent *e) {
	if (_controller) {
		_controller->put_IsVisible(TRUE);
		updateBounds();
	}
}

void WebWindow::hideEvent(QHideEvent *e) {
	if (_controller) {
		_controller->put_IsVisible(FALSE);
	}
}

void WebWindow::changeEvent(QEvent *e) {
	if (e->type() == QEvent::ActivationChange
		&& isActiveWindow()
		&& _controller) {
		_controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
	}
	RpWidget::changeEvent(e);
}

void WebWindow::closeEvent(QCloseEvent *e) {
	if (!Core::Quitting()) {
		// Прячем, а не закрываем: уведомления должны приходить дальше.
		e->ignore();
		hide();
	}
}

} // namespace

// Создать окно, если его ещё нет (не показывая).
WebWindow *Ensure(WebApp app) {
	static const auto kCleanup = [] {
		QObject::connect(
			qApp,
			&QCoreApplication::aboutToQuit,
			[] { Windows.clear(); });
		return true;
	}();
	(void)kCleanup;

	if (!Find(app)) {
		Windows.emplace(app, std::make_unique<WebWindow>(app));
		Find(app)->create();
		Created.fire_copy(app);
	}
	return Find(app);
}

void OpenWebApp(WebApp app) {
	if (const auto window = Ensure(app)) {
		window->reveal();
	}
}

bool WebAppsInBackground() {
	return Option(u"whatsapp_background"_q).toBool();
}

void SetWebAppsInBackground(bool enabled) {
	SetOption(u"whatsapp_background"_q, enabled);
}

void ScheduleWebAppsInBackground() {
	if (!WebAppsInBackground() || !WebAppUsed(WebApp::WhatsApp)) {
		return;
	}
	base::call_delayed(crl::time(20000), [] {
		if (!Core::Quitting()) {
			Ensure(WebApp::WhatsApp);
		}
	});
}

void ForgetWebApp(WebApp app) {
	Windows.remove(app);
	Created.fire_copy(app);
	// Процессы браузера закрываются не мгновенно и держат файлы.
	base::call_delayed(crl::time(1500), [=] {
		if (!Find(app)) {
			QDir(DataFolder(app)).removeRecursively();
		}
	});
}

bool WebAppUsed(WebApp app) {
	return Find(app) || QDir(DataFolder(app)).exists();
}

rpl::producer<int> WebAppUnreadValue(WebApp app) {
	return rpl::single(app) | rpl::then(
		Created.events() | rpl::filter([=](WebApp created) {
			return (created == app);
		})
	) | rpl::map([=](WebApp) -> rpl::producer<int> {
		const auto window = Find(app);
		return window ? window->unreadValue() : rpl::single(0);
	}) | rpl::flatten_latest();
}

} // namespace Nexgram

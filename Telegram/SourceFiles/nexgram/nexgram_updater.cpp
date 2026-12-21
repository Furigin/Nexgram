// Nexgram: проверка обновлений. См. nexgram_updater.h.
#include "nexgram/nexgram_updater.h"

#include "discord/nexgram_brand.h"
#include "base/call_delayed.h"
#include "base/unixtime.h"
#include "core/application.h"
#include "settings.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/labels.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtGui/QDesktopServices>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace Nexgram {
namespace {

constexpr auto kAutoCheckDelay = 30 * crl::time(1000);
constexpr auto kAutoCheckEvery = TimeId(6 * 3600);
constexpr auto kMaxInstaller = qint64(600) * 1024 * 1024;

struct Release {
	QString version;   // «0.5.1»
	QString notes;     // описание релиза
	QUrl installer;    // ссылка на *setup*.exe
	QString sha256;    // из описания, если указан
	qint64 size = 0;
};

[[nodiscard]] QString SettingsPath() {
	return cWorkingDir() + u"tdata/nexgram/settings.json"_q;
}

[[nodiscard]] QJsonObject ReadSettings() {
	auto file = QFile(SettingsPath());
	return file.open(QIODevice::ReadOnly)
		? QJsonDocument::fromJson(file.readAll()).object()
		: QJsonObject();
}

void WriteSetting(const QString &key, const QJsonValue &value) {
	auto json = ReadSettings();
	json.insert(key, value);
	QDir().mkpath(cWorkingDir() + u"tdata/nexgram"_q);
	auto file = QFile(SettingsPath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(json).toJson());
	}
}

[[nodiscard]] QNetworkAccessManager *Network() {
	static const auto result = new QNetworkAccessManager();
	return result;
}

[[nodiscard]] QNetworkRequest Request(const QUrl &url) {
	auto result = QNetworkRequest(url);
	result.setHeader(
		QNetworkRequest::UserAgentHeader,
		u"Nexgram/"_q + Version());
	result.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::NoLessSafeRedirectPolicy);
	return result;
}

// 0.5.10 > 0.5.9: сравниваем по числам.
[[nodiscard]] bool Newer(const QString &a, const QString &b) {
	const auto x = a.split('.');
	const auto y = b.split('.');
	for (auto i = 0; i != std::max(x.size(), y.size()); ++i) {
		const auto l = (i < x.size()) ? x[i].toInt() : 0;
		const auto r = (i < y.size()) ? y[i].toInt() : 0;
		if (l != r) {
			return l > r;
		}
	}
	return false;
}

// Качаем только с GitHub.
[[nodiscard]] bool TrustedHost(const QUrl &url) {
	const auto host = url.host().toLower();
	return (url.scheme() == u"https"_q)
		&& (host == u"github.com"_q
			|| host.endsWith(u".githubusercontent.com"_q));
}

[[nodiscard]] std::optional<Release> ParseRelease(const QByteArray &bytes) {
	const auto json = QJsonDocument::fromJson(bytes).object();
	auto result = Release{
		.version = json.value(u"tag_name"_q).toString().remove(
			QRegularExpression(u"^[vV]"_q)),
		.notes = json.value(u"body"_q).toString(),
	};
	if (result.version.isEmpty()
		|| json.value(u"draft"_q).toBool()
		|| json.value(u"prerelease"_q).toBool()) {
		return std::nullopt;
	}
	for (const auto &value : json.value(u"assets"_q).toArray()) {
		const auto asset = value.toObject();
		const auto name = asset.value(u"name"_q).toString().toLower();
		if (name.endsWith(u".exe"_q) && name.contains(u"setup"_q)) {
			result.installer = QUrl(
				asset.value(u"browser_download_url"_q).toString());
			result.size = qint64(asset.value(u"size"_q).toDouble());
			break;
		}
	}
	const auto match = QRegularExpression(
		u"SHA256[:\\s]+([0-9a-fA-F]{64})"_q).match(result.notes);
	if (match.hasMatch()) {
		result.sha256 = match.captured(1).toLower();
	}
	return result;
}

void DownloadAndInstall(
		not_null<Window::SessionController*> controller,
		Release release) {
	if (!TrustedHost(release.installer)) {
		controller->showToast(u"Установщик не на GitHub — отменено."_q);
		return;
	}
	struct State {
		rpl::variable<QString> status;
		QPointer<QNetworkReply> reply;
	};
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		const auto state = box->lifetime().make_state<State>();
		state->status = u"Начинаю загрузку…"_q;
		box->setTitle(rpl::single(u"Обновление Nexgram "_q + release.version));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			state->status.value(),
			st::boxLabel));
		box->addButton(rpl::single(u"Отмена"_q), [=] {
			if (state->reply) {
				state->reply->abort();
			}
			box->closeBox();
		});

		const auto reply = Network()->get(Request(release.installer));
		state->reply = reply;
		QObject::connect(reply, &QNetworkReply::downloadProgress, box, [=](
				qint64 received,
				qint64 total) {
			if (received > kMaxInstaller) {
				reply->abort();
				return;
			}
			state->status = u"Скачано %1 из %2 МБ"_q
				.arg(received / (1024. * 1024.), 0, 'f', 1)
				.arg((total > 0 ? total : release.size) / (1024. * 1024.), 0, 'f', 1);
		});
		QObject::connect(reply, &QNetworkReply::finished, box, [=] {
			reply->deleteLater();
			if (reply->error() != QNetworkReply::NoError) {
				state->status = u"Не скачалось: "_q + reply->errorString();
				return;
			}
			const auto bytes = reply->readAll();
			if (!release.sha256.isEmpty()) {
				const auto hash = QCryptographicHash::hash(
					bytes,
					QCryptographicHash::Sha256).toHex();
				if (QString::fromLatin1(hash) != release.sha256) {
					state->status = u"Хэш установщика не совпал с указанным "
						"в релизе — установка отменена."_q;
					return;
				}
			}
			const auto path = QStandardPaths::writableLocation(
				QStandardPaths::TempLocation)
				+ u"/Nexgram-setup-"_q
				+ release.version
				+ u".exe"_q;
			auto file = QFile(path);
			if (!file.open(QIODevice::WriteOnly)
				|| file.write(bytes) != bytes.size()) {
				state->status = u"Не получилось сохранить установщик."_q;
				return;
			}
			file.close();
			state->status = u"Запускаю установщик…"_q;
			// Установщик сам закроет Nexgram, обновит файлы и запустит
			// новую версию. Данные (tdata) не трогает.
			if (QProcess::startDetached(
					path,
					{ u"/SILENT"_q, u"/SUPPRESSMSGBOXES"_q, u"/NORESTART"_q })) {
				Core::Quit();
			} else {
				state->status = u"Не получилось запустить установщик."_q;
			}
		});
	}));
}

void ShowUpdateBox(
		not_null<Window::SessionController*> controller,
		Release release) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Доступен Nexgram "_q + release.version));
		box->setWidth(st::boxWideWidth);
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(u"У тебя "_q + Version() + u". Что нового:\n\n"_q
				+ (release.notes.trimmed().isEmpty()
					? u"(описания нет)"_q
					: release.notes.trimmed().left(3000))),
			st::boxLabel));
		if (release.installer.isEmpty()) {
			box->addButton(rpl::single(u"Открыть страницу"_q), [=] {
				QDesktopServices::openUrl(QUrl(
					u"https://github.com/"_q + Repository() + u"/releases"_q));
				box->closeBox();
			});
		} else {
			box->addButton(rpl::single(u"Скачать и установить"_q), [=] {
				box->closeBox();
				DownloadAndInstall(controller, release);
			});
		}
		box->addButton(rpl::single(u"Позже"_q), [=] { box->closeBox(); });
	}));
}

} // namespace

void CheckForUpdates(
		not_null<Window::SessionController*> controller,
		bool manual,
		Fn<void(QString)> status) {
	const auto report = [=](const QString &text) {
		if (status) {
			status(text);
		}
		if (manual) {
			controller->showToast(text);
		}
	};
	if (status) {
		status(u"Проверяю…"_q);
	}
	WriteSetting(u"last_check"_q, double(base::unixtime::now()));
	const auto url = QUrl(u"https://api.github.com/repos/"_q
		+ Repository()
		+ u"/releases/latest"_q);
	const auto reply = Network()->get(Request(url));
	const auto weak = base::make_weak(controller);
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		reply->deleteLater();
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		if (reply->error() != QNetworkReply::NoError) {
			report(u"Не удалось проверить обновления."_q);
			return;
		}
		const auto release = ParseRelease(reply->readAll());
		if (!release) {
			report(u"Релизов пока нет."_q);
		} else if (!Newer(release->version, Version())) {
			report(u"Установлена последняя версия ("_q + Version() + u")."_q);
		} else {
			if (status) {
				status(u"Доступна версия "_q + release->version);
			}
			ShowUpdateBox(strong, *release);
		}
	});
}

bool AutoUpdateEnabled() {
	return ReadSettings().value(u"auto_update"_q).toBool(true);
}

void SetAutoUpdateEnabled(bool enabled) {
	WriteSetting(u"auto_update"_q, enabled);
}

void ScheduleAutoCheck() {
	static auto scheduled = false;
	if (scheduled || !AutoUpdateEnabled()) {
		return;
	}
	scheduled = true;
	const auto last = TimeId(
		ReadSettings().value(u"last_check"_q).toDouble());
	if (last && base::unixtime::now() - last < kAutoCheckEvery) {
		return;
	}
	base::call_delayed(kAutoCheckDelay, [=] {
		const auto window = Core::App().activeWindow();
		if (const auto controller = window
				? window->sessionController()
				: nullptr) {
			CheckForUpdates(controller, false);
		}
	});
}

} // namespace Nexgram

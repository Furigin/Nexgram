// Nexgram: вход в Discord из настроек. См. discord_account_box.h.
#include "discord/discord_account_box.h"

#include "discord/discord_backend.h"
#include "discord/discord_web_login.h"
#include "qr/qr_generate.h"
#include "settings.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/painter.h"

#include "styles/style_layers.h"
#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QJsonObject>

namespace Discord {
namespace {

constexpr auto kQrPixel = 5;
constexpr auto kQrPadding = 12;

[[nodiscard]] QString ErrorText(const QString &error) {
	if (error == u"cancelled"_q) {
		return u"Вход отменён на телефоне."_q;
	} else if (error == u"expired"_q) {
		return u"QR-код устарел. Нажми «Войти по QR» ещё раз."_q;
	} else if (error == u"captcha"_q) {
		return u"Discord попросил капчу. Попробуй позже или войди по токену."_q;
	} else if (error == u"bad_token"_q) {
		return u"Токен не подошёл (неверный или устарел)."_q;
	}
	return u"Нет связи с Discord. Проверь интернет и попробуй ещё раз."_q;
}

[[nodiscard]] QString AccountText(const QJsonObject &account) {
	const auto state = account.value(u"state"_q).toString();
	if (state == u"logged_in"_q) {
		return u"Вы вошли как "_q + account.value(u"name"_q).toString() + '.';
	} else if (state == u"connecting"_q) {
		return u"Подключение к Discord…"_q;
	} else if (!Backend::Instance().running()) {
		return u"Бэкенд Discord не запущен."_q;
	}
	return u"Вход в Discord не выполнен."_q;
}

void TokenBox(not_null<Ui::GenericBox*> box) {
	box->setTitle(rpl::single(u"Вход по токену"_q));
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		rpl::single(u"Токен даёт полный доступ к аккаунту Discord. "
			"Вставляй его только сюда и никому не отправляй. "
			"Nexgram хранит его зашифрованным (Windows DPAPI)."_q),
		st::boxLabel));
	// Поле пароля сделано на QLineEdit — в addRow его не положить,
	// поэтому кладём контейнер и растягиваем поле по его ширине.
	const auto wrap = box->addRow(object_ptr<Ui::RpWidget>(box));
	const auto input = Ui::CreateChild<Ui::PasswordInput>(
		wrap,
		st::defaultInputField,
		rpl::single(u"Токен Discord"_q));
	wrap->widthValue() | rpl::on_next([=](int width) {
		input->resize(width, input->height());
		input->moveToLeft(0, 0);
		wrap->resize(width, input->height());
	}, wrap->lifetime());
	const auto submit = [=] {
		const auto token = input->getLastText().trimmed();
		if (token.isEmpty()) {
			input->showError();
			return;
		}
		Backend::Instance().send(QJsonObject{
			{ u"type"_q, u"login_token"_q },
			{ u"token"_q, token },
		});
		box->closeBox();
	};
	QObject::connect(input, &Ui::MaskedInputField::submitted, submit);
	box->setFocusCallback([=] { input->setFocusFast(); });
	box->addButton(rpl::single(u"Войти"_q), submit);
	box->addButton(rpl::single(u"Отмена"_q), [=] { box->closeBox(); });
}

} // namespace

rpl::producer<QString> AccountLabel() {
	return Backend::Instance().accountValue().value(
	) | rpl::map([](const QJsonObject &account) {
		const auto state = account.value(u"state"_q).toString();
		return (state == u"logged_in"_q)
			? account.value(u"name"_q).toString()
			: (state == u"connecting"_q)
			? u"подключение…"_q
			: u"не выполнен вход"_q;
	});
}

void AccountBox(not_null<Ui::GenericBox*> box) {
	struct State {
		rpl::variable<QString> status;
		QImage qr;
		bool waitingQr = false;
	};
	const auto state = box->lifetime().make_state<State>();
	auto &backend = Backend::Instance();

	box->setTitle(rpl::single(u"Discord"_q));
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		state->status.value(),
		st::boxLabel));

	// QR-код: показывается, пока идёт вход.
	const auto qr = box->addRow(object_ptr<Ui::RpWidget>(box));
	qr->resize(0, 0);
	qr->paintRequest() | rpl::on_next([=] {
		if (state->qr.isNull()) {
			return;
		}
		auto p = QPainter(qr);
		const auto size = state->qr.size() / state->qr.devicePixelRatio();
		const auto x = (qr->width() - size.width()) / 2;
		p.fillRect(
			QRect(x - kQrPadding, 0, size.width() + 2 * kQrPadding, qr->height()),
			Qt::white);
		p.drawImage(QPoint(x, kQrPadding), state->qr);
	}, qr->lifetime());

	const auto showQr = [=](const QString &url) {
		if (url.isEmpty()) {
			state->qr = QImage();
			qr->resize(qr->width(), 0);
		} else {
			const auto data = Qr::Encode(url, Qr::Redundancy::Quartile);
			state->qr = Qr::Generate(data, kQrPixel, Qt::black, Qt::white);
			qr->resize(qr->width(), state->qr.height() + 2 * kQrPadding);
		}
		qr->update();
	};

	state->status = AccountText(backend.accountValue().current());
	backend.accountValue().value(
	) | rpl::skip(1) | rpl::on_next([=](const QJsonObject &account) {
		state->waitingQr = false;
		showQr(QString());
		state->status = AccountText(account);
	}, box->lifetime());

	backend.messages(
	) | rpl::on_next([=](const QJsonObject &message) {
		const auto type = message.value(u"type"_q).toString();
		if (type == u"login_qr"_q) {
			showQr(message.value(u"url"_q).toString());
			state->status = u"Открой Discord на телефоне: Настройки → "
				"Сканировать QR-код, и наведи камеру на код ниже."_q;
		} else if (type == u"login_scanned"_q) {
			showQr(QString());
			state->status = message.value(u"name"_q).toString()
				+ u", подтверди вход на телефоне."_q;
		} else if (type == u"login_error"_q) {
			state->waitingQr = false;
			showQr(QString());
			state->status = ErrorText(message.value(u"error"_q).toString());
		}
	}, box->lifetime());

	// Запасные способы: QR (Discord иногда просит капчу) и токен.
	const auto qrLink = box->addRow(object_ptr<Ui::LinkButton>(
		box,
		u"Войти по QR-коду с телефона"_q));
	qrLink->setClickedCallback([=] {
		state->waitingQr = true;
		state->status = u"Получаю QR-код…"_q;
		Backend::Instance().send(QJsonObject{
			{ u"type"_q, u"login_qr"_q },
		});
	});
	const auto tokenLink = box->addRow(object_ptr<Ui::LinkButton>(
		box,
		u"Вставить токен вручную"_q));
	tokenLink->setClickedCallback([=] {
		box->uiShow()->showBox(Box(TokenBox));
	});

	// Основной способ: настоящая страница входа discord.com.
	box->addButton(rpl::single(u"Войти"_q), [=] {
		state->status = u"Войди в открывшемся окне Discord. "
			"Когда вход завершится, оно закроется само."_q;
		OpenWebLogin();
	});
	box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	box->addLeftButton(rpl::single(u"Выйти"_q), [=] {
		Backend::Instance().send(QJsonObject{ { u"type"_q, u"logout"_q } });
		// Забываем и вход во встроенном браузере — иначе «Войти» молча
		// вошёл бы в тот же аккаунт.
		QDir(cWorkingDir() + u"tdata/discord_webview"_q).removeRecursively();
	});

	// Закрыли окно посреди входа — отменяем вход у бэкенда.
	box->lifetime().add([=] {
		if (state->waitingQr) {
			Backend::Instance().send(QJsonObject{
				{ u"type"_q, u"login_cancel"_q },
			});
		}
	});
}

} // namespace Discord

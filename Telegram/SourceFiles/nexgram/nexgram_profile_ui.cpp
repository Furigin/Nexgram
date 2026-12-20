// Nexgram: интерфейс кастомизации профилей. См. nexgram_profile_ui.h.
#include "nexgram/nexgram_profile_ui.h"

#include "nexgram/nexgram_profiles.h"
#include "discord/discord_backend.h"
#include "core/file_utilities.h"
#include "data/data_document.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "info/profile/info_profile_emoji_status_panel.h"
#include "main/main_session.h"
#include "ui/basic_click_handlers.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_blocks.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QBuffer>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtWidgets/QTextBrowser>

namespace Nexgram {
namespace {

constexpr auto kAvatarSide = 256;

// Карточка профиля: обычный HTML/CSS, но без скриптов (их в QTextBrowser
// нет вообще) и без загрузки чего-либо извне — только встроенные картинки
// data:. Иначе чужая карточка могла бы узнавать твой IP при открытии профиля.
class SafeCard final : public QTextBrowser {
public:
	using QTextBrowser::QTextBrowser;

	QVariant loadResource(int type, const QUrl &url) override {
		if (url.scheme() == u"data"_q) {
			return QTextBrowser::loadResource(type, url);
		}
		return QVariant();
	}
};

[[nodiscard]] QByteArray PrepareAvatar(const QImage &source) {
	if (source.isNull()) {
		return {};
	}
	const auto side = std::min(source.width(), source.height());
	const auto square = source.copy(
		(source.width() - side) / 2,
		(source.height() - side) / 2,
		side,
		side).scaled(
			kAvatarSide,
			kAvatarSide,
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
	auto bytes = QByteArray();
	auto buffer = QBuffer(&bytes);
	buffer.open(QIODevice::WriteOnly);
	square.save(&buffer, "PNG");
	return bytes;
}

[[nodiscard]] int ReadColor(const QString &text, int max) {
	auto ok = false;
	const auto value = text.trimmed().toInt(&ok);
	return (ok && value >= 0 && value <= max) ? value : -1;
}

} // namespace

void AddProfileBlock(
		Ui::VerticalBlocks &blocks,
		not_null<Window::SessionController*> controller,
		not_null<UserData*> user) {
	const auto profiles = Profiles::Find(&user->session());
	if (!profiles) {
		return;
	}
	const auto userId = peerToUser(user->id);
	profiles->requestSynced({ userId });

	auto content = object_ptr<Ui::VerticalLayout>(blocks.layout());
	const auto layout = content.data();

	// HTML-карточка (если есть).
	const auto cardWrap = layout->add(object_ptr<Ui::RpWidget>(layout));
	const auto card = Ui::CreateChild<SafeCard>(cardWrap);
	card->setOpenLinks(false);
	card->setFrameShape(QFrame::NoFrame);
	card->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	card->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	card->setStyleSheet(u"QTextBrowser { background: transparent; }"_q);
	const auto relayout = [=](int width) {
		const auto html = profiles->style(userId).value_or(
			ProfileStyle()).cardHtml;
		if (html.isEmpty()) {
			cardWrap->resize(width, 0);
			card->hide();
			return;
		}
		card->show();
		const auto margin = st::settingsButtonNoIcon.padding.left();
		const auto inner = std::max(width - 2 * margin, 50);
		card->document()->setTextWidth(inner);
		const auto height = int(std::ceil(card->document()->size().height()));
		card->setGeometry(margin, 0, inner, height);
		cardWrap->resize(width, height);
	};
	const auto refresh = [=] {
		const auto html = profiles->style(userId).value_or(
			ProfileStyle()).cardHtml;
		card->setHtml(html);
		relayout(cardWrap->width());
	};
	cardWrap->widthValue() | rpl::on_next(relayout, cardWrap->lifetime());
	profiles->updated(
	) | rpl::filter([=](UserId id) {
		return id == userId;
	}) | rpl::on_next([=] {
		refresh();
	}, cardWrap->lifetime());
	refresh();

	// Кнопка «Оформление».
	const auto self = (userId == user->session().userId());
	const auto button = layout->add(object_ptr<Ui::SettingsButton>(
		layout,
		rpl::single(self
			? u"Моё оформление (Nexgram)"_q
			: u"Оформление (Nexgram, видишь только ты)"_q),
		st::settingsButtonNoIcon));
	button->setClickedCallback([=] {
		controller->show(Box(StyleBox, controller, user));
	});

	blocks.addSeparator();
	blocks.add(std::move(content));
}

void StyleBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		not_null<UserData*> user) {
	const auto profiles = Profiles::Find(&user->session());
	if (!profiles) {
		return;
	}
	const auto userId = peerToUser(user->id);
	const auto self = (userId == user->session().userId());
	struct State {
		ProfileStyle style;
		Info::Profile::EmojiStatusPanel panel;
		rpl::variable<QString> statusLabel;
		rpl::variable<QString> avatarLabel;
	};
	const auto state = box->lifetime().make_state<State>();
	state->style = self ? profiles->own() : profiles->local(userId);

	box->setTitle(rpl::single(self
		? u"Моё оформление"_q
		: (u"Оформление: "_q + user->name())));
	box->setWidth(st::boxWideWidth);
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		rpl::single(self
			? u"Это видят все пользователи Nexgram (если настроена "
				"синхронизация) и ты сам. Серверы Telegram ничего не получают."_q
			: u"Это видишь только ты, у себя в Nexgram."_q),
		st::boxDividerLabel));

	const auto field = [&](const QString &placeholder, const QString &value) {
		return box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(placeholder),
			value));
	};
	const auto multi = [&](const QString &placeholder, const QString &value) {
		return box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			Ui::InputField::Mode::MultiLine,
			rpl::single(placeholder),
			value));
	};
	const auto name = field(u"Имя (пусто — настоящее)"_q, state->style.name);
	const auto suffix = field(
		u"Символы после имени, например ⚡ ★ 👑"_q,
		state->style.suffix);

	// Эмодзи-статус и узоры — через родную панель Telegram, в режиме,
	// где выбор не отправляется на сервер.
	const auto pickEmoji = [=](
			not_null<QWidget*> anchor,
			Fn<void(DocumentId)> done) {
		state->panel.someCustomChosen(
		) | rpl::take(1) | rpl::on_next([=](
				Info::Profile::EmojiStatusPanel::CustomChosen chosen) {
			done(chosen.id.documentId);
		}, box->lifetime());
		state->panel.show({
			.controller = controller,
			.button = anchor,
			.backgroundEmojiMode = true,
		});
	};
	const auto emojiLabel = [](DocumentId id) {
		return id ? u"выбран"_q : u"нет"_q;
	};
	state->statusLabel = emojiLabel(state->style.emojiStatus);
	const auto statusButton = box->addRow(object_ptr<Ui::SettingsButton>(
		box,
		state->statusLabel.value() | rpl::map([](const QString &v) {
			return u"Эмодзи-статус: "_q + v;
		}),
		st::settingsButtonNoIcon));
	statusButton->setClickedCallback([=] {
		pickEmoji(statusButton, [=](DocumentId id) {
			state->style.emojiStatus = id;
			state->statusLabel = emojiLabel(id);
		});
	});
	const auto bgButton = box->addRow(object_ptr<Ui::SettingsButton>(
		box,
		rpl::single(u"Узор в цвете имени: выбрать"_q),
		st::settingsButtonNoIcon));
	bgButton->setClickedCallback([=] {
		pickEmoji(bgButton, [=](DocumentId id) {
			state->style.backgroundEmoji = id;
		});
	});
	const auto profileBgButton = box->addRow(object_ptr<Ui::SettingsButton>(
		box,
		rpl::single(u"Узор фона профиля: выбрать"_q),
		st::settingsButtonNoIcon));
	profileBgButton->setClickedCallback([=] {
		pickEmoji(profileBgButton, [=](DocumentId id) {
			state->style.profileBackgroundEmoji = id;
		});
	});

	const auto color = field(
		u"Цвет имени 0–20 (0 красный, 1 оранжевый, 2 фиолетовый, 3 зелёный, "
			"4 бирюзовый, 5 синий, 6 розовый, 7+ двухцветные)"_q,
		state->style.color >= 0 ? QString::number(state->style.color) : QString());
	const auto profileColor = field(
		u"Цвет профиля 0–15"_q,
		state->style.profileColor >= 0
			? QString::number(state->style.profileColor)
			: QString());
	const auto premium = box->addRow(object_ptr<Ui::Checkbox>(
		box,
		u"Значок Premium (только отображение)"_q,
		state->style.premium,
		st::defaultBoxCheckbox));
	const auto about = multi(u"О себе"_q, state->style.about);

	// Аватарка из файла.
	const auto avatarText = [](const QByteArray &avatar) {
		return avatar.isEmpty() ? u"своя аватарка: нет"_q : u"своя аватарка: выбрана"_q;
	};
	state->avatarLabel = avatarText(state->style.avatar);
	const auto avatarButton = box->addRow(object_ptr<Ui::SettingsButton>(
		box,
		state->avatarLabel.value(),
		st::settingsButtonNoIcon));
	avatarButton->setClickedCallback([=] {
		FileDialog::GetOpenPath(
			box.get(),
			u"Картинка для аватарки"_q,
			FileDialog::ImagesFilter(),
			[=](FileDialog::OpenResult &&result) {
				const auto image = !result.remoteContent.isEmpty()
					? QImage::fromData(result.remoteContent)
					: !result.paths.isEmpty()
					? QImage(result.paths.front())
					: QImage();
				state->style.avatar = PrepareAvatar(image);
				state->avatarLabel = avatarText(state->style.avatar);
			});
	});

	const auto card = multi(
		u"HTML-карточка профиля (HTML и CSS; без скриптов; картинки только "
			"data:image/...)"_q,
		state->style.cardHtml);

	const auto collect = [=] {
		auto style = state->style;
		style.name = name->getLastText().trimmed();
		style.suffix = suffix->getLastText().trimmed();
		style.color = ReadColor(color->getLastText(), 20);
		style.profileColor = ReadColor(profileColor->getLastText(), 15);
		style.premium = premium->checked();
		style.about = about->getLastText().trimmed();
		style.cardHtml = card->getLastText().trimmed();
		return style;
	};
	const auto apply = [=](ProfileStyle style) {
		if (self) {
			profiles->setOwn(std::move(style));
		} else {
			profiles->setLocal(userId, std::move(style));
		}
	};

	box->addButton(rpl::single(u"Сохранить"_q), [=] {
		apply(collect());
		box->closeBox();
	});
	box->addButton(rpl::single(u"Отмена"_q), [=] { box->closeBox(); });
	box->addLeftButton(rpl::single(u"Сбросить"_q), [=] {
		apply(ProfileStyle());
		box->closeBox();
	});
	box->addLeftButton(rpl::single(u"Экспорт"_q), [=] {
		FileDialog::GetWritePath(
			box.get(),
			u"Сохранить оформление"_q,
			u"Оформление Nexgram (*.nexstyle)"_q,
			u"profile.nexstyle"_q,
			[=](const QString &path) {
				auto file = QFile(path);
				if (file.open(QIODevice::WriteOnly)) {
					file.write(QJsonDocument(collect().toJson()).toJson());
				}
			});
	});
	box->addLeftButton(rpl::single(u"Импорт"_q), [=] {
		FileDialog::GetOpenPath(
			box.get(),
			u"Открыть оформление"_q,
			u"Оформление Nexgram (*.nexstyle);;Все файлы (*.*)"_q,
			[=](FileDialog::OpenResult &&result) {
				auto bytes = result.remoteContent;
				if (bytes.isEmpty() && !result.paths.isEmpty()) {
					auto file = QFile(result.paths.front());
					if (file.open(QIODevice::ReadOnly)) {
						bytes = file.read(1024 * 1024);
					}
				}
				const auto json = QJsonDocument::fromJson(bytes).object();
				if (!json.isEmpty()) {
					apply(ProfileStyle::FromJson(json));
					box->closeBox();
				}
			});
	});
}

void SyncBox(not_null<Ui::GenericBox*> box) {
	struct State {
		rpl::variable<QString> status;
	};
	const auto state = box->lifetime().make_state<State>();
	auto &backend = Discord::Backend::Instance();

	box->setTitle(rpl::single(u"Синхронизация оформления"_q));
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		rpl::single(u"Сервер Nexgram хранит только оформления профилей "
			"(«у пользователя X такое оформление»). Чтобы никто не мог "
			"подменить твоё, вход подтверждается через бота сервера: "
			"он узнаёт только твой Telegram ID."_q),
		st::boxDividerLabel));
	const auto server = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		rpl::single(u"Адрес сервера, например https://nexgram-sync.xxx.workers.dev"_q),
		QString()));
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		state->status.value(),
		st::boxLabel));
	state->status = u"Загрузка состояния…"_q;

	backend.messages(
	) | rpl::on_next([=](const QJsonObject &message) {
		const auto type = message.value(u"type"_q).toString();
		if (type == u"nex_sync_state"_q) {
			if (server->getLastText().isEmpty()) {
				server->setText(message.value(u"server"_q).toString());
			}
			const auto s = message.value(u"state"_q).toString();
			state->status = (s == u"logged_in"_q)
				? (u"Подключено (Telegram ID "_q
					+ message.value(u"user_id"_q).toString()
					+ u")."_q)
				: (s == u"waiting"_q)
				? u"Нажми «Start» в открывшемся чате с ботом…"_q
				: (s == u"no_server"_q)
				? u"Укажи адрес сервера."_q
				: (s == u"error"_q)
				? (u"Ошибка: "_q + message.value(u"error"_q).toString())
				: u"Не подключено."_q;
		} else if (type == u"nex_sync_link"_q) {
			// Ссылка на бота сервера — открывается прямо в Nexgram.
			UrlClickHandler::Open(message.value(u"url"_q).toString());
		}
	}, box->lifetime());
	backend.send(QJsonObject{ { u"type"_q, u"nex_sync_status"_q } });

	box->addButton(rpl::single(u"Подключить"_q), [=] {
		Discord::Backend::Instance().send(QJsonObject{
			{ u"type"_q, u"nex_sync_login"_q },
			{ u"server"_q, server->getLastText().trimmed() },
		});
		state->status = u"Связываюсь с сервером…"_q;
	});
	box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	box->addLeftButton(rpl::single(u"Отключить"_q), [=] {
		Discord::Backend::Instance().send(QJsonObject{
			{ u"type"_q, u"nex_sync_logout"_q },
		});
	});
}

} // namespace Nexgram

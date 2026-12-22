// Nexgram: раздел «Nexgram» в настройках. См. nexgram_settings.h.
#include "nexgram/nexgram_settings.h"

#include "ayu/ui/settings/settings_main.h"
#include "data/data_changes.h"
#include "data/data_user.h"
#include "discord/discord_account_box.h"
#include "discord/discord_backend.h"
#include "discord/nexgram_brand.h"
#include "main/main_session.h"
#include "nexgram/nexgram_card.h"
#include "nexgram/nexgram_profile_ui.h"
#include "nexgram/nexgram_profiles.h"
#include "nexgram/nexgram_themes.h"
#include "nexgram/nexgram_updater.h"
#include "nexgram/nexgram_web_apps.h"
#include "settings/sections/settings_main.h"
#include "settings/settings_builder.h"
#include "ui/abstract_button.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

namespace Settings {
namespace {

using namespace Builder;

rpl::variable<QString> UpdateStatus;

[[nodiscard]] bool DiscordConnected() {
	return Discord::Backend::Instance().accountValue().current().value(
		u"state"_q).toString() == u"logged_in"_q;
}

// Карточка-превью твоего профиля: как тебя видят пользователи Nexgram.
[[nodiscard]] object_ptr<Ui::RpWidget> MakeHero(
		QWidget *parent,
		not_null<Window::SessionController*> controller) {
	struct State {
		Nexgram::Card card;
	};
	auto result = object_ptr<Ui::AbstractButton>(parent);
	const auto raw = result.data();
	const auto state = raw->lifetime().make_state<State>();
	const auto user = controller->session().user();
	const auto selfId = controller->session().userId();
	const auto profiles = Nexgram::Profiles::Find(&controller->session());
	raw->resize(raw->width(), style::ConvertScale(132));

	const auto refresh = [=] {
		state->card = Nexgram::MakeCard(
			user,
			profiles ? profiles->ownActive() : Nexgram::ProfileStyle());
		raw->update();
	};
	refresh();
	raw->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(raw);
		Nexgram::PaintCard(p, raw->rect(), state->card, crl::now());
	}, raw->lifetime());
	Nexgram::Animate(raw, [=] { return state->card.live.any(); });
	raw->setClickedCallback([=] {
		controller->show(Box(Nexgram::StyleBox, controller, user));
	});

	if (profiles) {
		profiles->updated() | rpl::filter([=](UserId id) {
			return id == selfId;
		}) | rpl::on_next(refresh, raw->lifetime());
	}
	using Flag = Data::PeerUpdate::Flag;
	user->session().changes().peerUpdates(
		user,
		Flag::Name | Flag::ColorProfile | Flag::Photo | Flag::About
	) | rpl::on_next(refresh, raw->lifetime());
	return result;
}

// Цветная плитка: значок, название и живая подпись.
class Tile final : public Ui::AbstractButton {
public:
	struct Args {
		const style::icon &icon;
		QString title;
		rpl::producer<QString> subtitle;
		QColor from;
		QColor to;
		Fn<void()> onClick;
	};
	Tile(QWidget *parent, Args &&args)
	: AbstractButton(parent)
	, _icon(args.icon)
	, _title(args.title)
	, _from(args.from)
	, _to(args.to) {
		std::move(args.subtitle) | rpl::on_next([=](const QString &text) {
			_subtitle = text;
			update();
		}, lifetime());
		setClickedCallback(std::move(args.onClick));
		setAccessibleName(_title);
	}

	[[nodiscard]] static int Height() {
		return style::ConvertScale(104);
	}

private:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto over = isOver() || isDown();
		const auto radius = st::boxRadius * 2;
		auto gradient = QLinearGradient(QPointF(), QPointF(width(), height()));
		gradient.setColorAt(0., over ? _from.lighter(112) : _from);
		gradient.setColorAt(1., over ? _to.lighter(112) : _to);
		p.setPen(Qt::NoPen);
		p.setBrush(gradient);
		p.drawRoundedRect(rect(), radius, radius);

		const auto padding = style::ConvertScale(14);
		const auto circle = style::ConvertScale(36);
		p.setBrush(QColor(255, 255, 255, 50));
		p.drawEllipse(padding, padding, circle, circle);
		_icon.paint(
			p,
			padding + (circle - _icon.width()) / 2,
			padding + (circle - _icon.height()) / 2,
			width(),
			QColor(255, 255, 255));

		const auto available = width() - 2 * padding;
		const auto subtitleTop = height()
			- padding
			- st::normalFont->height;
		p.setPen(Qt::white);
		p.setFont(st::semiboldFont);
		p.drawText(
			padding,
			subtitleTop - style::ConvertScale(4) - st::semiboldFont->height
				+ st::semiboldFont->ascent,
			st::semiboldFont->elided(_title, available));
		p.setPen(QColor(255, 255, 255, 210));
		p.setFont(st::normalFont);
		p.drawText(
			padding,
			subtitleTop + st::normalFont->ascent,
			st::normalFont->elided(_subtitle, available));
	}
	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

	const style::icon &_icon;
	const QString _title;
	const QColor _from;
	const QColor _to;
	QString _subtitle;

};

// Плитки в две колонки.
class Tiles final : public Ui::RpWidget {
public:
	using RpWidget::RpWidget;

	void add(Tile::Args &&args) {
		_tiles.push_back(Ui::CreateChild<Tile>(this, std::move(args)));
	}

private:
	int resizeGetHeight(int newWidth) override {
		const auto skip = style::ConvertScale(10);
		const auto width = (newWidth - skip) / 2;
		const auto height = Tile::Height();
		for (auto i = 0; i != int(_tiles.size()); ++i) {
			_tiles[i]->setGeometry(
				(i % 2) ? (newWidth - width) : 0,
				(i / 2) * (height + skip),
				width,
				height);
		}
		const auto rows = (int(_tiles.size()) + 1) / 2;
		return rows * (height + skip) - skip;
	}

	std::vector<not_null<Tile*>> _tiles;

};

// Шаг «С чего начать»: кружок с номером или галочкой и текст.
class Step final : public Ui::AbstractButton {
public:
	Step(
		QWidget *parent,
		int number,
		QString title,
		QString about,
		rpl::producer<bool> done,
		Fn<void()> onClick)
	: AbstractButton(parent)
	, _number(number)
	, _title(std::move(title))
	, _about(std::move(about)) {
		resize(width(), style::ConvertScale(54));
		std::move(done) | rpl::on_next([=](bool value) {
			_done = value;
			update();
		}, lifetime());
		setClickedCallback(std::move(onClick));
		setAccessibleName(_title);
	}

private:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		if (isOver() || isDown()) {
			p.fillRect(rect(), st::windowBgOver);
		}
		const auto left = st::boxRowPadding.left();
		const auto size = style::ConvertScale(28);
		const auto circle = QRect(left, (height() - size) / 2, size, size);
		p.setPen(Qt::NoPen);
		p.setBrush(_done ? QColor(0x3b, 0xb2, 0x73) : st::windowBgActive->c);
		p.drawEllipse(circle);
		if (_done) {
			p.setPen(QPen(
				Qt::white,
				style::ConvertScale(2),
				Qt::SolidLine,
				Qt::RoundCap,
				Qt::RoundJoin));
			p.setBrush(Qt::NoBrush);
			const auto at = [&](double x, double y) {
				return QPointF(circle.x() + size * x, circle.y() + size * y);
			};
			p.drawPolyline(QPolygonF({
				at(0.29, 0.52),
				at(0.44, 0.67),
				at(0.72, 0.36),
			}));
		} else {
			p.setPen(Qt::white);
			p.setFont(st::semiboldFont);
			p.drawText(circle, Qt::AlignCenter, QString::number(_number));
		}

		const auto x = circle.x() + size + style::ConvertScale(14);
		const auto available = width() - x - st::boxRowPadding.right();
		const auto top = (height()
			- st::semiboldFont->height
			- st::normalFont->height) / 2;
		p.setPen(_done ? st::windowSubTextFg : st::windowBoldFg);
		p.setFont(st::semiboldFont);
		p.drawText(
			x,
			top + st::semiboldFont->ascent,
			st::semiboldFont->elided(_title, available));
		p.setPen(st::windowSubTextFg);
		p.setFont(st::normalFont);
		p.drawText(
			x,
			top + st::semiboldFont->height + st::normalFont->ascent,
			st::normalFont->elided(_about, available));
	}
	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

	const int _number;
	const QString _title;
	const QString _about;
	bool _done = false;

};

void SafetyBox(not_null<Ui::GenericBox*> box) {
	const auto part = [&](const QString &title, const QString &text) {
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(title),
			st::defaultSubsectionTitle));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(text),
			st::boxLabel));
		box->addSkip(style::ConvertScale(14));
	};
	box->setTitle(rpl::single(u"Безопасность аккаунтов"_q));
	box->setWidth(st::boxWideWidth);
	part(u"Telegram"_q, u"Nexgram — неофициальный клиент на Telegram API. "
		"Из AyuGram убрано всё, что запрещают правила Telegram: режим "
		"призрака, сохранение удалённых и исчезающих сообщений, скрытие "
		"официальной рекламы, обход запрета на копирование и «локальный "
		"Premium». Оформление, фоны и подарки рисуются только в Nexgram и на "
		"серверы Telegram не уходят."_q);
	part(u"WhatsApp"_q, u"Открывается официальный сайт WhatsApp Web, как в "
		"обычном браузере. Nexgram ничего не отправляет за тебя и не читает "
		"переписку."_q);
	part(u"Discord"_q, u"Есть два способа. Официальный Discord в окне — это "
		"тот же сайт, правил он не нарушает. Чаты Discord прямо в списке "
		"Telegram удобнее, но правилами Discord запрещены: аккаунт могут "
		"заблокировать. Важный аккаунт так не подключай."_q);
	box->addButton(rpl::single(u"Понятно"_q), [=] { box->closeBox(); });
}

[[nodiscard]] rpl::producer<QString> DiscordSubtitle() {
	return rpl::combine(
		Discord::Backend::Instance().accountValue().value(),
		Nexgram::WebAppUnreadValue(Nexgram::WebApp::Discord)
	) | rpl::map([](const QJsonObject &account, int unread) {
		return DiscordConnected()
			? account.value(u"name"_q).toString()
			: unread
			? u"Новых: %1"_q.arg(unread)
			: Nexgram::WebAppUsed(Nexgram::WebApp::Discord)
			? u"Открыть"_q
			: u"Подключить"_q;
	});
}

void BuildTiles(SectionBuilder &builder) {
	builder.add([](const WidgetContext &ctx) {
		const auto controller = ctx.controller;
		const auto session = &controller->session();
		const auto profiles = Nexgram::Profiles::Find(session);
		const auto selfId = session->userId();
		auto tiles = object_ptr<Tiles>(ctx.container);

		tiles->add({
			.icon = st::menuIconPalette,
			.title = u"Мой профиль"_q,
			.subtitle = rpl::single(u"Стили и фото"_q),
			.from = QColor(0xf0, 0x4f, 0x9c),
			.to = QColor(0x8e, 0x3d, 0xe8),
			.onClick = [=] {
				controller->show(Box(
					Nexgram::StyleBox,
					controller,
					session->user()));
			},
		});
		tiles->add({
			.icon = st::menuIconChangeColors,
			.title = u"Темы"_q,
			.subtitle = rpl::single(u"Весь Nexgram"_q),
			.from = QColor(0x8b, 0x5c, 0xf6),
			.to = QColor(0x3b, 0x4f, 0xe0),
			.onClick = [=] {
				controller->show(Box(Nexgram::ThemesBox, controller));
			},
		});
		const auto music = [=] {
			if (!profiles || !profiles->showNowPlaying()) {
				return u"Выключено"_q;
			}
			const auto track = profiles->nowPlaying(selfId);
			return track.isEmpty() ? u"Тишина"_q : track;
		};
		tiles->add({
			.icon = st::menuIconSoundOn,
			.title = u"Что я слушаю"_q,
			.subtitle = rpl::single(music()) | rpl::then(profiles
				? (profiles->updated() | rpl::filter([=](UserId id) {
					return id == selfId;
				}) | rpl::map([=](UserId) { return music(); }))
				: rpl::never<QString>() | rpl::type_erased),
			.from = QColor(0xff, 0x9a, 0x3c),
			.to = QColor(0xf0, 0x4a, 0x4a),
			.onClick = [=] {
				if (profiles) {
					const auto show = !profiles->showNowPlaying();
					profiles->setShowNowPlaying(show);
					controller->showToast(show
						? u"Трек появится в профиле Nexgram и в Discord. "
							"Подходит Яндекс Музыка, Spotify, YouTube."_q
						: u"Музыка больше не показывается."_q);
				}
			},
		});
		tiles->add({
			.icon = st::menuIconChats,
			.title = u"WhatsApp"_q,
			.subtitle = Nexgram::WebAppUnreadValue(
				Nexgram::WebApp::WhatsApp
			) | rpl::map([](int unread) {
				return unread
					? u"Новых: %1"_q.arg(unread)
					: Nexgram::WebAppUsed(Nexgram::WebApp::WhatsApp)
					? u"Открыть"_q
					: u"Вход по QR"_q;
			}),
			.from = QColor(0x2b, 0xc4, 0x6b),
			.to = QColor(0x0d, 0x8f, 0x6e),
			.onClick = [] {
				Nexgram::OpenWebApp(Nexgram::WebApp::WhatsApp);
			},
		});
		tiles->add({
			.icon = st::menuIconChatBubble,
			.title = u"Discord"_q,
			.subtitle = DiscordSubtitle(),
			.from = QColor(0x6d, 0x78, 0xf7),
			.to = QColor(0x43, 0x4d, 0xc9),
			.onClick = [=] { controller->show(Box(Discord::ChoiceBox)); },
		});
		tiles->add({
			.icon = st::menuIconShowAll,
			.title = u"Друзья"_q,
			.subtitle = Nexgram::SyncConnectedValue(
			) | rpl::map([](bool connected) {
				return connected
					? u"Видят стиль"_q
					: u"Не видят"_q;
			}),
			.from = QColor(0x36, 0xa9, 0xf5),
			.to = QColor(0x1f, 0x6f, 0xd6),
			.onClick = [=] { controller->show(Box(Nexgram::SyncBox)); },
		});
		tiles->add({
			.icon = st::menuIconGiftPremium,
			.title = u"Удиви меня"_q,
			.subtitle = rpl::single(u"Случайная тема"_q),
			.from = QColor(0xf7, 0x58, 0x9b),
			.to = QColor(0xf5, 0x8a, 0x3c),
			.onClick = [=] { Nexgram::ApplyRandomAppTheme(controller); },
		});
		tiles->add({
			.icon = st::menuIconSettings,
			.title = u"Плагины"_q,
			.subtitle = rpl::single(u"На Python"_q),
			.from = QColor(0x5b, 0x6b, 0x82),
			.to = QColor(0x33, 0x3f, 0x54),
			.onClick = [=] { controller->show(Box(Nexgram::PluginsBox)); },
		});
		return SectionBuilder::WidgetToAdd{
			.widget = std::move(tiles),
			.margin = st::boxRowPadding,
		};
	});
}

// «С чего начать» — пока не сделаны все три шага.
void BuildSteps(SectionBuilder &builder) {
	builder.add([](const WidgetContext &ctx) {
		const auto controller = ctx.controller;
		const auto session = &controller->session();
		const auto profiles = Nexgram::Profiles::Find(session);
		const auto selfId = session->userId();
		auto wrap = object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
			ctx.container,
			object_ptr<Ui::VerticalLayout>(ctx.container));
		const auto raw = wrap.data();
		const auto inner = raw->entity();

		struct State {
			rpl::variable<bool> styled;
			rpl::variable<bool> synced;
			rpl::variable<bool> messenger;
		};
		const auto state = inner->lifetime().make_state<State>();
		const auto styled = [=] {
			return profiles && !profiles->own().empty();
		};
		state->styled = styled();
		if (profiles) {
			profiles->updated() | rpl::filter([=](UserId id) {
				return id == selfId;
			}) | rpl::on_next([=] {
				state->styled = styled();
			}, inner->lifetime());
		}
		state->synced = Nexgram::SyncConnectedValue();
		state->messenger = rpl::combine(
			Discord::Backend::Instance().accountValue().value(),
			Nexgram::WebAppUnreadValue(Nexgram::WebApp::WhatsApp),
			Nexgram::WebAppUnreadValue(Nexgram::WebApp::Discord)
		) | rpl::map([](const QJsonObject&, int, int) {
			return DiscordConnected()
				|| Nexgram::WebAppUsed(Nexgram::WebApp::WhatsApp)
				|| Nexgram::WebAppUsed(Nexgram::WebApp::Discord);
		});

		inner->add(object_ptr<Ui::FlatLabel>(
			inner,
			rpl::single(u"С чего начать"_q),
			st::defaultSubsectionTitle), st::defaultSubsectionTitlePadding);
		inner->add(object_ptr<Step>(
			inner,
			1,
			u"Оформи профиль"_q,
			u"Выбери готовый стиль"_q,
			state->styled.value(),
			[=] {
				controller->show(Box(
					Nexgram::StyleBox,
					controller,
					session->user()));
			}));
		inner->add(object_ptr<Step>(
			inner,
			2,
			u"Покажи друзьям"_q,
			u"Подтверди себя в боте"_q,
			state->synced.value(),
			[=] { controller->show(Box(Nexgram::SyncBox)); }));
		inner->add(object_ptr<Step>(
			inner,
			3,
			u"Добавь мессенджер"_q,
			u"WhatsApp или Discord"_q,
			state->messenger.value(),
			[] { Nexgram::OpenWebApp(Nexgram::WebApp::WhatsApp); }));
		raw->toggleOn(rpl::combine(
			state->styled.value(),
			state->synced.value(),
			state->messenger.value()
		) | rpl::map([](bool a, bool b, bool c) {
			return !(a && b && c);
		}), anim::type::instant);
		return SectionBuilder::WidgetToAdd{ .widget = std::move(wrap) };
	});
}

void BuildNexgram(SectionBuilder &builder) {
	const auto controller = builder.controller();

	builder.addSkip();
	builder.add([](const WidgetContext &ctx) {
		return SectionBuilder::WidgetToAdd{
			.widget = MakeHero(ctx.container, ctx.controller),
			.margin = st::boxRowPadding,
		};
	});
	builder.addSkip(style::ConvertScale(10));
	BuildTiles(builder);
	builder.addSkip();
	BuildSteps(builder);
	builder.addSkip();
	builder.addDividerText(rpl::single(u"Свой фон для отдельного чата: "
		"открой чат, нажми ⋮ и выбери «Фон чата»."_q));
	builder.addSkip();

	builder.addSubsectionTitle(rpl::single(u"WhatsApp"_q));
	const auto background = builder.addButton({
		.id = u"nexgram/whatsapp_background"_q,
		.title = rpl::single(u"Запускать вместе с Nexgram"_q),
		.icon = { &st::menuIconChats },
		.toggled = rpl::single(Nexgram::WebAppsInBackground()),
		.keywords = { u"whatsapp"_q, u"уведомления"_q },
	});
	if (background) {
		background->toggledChanges(
		) | rpl::on_next([=](bool toggled) {
			Nexgram::SetWebAppsInBackground(toggled);
		}, background->lifetime());
	}
	builder.addButton({
		.id = u"nexgram/whatsapp_logout"_q,
		.title = rpl::single(u"Выйти на этом компьютере"_q),
		.icon = { &st::menuIconLeave },
		.onClick = [=] {
			if (!controller) {
				return;
			}
			controller->show(Ui::MakeConfirmBox({
				.text = u"Стереть вход в WhatsApp с этого компьютера? "
					"Чтобы убрать его и из списка устройств, отключи "
					"компьютер в WhatsApp на телефоне: «Связанные "
					"устройства»."_q,
				.confirmed = [=](Fn<void()> close) {
					Nexgram::ForgetWebApp(Nexgram::WebApp::WhatsApp);
					close();
				},
				.confirmText = u"Стереть"_q,
				.cancelText = u"Отмена"_q,
			}));
		},
	});
	builder.addSkip();
	builder.addDividerText(rpl::single(u"Уведомления придут, даже если окно "
		"WhatsApp не открыто. Браузер внутри займёт несколько сотен мегабайт "
		"памяти."_q));
	builder.addSkip();

	builder.addSubsectionTitle(rpl::single(u"Программа"_q));
	if (UpdateStatus.current().isEmpty()) {
		UpdateStatus = u"версия "_q + Nexgram::Version();
	}
	builder.addButton({
		.id = u"nexgram/update"_q,
		.title = rpl::single(u"Проверить обновления"_q),
		.icon = { &st::menuIconRestore },
		.label = UpdateStatus.value(),
		.onClick = [=] {
			if (controller) {
				Nexgram::CheckForUpdates(controller, true, [](QString text) {
					UpdateStatus = text;
				});
			}
		},
		.keywords = { u"обновление"_q, u"версия"_q },
	});
	const auto autoUpdate = builder.addButton({
		.id = u"nexgram/auto_update"_q,
		.title = rpl::single(u"Проверять автоматически"_q),
		.icon = { &st::menuIconReschedule },
		.toggled = rpl::single(Nexgram::AutoUpdateEnabled()),
	});
	if (autoUpdate) {
		autoUpdate->toggledChanges(
		) | rpl::on_next([=](bool toggled) {
			Nexgram::SetAutoUpdateEnabled(toggled);
		}, autoUpdate->lifetime());
	}
	builder.addButton({
		.id = u"nexgram/safety"_q,
		.title = rpl::single(u"Безопасность аккаунтов"_q),
		.icon = { &st::menuIconLock },
		.onClick = [=] {
			if (controller) {
				controller->show(Box(SafetyBox));
			}
		},
		.keywords = { u"бан"_q, u"безопасность"_q, u"правила"_q },
	});
	builder.addSectionButton({
		.title = rpl::single(u"Дополнительные настройки"_q),
		.targetSection = AyuMain::Id(),
		.icon = { &st::menuIconManage },
		.keywords = { u"ayugram"_q, u"ayu"_q },
	});
	builder.addSkip();
	builder.addDividerText(rpl::single(u"Nexgram — неофициальный клиент "
		"Telegram на основе AyuGram. Исходники: github.com/"_q
		+ Nexgram::Repository()
		+ u" (GPL-3.0)."_q));
	builder.addSkip();
}

const auto kMeta = BuildHelper({
	.id = NexgramSettings::Id(),
	.parentId = MainId(),
	.title = u"Nexgram"_q,
	.icon = &st::menuIconPalette,
}, [](SectionBuilder &builder) {
	BuildNexgram(builder);
});

} // namespace

rpl::producer<QString> NexgramSettings::title() {
	return rpl::single(u"Nexgram"_q);
}

NexgramSettings::NexgramSettings(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

void NexgramSettings::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kMeta.build);
	Ui::ResizeFitChild(this, content);
}

Type NexgramSettingsId() {
	return NexgramSettings::Id();
}

} // namespace Settings

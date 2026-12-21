// Nexgram: раздел «Nexgram» в настройках. См. nexgram_settings.h.
#include "nexgram/nexgram_settings.h"

#include "api/api_peer_colors.h"
#include "apiwrap.h"
#include "ayu/ui/settings/settings_main.h"
#include "data/data_changes.h"
#include "data/data_peer_colors.h"
#include "data/data_user.h"
#include "discord/discord_account_box.h"
#include "discord/nexgram_brand.h"
#include "main/main_session.h"
#include "nexgram/nexgram_profile_ui.h"
#include "nexgram/nexgram_profiles.h"
#include "nexgram/nexgram_updater.h"
#include "settings/settings_builder.h"
#include "ui/abstract_button.h"
#include "ui/controls/userpic_button.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/widgets/buttons.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

namespace Settings {
namespace {

using namespace Builder;

rpl::variable<QString> UpdateStatus;

// Карточка-превью твоего профиля: как тебя видят пользователи Nexgram.
[[nodiscard]] object_ptr<Ui::RpWidget> MakeHero(
		QWidget *parent,
		not_null<Window::SessionController*> controller) {
	auto result = object_ptr<Ui::AbstractButton>(parent);
	const auto raw = result.data();
	const auto session = &controller->session();
	const auto user = session->user();
	const auto selfId = session->userId();
	const auto profiles = Nexgram::Profiles::Find(session);
	const auto height = style::ConvertScale(132);
	const auto padding = style::ConvertScale(20);
	raw->resize(raw->width(), height);
	raw->setCursor(style::cur_pointer);

	const auto userpic = Ui::CreateChild<Ui::UserpicButton>(
		raw,
		controller,
		user,
		Ui::UserpicButton::Role::Custom,
		Ui::UserpicButton::Source::PeerPhoto,
		st::settingsInfoPhoto);
	userpic->setAttribute(Qt::WA_TransparentForMouseEvents);
	raw->sizeValue() | rpl::on_next([=](QSize size) {
		userpic->moveToLeft(
			padding,
			(size.height() - userpic->height()) / 2);
	}, raw->lifetime());

	raw->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(raw);
		auto hq = PainterHighQualityEnabler(p);
		const auto rect = raw->rect();
		const auto radius = st::boxRadius * 2;
		auto path = QPainterPath();
		path.addRoundedRect(rect, radius, radius);
		p.setClipPath(path);

		// Фон: своя обложка, иначе цвет профиля, иначе цвет акцента.
		const auto cover = profiles
			? profiles->coverImage(selfId)
			: QImage();
		if (!cover.isNull()) {
			const auto scaled = cover.scaled(
				rect.size() * style::DevicePixelRatio(),
				Qt::KeepAspectRatioByExpanding,
				Qt::SmoothTransformation);
			const auto source = QRect(
				(scaled.width() - rect.width() * style::DevicePixelRatio()) / 2,
				(scaled.height() - rect.height() * style::DevicePixelRatio()) / 2,
				rect.width() * style::DevicePixelRatio(),
				rect.height() * style::DevicePixelRatio());
			p.drawImage(rect, scaled, source);
		} else {
			const auto set = session->api().peerColors().colorProfileFor(user);
			auto gradient = QLinearGradient(rect.topLeft(), rect.bottomRight());
			if (set && !set->bg.empty()) {
				gradient.setColorAt(0., set->bg.back());
				gradient.setColorAt(1., set->bg.front());
			} else {
				const auto accent = st::windowBgActive->c;
				gradient.setColorAt(0., accent.lighter(115));
				gradient.setColorAt(1., accent.darker(160));
			}
			p.fillRect(rect, gradient);
		}
		p.fillRect(rect, QColor(0, 0, 0, 70));

		// Текст справа от аватарки.
		const auto left = padding * 2 + userpic->width();
		const auto width = rect.width() - left - padding;
		auto nameFont = st::semiboldFont->f;
		nameFont.setPixelSize(style::ConvertScale(19));
		auto smallFont = st::normalFont->f;
		smallFont.setPixelSize(style::ConvertScale(13));
		const auto playing = profiles
			? profiles->nowPlaying(selfId)
			: QString();
		const auto line2 = playing.isEmpty()
			? u"Оформление видят пользователи Nexgram"_q
			: (u"🎵 "_q + playing);
		const auto line3 = u"Nexgram "_q
			+ Nexgram::Version()
			+ u" · нажми, чтобы изменить оформление"_q;

		p.setPen(Qt::white);
		p.setFont(nameFont);
		const auto top = rect.height() / 2 - style::ConvertScale(30);
		p.drawText(
			QRect(left, top, width, style::ConvertScale(26)),
			Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(nameFont).elidedText(
				user->name(),
				Qt::ElideRight,
				width));
		p.setFont(smallFont);
		p.setPen(QColor(255, 255, 255, 220));
		p.drawText(
			QRect(left, top + style::ConvertScale(28), width, style::ConvertScale(18)),
			Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(smallFont).elidedText(line2, Qt::ElideRight, width));
		p.setPen(QColor(255, 255, 255, 160));
		p.drawText(
			QRect(left, top + style::ConvertScale(46), width, style::ConvertScale(18)),
			Qt::AlignLeft | Qt::AlignVCenter,
			QFontMetrics(smallFont).elidedText(line3, Qt::ElideRight, width));
	}, raw->lifetime());

	raw->setClickedCallback([=] {
		controller->show(Box(Nexgram::StyleBox, controller, user));
	});
	if (profiles) {
		profiles->updated(
		) | rpl::filter([=](UserId id) {
			return id == selfId;
		}) | rpl::on_next([=] {
			raw->update();
		}, raw->lifetime());
	}
	session->changes().peerUpdates(
		user,
		Data::PeerUpdate::Flag::Name
			| Data::PeerUpdate::Flag::ColorProfile
			| Data::PeerUpdate::Flag::Photo
	) | rpl::on_next([=] {
		raw->update();
	}, raw->lifetime());

	return result;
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
	builder.addSkip();

	// --- Аккаунты ---------------------------------------------------------
	builder.addSubsectionTitle(rpl::single(u"Аккаунты"_q));
	builder.addButton({
		.id = u"nexgram/discord"_q,
		.title = rpl::single(u"Discord"_q),
		.icon = { &st::menuIconChatBubble },
		.label = Discord::AccountLabel(),
		.onClick = [=] {
			if (controller) {
				controller->show(Box(Discord::AccountBox));
			}
		},
		.keywords = { u"discord"_q, u"дискорд"_q, u"токен"_q },
	});
	builder.addButton({
		.id = u"nexgram/sync"_q,
		.title = rpl::single(u"Синхронизация оформления"_q),
		.icon = { &st::menuIconShowAll },
		.onClick = [=] {
			if (controller) {
				controller->show(Box(Nexgram::SyncBox));
			}
		},
		.keywords = { u"сервер"_q, u"синхронизация"_q },
	});
	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	// --- Профиль ----------------------------------------------------------
	builder.addSubsectionTitle(rpl::single(u"Профиль"_q));
	builder.addButton({
		.id = u"nexgram/style"_q,
		.title = rpl::single(u"Моё оформление"_q),
		.icon = { &st::menuIconPalette },
		.onClick = [=] {
			if (controller) {
				controller->show(Box(
					Nexgram::StyleBox,
					controller,
					controller->session().user()));
			}
		},
		.keywords = {
			u"оформление"_q,
			u"обложка"_q,
			u"аватарка"_q,
			u"подарки"_q,
		},
	});
	const auto profiles = controller
		? Nexgram::Profiles::Find(&controller->session())
		: nullptr;
	const auto playing = builder.addButton({
		.id = u"nexgram/now_playing"_q,
		.title = rpl::single(u"Показывать, что я слушаю"_q),
		.icon = { &st::menuIconSoundOn },
		.toggled = rpl::single(profiles && profiles->showNowPlaying()),
		.keywords = { u"музыка"_q, u"яндекс"_q, u"spotify"_q },
	});
	if (playing && profiles) {
		playing->toggledChanges(
		) | rpl::on_next([=](bool toggled) {
			profiles->setShowNowPlaying(toggled);
		}, playing->lifetime());
	}
	builder.addSkip();
	builder.addDividerText(rpl::single(u"Трек берётся из Windows: Яндекс "
		"Музыка, Spotify, YouTube в браузере — всё, что показывается над "
		"ползунком громкости. Видно в профиле Nexgram и в статусе Discord."_q));
	builder.addSkip();

	// --- Внешний вид ------------------------------------------------------
	builder.addSubsectionTitle(rpl::single(u"Внешний вид"_q));
	builder.addDividerText(rpl::single(u"Свой фон для отдельного чата: "
		"открой чат → ⋮ → «Фон чата (Nexgram)». Картинка или градиент, "
		"видишь только ты; можно сохранить в файл и отдать другу."_q));
	builder.addSkip();

	// --- Расширения -------------------------------------------------------
	builder.addSubsectionTitle(rpl::single(u"Расширения"_q));
	builder.addButton({
		.id = u"nexgram/plugins"_q,
		.title = rpl::single(u"Плагины"_q),
		.icon = { &st::menuIconSettings },
		.onClick = [=] {
			if (controller) {
				controller->show(Box(Nexgram::PluginsBox));
			}
		},
		.keywords = { u"плагины"_q, u"python"_q },
	});
	builder.addSkip();
	builder.addDivider();
	builder.addSkip();

	// --- Обновления -------------------------------------------------------
	builder.addSubsectionTitle(rpl::single(u"Обновления"_q));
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
	builder.addSkip();
	builder.addDividerText(rpl::single(u"Nexgram — форк AyuGram с чатами "
		"Discord и кастомизацией. Исходники открыты: github.com/"_q
		+ Nexgram::Repository()
		+ u" (GPL-3.0)."_q));
	builder.addSkip();
}

const auto kMeta = BuildHelper({
	.id = NexgramSettings::Id(),
	.parentId = AyuMain::Id(),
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

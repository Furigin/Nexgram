// Nexgram: отладка. См. nexgram_dev.h.
#include "nexgram/nexgram_dev.h"

#include "base/call_delayed.h"
#include "core/application.h"
#include "data/data_user.h"
#include "ayu/ui/settings/settings_chats.h"
#include "ayu/ui/settings/settings_general.h"
#include "ayu/ui/settings/settings_main.h"
#include "discord/discord_account_box.h"
#include "info/profile/info_profile_top_bar.h"
#include "main/main_session.h"
#include "nexgram/nexgram_card.h"
#include "nexgram/nexgram_effects.h"
#include "nexgram/nexgram_profile_ui.h"
#include "nexgram/nexgram_profiles.h"
#include "nexgram/nexgram_settings.h"
#include "nexgram/nexgram_themes.h"
#include "nexgram/nexgram_web_apps.h"
#include "ui/style/style_core_palette.h"
#include "ui/color_contrast.h"
#include "window/themes/window_theme.h"
#include "window/themes/window_themes_embedded.h"
#include "ui/layers/generic_box.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include <QtWidgets/QApplication>

namespace Nexgram {
namespace {

constexpr auto kStart = crl::time(12000);
constexpr auto kStep = crl::time(1500);

[[nodiscard]] Window::SessionController *Controller() {
	const auto window = Core::App().activePrimaryWindow();
	return window ? window->sessionController() : nullptr;
}

void SaveBox(const QString &path) {
	for (const auto widget : QApplication::allWidgets()) {
		if (dynamic_cast<Ui::GenericBox*>(widget) && widget->isVisible()) {
			widget->parentWidget()->parentWidget()->grab().save(path);
			// И всё содержимое целиком, без прокрутки.
			widget->grab().save(QString(path).replace(
				u".png"_q,
				u"_full.png"_q));
		}
	}
}

// Самый слабый контраст текста по важным местам интерфейса.
[[nodiscard]] QString WeakestContrast(const style::palette &palette) {
	struct Pair {
		QString name;
		style::color text;
		style::color back;
	};
	const auto pairs = std::vector<Pair>{
		{ u"window"_q, palette.windowFg(), palette.windowBg() },
		{ u"subtext"_q, palette.windowSubTextFg(), palette.windowBg() },
		{ u"dialog"_q, palette.dialogsNameFg(), palette.dialogsBg() },
		{ u"dialog-active"_q, palette.dialogsNameFgActive(), palette.dialogsBgActive() },
		{ u"in"_q, palette.historyTextInFg(), palette.msgInBg() },
		{ u"out"_q, palette.historyTextOutFg(), palette.msgOutBg() },
		{ u"out-link"_q, palette.historyLinkOutFg(), palette.msgOutBg() },
		{ u"in-link"_q, palette.historyLinkInFg(), palette.msgInBg() },
		{ u"button"_q, palette.activeButtonFg(), palette.activeButtonBg() },
	};
	auto worst = 100.;
	auto name = QString();
	for (const auto &pair : pairs) {
		const auto value = Ui::CountContrast(pair.text->c, pair.back->c);
		if (worst > value) {
			worst = value;
			name = pair.name;
		}
	}
	return u"%1 (%2)"_q.arg(worst, 0, 'f', 2).arg(name);
}

void CheckThemes(
		not_null<Window::SessionController*> controller,
		const QString &folder) {
	using namespace Window::Theme;
	const auto grab = [&](const QString &name) {
		auto section = object_ptr<Settings::NexgramSettings>(
			nullptr,
			controller);
		section->resizeToWidth(420);
		section->grab().save(folder + '/' + name + u".png"_q);
		section.destroy();
		auto chats = object_ptr<Settings::AyuChats>(nullptr, controller);
		chats->resizeToWidth(420);
		chats->grab(QRect(0, 0, 420, 900)).save(
			folder + '/' + name + u"_chat.png"_q);
		chats.destroy();
	};
	for (const auto light : { false, true }) {
		LOG(("Nexgram: theme base light:%1 contrast %2").arg(
			Logs::b(light),
			WeakestContrast(*PrepareEmbeddedPalette(
				light ? EmbeddedType::DayBlue : EmbeddedType::Night,
				std::nullopt))));
		for (const auto &preset : Presets()) {
			const auto palette = AppThemePalette(
				ThemeFromPreset(preset, light));
			LOG(("Nexgram: theme %1 light:%2 contrast %3").arg(
				preset.title,
				Logs::b(light),
				palette ? WeakestContrast(*palette) : u"FAILED"_q));
		}
	}

	// Поставить тему, потом вернуть прежнюю и сравнить побайтно.
	const auto colors = style::main_palette::save();
	const auto paper = Background()->paper().key();
	const auto image = Background()->prepared();
	const auto applied = ApplyAppTheme(ThemeFromPreset(Presets()[0], false));
	grab(u"theme_space"_q);
	const auto second = ApplyAppTheme(ThemeFromPreset(Presets()[3], true));
	grab(u"theme_sakura_light"_q);
	RestoreAppTheme();
	LOG(("Nexgram: themes applied: %1 %2, restored colors: %3, paper: %4, "
		"image: %5.").arg(
			Logs::b(applied),
			Logs::b(second),
			Logs::b(colors == style::main_palette::save()),
			Logs::b(paper == Background()->paper().key()),
			Logs::b(image == Background()->prepared())));
}

} // namespace

void ScheduleUiShots() {
	const auto folder = qEnvironmentVariable("NEXGRAM_UI_SHOT");
	if (folder.isEmpty()) {
		return;
	}
	base::call_delayed(kStart, [=] {
		const auto controller = Controller();
		if (!controller) {
			LOG(("Nexgram: UI shots skipped, no session."));
			return;
		}
		// Разделы создаём отдельно от окна — чаты в кадр не попадают.
		const auto section = [&](
				object_ptr<Settings::AbstractSection> widget,
				const QString &name) {
			widget->resizeToWidth(420);
			widget->grab().save(folder + '/' + name);
			widget.destroy();
		};
		section(
			object_ptr<Settings::NexgramSettings>(nullptr, controller),
			u"nexgram.png"_q);
		section(
			object_ptr<Settings::AyuMain>(nullptr, controller),
			u"extra.png"_q);
		section(
			object_ptr<Settings::AyuGeneral>(nullptr, controller),
			u"extra_general.png"_q);
		if (qEnvironmentVariableIsSet("NEXGRAM_UI_SHOT_WEB")) {
			OpenWebApp(WebApp::WhatsApp);
			OpenWebApp(WebApp::Discord);
		}

		// Уходит ли наружу настоящее имя (сами имена в лог не пишем).
		const auto user = controller->session().user();
		LOG(("Nexgram: styled name shown: %1, real name kept: %2.").arg(
			Logs::b(user->name() != RealData(user).name()),
			Logs::b(!RealData(user).first.isEmpty())));

		if (qEnvironmentVariableIsSet("NEXGRAM_UI_SHOT_THEMES")) {
			CheckThemes(controller, folder);
			return;
		}

		struct Shot {
			QString name;
			Fn<void(not_null<Window::SessionController*>)> show;
		};
		const auto shots = std::vector<Shot>{
			{ u"style.png"_q, [](auto controller) {
				controller->show(Box(
					StyleBox,
					controller,
					controller->session().user()));
			} },
			{ u"discord.png"_q, [](auto controller) {
				controller->show(Box(Discord::ChoiceBox));
			} },
			{ u"sync.png"_q, [](auto controller) {
				controller->show(Box(SyncBox));
			} },
			{ u"themes.png"_q, [](auto controller) {
				controller->show(Box(ThemesBox, controller));
			} },
			{ u"night.png"_q, [](auto controller) {
				controller->show(Box(
					NightBox,
					controller->session().user(),
					[] {}));
			} },
			{ u"effects.png"_q, [=](auto) {
				// Все анимации и рамки в два разных момента времени.
				auto image = QImage(1260, 760, QImage::Format_RGB32);
				image.fill(QColor(0x2a, 0x22, 0x50));
				auto p = QPainter(&image);
				for (auto i = 1; i != int(Effect::Count); ++i) {
					for (auto j = 0; j != 2; ++j) {
						const auto rect = QRect(
							(i - 1) * 210 + 5,
							j * 210 + 5,
							200,
							200);
						p.fillRect(rect, QColor(0x3b, 0x2f, 0x78));
						PaintEffect(p, rect, Effect(i), 4100 + j * 1100);
					}
				}
				for (auto i = 1; i != int(Frame::Count); ++i) {
					for (auto j = 0; j != 2; ++j) {
						const auto rect = QRect(
							(i - 1) * 210 + 55,
							450 + j * 160,
							100,
							100);
						p.setPen(Qt::NoPen);
						p.setBrush(QColor(0x8a, 0x80, 0xb8));
						p.drawEllipse(rect);
						PaintFrame(p, rect, Frame(i), 4100 + j * 600);
					}
				}
				p.end();
				// Сколько стоит один кадр шапки профиля.
				auto frame = QImage(
					QSize(420, 300) * style::DevicePixelRatio(),
					QImage::Format_ARGB32_Premultiplied);
				frame.setDevicePixelRatio(style::DevicePixelRatio());
				for (auto i = 1; i != int(Effect::Count); ++i) {
					auto q = QPainter(&frame);
					const auto start = crl::profile();
					for (auto j = 0; j != 50; ++j) {
						PaintEffect(q, { 0, 0, 420, 300 }, Effect(i), j * 33);
						PaintFrame(q, { 160, 80, 100, 100 }, Frame(i), j * 33);
					}
					LOG(("Nexgram: %1 + %2: %3 ms per frame.").arg(
						EffectId(Effect(i)),
						FrameId(Frame(i))).arg(
							(crl::profile() - start) / 50000.,
							0,
							'f',
							2));
				}
				image.save(folder + u"/effects_all.png"_q);
			} },
			{ u"profile.png"_q, [=](auto controller) {
				// Шапка профиля с анимацией. Стиль ставим локально (он не
				// публикуется) и сразу после снимка убираем.
				const auto user = controller->session().user();
				const auto id = controller->session().userId();
				const auto profiles = Profiles::Find(&controller->session());
				if (!profiles || !profiles->local(id).empty()) {
					return;
				}
				auto style = profiles->ownActive();
				style.live = { Effect::Stars, Frame::Neon };
				profiles->setLocal(id, style);
				controller->showPeerInfo(user);
				base::call_delayed(kStep / 2, [=] {
					for (const auto widget : QApplication::allWidgets()) {
						if (dynamic_cast<Info::Profile::TopBar*>(widget)
							&& widget->isVisible()) {
							widget->grab().save(folder + u"/top_bar.png"_q);
						}
					}
					if (const auto controller = Controller()) {
						if (const auto profiles = Profiles::Find(
								&controller->session())) {
							profiles->setLocal(id, ProfileStyle());
						}
					}
				});
			} },
			{ u"open_style.png"_q, [=](auto controller) {
				if (!OpenStyleFile(controller, folder + u"/test.nexstyle"_q)) {
					LOG(("Nexgram: no test.nexstyle for UI shots."));
				}
			} },
		};
		for (auto i = 0; i != int(shots.size()); ++i) {
			const auto shot = shots[i];
			base::call_delayed(kStep * (2 * i + 1), [=] {
				if (const auto controller = Controller()) {
					shot.show(controller);
				}
			});
			base::call_delayed(kStep * (2 * i + 2), [=] {
				SaveBox(folder + '/' + shot.name);
				if (const auto controller = Controller()) {
					controller->hideLayer(anim::type::instant);
				}
			});
		}
	});
}

} // namespace Nexgram

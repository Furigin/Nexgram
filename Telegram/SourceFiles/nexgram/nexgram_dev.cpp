// Nexgram: отладка. См. nexgram_dev.h.
#include "nexgram/nexgram_dev.h"

#include "base/call_delayed.h"
#include "core/application.h"
#include "data/data_user.h"
#include "ayu/ui/settings/settings_general.h"
#include "ayu/ui/settings/settings_main.h"
#include "discord/discord_account_box.h"
#include "main/main_session.h"
#include "nexgram/nexgram_profile_ui.h"
#include "nexgram/nexgram_profiles.h"
#include "nexgram/nexgram_settings.h"
#include "nexgram/nexgram_web_apps.h"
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
		}
	}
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

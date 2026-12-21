// Nexgram: раздел «Nexgram» в настройках.
//
// Сверху — карточка-превью твоего профиля (обложка, аватарка, имя,
// «слушает»), ниже — аккаунты, оформление, внешний вид, плагины
// и обновления. Всё, что раньше было отдельными кнопками.
#pragma once

#include "settings/settings_common.h"
#include "settings/settings_common_session.h"

namespace Window {
class SessionController;
} // namespace Window

namespace Settings {

class NexgramSettings : public Section<NexgramSettings> {
public:
	NexgramSettings(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

[[nodiscard]] Type NexgramSettingsId();

} // namespace Settings

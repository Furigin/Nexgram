// Nexgram: вход в Discord из настроек (QR-код или токен).
#pragma once

namespace Ui {
class GenericBox;
} // namespace Ui

namespace Discord {

// Подпись кнопки «Discord» в настройках: имя аккаунта или «не выполнен вход».
[[nodiscard]] rpl::producer<QString> AccountLabel();

// Выбор: официальный Discord в окне (без риска) или чаты в списке Telegram.
void ChoiceBox(not_null<Ui::GenericBox*> box);

// Окно аккаунта Discord: состояние, QR-код для входа, вход по токену, выход.
void AccountBox(not_null<Ui::GenericBox*> box);

} // namespace Discord

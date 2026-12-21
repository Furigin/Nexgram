// Nexgram: проверка обновлений через релизы GitHub.
//
// Берёт последний релиз из github.com/Furigin/Nexgram, сравнивает версию
// с Version() и предлагает скачать установщик. Установщик качается только
// с GitHub, а если в описании релиза есть «SHA256: …» — проверяется хэш.
#pragma once

namespace Window {
class SessionController;
} // namespace Window

namespace Nexgram {

// Проверить сейчас. manual = true — показать результат даже если
// обновлений нет. status — короткий текст для кнопки в настройках.
void CheckForUpdates(
	not_null<Window::SessionController*> controller,
	bool manual,
	Fn<void(QString)> status = nullptr);

// Автопроверка: через 30 секунд после запуска, не чаще раза в 6 часов.
[[nodiscard]] bool AutoUpdateEnabled();
void SetAutoUpdateEnabled(bool enabled);
void ScheduleAutoCheck();

} // namespace Nexgram

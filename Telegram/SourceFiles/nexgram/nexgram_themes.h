// Nexgram: тема всего приложения из готового стиля.
//
// Основа — «тонированная» тема Telegram (тёмная или светлая): она умеет
// перекрашивать весь интерфейс под один цвет и следит за читаемостью.
// Мы добавляем цвет стиля и его рисунок как общий фон чатов.
//
// Прежние тема и фон не перезаписываются: их файлы откладываются, и кнопка
// «Вернуть прежнюю» ставит их обратно. Всё локально, на серверы Telegram
// ничего не уходит.
#pragma once

class UserData;

namespace style {
class palette;
} // namespace style

namespace Ui {
class GenericBox;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Nexgram {

struct Preset;

struct AppTheme {
	QColor accent;
	QImage background; // уже подготовленный фон чатов
	bool light = false;
};

[[nodiscard]] AppTheme ThemeFromPreset(const Preset &preset, bool light);
[[nodiscard]] AppTheme ThemeFromCover(const QImage &cover, bool light);

[[nodiscard]] bool ApplyAppTheme(const AppTheme &theme);
[[nodiscard]] bool CanRestoreAppTheme();
void RestoreAppTheme();

// Палитра темы без применения — для проверки читаемости.
[[nodiscard]] std::unique_ptr<style::palette> AppThemePalette(
	const AppTheme &theme);

// Плитка «Удиви меня»: случайная тема в один клик.
void ApplyRandomAppTheme(not_null<Window::SessionController*> controller);

void ThemesBox(
	not_null<Ui::GenericBox*> box,
	not_null<Window::SessionController*> controller);

} // namespace Nexgram

// Nexgram: интерфейс кастомизации профилей.
//   * блок в профиле пользователя: HTML-карточка + кнопка «Оформление»;
//   * окно оформления (своего профиля или любого пользователя, локально);
//   * окно синхронизации оформлений через сервер Nexgram.
#pragma once

class UserData;

namespace Ui {
class GenericBox;
class VerticalBlocks;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Nexgram {

struct Preset;
struct ProfileStyle;

// Добавить в профиль пользователя карточку и кнопку «Оформление (Nexgram)».
void AddProfileBlock(
	Ui::VerticalBlocks &blocks,
	not_null<Window::SessionController*> controller,
	not_null<UserData*> user);

// Окно оформления. Для себя — твоё оформление (публикуется на сервер),
// для других — локальное (видишь только ты).
void StyleBox(
	not_null<Ui::GenericBox*> box,
	not_null<Window::SessionController*> controller,
	not_null<UserData*> user);

// Готовый стиль как оформление (имя и аватарка остаются от base).
[[nodiscard]] ProfileStyle StyleFromPreset(
	const Preset &preset,
	ProfileStyle base);

// Общие кирпичики окон Nexgram: сетка готовых стилей и строка-кнопка.
void AddPresetGrid(not_null<Ui::GenericBox*> box, Fn<void(int)> chosen);
void AddBoxButton(
	not_null<Ui::GenericBox*> box,
	const QString &text,
	Fn<void()> callback);

// Ночной стиль по расписанию. changed — после сохранения.
void NightBox(
	not_null<Ui::GenericBox*> box,
	not_null<UserData*> user,
	Fn<void()> changed);

// Открыть файл .nexstyle (например, из чата): превью и «Поставить себе».
// false — это не стиль Nexgram.
[[nodiscard]] bool OpenStyleFile(
	not_null<Window::SessionController*> controller,
	const QString &path);

// Подключена ли синхронизация (видят ли оформление друзья).
[[nodiscard]] rpl::producer<bool> SyncConnectedValue();

// Окно синхронизации: адрес сервера, подтверждение через бота.
void SyncBox(not_null<Ui::GenericBox*> box);

// Окно плагинов на Python: список, ошибки, перезагрузка, папка.
void PluginsBox(not_null<Ui::GenericBox*> box);

} // namespace Nexgram

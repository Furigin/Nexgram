// Nexgram: кастомизация профилей.
//
// Оформление (ProfileStyle) накладывается поверх данных пользователя
// Telegram ТОЛЬКО локально: имя, символы после имени, эмодзи-статус, цвета,
// узоры, значок Premium, «О себе», аватарка, HTML-карточка. На серверы
// Telegram ничего не уходит.
//
// Откуда берётся оформление (по приоритету):
//   1. local  — ты сам оформил этого пользователя (видишь только ты);
//   2. synced — пользователь Nexgram опубликовал оформление для себя
//               (сервер синхронизации, видят все с Nexgram);
//   3. own    — твоё собственное оформление (для твоего профиля,
//               его же публикуешь на сервер).
// Хранится в tdata/nexgram/profiles.json.
#pragma once

#include <QtCore/QJsonObject>

class UserData;

namespace Main {
class Session;
} // namespace Main

namespace Nexgram {

struct ProfileStyle {
	QString name;          // своё имя (пусто — оригинальное)
	QString suffix;        // символы после имени: «⚡ ★»
	QString about;         // своё «О себе»
	QString cardHtml;      // HTML-карточка (без скриптов, см. profile_card)
	DocumentId emojiStatus = 0;
	DocumentId backgroundEmoji = 0;        // узор в цвете имени
	DocumentId profileBackgroundEmoji = 0; // узор фона профиля
	int color = -1;                        // цвет имени (0..20), -1 — не менять
	int profileColor = -1;                 // цвет профиля (0..15)
	bool premium = false;                  // значок Premium
	QByteArray avatar;                     // PNG, до ~200 КБ

	[[nodiscard]] bool empty() const;
	[[nodiscard]] QJsonObject toJson() const;
	[[nodiscard]] static ProfileStyle FromJson(const QJsonObject &json);
};

class Profiles final {
public:
	explicit Profiles(not_null<Main::Session*> session);
	~Profiles();

	[[nodiscard]] static Profiles *Find(not_null<Main::Session*> session);

	// Итоговое оформление пользователя (с учётом приоритета).
	[[nodiscard]] std::optional<ProfileStyle> style(UserId id) const;

	[[nodiscard]] ProfileStyle local(UserId id) const;
	void setLocal(UserId id, ProfileStyle style);

	[[nodiscard]] ProfileStyle own() const;
	void setOwn(ProfileStyle style); // + публикация на сервер

	void setSynced(UserId id, ProfileStyle style);

	// Что-то поменялось у пользователя (для обновления карточек).
	[[nodiscard]] rpl::producer<UserId> updated() const;

	// Запросить с сервера оформление этих пользователей (если включена
	// синхронизация). Повторно не чаще раза в 10 минут на пользователя.
	void requestSynced(const std::vector<UserId> &ids);

private:
	struct Original;

	void load();
	void save() const;
	void applyAll();
	void apply(not_null<UserData*> user);
	void handleBackend(const QJsonObject &message);

	const not_null<Main::Session*> _session;
	base::flat_map<UserId, ProfileStyle> _local;
	base::flat_map<UserId, ProfileStyle> _synced;
	ProfileStyle _own;
	base::flat_map<UserId, std::unique_ptr<Original>> _originals;
	base::flat_map<UserId, crl::time> _requested;
	rpl::event_stream<UserId> _updated;
	rpl::lifetime _lifetime;

};

// Подписаться на сессии (вызывается из Discord::Start()).
void AttachToSessions();

} // namespace Nexgram

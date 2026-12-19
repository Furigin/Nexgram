// Discord-чаты в AyuGram (форк).
//
// Чаты Discord внутри сессии Telegram: фейковые собеседники, их история,
// входящие сообщения с уведомлениями, отправка текста и отметка о прочтении.
//
// Сообщения Discord — обычные (не «локальные») сообщения Telegram, поэтому
// непрочитанные, уведомления и список чатов работают штатно. ID сообщений
// выдаёт бэкенд (время в мс + счётчик, 51 бит, < ServerMaxMsgId).
#pragma once

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>

class History;
class HistoryItem;
class PhotoData;
class PeerData;
class UserData;

namespace Api {
struct MessageToSend;
struct SendAction;
} // namespace Api

namespace Ui {
struct PreparedList;
} // namespace Ui

namespace Main {
class Session;
} // namespace Main

namespace Discord {

class Chats final {
public:
	explicit Chats(not_null<Main::Session*> session);

	// Перехват отправки текста (из ApiWrap::sendMessage).
	void sendText(not_null<History*> history, const QString &text);

	// Перехват отправки файлов (из ApiWrap::sendFiles).
	void sendFiles(not_null<History*> history, const Ui::PreparedList &list);

	// Перехват отметки о прочтении (из Data::Histories::readInboxTill).
	void readTill(not_null<History*> history, MsgId tillId);

private:
	struct PendingSend {
		int n = 0;
		QString text;
	};

	void handle(const QJsonObject &message);
	void applyChats(const QJsonArray &chats);
	void applyHistory(int n, const QJsonArray &messages);
	void applyNewMessage(int n, const QJsonObject &message);
	void applySent(const QJsonObject &message);
	void applyTyping(int n);
	void ensureFilter();

	void requestHistory(int n);
	[[nodiscard]] not_null<UserData*> ensureUser(int n, const QString &name);
	void applyAvatar(not_null<UserData*> user, const QString &path);
	void applyChatInfo(int n, const QJsonObject &chat);
	[[nodiscard]] PhotoData *makePhoto(const QString &path, TimeId date);
	[[nodiscard]] HistoryItem *makeItem(
		not_null<History*> history,
		const QJsonObject &message);

	const not_null<Main::Session*> _session;
	base::flat_map<int, bool> _isGroup;          // n -> групповое ЛС
	base::flat_set<int> _historyLoaded;          // история уже в AyuGram
	base::flat_set<int> _historyRequested;       // запросили, ждём ответа
	base::flat_map<QString, PendingSend> _pending; // nonce -> отправка
	rpl::lifetime _lifetime;

};

// Это Discord-собеседник? (фейковый UserId из нашего диапазона)
[[nodiscard]] bool IsDiscordPeer(not_null<const PeerData*> peer);

// Крючки для кода Telegram. Возвращают true, если сообщение/чат
// относится к Discord и уже обработано (дальше идти не нужно).
[[nodiscard]] bool HandleSendMessage(const Api::MessageToSend &message);
[[nodiscard]] bool HandleReadInbox(not_null<History*> history, MsgId tillId);
[[nodiscard]] bool HandleSendFiles(
	const Ui::PreparedList &list,
	const Api::SendAction &action);

// Подписаться на сессии (вызывается из Discord::Start()).
void AttachToSessions();

} // namespace Discord

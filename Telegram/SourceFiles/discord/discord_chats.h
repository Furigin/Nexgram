// Discord-чаты в AyuGram (форк).
//
// Чаты Discord внутри сессии Telegram: фейковые собеседники, их история,
// входящие сообщения с уведомлениями, отправка текста и отметка о прочтении.
//
// Сообщения Discord — обычные (не «локальные») сообщения Telegram, поэтому
// непрочитанные, уведомления и список чатов работают штатно. ID сообщений
// выдаёт бэкенд (время в мс + счётчик, 51 бит, < ServerMaxMsgId).
#pragma once

#include "data/data_types.h" // VoiceWaveform

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>

class History;
class HistoryItem;
class PhotoData;
class DocumentData;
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
	void sendText(
		not_null<History*> history,
		const QString &text,
		MsgId replyTo);

	// Перехват отправки файлов (из ApiWrap::sendFiles).
	void sendFiles(
		not_null<History*> history,
		const Ui::PreparedList &list,
		MsgId replyTo);

	// Перехват отправки стикера / гифки (из Api::SendExistingDocument).
	void sendDocument(
		not_null<History*> history,
		not_null<DocumentData*> document,
		MsgId replyTo);

	// Перехват отправки голосового (из ApiWrap::sendVoiceMessage).
	void sendVoice(
		not_null<History*> history,
		const QByteArray &data,
		const VoiceWaveform &waveform,
		crl::time duration,
		bool video,
		MsgId replyTo);

	// Догрузка старой истории при прокрутке вверх (из HistoryWidget).
	void loadOlder(not_null<History*> history);

	// Переход к сообщению, которого нет в загруженной части (из HistoryWidget):
	// грузим кусок истории вокруг него. Без msgId — заново последние сообщения.
	void loadAround(not_null<History*> history, MsgId msgId);
	// Прокрутка вниз после перехода к старому сообщению.
	void loadNewer(not_null<History*> history);

	// Поиск по локальной базе бэкенда (в чате или по всем Discord-чатам).
	using SearchDone = Fn<void(std::vector<not_null<HistoryItem*>>)>;
	void search(const QString &query, PeerData *inPeer, SearchDone done);

	// Профиль собеседника (из ApiWrap::requestFullPeer).
	void requestProfile(not_null<UserData*> user);

	// Перехват «печатает…» (из Api::SendProgressManager).
	void sendTyping(not_null<History*> history);

	// Перехват редактирования своего сообщения (из Api::EditMessage).
	void editMessage(not_null<HistoryItem*> item, const QString &text);

	// Перехват реакций (из Data::Reactions::send): весь мой набор реакций.
	void sendReactions(not_null<HistoryItem*> item);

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
	void applySlice(int n, const QJsonObject &message);
	void applyNewer(int n, const QJsonObject &message);
	void applySearch(const QJsonObject &message);
	[[nodiscard]] HistoryItem *itemFor(
		not_null<History*> history,
		const QJsonObject &message);
	void applySent(const QJsonObject &message);
	void applyTyping(int n);
	void applyPresence(const QJsonObject &message);
	void applyEdited(int n, const QJsonObject &message);
	void applyDeleted(int n, MsgId id);
	void applyReactions(not_null<HistoryItem*> item, const QJsonArray &list);
	void sendToBackend(
		not_null<History*> history,
		const QString &text,
		const QJsonArray &files,
		MsgId replyTo,
		const QJsonObject &voice = QJsonObject());
	[[nodiscard]] QString tempUploadPath(const QString &name) const;
	void ensureFilter();

	void requestHistory(int n);
	[[nodiscard]] not_null<UserData*> ensureUser(int n, const QString &name);
	void applyAvatar(not_null<UserData*> user, const QString &path);
	void applyChatInfo(int n, const QJsonObject &chat);
	void applyProfile(const QJsonObject &profile);
	[[nodiscard]] PhotoData *makePhoto(const QString &path, TimeId date);
	[[nodiscard]] DocumentData *makeDocument(
		const QJsonObject &attachment,
		TimeId date);
	[[nodiscard]] HistoryItem *makeItem(
		not_null<History*> history,
		const QJsonObject &message);

	const not_null<Main::Session*> _session;
	base::flat_map<int, bool> _isGroup;          // n -> групповое ЛС
	base::flat_set<int> _historyLoaded;          // история уже в AyuGram
	base::flat_set<int> _historyRequested;       // запросили, ждём ответа
	base::flat_set<int> _olderRequested;         // ждём старые сообщения
	base::flat_set<int> _newerRequested;         // ждём новые (после перехода)
	base::flat_map<int, MsgId> _sliceRequested;  // ждём кусок (переход/перезагрузка)
	base::flat_map<QString, SearchDone> _searches; // "запрос|n" -> колбэк
	base::flat_map<QString, PendingSend> _pending; // nonce -> отправка
	base::flat_map<int, MsgId> _readSent;          // n -> до чего отметили прочтение
	base::flat_map<int, crl::time> _profileRequested; // n -> когда запросили профиль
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
[[nodiscard]] bool HandleSendDocument(
	const Api::MessageToSend &message,
	not_null<DocumentData*> document);
[[nodiscard]] bool HandleSendTyping(not_null<History*> history);
[[nodiscard]] bool HandleSendVoice(
	const QByteArray &data,
	const VoiceWaveform &waveform,
	crl::time duration,
	bool video,
	const Api::SendAction &action);
[[nodiscard]] bool HandleLoadOlder(not_null<History*> history);
[[nodiscard]] bool HandleRequestFullPeer(not_null<PeerData*> peer);
[[nodiscard]] bool HandleFirstLoad(not_null<History*> history, MsgId showAt);
[[nodiscard]] bool HandleLoadNewer(not_null<History*> history);

// Поиск по Discord из списка чатов. inPeer — Discord-чат (поиск в нём)
// или nullptr (общий поиск). done вызывается позже, на главном потоке.
void SearchDiscord(
	not_null<Main::Session*> session,
	const QString &query,
	PeerData *inPeer,
	Fn<void(std::vector<not_null<HistoryItem*>>)> done);
[[nodiscard]] bool HasDiscordChats(not_null<Main::Session*> session);
[[nodiscard]] bool HandleEditMessage(
	not_null<HistoryItem*> item,
	const QString &text);
[[nodiscard]] bool HandleSendReactions(not_null<HistoryItem*> item);

// Подписаться на сессии (вызывается из Discord::Start()).
void AttachToSessions();

} // namespace Discord

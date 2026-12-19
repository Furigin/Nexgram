// Discord-чаты в AyuGram (форк). См. discord_chats.h.
#include "discord/discord_chats.h"

#include "discord/discord_backend.h"
#include "discord/discord_guard.h"
#include "api/api_common.h"
#include "base/random.h"
#include "core/application.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "ui/text/text_entity.h"
#include "window/notifications_manager.h"

namespace Discord {
namespace {

// Сколько чатов подгружать сразу после запуска (остальные появятся,
// когда в них придёт новое сообщение). Каждый чат — запрос к Discord,
// поэтому много сразу не берём.
constexpr auto kPreloadChats = 15;
constexpr auto kHistoryLimit = 40;

// Объект Chats на каждую сессию Telegram.
base::flat_map<not_null<Main::Session*>, std::unique_ptr<Chats>> All;
rpl::lifetime AttachLifetime;

[[nodiscard]] Chats *Find(not_null<Main::Session*> session) {
	const auto i = All.find(session);
	return (i != end(All)) ? i->second.get() : nullptr;
}

[[nodiscard]] int ChannelNumber(not_null<const PeerData*> peer) {
	return int(peerToUser(peer->id).bare - kFakeUserBase);
}

[[nodiscard]] MsgId ReadMsgId(const QJsonValue &value) {
	// 51-битные ID: в JSON это число, в Qt 6 читаем без потери точности.
	return MsgId(value.toInteger());
}

} // namespace

bool IsDiscordPeer(not_null<const PeerData*> peer) {
	return peer->isUser() && IsFakeUserId(peerToUser(peer->id).bare);
}

Chats::Chats(not_null<Main::Session*> session) : _session(session) {
	auto &backend = Backend::Instance();
	backend.messages(
	) | rpl::on_next([=](const QJsonObject &message) {
		handle(message);
	}, _lifetime);

	// Список чатов мог прийти до входа в аккаунт — применяем сохранённый.
	if (const auto chats = backend.lastChats()) {
		handle(*chats);
	}
}

void Chats::handle(const QJsonObject &message) {
	const auto type = message.value(u"type"_q).toString();
	if (type == u"chats"_q) {
		applyChats(message.value(u"chats"_q).toArray());
	} else if (type == u"history"_q) {
		applyHistory(
			message.value(u"n"_q).toInt(),
			message.value(u"messages"_q).toArray());
	} else if (type == u"message"_q) {
		const auto chat = message.value(u"chat"_q).toObject();
		if (!chat.isEmpty()) {
			const auto n = message.value(u"n"_q).toInt();
			_isGroup[n] = chat.value(u"is_group"_q).toBool();
			ensureUser(n, chat.value(u"name"_q).toString());
		}
		applyNewMessage(
			message.value(u"n"_q).toInt(),
			message.value(u"msg"_q).toObject());
	} else if (type == u"sent"_q) {
		applySent(message);
	}
}

not_null<UserData*> Chats::ensureUser(int n, const QString &name) {
	const auto user = _session->data().user(UserId(FakeUserId(n)));
	// Магический access_hash: по нему предохранитель узнаёт собеседника
	// в любых запросах и не пускает их на серверы Telegram.
	user->setAccessHash(kMagicAccessHash);
	if (!name.isEmpty()) {
		user->setName(name, QString(), QString(), QString());
	}
	if (!user->isLoaded()) {
		// Иначе Telegram попытается загрузить пользователя с сервера.
		user->setLoadedStatus(PeerData::LoadedStatus::Normal);
	}
	return user;
}

void Chats::applyChats(const QJsonArray &chats) {
	auto preloaded = 0;
	for (const auto &value : chats) {
		const auto chat = value.toObject();
		const auto n = chat.value(u"n"_q).toInt();
		if (n <= 0) {
			continue;
		}
		_isGroup[n] = chat.value(u"is_group"_q).toBool();
		ensureUser(n, chat.value(u"name"_q).toString());
		if (preloaded++ < kPreloadChats) {
			requestHistory(n);
		}
	}
	LOG(("Discord: %1 chats, preloading %2."
		).arg(chats.size()
		).arg(std::min(int(chats.size()), kPreloadChats)));
}

void Chats::requestHistory(int n) {
	if (_historyLoaded.contains(n) || _historyRequested.contains(n)) {
		return;
	}
	_historyRequested.emplace(n);
	Backend::Instance().send(QJsonObject{
		{ u"type"_q, u"history"_q },
		{ u"n"_q, n },
		{ u"limit"_q, kHistoryLimit },
	});
}

HistoryItem *Chats::makeItem(
		not_null<History*> history,
		const QJsonObject &message) {
	const auto id = ReadMsgId(message.value(u"id"_q));
	if (!id || id >= ServerMaxMsgId) {
		LOG(("Discord: bad message id %1.").arg(id.bare));
		return nullptr;
	} else if (_session->data().message(history->peer, id)) {
		return nullptr; // уже есть
	}
	const auto out = message.value(u"out"_q).toBool();
	auto text = message.value(u"text"_q).toString();

	// В групповых ЛС все сообщения «от» одного фейкового собеседника,
	// поэтому подписываем автора в тексте.
	const auto n = ChannelNumber(history->peer);
	const auto group = _isGroup.find(n);
	if (!out && group != end(_isGroup) && group->second) {
		text = message.value(u"author_name"_q).toString() + u": "_q + text;
	}
	// Вложения пока показываем ссылкой на файл в кэше бэкенда.
	for (const auto &value : message.value(u"attachments"_q).toArray()) {
		const auto attachment = value.toObject();
		const auto path = attachment.value(u"path"_q).toString();
		const auto url = attachment.value(u"url"_q).toString();
		const auto link = !path.isEmpty()
			? (u"file:///"_q + QString(path).replace('\\', '/'))
			: url;
		text += u"\n\U0001F4CE "_q
			+ attachment.value(u"name"_q).toString()
			+ (link.isEmpty() ? QString() : (u" — "_q + link));
	}
	if (text.trimmed().isEmpty()) {
		text = u"[пустое сообщение]"_q;
	}
	auto textWithEntities = TextWithEntities{ text };
	TextUtilities::ParseEntities(textWithEntities, TextParseLinks);

	auto flags = MessageFlags();
	if (out) {
		// HasFromId: автор — мы, а не собеседник (так устроен HistoryItem).
		flags |= MessageFlag::Outgoing | MessageFlag::HasFromId;
	}
	return history->makeMessage(
		HistoryItemCommonFields{
			.id = id,
			.flags = flags,
			.from = out ? _session->userPeerId() : history->peer->id,
			.date = TimeId(message.value(u"date"_q).toInteger()),
		},
		textWithEntities,
		MTP_messageMediaEmpty());
}

void Chats::applyHistory(int n, const QJsonArray &messages) {
	_historyRequested.remove(n);
	const auto user = ensureUser(n, QString());
	const auto history = _session->data().history(user);

	if (_historyLoaded.contains(n)) {
		// История уже есть — это догрузка, добавляем как новые.
		for (const auto &value : messages) {
			applyNewMessage(n, value.toObject());
		}
		return;
	}

	auto items = std::vector<not_null<HistoryItem*>>();
	items.reserve(messages.size());
	for (const auto &value : messages) {
		if (const auto item = makeItem(history, value.toObject())) {
			items.push_back(item);
		}
	}
	if (items.empty()) {
		return;
	}
	_historyLoaded.emplace(n);

	// Историю целиком отдаём Telegram как «загруженную с сервера»:
	// сверху и снизу больше нечего догружать — значит, никаких запросов.
	history->_loadedAtTop = true;
	history->_loadedAtBottom = true;
	history->clearFolder(); // основной список чатов
	history->addCreatedOlderSlice(items);
	const auto last = items.back();
	history->setLastMessage(last);
	// Всё загруженное считаем прочитанным: непрочитанные — только новые.
	history->setInboxReadTill(last->id);
	history->setOutboxReadTill(last->id);
	history->setUnreadCount(0);
	history->updateChatListExistence();
	history->updateChatListEntry();
	LOG(("Discord: history %1 loaded, %2 messages.").arg(n).arg(items.size()));
}

void Chats::applyNewMessage(int n, const QJsonObject &message) {
	if (!_historyLoaded.contains(n)) {
		// Чата ещё нет в AyuGram — загружаем историю (новое сообщение в ней будет).
		requestHistory(n);
		return;
	}
	const auto history = _session->data().history(
		peerFromUser(UserId(FakeUserId(n))));
	if (const auto item = makeItem(history, message)) {
		// unread = true: уведомление, счётчик непрочитанных, подъём чата вверх.
		history->addNewItem(item, true);
	}
}

void Chats::applySent(const QJsonObject &message) {
	const auto nonce = message.value(u"nonce"_q).toString();
	const auto i = _pending.find(nonce);
	if (i == end(_pending)) {
		return;
	}
	const auto pending = i->second;
	_pending.erase(i);
	if (message.contains(u"error"_q)) {
		LOG(("Discord: send failed: %1"
			).arg(message.value(u"error"_q).toString()));
		return;
	}
	applyNewMessage(pending.n, QJsonObject{
		{ u"id"_q, message.value(u"id"_q) },
		{ u"out"_q, true },
		{ u"text"_q, pending.text },
		{ u"date"_q, message.value(u"date"_q) },
	});
}

void Chats::sendText(not_null<History*> history, const QString &text) {
	if (text.trimmed().isEmpty()) {
		return;
	}
	const auto n = ChannelNumber(history->peer);
	const auto nonce = QString::number(base::RandomValue<uint64>());
	_pending[nonce] = PendingSend{ .n = n, .text = text };
	Backend::Instance().send(QJsonObject{
		{ u"type"_q, u"send"_q },
		{ u"n"_q, n },
		{ u"text"_q, text },
		{ u"nonce"_q, nonce },
	});
}

void Chats::readTill(not_null<History*> history, MsgId tillId) {
	Core::App().notifications().clearIncomingFromHistory(history);
	if (!tillId || !IsServerMsgId(tillId)) {
		return;
	}
	history->setInboxReadTill(tillId);
	history->setUnreadCount(history->countStillUnreadLocal(tillId).value_or(0));
	history->updateChatListEntry();
	Backend::Instance().send(QJsonObject{
		{ u"type"_q, u"read"_q },
		{ u"n"_q, ChannelNumber(history->peer) },
		{ u"up_to_id"_q, tillId.bare },
	});
}

bool HandleSendMessage(const Api::MessageToSend &message) {
	const auto history = message.action.history;
	if (!IsDiscordPeer(history->peer)) {
		return false;
	}
	if (const auto chats = Find(&history->session())) {
		chats->sendText(history, message.textWithTags.text);
	}
	return true;
}

bool HandleReadInbox(not_null<History*> history, MsgId tillId) {
	if (!IsDiscordPeer(history->peer)) {
		return false;
	}
	if (const auto chats = Find(&history->session())) {
		chats->readTill(history, tillId);
	}
	return true;
}

void AttachToSessions() {
	Core::App().domain().activeValue(
	) | rpl::map([](Main::Account *account) {
		return account
			? account->sessionValue()
			: rpl::single<Main::Session*>(nullptr);
	}) | rpl::flatten_latest(
	) | rpl::on_next([](Main::Session *session) {
		if (!session || Find(session)) {
			return;
		}
		LOG(("Discord: attaching to session."));
		All.emplace(session, std::make_unique<Chats>(session));
		session->lifetime().add([=] {
			All.remove(session);
		});
	}, AttachLifetime);
}

} // namespace Discord

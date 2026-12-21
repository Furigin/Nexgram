// Discord-чаты в AyuGram (форк). См. discord_chats.h.
#include "discord/discord_chats.h"

#include "discord/discord_backend.h"
#include "discord/discord_emoji.h"
#include "discord/discord_guard.h"
#include "api/api_common.h"
#include "base/random.h"
#include "base/unixtime.h"
#include "core/application.h"
#include "core/file_location.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"
#include "data/data_session.h"
#include "data/data_changes.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_message_reactions.h"
#include "data/data_chat_filters.h"
#include "data/data_send_action.h"
#include "data/data_photo.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "nexgram/nexgram_profiles.h"
#include "settings.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/image/image_location.h"
#include "ui/image/image_location_factory.h"
#include "ui/text/text_entity.h"
#include "window/notifications_manager.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtGui/QImage>

namespace Discord {
namespace {

// Сколько чатов подгружать сразу после запуска (остальные появятся,
// когда в них придёт новое сообщение). Каждый чат — запрос к Discord,
// поэтому много сразу не берём.
constexpr auto kPreloadChats = 50; // бэкенд отдаёт их по одному с паузой
constexpr auto kHistoryLimit = 40;

// Локальная папка (вкладка) «Discord». ID вне диапазона серверных папок
// Telegram (2..255), поэтому с ними не пересекается. На сервер не уходит.
constexpr auto kFilterId = FilterId(0x0D15);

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

// Кастомные эмодзи Discord: бэкенд присылает, где в тексте ":name:" и id
// картинки. shift — на сколько сдвинут текст (подпись автора в групповом ЛС).
void AddDiscordEmoji(
		TextWithEntities &text,
		const QJsonArray &emoji,
		int shift) {
	auto added = false;
	for (const auto &value : emoji) {
		const auto e = value.toObject();
		const auto offset = e.value(u"offset"_q).toInt() + shift;
		const auto length = e.value(u"length"_q).toInt();
		const auto id = e.value(u"emoji_id"_q).toString();
		if (id.isEmpty()
			|| offset < 0
			|| length <= 0
			|| offset + length > text.text.size()) {
			continue;
		}
		text.entities.push_back(EntityInText(
			EntityType::CustomEmoji,
			offset,
			length,
			EmojiData(id)));
		added = true;
	}
	if (added) {
		std::stable_sort(
			text.entities.begin(),
			text.entities.end(),
			[](const EntityInText &a, const EntityInText &b) {
				return a.offset() < b.offset();
			});
	}
}

// На какое сообщение этого же Discord-чата отвечаем (0 — ни на какое).
[[nodiscard]] MsgId ReplyToIn(
		not_null<History*> history,
		const Api::SendAction &action) {
	const auto &id = action.replyTo.messageId;
	return (id && id.peer == history->peer->id) ? id.msg : MsgId(0);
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

	// Синхронизация папок с сервером убирает «чужие» папки — возвращаем свою.
	_session->data().chatsFilters().changed(
	) | rpl::on_next([=] {
		ensureFilter();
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
		const auto n = message.value(u"n"_q).toInt();
		if (message.contains(u"after_id"_q)) {
			applyNewer(n, message);
		} else if (_sliceRequested.contains(n)) {
			applySlice(n, message);
		} else {
			applyHistory(n, message.value(u"messages"_q).toArray());
		}
	} else if (type == u"search_results"_q) {
		applySearch(message);
	} else if (type == u"message"_q) {
		const auto chat = message.value(u"chat"_q).toObject();
		if (!chat.isEmpty()) {
			applyChatInfo(message.value(u"n"_q).toInt(), chat);
		}
		applyNewMessage(
			message.value(u"n"_q).toInt(),
			message.value(u"msg"_q).toObject());
	} else if (type == u"sent"_q) {
		applySent(message);
	} else if (type == u"typing"_q) {
		applyTyping(message.value(u"n"_q).toInt());
	} else if (type == u"presence"_q) {
		applyPresence(message);
	} else if (type == u"edited"_q) {
		applyEdited(
			message.value(u"n"_q).toInt(),
			message.value(u"msg"_q).toObject());
	} else if (type == u"profile"_q) {
		applyProfile(message);
	} else if (type == u"reactions"_q) {
		const auto peer = peerFromUser(
			UserId(FakeUserId(message.value(u"n"_q).toInt())));
		const auto id = ReadMsgId(message.value(u"id"_q));
		if (const auto item = _session->data().message(peer, id)) {
			applyReactions(item, message.value(u"reactions"_q).toArray());
		}
	} else if (type == u"deleted"_q) {
		applyDeleted(
			message.value(u"n"_q).toInt(),
			ReadMsgId(message.value(u"id"_q)));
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

void Chats::applyChatInfo(int n, const QJsonObject &chat) {
	_isGroup[n] = chat.value(u"is_group"_q).toBool();
	const auto user = ensureUser(n, chat.value(u"name"_q).toString());
	applyAvatar(user, chat.value(u"avatar_path"_q).toString());
}

void Chats::applyAvatar(not_null<UserData*> user, const QString &path) {
	if (path.isEmpty()) {
		return;
	}
	// ID «фото» — от пути к файлу: в имени файла бэкенд хранит ключ аватарки
	// Discord, поэтому новая аватарка = новый путь = новый ID. Старую не трогаем.
	const auto photoId = PhotoId(qHash(path, 0x0D15C0D) | 1ULL);
	if (user->userpicPhotoId() == photoId) {
		return;
	}
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		LOG(("Discord: can't read avatar %1").arg(path));
		return;
	}
	const auto bytes = file.readAll();
	const auto image = QImage::fromData(bytes);
	if (image.isNull()) {
		LOG(("Discord: bad avatar image %1").arg(path));
		return;
	}
	// Как UpdatePhotoLocally в настройках: картинка прямо в памяти,
	// ничего не загружается с серверов Telegram.
	user->setUserpic(
		photoId,
		ImageLocation(
			{ .data = InMemoryLocation{ .bytes = bytes } },
			image.width(),
			image.height()),
		false);
	_session->changes().peerUpdated(user, Data::PeerUpdate::Flag::Photo);
}

void Chats::requestProfile(not_null<UserData*> user) {
	// Не чаще раза в 10 минут на собеседника (бэкенд ещё и кэширует на час).
	const auto n = ChannelNumber(user);
	const auto now = crl::now();
	const auto i = _profileRequested.find(n);
	if (i != end(_profileRequested) && now - i->second < 10 * 60 * 1000) {
		return;
	}
	_profileRequested[n] = now;
	Backend::Instance().send(QJsonObject{
		{ u"type"_q, u"profile"_q },
		{ u"n"_q, n },
	});
}

void Chats::applyProfile(const QJsonObject &profile) {
	const auto n = profile.value(u"n"_q).toInt();
	const auto user = _session->data().user(UserId(FakeUserId(n)));
	// Всё показываем в поле «О себе»: описание, ник Discord, общие серверы.
	// Ник не ставим как username — это ник Telegram, ссылка вела бы не туда.
	auto lines = QStringList();
	const auto bio = profile.value(u"bio"_q).toString().trimmed();
	if (!bio.isEmpty()) {
		lines.push_back(bio);
	}
	const auto username = profile.value(u"username"_q).toString();
	if (!username.isEmpty()) {
		lines.push_back(u"Discord: @"_q + username);
	}
	auto guilds = QStringList();
	for (const auto &guild : profile.value(u"mutual_guilds"_q).toArray()) {
		guilds.push_back(guild.toString());
	}
	if (!guilds.isEmpty()) {
		lines.push_back(u"Общие серверы: "_q + guilds.join(u", "_q));
	}
	if (user->setAbout(lines.join(u"\n\n"_q))) {
		_session->changes().peerUpdated(user, Data::PeerUpdate::Flag::About);
	}
}

void Chats::applyChats(const QJsonArray &chats) {
	auto preloaded = 0;
	for (const auto &value : chats) {
		const auto chat = value.toObject();
		const auto n = chat.value(u"n"_q).toInt();
		if (n <= 0) {
			continue;
		}
		applyChatInfo(n, chat);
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
	auto shift = 0;
	if (!out && group != end(_isGroup) && group->second) {
		const auto prefix = message.value(u"author_name"_q).toString() + u": "_q;
		shift = prefix.size();
		text = prefix + text;
	}
	const auto date = TimeId(message.value(u"date"_q).toInteger());

	// Первое скачанное вложение — настоящим медиа (фото, голосовое, видео,
	// файл), остальные — ссылками. В Telegram у сообщения одно медиа.
	auto photo = (PhotoData*)nullptr;
	auto document = (DocumentData*)nullptr;
	for (const auto &value : message.value(u"attachments"_q).toArray()) {
		const auto attachment = value.toObject();
		const auto path = attachment.value(u"path"_q).toString();
		if (!photo && !document && !path.isEmpty()) {
			const auto kind = attachment.value(u"kind"_q).toString();
			const auto image = (kind == u"image"_q)
				|| (kind.isEmpty()
					&& attachment.value(u"mime"_q).toString().startsWith(
						u"image/"_q));
			if (image) {
				photo = makePhoto(path, date);
			}
			if (!photo) {
				document = makeDocument(attachment, date);
			}
			if (photo || document) {
				continue;
			}
		}
		const auto url = attachment.value(u"url"_q).toString();
		const auto link = !path.isEmpty()
			? (u"file:///"_q + QString(path).replace('\\', '/'))
			: url;
		text += u"\n\U0001F4CE "_q
			+ attachment.value(u"name"_q).toString()
			+ (link.isEmpty() ? QString() : (u" — "_q + link));
	}
	if (text.trimmed().isEmpty() && !photo && !document) {
		text = u"[пустое сообщение]"_q;
	}
	auto textWithEntities = TextWithEntities{ text };
	TextUtilities::ParseEntities(textWithEntities, TextParseLinks);
	AddDiscordEmoji(
		textWithEntities,
		message.value(u"emoji"_q).toArray(),
		shift);

	auto flags = MessageFlags();
	if (out) {
		// HasFromId: автор — мы, а не собеседник (так устроен HistoryItem).
		flags |= MessageFlag::Outgoing | MessageFlag::HasFromId;
	}
	auto fields = HistoryItemCommonFields{
		.id = id,
		.flags = flags,
		.from = out ? _session->userPeerId() : history->peer->id,
		.date = date,
	};
	// Ответ: ссылаемся только на сообщение, которое уже есть в AyuGram.
	// Иначе Telegram пошёл бы искать его на своих серверах.
	const auto replyId = ReadMsgId(message.value(u"reply_to"_q));
	if (replyId && _session->data().message(history->peer, replyId)) {
		// Без HasReplyInfo Telegram не рисует цитату ответа.
		fields.flags |= MessageFlag::HasReplyInfo;
		fields.replyTo = FullReplyTo{
			.messageId = FullMsgId(history->peer->id, replyId),
		};
	}
	const auto item = photo
		? history->makeMessage(
			std::move(fields),
			not_null<PhotoData*>(photo),
			textWithEntities)
		: document
		? history->makeMessage(
			std::move(fields),
			not_null<DocumentData*>(document),
			textWithEntities)
		: history->makeMessage(
			std::move(fields),
			textWithEntities,
			MTP_messageMediaEmpty());
	applyReactions(item, message.value(u"reactions"_q).toArray());
	return item;
}

DocumentData *Chats::makeDocument(
		const QJsonObject &attachment,
		TimeId date) {
	const auto path = attachment.value(u"path"_q).toString();
	const auto info = QFileInfo(path);
	if (!info.exists()) {
		return nullptr;
	}
	const auto name = attachment.value(u"name"_q).toString();
	const auto kind = attachment.value(u"kind"_q).toString();
	auto mime = attachment.value(u"mime"_q).toString();
	auto attributes = QVector<MTPDocumentAttribute>();
	attributes.push_back(MTP_documentAttributeFilename(MTP_string(name)));

	if (kind == u"voice"_q) {
		// Волна Discord: до 256 значений 0..255. В Telegram: ~100 значений 0..31.
		const auto source = attachment.value(u"waveform"_q).toArray();
		auto waveform = VoiceWaveform();
		constexpr auto kSamples = 100;
		if (!source.isEmpty()) {
			waveform.reserve(kSamples);
			for (auto i = 0; i != kSamples; ++i) {
				const auto j = i * source.size() / kSamples;
				waveform.push_back(char(source[j].toInt() * 31 / 255));
			}
		}
		using Flag = MTPDdocumentAttributeAudio::Flag;
		attributes.push_back(MTP_documentAttributeAudio(
			MTP_flags(Flag::f_voice
				| (waveform.isEmpty() ? Flag(0) : Flag::f_waveform)),
			MTP_int(attachment.value(u"duration"_q).toInt()),
			MTPstring(),
			MTPstring(),
			MTP_bytes(documentWaveformEncode5bit(waveform))));
		if (mime.isEmpty()) {
			mime = u"audio/ogg"_q;
		}
	} else if (kind == u"video"_q) {
		// Размеры и длительность неизвестны — Telegram покажет видео
		// и определит их при воспроизведении локального файла.
		attributes.push_back(MTP_documentAttributeVideo(
			MTP_flags(MTPDdocumentAttributeVideo::Flag::f_supports_streaming),
			MTP_double(0.),
			MTP_int(0),
			MTP_int(0),
			MTPint(),
			MTPdouble(),
			MTPstring()));
	}
	// ID из диапазона Discord + магический access_hash: предохранитель
	// не пустит запросы про этот документ на серверы Telegram.
	const auto document = _session->data().document(
		DocumentId(kFakeUserBase | base::RandomValue<uint32>()),
		kMagicAccessHash,
		QByteArray(), // file reference
		date,
		attributes,
		mime.isEmpty() ? u"application/octet-stream"_q : mime,
		InlineImageLocation(),
		ImageWithLocation(),
		ImageWithLocation(),
		false, // premium sticker
		0, // dc
		info.size());
	// Файл уже лежит на диске (скачан бэкендом) — Telegram берёт его отсюда.
	document->setLocation(Core::FileLocation(path));
	return document;
}

PhotoData *Chats::makePhoto(const QString &path, TimeId date) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		LOG(("Discord: can't read image %1").arg(path));
		return nullptr;
	}
	const auto bytes = file.readAll();
	const auto image = QImage::fromData(bytes);
	if (image.isNull()) {
		LOG(("Discord: bad image %1").arg(path));
		return nullptr;
	}
	// Картинка целиком в памяти: превью и полный размер, ничего не грузится
	// с серверов Telegram. ID — из диапазона Discord, access_hash — магический,
	// так что любой запрос про это фото тоже остановит предохранитель.
	const auto scaled = [&](int side) {
		return Images::FromImageInMemory(
			image.scaled(
				side,
				side,
				Qt::KeepAspectRatio,
				Qt::SmoothTransformation),
			"JPG");
	};
	const auto id = PhotoId(kFakeUserBase | base::RandomValue<uint32>());
	return _session->data().photo(
		id,
		kMagicAccessHash,
		QByteArray(), // file reference
		date,
		0, // dc
		false, // has stickers
		QByteArray(), // inline thumbnail
		scaled(90),
		scaled(320),
		Images::FromImageInMemory(image, "JPG", bytes),
		ImageWithLocation(),
		ImageWithLocation(),
		crl::time(0));
}

void Chats::applyHistory(int n, const QJsonArray &messages) {
	_historyRequested.remove(n);
	const auto user = ensureUser(n, QString());
	const auto history = _session->data().history(user);

	if (_olderRequested.remove(n) && _historyLoaded.contains(n)) {
		// Догрузка при прокрутке вверх: добавляем блок сверху.
		auto older = std::vector<not_null<HistoryItem*>>();
		for (const auto &value : messages) {
			if (const auto item = makeItem(history, value.toObject())) {
				older.push_back(item);
			}
		}
		if (!older.empty()) {
			history->addCreatedOlderSlice(older);
		}
		if (messages.size() < kHistoryLimit) {
			history->_loadedAtTop = true; // дальше вверх ничего нет
		}
		_session->data().notifyHistoryChangeDelayed(history);
		LOG(("Discord: history %1, %2 older messages.").arg(n).arg(older.size()));
		return;
	}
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
	// Пришло меньше лимита — это вся переписка, вверх грузить нечего.
	// Иначе при прокрутке вверх догрузим через HistoryWidget -> loadOlder.
	history->_loadedAtTop = (messages.size() < kHistoryLimit);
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
	ensureFilter();
}

HistoryItem *Chats::itemFor(
		not_null<History*> history,
		const QJsonObject &message) {
	// Сообщение могло остаться в памяти после выгрузки истории — берём его.
	const auto id = ReadMsgId(message.value(u"id"_q));
	if (const auto existing = _session->data().message(history->peer, id)) {
		return existing->mainView() ? nullptr : existing;
	}
	return makeItem(history, message);
}

void Chats::applySlice(int n, const QJsonObject &message) {
	const auto target = _sliceRequested.take(n).value_or(MsgId(0));
	_olderRequested.remove(n);
	_newerRequested.remove(n);
	const auto history = _session->data().history(
		peerFromUser(UserId(FakeUserId(n))));
	auto items = std::vector<not_null<HistoryItem*>>();
	for (const auto &value : message.value(u"messages"_q).toArray()) {
		if (const auto item = itemFor(history, value.toObject())) {
			items.push_back(item);
		}
	}
	if (!history->isEmpty()) {
		history->clear(History::ClearType::Unload);
	}
	const auto around = message.contains(u"around_id"_q);
	history->_loadedAtTop = around
		? message.value(u"at_top"_q).toBool()
		: (message.value(u"messages"_q).toArray().size() < kHistoryLimit);
	history->_loadedAtBottom = !around
		|| message.value(u"at_bottom"_q).toBool();
	if (!items.empty()) {
		history->addCreatedOlderSlice(items);
		if (history->_loadedAtBottom) {
			history->setLastMessage(items.back());
		}
	}
	_session->data().notifyHistoryChangeDelayed(history);
	LOG(("Discord: history %1 slice (%2 messages, around %3)."
		).arg(n).arg(items.size()).arg(target.bare));

	// История готова — просим окно показать нужное место ещё раз.
	if (const auto window = Core::App().activeWindow()) {
		if (const auto controller = window->sessionController()) {
			if (&controller->session() == _session) {
				controller->showPeerHistory(
					history,
					Window::SectionShow::Way::ClearStack,
					target ? target : ShowAtUnreadMsgId);
			}
		}
	}
}

void Chats::applyNewer(int n, const QJsonObject &message) {
	_newerRequested.remove(n);
	const auto history = _session->data().history(
		peerFromUser(UserId(FakeUserId(n))));
	auto added = 0;
	for (const auto &value : message.value(u"messages"_q).toArray()) {
		if (const auto item = itemFor(history, value.toObject())) {
			history->addItemToBlock(item);
			++added;
		}
	}
	if (message.value(u"at_bottom"_q).toBool()) {
		history->_loadedAtBottom = true;
		if (const auto last = history->lastAvailableMessage()) {
			history->setLastMessage(last);
		}
	}
	_session->data().notifyHistoryChangeDelayed(history);
	LOG(("Discord: history %1, %2 newer messages.").arg(n).arg(added));
}

void Chats::loadAround(not_null<History*> history, MsgId msgId) {
	const auto n = ChannelNumber(history->peer);
	if (_sliceRequested.contains(n)) {
		return;
	}
	_sliceRequested[n] = msgId;
	auto request = QJsonObject{
		{ u"type"_q, u"history"_q },
		{ u"n"_q, n },
		{ u"limit"_q, kHistoryLimit },
	};
	if (msgId > 0) {
		request.insert(u"around_id"_q, msgId.bare);
	}
	Backend::Instance().send(request);
}

void Chats::loadNewer(not_null<History*> history) {
	const auto n = ChannelNumber(history->peer);
	if (history->loadedAtBottom()
		|| _newerRequested.contains(n)
		|| _sliceRequested.contains(n)) {
		return;
	}
	_newerRequested.emplace(n);
	Backend::Instance().send(QJsonObject{
		{ u"type"_q, u"history"_q },
		{ u"n"_q, n },
		{ u"limit"_q, kHistoryLimit },
		{ u"after_id"_q, history->maxMsgId().bare },
	});
}

void Chats::search(const QString &query, PeerData *inPeer, SearchDone done) {
	const auto n = inPeer ? ChannelNumber(inPeer) : 0;
	_searches[query + '|' + QString::number(n)] = std::move(done);
	auto request = QJsonObject{
		{ u"type"_q, u"search"_q },
		{ u"query"_q, query },
		{ u"limit"_q, 50 },
	};
	if (n) {
		request.insert(u"n"_q, n);
	}
	Backend::Instance().send(request);
}

void Chats::applySearch(const QJsonObject &message) {
	const auto n = message.value(u"n"_q).toInt();
	const auto key = message.value(u"query"_q).toString()
		+ '|'
		+ QString::number(n);
	const auto done = _searches.take(key);
	if (!done || !*done) {
		return;
	}
	auto items = std::vector<not_null<HistoryItem*>>();
	for (const auto &value : message.value(u"results"_q).toArray()) {
		const auto result = value.toObject();
		const auto chatN = result.value(u"n"_q).toInt();
		const auto chat = result.value(u"chat"_q).toObject();
		if (!chat.isEmpty()) {
			applyChatInfo(chatN, chat);
		}
		const auto history = _session->data().history(
			ensureUser(chatN, QString()));
		const auto msg = result.value(u"msg"_q).toObject();
		const auto id = ReadMsgId(msg.value(u"id"_q));
		if (const auto existing = _session->data().message(history->peer, id)) {
			items.push_back(existing);
		} else if (const auto item = makeItem(history, msg)) {
			items.push_back(item); // как результаты поиска Telegram: без вставки в историю
		}
	}
	(*done)(std::move(items));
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
	const auto full = message.value(u"msg"_q).toObject();
	applyNewMessage(pending.n, !full.isEmpty() ? full : QJsonObject{
		{ u"id"_q, message.value(u"id"_q) },
		{ u"out"_q, true },
		{ u"text"_q, pending.text },
		{ u"date"_q, message.value(u"date"_q) },
	});
}

void Chats::applyPresence(const QJsonObject &message) {
	const auto n = message.value(u"n"_q).toInt();
	const auto user = _session->data().userLoaded(UserId(FakeUserId(n)));
	if (!user) {
		return;
	}
	// «В сети» — как у Telegram: онлайн до момента в будущем.
	// Ушёл из сети — «был(а) только что»; при старте неизвестно когда —
	// «был(а) недавно».
	const auto status = message.value(u"status"_q).toString();
	const auto online = (status == u"online"_q)
		|| (status == u"idle"_q)
		|| (status == u"dnd"_q);
	const auto now = base::unixtime::now();
	const auto lastseen = online
		? Data::LastseenStatus::OnlineTill(now + 24 * 3600)
		: message.value(u"initial"_q).toBool()
		? Data::LastseenStatus::Recently()
		: Data::LastseenStatus::OnlineTill(now);
	if (user->updateLastseen(lastseen)) {
		_session->changes().peerUpdated(
			user,
			Data::PeerUpdate::Flag::OnlineStatus);
	}
	// «Играет в …» — строкой в профиле (блок Nexgram).
	if (const auto profiles = Nexgram::Profiles::Find(_session)) {
		profiles->setActivity(
			peerToUser(user->id),
			message.value(u"activity"_q).toString());
	}
}

void Chats::applyTyping(int n) {
	if (!_historyLoaded.contains(n)) {
		return;
	}
	const auto user = _session->data().user(UserId(FakeUserId(n)));
	// Так же, как если бы «печатает…» пришло с сервера Telegram.
	_session->data().sendActionManager().registerFor(
		_session->data().history(user),
		MsgId(0),
		user,
		MTP_sendMessageTypingAction(),
		base::unixtime::now());
}

void Chats::ensureFilter() {
	auto always = base::flat_set<not_null<History*>>();
	for (const auto n : _historyLoaded) {
		always.emplace(_session->data().history(
			peerFromUser(UserId(FakeUserId(n)))));
	}
	if (always.empty()) {
		return;
	}
	auto &filters = _session->data().chatsFilters();
	const auto &list = filters.list();
	const auto i = ranges::find(list, kFilterId, &Data::ChatFilter::id);
	if (i != end(list) && i->always() == always) {
		return; // папка уже есть и актуальна
	}
	filters.set(Data::ChatFilter(
		kFilterId,
		Data::ChatFilterTitle{ .text = TextWithEntities{ u"Discord"_q } },
		u"🎮"_q, // 🎮
		std::nullopt,
		{},
		std::move(always),
		{},
		{}));
}

QString Chats::tempUploadPath(const QString &name) const {
	const auto dir = cWorkingDir() + u"tdata/discord_upload/"_q;
	QDir().mkpath(dir);
	return dir + QString::number(base::RandomValue<uint32>()) + u"_"_q + name;
}

void Chats::sendToBackend(
		not_null<History*> history,
		const QString &text,
		const QJsonArray &files,
		MsgId replyTo,
		const QJsonObject &voice) {
	if (text.trimmed().isEmpty() && files.isEmpty()) {
		return;
	}
	const auto n = ChannelNumber(history->peer);
	const auto nonce = QString::number(base::RandomValue<uint64>());
	_pending[nonce] = PendingSend{ .n = n, .text = text };
	auto request = QJsonObject{
		{ u"type"_q, u"send"_q },
		{ u"n"_q, n },
		{ u"text"_q, text },
		{ u"nonce"_q, nonce },
	};
	if (!files.isEmpty()) {
		request.insert(u"files"_q, files);
	}
	if (replyTo) {
		request.insert(u"reply_to"_q, replyTo.bare);
	}
	if (!voice.isEmpty()) {
		request.insert(u"voice"_q, voice);
	}
	Backend::Instance().send(request);
}

void Chats::sendText(
		not_null<History*> history,
		const QString &text,
		MsgId replyTo) {
	sendToBackend(history, text, {}, replyTo);
}

void Chats::sendFiles(
		not_null<History*> history,
		const Ui::PreparedList &list,
		MsgId replyTo) {
	auto paths = QJsonArray();
	auto caption = QString();
	for (const auto &file : list.files) {
		if (caption.isEmpty()) {
			caption = file.caption.text;
		}
		auto path = file.path;
		if (path.isEmpty()) {
			// Файл без пути на диске (вставка из буфера) — во временную папку.
			path = tempUploadPath(file.displayName.isEmpty()
				? u"image.png"_q
				: file.displayName);
			auto out = QFile(path);
			if (!file.content.isEmpty() && out.open(QIODevice::WriteOnly)) {
				out.write(file.content);
			} else if (file.content.isEmpty() && !file.preview.isNull()) {
				file.preview.save(path, "PNG");
			} else {
				LOG(("Discord: can't prepare file %1").arg(path));
				continue;
			}
		}
		paths.push_back(path);
	}
	sendToBackend(history, caption, paths, replyTo);
}

void Chats::sendDocument(
		not_null<History*> history,
		not_null<DocumentData*> document,
		MsgId replyTo) {
	// Имя и расширение — по типу: Discord показывает webp/png картинкой,
	// webm/mp4 — видео. Анимированные TGS (lottie) Discord не умеет.
	auto name = document->filename();
	if (const auto sticker = document->sticker()) {
		if (!sticker->isWebm()) {
			// Discord не умеет TGS, а WebP показывает не везде — шлём PNG.
			// Для TGS берём готовую статичную миниатюру стикера.
			const auto media = document->createMediaView();
			auto image = QImage();
			if (sticker->isLottie()) {
				if (const auto thumb = media->thumbnail()) {
					image = thumb->original();
				}
			} else {
				auto bytes = media->bytes();
				if (bytes.isEmpty()) {
					auto f = QFile(document->filepath(true));
					if (f.open(QIODevice::ReadOnly)) {
						bytes = f.readAll();
					}
				}
				image = QImage::fromData(bytes);
			}
			if (image.isNull()) {
				LOG(("Discord: sticker image is not loaded yet."));
				return;
			}
			const auto png = tempUploadPath(u"sticker.png"_q);
			if (!image.save(png, "PNG")) {
				return;
			}
			sendToBackend(history, QString(), QJsonArray{ png }, replyTo);
			return;
		}
		name = u"sticker.webm"_q;
	} else if (document->isAnimation() || document->isGifv()) {
		name = u"animation.mp4"_q;
	} else if (name.isEmpty()) {
		name = u"file"_q;
	}
	auto path = document->filepath(true);
	if (path.isEmpty()) {
		// Стикеры и гифки из панели обычно уже загружены в память.
		const auto media = document->createMediaView();
		const auto bytes = media->bytes();
		if (bytes.isEmpty()) {
			LOG(("Discord: document is not downloaded yet: %1").arg(name));
			return;
		}
		path = tempUploadPath(name);
		auto out = QFile(path);
		if (!out.open(QIODevice::WriteOnly)) {
			LOG(("Discord: can't write %1").arg(path));
			return;
		}
		out.write(bytes);
	}
	sendToBackend(history, QString(), QJsonArray{ path }, replyTo);
}

void Chats::sendVoice(
		not_null<History*> history,
		const QByteArray &data,
		const VoiceWaveform &waveform,
		crl::time duration,
		bool video,
		MsgId replyTo) {
	// Кружочков в Discord нет — уходит видео (mp4), оно играет прямо в чате.
	const auto path = tempUploadPath(video
		? u"round-video.mp4"_q
		: u"voice-message.ogg"_q);
	auto out = QFile(path);
	if (!out.open(QIODevice::WriteOnly)) {
		LOG(("Discord: can't write %1").arg(path));
		return;
	}
	out.write(data);
	out.close();
	if (video) {
		sendToBackend(history, QString(), QJsonArray{ path }, replyTo);
		return;
	}
	// Голосовое Discord: длительность и волна (0..31, бэкенд растянет).
	auto wave = QJsonArray();
	for (const auto value : waveform) {
		wave.push_back(int(value));
	}
	sendToBackend(history, QString(), QJsonArray{ path }, replyTo, QJsonObject{
		{ u"duration"_q, duration / 1000. },
		{ u"waveform"_q, wave },
	});
}

void Chats::loadOlder(not_null<History*> history) {
	const auto n = ChannelNumber(history->peer);
	if (!_historyLoaded.contains(n)
		|| _olderRequested.contains(n)
		|| history->loadedAtTop()) {
		return;
	}
	_olderRequested.emplace(n);
	Backend::Instance().send(QJsonObject{
		{ u"type"_q, u"history"_q },
		{ u"n"_q, n },
		{ u"limit"_q, kHistoryLimit },
		{ u"before_id"_q, history->minMsgId().bare },
	});
}

void Chats::sendTyping(not_null<History*> history) {
	// Частоту ограничивает бэкенд (не чаще раза в 8 секунд на канал).
	Backend::Instance().send(QJsonObject{
		{ u"type"_q, u"typing"_q },
		{ u"n"_q, ChannelNumber(history->peer) },
	});
}

void Chats::applyEdited(int n, const QJsonObject &message) {
	const auto peer = peerFromUser(UserId(FakeUserId(n)));
	const auto item = _session->data().message(
		peer,
		ReadMsgId(message.value(u"id"_q)));
	if (!item) {
		return;
	}
	auto text = TextWithEntities{ message.value(u"text"_q).toString() };
	TextUtilities::ParseEntities(text, TextParseLinks);
	AddDiscordEmoji(text, message.value(u"emoji"_q).toArray(), 0);
	item->setText(text);
	_session->data().requestItemTextRefresh(item);
}

void Chats::applyReactions(
		not_null<HistoryItem*> item,
		const QJsonArray &list) {
	if (list.isEmpty() && item->reactions().empty()) {
		return;
	}
	// Собираем ту же структуру, что приходит с серверов Telegram.
	using Flag = MTPDreactionCount::Flag;
	auto results = QVector<MTPReactionCount>();
	auto order = 0;
	for (const auto &value : list) {
		const auto reaction = value.toObject();
		const auto emoji = reaction.value(u"emoji"_q).toString();
		const auto count = reaction.value(u"count"_q).toInt();
		if (emoji.isEmpty() || count <= 0) {
			continue;
		}
		const auto me = reaction.value(u"me"_q).toBool();
		results.push_back(MTP_reactionCount(
			MTP_flags(me ? Flag::f_chosen_order : Flag(0)),
			MTP_int(me ? order++ : 0),
			MTP_reactionEmoji(MTP_string(emoji)),
			MTP_int(count)));
	}
	const auto data = MTPMessageReactions(MTP_messageReactions(
		MTP_flags(0),
		MTP_vector<MTPReactionCount>(std::move(results)),
		MTPVector<MTPMessagePeerReaction>(),
		MTPVector<MTPMessageReactor>()));
	item->updateReactions(&data);
	_session->data().requestItemResize(item);
}

void Chats::editMessage(not_null<HistoryItem*> item, const QString &text) {
	// Сразу показываем новый текст, правку отправляем в Discord.
	auto textWithEntities = TextWithEntities{ text };
	TextUtilities::ParseEntities(textWithEntities, TextParseLinks);
	item->setText(textWithEntities);
	_session->data().requestItemTextRefresh(item);
	Backend::Instance().send(QJsonObject{
		{ u"type"_q, u"edit"_q },
		{ u"n"_q, ChannelNumber(item->history()->peer) },
		{ u"id"_q, item->id.bare },
		{ u"text"_q, text },
	});
}

void Chats::sendReactions(not_null<HistoryItem*> item) {
	auto emojis = QJsonArray();
	for (const auto &id : item->chosenReactions()) {
		if (const auto emoji = id.emoji(); !emoji.isEmpty()) {
			emojis.push_back(emoji); // кастомные (премиум) эмодзи Discord не примет
		}
	}
	Backend::Instance().send(QJsonObject{
		{ u"type"_q, u"react"_q },
		{ u"n"_q, ChannelNumber(item->history()->peer) },
		{ u"id"_q, item->id.bare },
		{ u"emojis"_q, emojis },
	});
}

void Chats::applyDeleted(int n, MsgId id) {
	const auto peer = peerFromUser(UserId(FakeUserId(n)));
	if (const auto item = _session->data().message(peer, id)) {
		item->destroy();
	}
}

void Chats::readTill(not_null<History*> history, MsgId tillId) {
	Core::App().notifications().clearIncomingFromHistory(history);
	if (!tillId || !IsServerMsgId(tillId)) {
		return;
	}
	history->setInboxReadTill(tillId);
	history->setUnreadCount(history->countStillUnreadLocal(tillId).value_or(0));
	history->updateChatListEntry();
	const auto n = ChannelNumber(history->peer);
	auto &sent = _readSent[n];
	if (tillId <= sent) {
		return; // уже отметили — бэкенд не дёргаем
	}
	sent = tillId;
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
		chats->sendText(
			history,
			message.textWithTags.text,
			ReplyToIn(history, message.action));
	}
	return true;
}

bool HandleSendFiles(
		const Ui::PreparedList &list,
		const Api::SendAction &action) {
	const auto history = action.history;
	if (!IsDiscordPeer(history->peer)) {
		return false;
	}
	if (const auto chats = Find(&history->session())) {
		chats->sendFiles(history, list, ReplyToIn(history, action));
	}
	return true;
}

bool HandleSendDocument(
		const Api::MessageToSend &message,
		not_null<DocumentData*> document) {
	const auto history = message.action.history;
	if (!IsDiscordPeer(history->peer)) {
		return false;
	}
	if (const auto chats = Find(&history->session())) {
		chats->sendDocument(
			history,
			document,
			ReplyToIn(history, message.action));
	}
	return true;
}

bool HandleSendTyping(not_null<History*> history) {
	if (!IsDiscordPeer(history->peer)) {
		return false;
	}
	if (const auto chats = Find(&history->session())) {
		chats->sendTyping(history);
	}
	return true;
}

bool HandleEditMessage(not_null<HistoryItem*> item, const QString &text) {
	if (!IsDiscordPeer(item->history()->peer)) {
		return false;
	}
	if (const auto chats = Find(&item->history()->session())) {
		chats->editMessage(item, text);
	}
	return true;
}

bool HandleSendReactions(not_null<HistoryItem*> item) {
	if (!IsDiscordPeer(item->history()->peer)) {
		return false;
	}
	if (const auto chats = Find(&item->history()->session())) {
		chats->sendReactions(item);
	}
	return true;
}

bool HandleSendVoice(
		const QByteArray &data,
		const VoiceWaveform &waveform,
		crl::time duration,
		bool video,
		const Api::SendAction &action) {
	const auto history = action.history;
	if (!IsDiscordPeer(history->peer)) {
		return false;
	}
	if (const auto chats = Find(&history->session())) {
		chats->sendVoice(
			history,
			data,
			waveform,
			duration,
			video,
			ReplyToIn(history, action));
	}
	return true;
}

bool HandleLoadOlder(not_null<History*> history) {
	if (!IsDiscordPeer(history->peer)) {
		return false;
	}
	if (const auto chats = Find(&history->session())) {
		chats->loadOlder(history);
	}
	return true;
}

bool HandleRequestFullPeer(not_null<PeerData*> peer) {
	if (!IsDiscordPeer(peer)) {
		return false;
	}
	if (const auto chats = Find(&peer->session())) {
		chats->requestProfile(peer->asUser());
	}
	return true;
}

bool HandleFirstLoad(not_null<History*> history, MsgId showAt) {
	if (!IsDiscordPeer(history->peer)) {
		return false;
	}
	if (const auto chats = Find(&history->session())) {
		chats->loadAround(history, (showAt > 0) ? showAt : MsgId(0));
	}
	return true;
}

bool HandleLoadNewer(not_null<History*> history) {
	if (!IsDiscordPeer(history->peer)) {
		return false;
	}
	if (const auto chats = Find(&history->session())) {
		chats->loadNewer(history);
	}
	return true;
}

void SearchDiscord(
		not_null<Main::Session*> session,
		const QString &query,
		PeerData *inPeer,
		Fn<void(std::vector<not_null<HistoryItem*>>)> done) {
	if (const auto chats = Find(session)) {
		chats->search(query, inPeer, std::move(done));
	}
}

bool HasDiscordChats(not_null<Main::Session*> session) {
	return Find(session) != nullptr && Backend::Instance().running();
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

// Nexgram: кастомизация профилей. См. nexgram_profiles.h.
#include "nexgram/nexgram_profiles.h"

#include "discord/discord_backend.h"
#include "nexgram/nexgram_now_playing.h"
#include "api/api_premium.h"
#include "data/data_star_gift.h"
#include "base/call_delayed.h"
#include "core/application.h"
#include "data/data_changes.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "settings.h"
#include "ui/image/image_location.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QTime>
#include <QtGui/QImage>

namespace Nexgram {
namespace {

constexpr auto kRequestAgain = 10 * 60 * crl::time(1000);
constexpr auto kStartupFetchDelay = 15 * crl::time(1000);
constexpr auto kMaxStartupFetch = 200;
constexpr auto kNightCheck = 60 * crl::time(1000);

base::flat_map<not_null<Main::Session*>, std::unique_ptr<Profiles>> All;
rpl::lifetime AttachLifetime;

[[nodiscard]] QString StoragePath() {
	return cWorkingDir() + u"tdata/nexgram/profiles.json"_q;
}

[[nodiscard]] DocumentId ReadId(const QJsonValue &value) {
	return DocumentId(value.toString().toULongLong());
}

[[nodiscard]] PhotoId AvatarPhotoId(const QByteArray &png) {
	return PhotoId(qHash(png, 0x7E57) | 1ULL);
}

} // namespace

// --- ProfileStyle -----------------------------------------------------------

bool ProfileStyle::empty() const {
	return name.isEmpty()
		&& suffix.isEmpty()
		&& about.isEmpty()
		&& cardHtml.isEmpty()
		&& !emojiStatus
		&& !backgroundEmoji
		&& !profileBackgroundEmoji
		&& color < 0
		&& profileColor < 0
		&& avatar.isEmpty()
		&& gifts.empty()
		&& cover.isEmpty()
		&& avatarGif.isEmpty()
		&& !live.any();
}

ProfileStyle ProfileStyle::withIdentityOf(const ProfileStyle &mine) const {
	auto result = *this;
	result.name = mine.name;
	result.about = mine.about;
	result.avatar = mine.avatar;
	result.avatarGif = mine.avatarGif;
	return result;
}

QJsonObject ProfileStyle::toJson() const {
	auto result = QJsonObject{ { u"v"_q, 1 } };
	const auto put = [&](const QString &key, const QString &value) {
		if (!value.isEmpty()) {
			result.insert(key, value);
		}
	};
	put(u"name"_q, name);
	put(u"suffix"_q, suffix);
	put(u"about"_q, about);
	put(u"card_html"_q, cardHtml);
	// ID документов — строкой: в JSON-числе 64-битные ID теряют точность.
	if (emojiStatus) {
		result.insert(u"emoji_status"_q, QString::number(emojiStatus));
	}
	if (backgroundEmoji) {
		result.insert(u"bg_emoji"_q, QString::number(backgroundEmoji));
	}
	if (profileBackgroundEmoji) {
		result.insert(
			u"profile_bg_emoji"_q,
			QString::number(profileBackgroundEmoji));
	}
	if (color >= 0) {
		result.insert(u"color"_q, color);
	}
	if (profileColor >= 0) {
		result.insert(u"profile_color"_q, profileColor);
	}
	if (!avatar.isEmpty()) {
		result.insert(u"avatar"_q, QString::fromLatin1(avatar.toBase64()));
	}
	if (!cover.isEmpty()) {
		result.insert(u"cover"_q, QString::fromLatin1(cover.toBase64()));
	}
	if (!avatarGif.isEmpty()) {
		result.insert(
			u"avatar_gif"_q,
			QString::fromLatin1(avatarGif.toBase64()));
	}
	if (!gifts.empty()) {
		auto list = QJsonArray();
		for (const auto id : gifts) {
			list.push_back(QString::number(id));
		}
		result.insert(u"gifts"_q, list);
	}
	if (live.effect != Effect::None) {
		result.insert(u"effect"_q, EffectId(live.effect));
	}
	if (live.frame != Frame::None) {
		result.insert(u"frame"_q, FrameId(live.frame));
	}
	return result;
}

ProfileStyle ProfileStyle::FromJson(const QJsonObject &json) {
	auto result = ProfileStyle();
	// Ограничения на размеры — чужие данные приходят с сервера.
	result.name = json.value(u"name"_q).toString().left(64);
	result.suffix = json.value(u"suffix"_q).toString().left(32);
	result.about = json.value(u"about"_q).toString().left(1000);
	result.cardHtml = json.value(u"card_html"_q).toString().left(20000);
	result.emojiStatus = ReadId(json.value(u"emoji_status"_q));
	result.backgroundEmoji = ReadId(json.value(u"bg_emoji"_q));
	result.profileBackgroundEmoji = ReadId(json.value(u"profile_bg_emoji"_q));
	const auto color = json.value(u"color"_q).toInt(-1);
	result.color = (color >= 0 && color <= 20) ? color : -1;
	const auto profileColor = json.value(u"profile_color"_q).toInt(-1);
	result.profileColor = (profileColor >= 0 && profileColor <= 63)
		? profileColor
		: -1;
	const auto avatar = QByteArray::fromBase64(
		json.value(u"avatar"_q).toString().toLatin1());
	if (avatar.size() <= 300 * 1024) {
		result.avatar = avatar;
	}
	const auto cover = QByteArray::fromBase64(
		json.value(u"cover"_q).toString().toLatin1());
	if (cover.size() <= 400 * 1024) {
		result.cover = cover;
	}
	const auto gif = QByteArray::fromBase64(
		json.value(u"avatar_gif"_q).toString().toLatin1());
	if (gif.size() <= 800 * 1024) {
		result.avatarGif = gif;
	}
	result.live = {
		.effect = EffectFromId(json.value(u"effect"_q).toString()),
		.frame = FrameFromId(json.value(u"frame"_q).toString()),
	};
	for (const auto &value : json.value(u"gifts"_q).toArray()) {
		const auto id = value.toString().toULongLong();
		if (id && result.gifts.size() < 30) {
			result.gifts.push_back(id);
		}
	}
	return result;
}

// --- Оригиналы (чтобы вернуть всё как было) ----------------------------------

struct Profiles::Original {
	// Что было у пользователя до оформления (обновляется, если сервер
	// присылает новое значение поверх нашего).
	QString first;
	QString last;
	EmojiStatusId status;
	uint8 color = 0;
	DocumentId background = 0;
	std::optional<uint8> profileColor;
	DocumentId profileBackground = 0;
	QString about;
	PhotoId photoId = 0;
	ImageLocation photo;
	bool photoVideo = false;
	int giftsCount = 0;

	// Что мы поставили последним (чтобы отличить своё от серверного).
	bool nameApplied = false;
	QString appliedName;
	DocumentId appliedStatus = 0;
	bool aboutApplied = false;
	QString appliedAbout;
	uint8 appliedColor = 0;
	DocumentId appliedBackground = 0;
	std::optional<uint8> appliedProfileColor;
	DocumentId appliedProfileBackground = 0;
	PhotoId appliedPhoto = 0;
	int appliedGifts = -1;
	size_t appliedCover = 0;
};

// --- Profiles ------------------------------------------------------------------

Profiles::Profiles(not_null<Main::Session*> session) : _session(session) {
	load();

	// После любого обновления пользователя с сервера — накладываем снова.
	using Flag = Data::PeerUpdate::Flag;
	_session->changes().peerUpdates(
		Flag::Name
		| Flag::Photo
		| Flag::About
		| Flag::EmojiStatus
		| Flag::Color
		| Flag::ColorProfile
		| Flag::BackgroundEmoji
		| Flag::PeerGifts
	) | rpl::on_next([=](const Data::PeerUpdate &update) {
		if (const auto user = update.peer->asUser()) {
			if (style(peerToUser(user->id))) {
				apply(user);
			}
		}
	}, _lifetime);

	Discord::Backend::Instance().messages(
	) | rpl::on_next([=](const QJsonObject &message) {
		handleBackend(message);
	}, _lifetime);

	applyAll();

	_nightTimer.setCallback([=] { checkNight(); });
	_nightTimer.callEach(kNightCheck);
	checkNight();

	if (_showNowPlaying) {
		StartNowPlaying([=](QString text, QByteArray cover) {
			setOwnNowPlaying(text, cover);
		});
	}

	// Чуть погодя — подтягиваем с сервера оформление собеседников из списка
	// чатов (если синхронизация настроена — иначе бэкенд просто промолчит).
	base::call_delayed(kStartupFetchDelay, _session, [=] {
		auto ids = std::vector<UserId>();
		for (const auto &row : _session->data().chatsList()->indexed()->all()) {
			if (const auto history = row->history()) {
				if (const auto user = history->peer->asUser()) {
					ids.push_back(peerToUser(user->id));
					if (int(ids.size()) >= kMaxStartupFetch) {
						break;
					}
				}
			}
		}
		ids.push_back(_session->userId());
		requestSynced(ids);
		requestGiftCatalog();
	});
}

Profiles::~Profiles() {
	StopNowPlaying();
}

Profiles *Profiles::Find(not_null<Main::Session*> session) {
	const auto i = All.find(session);
	return (i != end(All)) ? i->second.get() : nullptr;
}

std::optional<ProfileStyle> Profiles::style(UserId id) const {
	if (const auto i = _local.find(id); i != end(_local)) {
		return i->second;
	} else if (const auto j = _synced.find(id); j != end(_synced)) {
		return j->second;
	} else if (id == _session->userId()) {
		auto active = ownActive();
		return active.empty()
			? std::nullopt
			: std::make_optional(std::move(active));
	}
	return std::nullopt;
}

RealUser Profiles::real(not_null<UserData*> user) const {
	auto result = RealUser{
		.first = user->firstName,
		.last = user->lastName,
		.about = user->about(),
		.color = user->colorIndex(),
		.backgroundEmoji = user->backgroundEmojiId(),
		.profileColor = user->colorProfileIndex(),
		.profileBackgroundEmoji = user->profileBackgroundEmojiId(),
	};
	const auto i = _originals.find(peerToUser(user->id));
	if (i == end(_originals) || !i->second) {
		return result;
	}
	// Подменяем только то, что сейчас действительно наше: сервер мог уже
	// прислать новое значение поверх.
	const auto &o = *i->second;
	if (o.nameApplied && user->name() == o.appliedName) {
		result.first = o.first;
		result.last = o.last;
	}
	if (o.aboutApplied && user->about() == o.appliedAbout) {
		result.about = o.about;
	}
	if (result.color == o.appliedColor) {
		result.color = o.color;
	}
	if (result.backgroundEmoji == o.appliedBackground) {
		result.backgroundEmoji = o.background;
	}
	if (result.profileColor == o.appliedProfileColor) {
		result.profileColor = o.profileColor;
	}
	if (result.profileBackgroundEmoji == o.appliedProfileBackground) {
		result.profileBackgroundEmoji = o.profileBackground;
	}
	return result;
}

ProfileStyle Profiles::local(UserId id) const {
	const auto i = _local.find(id);
	return (i != end(_local)) ? i->second : ProfileStyle();
}

void Profiles::setLocal(UserId id, ProfileStyle style) {
	if (style.empty()) {
		_local.remove(id);
	} else {
		_local[id] = std::move(style);
	}
	save();
	if (const auto user = _session->data().userLoaded(id)) {
		apply(user);
	}
	_updated.fire_copy(id);
}

ProfileStyle Profiles::own() const {
	return _own;
}

void Profiles::setOwn(ProfileStyle style) {
	_own = std::move(style);
	publishOwn();
}

void Profiles::publishOwn() {
	save();
	const auto self = _session->user();
	apply(self);
	_updated.fire_copy(peerToUser(self->id));
	Discord::Backend::Instance().send(QJsonObject{
		{ u"type"_q, u"nex_publish"_q },
		{ u"style"_q, ownActive().toJson() },
	});
}

ProfileStyle Profiles::ownActive() const {
	return (_nightNow && !_night.style.empty())
		? _night.style.withIdentityOf(_own)
		: _own;
}

NightStyle Profiles::night() const {
	return _night;
}

void Profiles::setNight(NightStyle night) {
	_night = std::move(night);
	_nightNow = false;
	checkNight();
	publishOwn();
}

void Profiles::checkNight() {
	const auto hour = QTime::currentTime().hour();
	const auto from = _night.from;
	const auto till = _night.till;
	// 22–8 переходит через полночь, 1–5 — нет.
	const auto now = _night.enabled && ((from <= till)
		? (hour >= from && hour < till)
		: (hour >= from || hour < till));
	if (_nightNow != now) {
		_nightNow = now;
		publishOwn();
	}
}

void Profiles::setSynced(UserId id, ProfileStyle style) {
	if (style.empty()) {
		_synced.remove(id);
	} else {
		_synced[id] = std::move(style);
	}
	save();
	if (const auto user = _session->data().userLoaded(id)) {
		apply(user);
	}
	_updated.fire_copy(id);
}

QString Profiles::note(UserId id) const {
	const auto i = _notes.find(id);
	return (i != end(_notes)) ? i->second : QString();
}

void Profiles::setNote(UserId id, const QString &note) {
	const auto text = note.trimmed().left(2000);
	if (text == this->note(id)) {
		return;
	} else if (text.isEmpty()) {
		_notes.remove(id);
	} else {
		_notes[id] = text;
	}
	save();
	_updated.fire_copy(id);
}

QString Profiles::nowPlaying(UserId id) const {
	if (id == _session->userId() && !_showNowPlaying) {
		return QString();
	}
	const auto i = _nowPlaying.find(id);
	return (i != end(_nowPlaying)) ? i->second : QString();
}

bool Profiles::showNowPlaying() const {
	return _showNowPlaying;
}

void Profiles::setShowNowPlaying(bool show) {
	if (_showNowPlaying == show) {
		return;
	}
	_showNowPlaying = show;
	save();
	if (show) {
		StartNowPlaying([=](QString text, QByteArray cover) {
			setOwnNowPlaying(text, cover);
		});
	} else {
		StopNowPlaying();
		setOwnNowPlaying(QString());
	}
	_updated.fire_copy(_session->userId());
}

void Profiles::setOwnNowPlaying(
		const QString &text,
		const QByteArray &cover) {
	const auto self = _session->userId();
	const auto value = _showNowPlaying ? text.left(120) : QString();
	const auto was = _nowPlaying.find(self);
	if ((was != end(_nowPlaying) ? was->second : QString()) == value) {
		return;
	}
	if (value.isEmpty()) {
		_nowPlaying.remove(self);
		_nowPlayingCovers.remove(self);
	} else {
		_nowPlaying[self] = value;
		if (cover.isEmpty()) {
			_nowPlayingCovers.remove(self);
		} else {
			_nowPlayingCovers[self] = cover;
		}
	}
	// Бэкенд отправит это в статус Discord и на сервер синхронизации.
	Discord::Backend::Instance().send(QJsonObject{
		{ u"type"_q, u"nex_now_playing"_q },
		{ u"text"_q, value },
		{ u"cover"_q, value.isEmpty()
			? QString()
			: QString::fromLatin1(cover.toBase64()) },
	});
	_updated.fire_copy(self);
}

QByteArray Profiles::nowPlayingCover(UserId id) const {
	if (nowPlaying(id).isEmpty()) {
		return QByteArray();
	}
	const auto i = _nowPlayingCovers.find(id);
	return (i != end(_nowPlayingCovers)) ? i->second : QByteArray();
}

QString Profiles::activity(UserId id) const {
	const auto i = _activities.find(id);
	return (i != end(_activities)) ? i->second : QString();
}

void Profiles::setActivity(UserId id, const QString &text) {
	const auto value = text.trimmed().left(160);
	if (activity(id) == value) {
		return;
	} else if (value.isEmpty()) {
		_activities.remove(id);
	} else {
		_activities[id] = value;
	}
	_updated.fire_copy(id);
}

QImage Profiles::coverImage(UserId id) const {
	const auto maybe = style(id);
	if (!maybe || maybe->cover.isEmpty()) {
		return QImage();
	}
	const auto key = qHash(maybe->cover);
	const auto i = _coverCache.find(id);
	if (i != end(_coverCache) && i->second.first == key) {
		return i->second.second;
	}
	auto image = QImage::fromData(maybe->cover);
	_coverCache[id] = { key, image };
	return image;
}

QByteArray Profiles::animatedAvatar(UserId id) const {
	const auto maybe = style(id);
	return maybe ? maybe->avatarGif : QByteArray();
}

const std::vector<Data::StarGift> &Profiles::giftCatalog() const {
	return _giftCatalog;
}

rpl::producer<> Profiles::giftCatalogUpdated() const {
	return _giftCatalogUpdated.events();
}

void Profiles::requestGiftCatalog() {
	if (_giftApi) {
		return; // уже грузится или загружен
	}
	_giftApi = std::make_unique<Api::PremiumGiftCodeOptions>(
		_session->user());
	_giftLifetime = _giftApi->requestStarGifts(
	) | rpl::on_error_done([=](const QString &error) {
		LOG(("Nexgram: gift catalog failed: %1").arg(error));
		_giftLifetime.destroy();
		_giftApi = nullptr; // можно попробовать снова позже
	}, [=] {
		_giftCatalog = _giftApi->starGifts();
		_giftCatalogUpdated.fire({});
		_giftLifetime.destroy();
	});
}

rpl::producer<UserId> Profiles::updated() const {
	return _updated.events();
}

void Profiles::requestSynced(const std::vector<UserId> &ids) {
	const auto now = crl::now();
	auto list = QJsonArray();
	for (const auto id : ids) {
		auto &when = _requested[id];
		if (when && now - when < kRequestAgain) {
			continue;
		}
		when = now;
		list.push_back(QString::number(id.bare));
	}
	if (!list.isEmpty()) {
		Discord::Backend::Instance().send(QJsonObject{
			{ u"type"_q, u"nex_fetch"_q },
			{ u"ids"_q, list },
		});
	}
}

void Profiles::handleBackend(const QJsonObject &message) {
	if (message.value(u"type"_q).toString() != u"nex_styles"_q) {
		return;
	}
	// Ответ приходит пачкой (до сотен пользователей): меняем только то,
	// что действительно поменялось, и сохраняем файл один раз.
	const auto styles = message.value(u"styles"_q).toObject();
	auto changed = std::vector<UserId>();

	// Обложки треков (JPEG в base64).
	const auto covers = message.value(u"covers"_q).toObject();
	for (auto i = covers.begin(); i != covers.end(); ++i) {
		const auto id = UserId(i.key().toULongLong());
		if (!id || id == _session->userId()) {
			continue;
		}
		const auto bytes = QByteArray::fromBase64(
			i.value().toString().toLatin1());
		if (bytes.isEmpty() || bytes.size() > 16 * 1024) {
			_nowPlayingCovers.remove(id);
		} else {
			_nowPlayingCovers[id] = bytes;
		}
	}

	// «Сейчас слушает» — не сохраняем на диск, только в памяти.
	const auto statuses = message.value(u"status"_q).toObject();
	for (auto i = statuses.begin(); i != statuses.end(); ++i) {
		const auto id = UserId(i.key().toULongLong());
		if (!id || id == _session->userId()) {
			continue;
		}
		const auto text = i.value().toString().left(120);
		const auto was = _nowPlaying.find(id);
		const auto old = (was != end(_nowPlaying)) ? was->second : QString();
		if (old == text) {
			continue;
		} else if (text.isEmpty()) {
			_nowPlaying.remove(id);
		} else {
			_nowPlaying[id] = text;
		}
		_updated.fire_copy(id);
	}

	for (auto i = styles.begin(); i != styles.end(); ++i) {
		const auto id = UserId(i.key().toULongLong());
		if (!id || id == _session->userId()) {
			continue; // своё храним как own
		}
		const auto style = ProfileStyle::FromJson(i.value().toObject());
		const auto was = _synced.find(id);
		const auto had = (was != end(_synced));
		if (style.empty()) {
			if (!had) {
				continue;
			}
			_synced.erase(was);
		} else if (had && was->second.toJson() == style.toJson()) {
			continue;
		} else {
			_synced[id] = style;
		}
		changed.push_back(id);
	}
	if (changed.empty()) {
		return;
	}
	save();

	for (const auto id : changed) {
		if (const auto user = _session->data().userLoaded(id)) {
			apply(user);
		}
		_updated.fire_copy(id);
	}
}

void Profiles::load() {
	auto file = QFile(StoragePath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto json = QJsonDocument::fromJson(file.readAll()).object();
	const auto readMap = [&](const QString &key, auto &map) {
		const auto object = json.value(key).toObject();
		for (auto i = object.begin(); i != object.end(); ++i) {
			const auto id = UserId(i.key().toULongLong());
			if (id) {
				map[id] = ProfileStyle::FromJson(i.value().toObject());
			}
		}
	};
	readMap(u"local"_q, _local);
	readMap(u"synced"_q, _synced);
	_own = ProfileStyle::FromJson(json.value(u"own"_q).toObject());
	const auto notes = json.value(u"notes"_q).toObject();
	for (auto i = notes.begin(); i != notes.end(); ++i) {
		if (const auto id = UserId(i.key().toULongLong())) {
			_notes[id] = i.value().toString().left(2000);
		}
	}
	_showNowPlaying = json.value(u"show_now_playing"_q).toBool();
	const auto night = json.value(u"night"_q).toObject();
	_night = {
		.enabled = night.value(u"enabled"_q).toBool(),
		.from = std::clamp(night.value(u"from"_q).toInt(22), 0, 23),
		.till = std::clamp(night.value(u"till"_q).toInt(8), 0, 23),
		.style = ProfileStyle::FromJson(
			night.value(u"style"_q).toObject()),
	};
}

void Profiles::save() const {
	const auto writeMap = [](const auto &map) {
		auto object = QJsonObject();
		for (const auto &[id, style] : map) {
			object.insert(QString::number(id.bare), style.toJson());
		}
		return object;
	};
	auto notes = QJsonObject();
	for (const auto &[id, note] : _notes) {
		notes.insert(QString::number(id.bare), note);
	}
	const auto json = QJsonObject{
		{ u"local"_q, writeMap(_local) },
		{ u"synced"_q, writeMap(_synced) },
		{ u"own"_q, _own.toJson() },
		// Для бэкенда: что публиковать сразу после входа на сервер.
		{ u"own_active"_q, ownActive().toJson() },
		{ u"night"_q, QJsonObject{
			{ u"enabled"_q, _night.enabled },
			{ u"from"_q, _night.from },
			{ u"till"_q, _night.till },
			{ u"style"_q, _night.style.toJson() },
		} },
		{ u"notes"_q, notes },
		{ u"show_now_playing"_q, _showNowPlaying },
	};
	QDir().mkpath(cWorkingDir() + u"tdata/nexgram"_q);
	auto file = QFile(StoragePath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(json).toJson(QJsonDocument::Compact));
	}
}

void Profiles::applyAll() {
	auto ids = std::vector<UserId>();
	for (const auto &[id, style] : _local) {
		ids.push_back(id);
	}
	for (const auto &[id, style] : _synced) {
		ids.push_back(id);
	}
	ids.push_back(_session->userId());
	for (const auto id : ids) {
		if (const auto user = _session->data().userLoaded(id)) {
			apply(user);
		}
	}
}

void Profiles::apply(not_null<UserData*> user) {
	const auto id = peerToUser(user->id);
	const auto maybe = style(id);
	auto &original = _originals[id];
	if (!original) {
		if (!maybe) {
			return; // не оформлен и никогда не был
		}
		original = std::make_unique<Original>();
		original->first = user->firstName;
		original->last = user->lastName;
		original->status = user->emojiStatusId();
		original->color = user->colorIndex();
		original->background = user->backgroundEmojiId();
		original->profileColor = user->colorProfileIndex();
		original->profileBackground = user->profileBackgroundEmojiId();
		original->about = user->about();
		original->appliedColor = original->color;
		original->appliedBackground = original->background;
		original->appliedProfileColor = original->profileColor;
		original->appliedProfileBackground = original->profileBackground;
		original->photoId = user->userpicPhotoId();
		original->photo = user->userpicLocation();
		original->photoVideo = user->userpicHasVideo();
		original->giftsCount = user->peerGiftsCount();
	}
	const auto o = original.get();
	const auto s = maybe.value_or(ProfileStyle());
	using Flag = Data::PeerUpdate::Flag;
	auto flags = Data::PeerUpdate::Flags();

	// Имя (+ символы после него). Если сейчас стоит не наше — значит, его
	// прислал сервер, и это новый оригинал. Так же и со всем остальным.
	if (!o->nameApplied || user->name() != o->appliedName) {
		o->first = user->firstName;
		o->last = user->lastName;
		o->nameApplied = false;
	}
	if (!s.name.isEmpty() || !s.suffix.isEmpty()) {
		const auto real = o->last.isEmpty()
			? o->first
			: (o->first + ' ' + o->last);
		const auto wanted = (s.name.isEmpty() ? real : s.name)
			+ (s.suffix.isEmpty() ? QString() : (' ' + s.suffix));
		if (user->name() != wanted) {
			user->setName(
				wanted,
				QString(),
				user->nameOrPhone,
				user->username());
			flags |= Flag::Name;
		}
		o->nameApplied = true;
		o->appliedName = user->name();
	} else if (o->nameApplied) {
		user->setName(
			o->first,
			o->last,
			user->nameOrPhone,
			user->username());
		o->nameApplied = false;
		flags |= Flag::Name;
	}

	// Эмодзи-статус.
	const auto currentStatus = user->emojiStatusId().documentId;
	if (currentStatus != o->appliedStatus) {
		o->status = user->emojiStatusId();
	}
	const auto wantStatus = s.emojiStatus
		? EmojiStatusId{ .documentId = s.emojiStatus }
		: o->status;
	if (user->emojiStatusId().documentId != wantStatus.documentId) {
		user->setEmojiStatus(wantStatus);
		flags |= Flag::EmojiStatus;
	}
	o->appliedStatus = wantStatus.documentId;

	// Цвета и узоры.
	if (user->colorIndex() != o->appliedColor) {
		o->color = user->colorIndex();
	}
	if (user->backgroundEmojiId() != o->appliedBackground) {
		o->background = user->backgroundEmojiId();
	}
	if (user->colorProfileIndex() != o->appliedProfileColor) {
		o->profileColor = user->colorProfileIndex();
	}
	if (user->profileBackgroundEmojiId() != o->appliedProfileBackground) {
		o->profileBackground = user->profileBackgroundEmojiId();
	}
	if (user->changeColorIndex(
			s.color >= 0 ? uint8(s.color) : o->color)) {
		flags |= Flag::Color;
	}
	if (user->changeBackgroundEmojiId(
			s.backgroundEmoji ? s.backgroundEmoji : o->background)) {
		flags |= Flag::BackgroundEmoji;
	}
	const auto profileColor = (s.profileColor >= 0)
		? std::optional<uint8>(uint8(s.profileColor))
		: o->profileColor;
	if (profileColor
		? user->changeColorProfileIndex(*profileColor)
		: user->clearColorProfileIndex()) {
		flags |= Flag::ColorProfile;
	}
	if (user->changeProfileBackgroundEmojiId(s.profileBackgroundEmoji
			? s.profileBackgroundEmoji
			: o->profileBackground)) {
		flags |= Flag::ColorProfile;
	}

	o->appliedColor = user->colorIndex();
	o->appliedBackground = user->backgroundEmojiId();
	o->appliedProfileColor = user->colorProfileIndex();
	o->appliedProfileBackground = user->profileBackgroundEmojiId();

	// «О себе».
	if (!o->aboutApplied || user->about() != o->appliedAbout) {
		o->about = user->about();
		o->aboutApplied = false;
	}
	if (!s.about.isEmpty() || o->aboutApplied) {
		if (user->setAbout(s.about.isEmpty() ? o->about : s.about)) {
			flags |= Flag::About;
		}
		o->aboutApplied = !s.about.isEmpty();
		o->appliedAbout = user->about();
	}

	// Аватарка — картинка прямо в памяти, как у собеседников Discord.
	const auto wantPhoto = s.avatar.isEmpty() ? 0 : AvatarPhotoId(s.avatar);
	if (user->userpicPhotoId() != o->appliedPhoto
		&& user->userpicPhotoId() != wantPhoto
		&& (o->appliedPhoto || wantPhoto)) {
		o->photoId = user->userpicPhotoId();
		o->photo = user->userpicLocation();
		o->photoVideo = user->userpicHasVideo();
	}
	if (!s.avatar.isEmpty()) {
		const auto photoId = AvatarPhotoId(s.avatar);
		if (user->userpicPhotoId() != photoId) {
			const auto image = QImage::fromData(s.avatar);
			if (!image.isNull()) {
				user->setUserpic(
					photoId,
					ImageLocation(
						{ .data = InMemoryLocation{ .bytes = s.avatar } },
						image.width(),
						image.height()),
					false);
				flags |= Flag::Photo;
			}
		}
		o->appliedPhoto = photoId;
	} else if (o->appliedPhoto) {
		user->setUserpic(o->photoId, o->photo, o->photoVideo);
		o->appliedPhoto = 0;
		flags |= Flag::Photo;
	}

	// Обложка и GIF-аватарка рисуются в шапке профиля — сообщаем ей.
	const auto coverKey = qHash(s.cover)
		^ (qHash(s.avatarGif) << 1)
		^ size_t(int(s.live.effect) * 100 + int(s.live.frame));
	if (coverKey != o->appliedCover) {
		o->appliedCover = coverKey;
		_coverCache.remove(id);
		flags |= Flag::ColorProfile;
	}

	// Подарки в витрине: счётчик, чтобы вкладка «Подарки» появилась
	// в профиле. Сами подарки подставляет info_peer_gifts_widget.cpp.
	if (o->appliedGifts >= 0 && user->peerGiftsCount() != o->appliedGifts) {
		o->giftsCount = user->peerGiftsCount(); // сервер прислал новое
	}
	const auto wantGifts = o->giftsCount + int(s.gifts.size());
	o->appliedGifts = wantGifts;
	user->setPeerGiftsCount(wantGifts); // сам сообщает об изменении

	if (flags) {
		_session->changes().peerUpdated(user, flags);
	}
	if (!maybe) {
		_originals.remove(id); // всё вернули — оригинал больше не нужен
	}
}

RealUser RealData(not_null<UserData*> user) {
	if (const auto profiles = Profiles::Find(&user->session())) {
		return profiles->real(user);
	}
	return {
		.first = user->firstName,
		.last = user->lastName,
		.about = user->about(),
		.color = user->colorIndex(),
		.backgroundEmoji = user->backgroundEmojiId(),
		.profileColor = user->colorProfileIndex(),
		.profileBackgroundEmoji = user->profileBackgroundEmojiId(),
	};
}

QImage ProfileCover(not_null<PeerData*> peer) {
	const auto user = peer->asUser();
	const auto profiles = user ? Profiles::Find(&peer->session()) : nullptr;
	return profiles ? profiles->coverImage(peerToUser(user->id)) : QImage();
}

QByteArray ProfileAnimatedAvatar(not_null<PeerData*> peer) {
	const auto user = peer->asUser();
	const auto profiles = user ? Profiles::Find(&peer->session()) : nullptr;
	return profiles
		? profiles->animatedAvatar(peerToUser(user->id))
		: QByteArray();
}

LiveLook ProfileLive(not_null<PeerData*> peer) {
	const auto user = peer->asUser();
	const auto profiles = user ? Profiles::Find(&peer->session()) : nullptr;
	const auto style = profiles
		? profiles->style(peerToUser(user->id))
		: std::nullopt;
	return style ? style->live : LiveLook();
}

void AttachToSessions() {
	Core::App().domain().activeValue(
	) | rpl::map([](Main::Account *account) {
		return account
			? account->sessionValue()
			: rpl::single<Main::Session*>(nullptr);
	}) | rpl::flatten_latest(
	) | rpl::on_next([](Main::Session *session) {
		if (!session || Profiles::Find(session)) {
			return;
		}
		All.emplace(session, std::make_unique<Profiles>(session));
		session->lifetime().add([=] {
			All.remove(session);
		});
	}, AttachLifetime);
}

} // namespace Nexgram

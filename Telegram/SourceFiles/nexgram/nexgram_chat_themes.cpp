// Nexgram: свой фон для отдельного чата. См. nexgram_chat_themes.h.
#include "nexgram/nexgram_chat_themes.h"

#include "core/file_utilities.h"
#include "data/data_changes.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "main/main_session.h"
#include "settings.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>
#include <QtGui/QImage>
#include <QtGui/QMouseEvent>
#include <QtGui/QLinearGradient>

namespace Nexgram {
namespace {

// Наши обои узнаём по старшим битам id.
constexpr auto kPaperBase = 0x4E47000000000000ULL;
constexpr auto kPaperMask = 0xFFFF000000000000ULL;
constexpr auto kMaxImage = 3 * 1024 * 1024;

struct Entry {
	std::vector<QColor> colors;
	QString imageFile; // имя файла в tdata/nexgram/walls
};

base::flat_map<PeerId, Entry> Entries;
base::flat_map<WallPaperId, QString> PaperFiles; // id обоев -> файл
base::flat_set<not_null<Main::Session*>> Attached;
bool Loaded = false;

[[nodiscard]] QString Folder() {
	return cWorkingDir() + u"tdata/nexgram/"_q;
}

[[nodiscard]] QString WallsFolder() {
	return Folder() + u"walls/"_q;
}

[[nodiscard]] bool IsOurs(WallPaperId id) {
	return (id & kPaperMask) == kPaperBase;
}

[[nodiscard]] QJsonArray ColorsToJson(const std::vector<QColor> &colors) {
	auto result = QJsonArray();
	for (const auto &color : colors) {
		result.push_back(color.name(QColor::HexRgb));
	}
	return result;
}

[[nodiscard]] std::vector<QColor> ColorsFromJson(const QJsonArray &list) {
	auto result = std::vector<QColor>();
	for (const auto &value : list) {
		const auto color = QColor(value.toString());
		if (color.isValid() && result.size() < 4) {
			result.push_back(color);
		}
	}
	return result;
}

void Load() {
	if (Loaded) {
		return;
	}
	Loaded = true;
	auto file = QFile(Folder() + u"chat_themes.json"_q);
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto json = QJsonDocument::fromJson(file.readAll()).object();
	for (auto i = json.begin(); i != json.end(); ++i) {
		const auto peer = PeerId(PeerIdHelper(i.key().toULongLong()));
		const auto object = i.value().toObject();
		auto entry = Entry{
			.colors = ColorsFromJson(object.value(u"colors"_q).toArray()),
			.imageFile = object.value(u"image"_q).toString(),
		};
		if (peer && (!entry.colors.empty() || !entry.imageFile.isEmpty())) {
			Entries[peer] = std::move(entry);
		}
	}
}

void Save() {
	auto json = QJsonObject();
	for (const auto &[peer, entry] : Entries) {
		auto object = QJsonObject{
			{ u"colors"_q, ColorsToJson(entry.colors) },
		};
		if (!entry.imageFile.isEmpty()) {
			object.insert(u"image"_q, entry.imageFile);
		}
		json.insert(QString::number(peer.value), object);
	}
	QDir().mkpath(Folder());
	auto file = QFile(Folder() + u"chat_themes.json"_q);
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(json).toJson(QJsonDocument::Compact));
	}
}

[[nodiscard]] QByteArray ReadImage(const QString &name) {
	if (name.isEmpty()) {
		return {};
	}
	auto file = QFile(WallsFolder() + name);
	return file.open(QIODevice::ReadOnly) ? file.read(kMaxImage) : QByteArray();
}

// Картинка для фона: до 2560 px по длинной стороне, JPEG.
[[nodiscard]] QByteArray PrepareImage(const QImage &source) {
	if (source.isNull()) {
		return {};
	}
	const auto image = source.scaled(
		QSize(2560, 2560),
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
	auto bytes = QByteArray();
	auto buffer = QBuffer(&bytes);
	buffer.open(QIODevice::WriteOnly);
	image.save(&buffer, "JPG", 88);
	return (bytes.size() <= kMaxImage) ? bytes : QByteArray();
}

[[nodiscard]] WallPaperId PaperIdFor(PeerId peer, const Entry &entry) {
	auto key = QString::number(peer.value) + entry.imageFile;
	for (const auto &color : entry.colors) {
		key += color.name();
	}
	const auto hash = qHash(key, 0x4E47) & 0x0000FFFFFFFFFFFFULL;
	return kPaperBase | (hash ? hash : 1);
}

void AttachSession(not_null<Main::Session*> session) {
	if (Attached.contains(session)) {
		return;
	}
	Attached.emplace(session);
	session->lifetime().add([=] { Attached.remove(session); });
	// Сервер прислал свои обои поверх наших — ставим наши обратно.
	session->changes().peerUpdates(
		Data::PeerUpdate::Flag::ChatWallPaper
	) | rpl::on_next([=](const Data::PeerUpdate &update) {
		const auto peer = update.peer;
		if (Entries.contains(peer->id)) {
			const auto paper = peer->wallPaper();
			if (!paper || !IsOurs(paper->id())) {
				ApplyChatLook(peer);
			}
		}
	}, session->lifetime());
}

// Предпросмотр фона: картинка или градиент в скруглённом прямоугольнике.
void PaintLook(QPainter &p, QRect rect, const ChatLook &look, QImage *cache) {
	auto hq = PainterHighQualityEnabler(p);
	auto path = QPainterPath();
	path.addRoundedRect(rect, st::boxRadius, st::boxRadius);
	p.save();
	p.setClipPath(path);
	if (!look.image.isEmpty()) {
		if (cache->isNull()) {
			*cache = QImage::fromData(look.image);
		}
		const auto scaled = cache->scaled(
			rect.size(),
			Qt::KeepAspectRatioByExpanding,
			Qt::SmoothTransformation);
		p.drawImage(
			rect,
			scaled,
			QRect(
				(scaled.width() - rect.width()) / 2,
				(scaled.height() - rect.height()) / 2,
				rect.width(),
				rect.height()));
	} else if (!look.colors.empty()) {
		auto gradient = QLinearGradient(rect.topLeft(), rect.bottomRight());
		const auto count = int(look.colors.size());
		for (auto i = 0; i != count; ++i) {
			gradient.setColorAt(
				count > 1 ? (i / double(count - 1)) : 0.,
				look.colors[i]);
		}
		p.fillRect(rect, gradient);
	} else {
		p.fillRect(rect, st::windowBgOver);
		p.setPen(st::windowSubTextFg);
		p.drawText(rect, Qt::AlignCenter, u"Фон Telegram (как сейчас)"_q);
	}
	p.restore();
}

// Готовые градиенты.
[[nodiscard]] std::vector<std::vector<QColor>> Presets() {
	const auto c = [](const char *hex) { return QColor(QString::fromLatin1(hex)); };
	return {
		{ c("#1e3c72"), c("#2a5298") },
		{ c("#0f2027"), c("#203a43"), c("#2c5364") },
		{ c("#8e2de2"), c("#4a00e0") },
		{ c("#ff512f"), c("#dd2476") },
		{ c("#11998e"), c("#38ef7d") },
		{ c("#fc466b"), c("#3f5efb") },
		{ c("#f7971e"), c("#ffd200") },
		{ c("#232526"), c("#414345") },
		{ c("#c94b4b"), c("#4b134f") },
		{ c("#00c6ff"), c("#0072ff") },
		{ c("#ee9ca7"), c("#ffdde1") },
		{ c("#141e30"), c("#243b55") },
		{ c("#dbe6f6"), c("#c5796d") },
		{ c("#a8edea"), c("#fed6e3") },
	};
}

} // namespace

QJsonObject ChatLook::toJson() const {
	auto result = QJsonObject{
		{ u"v"_q, 1 },
		{ u"colors"_q, ColorsToJson(colors) },
	};
	if (!image.isEmpty()) {
		result.insert(u"image"_q, QString::fromLatin1(image.toBase64()));
	}
	return result;
}

ChatLook ChatLook::FromJson(const QJsonObject &json) {
	auto result = ChatLook{
		.colors = ColorsFromJson(json.value(u"colors"_q).toArray()),
	};
	const auto image = QByteArray::fromBase64(
		json.value(u"image"_q).toString().toLatin1());
	if (image.size() <= kMaxImage && !QImage::fromData(image).isNull()) {
		result.image = image;
	}
	return result;
}

ChatLook ChatLookFor(PeerId peer) {
	Load();
	const auto i = Entries.find(peer);
	if (i == end(Entries)) {
		return {};
	}
	return ChatLook{
		.colors = i->second.colors,
		.image = ReadImage(i->second.imageFile),
	};
}

void SetChatLook(not_null<PeerData*> peer, ChatLook look) {
	Load();
	const auto i = Entries.find(peer->id);
	if (i != end(Entries) && !i->second.imageFile.isEmpty()) {
		QFile::remove(WallsFolder() + i->second.imageFile);
	}
	if (look.empty()) {
		Entries.remove(peer->id);
	} else {
		auto entry = Entry{ .colors = look.colors };
		if (!look.image.isEmpty()) {
			// Имя файла с хэшем — чтобы кэш фонов не путал старую и новую.
			entry.imageFile = u"%1_%2.jpg"_q
				.arg(peer->id.value)
				.arg(qHash(look.image), 0, 16);
			QDir().mkpath(WallsFolder());
			auto file = QFile(WallsFolder() + entry.imageFile);
			if (file.open(QIODevice::WriteOnly)) {
				file.write(look.image);
			}
			entry.colors.clear();
		}
		Entries[peer->id] = std::move(entry);
	}
	Save();
	ApplyChatLook(peer);
}

void ApplyChatLook(not_null<PeerData*> peer) {
	Load();
	AttachSession(&peer->session());
	const auto current = peer->wallPaper();
	const auto i = Entries.find(peer->id);
	if (i == end(Entries)) {
		if (current && IsOurs(current->id())) {
			peer->setWallPaper(std::nullopt); // вернётся фон Telegram
		}
		return;
	}
	const auto id = PaperIdFor(peer->id, i->second);
	if (current && current->id() == id) {
		return;
	}
	auto paper = Data::WallPaper(id);
	if (!i->second.imageFile.isEmpty()) {
		PaperFiles[id] = i->second.imageFile;
	} else {
		paper = paper.withBackgroundColors(i->second.colors);
	}
	peer->setWallPaper(paper);
}

QByteArray ChatLookBytes(WallPaperId id) {
	if (!IsOurs(id)) {
		return {};
	}
	const auto i = PaperFiles.find(id);
	return (i != end(PaperFiles)) ? ReadImage(i->second) : QByteArray();
}

void ChatThemeBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	struct State {
		ChatLook look;
		QImage cache;
		Ui::RpWidget *preview = nullptr;
	};
	const auto state = box->lifetime().make_state<State>();
	state->look = ChatLookFor(peer->id);
	const auto changed = [=] {
		state->cache = QImage();
		state->preview->update();
	};

	box->setTitle(rpl::single(u"Фон чата: "_q + peer->name()));
	box->setWidth(st::boxWideWidth);
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		rpl::single(u"Видишь только ты, у себя в Nexgram. Собеседник и "
			"серверы Telegram ничего не получают."_q),
		st::boxDividerLabel));

	const auto preview = box->addRow(object_ptr<Ui::RpWidget>(box));
	state->preview = preview;
	preview->resize(preview->width(), style::ConvertScale(150));
	preview->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(preview);
		PaintLook(p, preview->rect(), state->look, &state->cache);
	}, preview->lifetime());

	// Готовые градиенты — ряд кружков.
	const auto presets = Presets();
	const auto picker = box->addRow(object_ptr<Ui::RpWidget>(box));
	const auto size = style::ConvertScale(36);
	const auto skip = style::ConvertScale(10);
	const auto perRow = std::max(
		(st::boxWideWidth - 2 * st::boxRowPadding.left() + skip)
			/ (size + skip),
		1);
	const auto rows = (int(presets.size()) + perRow - 1) / perRow;
	picker->resize(picker->width(), rows * (size + skip) + skip);
	const auto circle = [=](int index) {
		return QRect(
			(index % perRow) * (size + skip),
			skip + (index / perRow) * (size + skip),
			size,
			size);
	};
	picker->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(picker);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		for (auto i = 0; i != int(presets.size()); ++i) {
			const auto rect = circle(i);
			auto gradient = QLinearGradient(rect.topLeft(), rect.bottomRight());
			const auto &colors = presets[i];
			for (auto j = 0; j != int(colors.size()); ++j) {
				gradient.setColorAt(j / double(colors.size() - 1), colors[j]);
			}
			p.setBrush(gradient);
			p.drawEllipse(rect);
			if (state->look.image.isEmpty() && state->look.colors == colors) {
				p.setBrush(Qt::NoBrush);
				p.setPen(QPen(st::windowActiveTextFg->c, st::lineWidth * 2));
				p.drawEllipse(rect.marginsAdded(QMargins(3, 3, 3, 3)));
				p.setPen(Qt::NoPen);
			}
		}
	}, picker->lifetime());
	picker->events() | rpl::filter([](not_null<QEvent*> e) {
		return e->type() == QEvent::MouseButtonPress;
	}) | rpl::on_next([=](not_null<QEvent*> e) {
		const auto pos = static_cast<QMouseEvent*>(e.get())->pos();
		for (auto i = 0; i != int(presets.size()); ++i) {
			if (circle(i).contains(pos)) {
				state->look.colors = presets[i];
				state->look.image = QByteArray();
				changed();
				picker->update();
				return;
			}
		}
	}, picker->lifetime());

	// Свои цвета: «#1e3c72 #2a5298» (до четырёх).
	const auto custom = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		rpl::single(u"Свои цвета, например: #1e3c72 #2a5298 (до 4)"_q),
		QString()));
	custom->changes() | rpl::on_next([=] {
		auto colors = std::vector<QColor>();
		for (const auto &part : custom->getLastText().split(
				QRegularExpression(u"[\\s,;]+"_q),
				Qt::SkipEmptyParts)) {
			const auto color = QColor(part.startsWith('#') ? part : ('#' + part));
			if (color.isValid() && colors.size() < 4) {
				colors.push_back(color);
			}
		}
		if (!colors.empty()) {
			state->look.colors = colors;
			state->look.image = QByteArray();
			changed();
			picker->update();
		}
	}, custom->lifetime());

	const auto imageButton = box->addRow(object_ptr<Ui::SettingsButton>(
		box,
		rpl::single(u"Картинка из файла…"_q),
		st::settingsButtonNoIcon));
	imageButton->setClickedCallback([=] {
		FileDialog::GetOpenPath(
			box.get(),
			u"Картинка для фона чата"_q,
			FileDialog::ImagesFilter(),
			[=](FileDialog::OpenResult &&result) {
				const auto image = !result.remoteContent.isEmpty()
					? QImage::fromData(result.remoteContent)
					: !result.paths.isEmpty()
					? QImage(result.paths.front())
					: QImage();
				const auto bytes = PrepareImage(image);
				if (bytes.isEmpty()) {
					box->showToast(u"Не получилось открыть картинку."_q);
					return;
				}
				state->look.image = bytes;
				state->look.colors.clear();
				changed();
				picker->update();
			});
	});

	box->addButton(rpl::single(u"Сохранить"_q), [=] {
		SetChatLook(peer, state->look);
		box->closeBox();
	});
	box->addButton(rpl::single(u"Отмена"_q), [=] { box->closeBox(); });
	box->addLeftButton(rpl::single(u"Сбросить"_q), [=] {
		SetChatLook(peer, ChatLook());
		box->closeBox();
	});
	box->addLeftButton(rpl::single(u"Экспорт"_q), [=] {
		FileDialog::GetWritePath(
			box.get(),
			u"Сохранить фон чата"_q,
			u"Фон Nexgram (*.nexchat)"_q,
			u"background.nexchat"_q,
			[=](const QString &path) {
				auto file = QFile(path);
				if (file.open(QIODevice::WriteOnly)) {
					file.write(QJsonDocument(state->look.toJson()).toJson());
				}
			});
	});
	box->addLeftButton(rpl::single(u"Импорт"_q), [=] {
		FileDialog::GetOpenPath(
			box.get(),
			u"Открыть фон чата"_q,
			u"Фон Nexgram (*.nexchat);;Все файлы (*.*)"_q,
			[=](FileDialog::OpenResult &&result) {
				auto bytes = result.remoteContent;
				if (bytes.isEmpty() && !result.paths.isEmpty()) {
					auto file = QFile(result.paths.front());
					if (file.open(QIODevice::ReadOnly)) {
						bytes = file.read(2 * kMaxImage);
					}
				}
				const auto look = ChatLook::FromJson(
					QJsonDocument::fromJson(bytes).object());
				if (look.empty()) {
					box->showToast(u"В файле нет фона Nexgram."_q);
					return;
				}
				state->look = look;
				changed();
				picker->update();
			});
	});
}

bool OpenChatLookFile(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return false;
	}
	const auto look = ChatLook::FromJson(
		QJsonDocument::fromJson(file.read(2 * kMaxImage)).object());
	if (look.empty()) {
		return false;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Фон чата"_q));
		box->setWidth(st::boxWideWidth);
		const auto cache = box->lifetime().make_state<QImage>();
		const auto preview = box->addRow(object_ptr<Ui::RpWidget>(box));
		preview->resize(st::boxWideWidth, style::ConvertScale(200));
		preview->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(preview);
			PaintLook(p, preview->rect(), look, cache);
		}, preview->lifetime());
		box->addSkip(style::ConvertScale(12));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(u"Поставить этот фон чату «%1»? Увидишь его "
				"только ты."_q.arg(peer->name())),
			st::boxLabel));
		box->addButton(rpl::single(u"Поставить"_q), [=] {
			SetChatLook(peer, look);
			box->closeBox();
		});
		box->addButton(rpl::single(u"Отмена"_q), [=] { box->closeBox(); });
	}));
	return true;
}

} // namespace Nexgram

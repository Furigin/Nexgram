// Nexgram: интерфейс кастомизации профилей. См. nexgram_profile_ui.h.
#include "nexgram/nexgram_profile_ui.h"

#include "nexgram/nexgram_card.h"
#include "nexgram/nexgram_profiles.h"
#include "discord/discord_backend.h"
#include "api/api_peer_colors.h"
#include "apiwrap.h"
#include "core/file_utilities.h"
#include "data/data_peer_colors.h"
#include "data/data_star_gift.h"
#include "info/peer_gifts/info_peer_gifts_common.h"
#include "ui/chat/chat_style.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/wrap/slide_wrap.h"
#include "data/data_document.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "info/profile/info_profile_emoji_status_panel.h"
#include "main/main_session.h"
#include "settings.h"
#include "ui/basic_click_handlers.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_blocks.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_credits.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QBuffer>
#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QDir>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtGui/QDesktopServices>
#include <QtWidgets/QTextBrowser>

namespace Nexgram {
namespace {

constexpr auto kAvatarSide = 256;

// Карточка профиля: обычный HTML/CSS, но без скриптов (их в QTextBrowser
// нет вообще) и без загрузки чего-либо извне — только встроенные картинки
// data:. Иначе чужая карточка могла бы узнавать твой IP при открытии профиля.
class SafeCard final : public QTextBrowser {
public:
	using QTextBrowser::QTextBrowser;

	QVariant loadResource(int type, const QUrl &url) override {
		if (url.scheme() == u"data"_q) {
			return QTextBrowser::loadResource(type, url);
		}
		return QVariant();
	}
};

[[nodiscard]] QByteArray PrepareAvatar(const QImage &source) {
	if (source.isNull()) {
		return {};
	}
	const auto side = std::min(source.width(), source.height());
	const auto square = source.copy(
		(source.width() - side) / 2,
		(source.height() - side) / 2,
		side,
		side).scaled(
			kAvatarSide,
			kAvatarSide,
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
	auto bytes = QByteArray();
	auto buffer = QBuffer(&bytes);
	buffer.open(QIODevice::WriteOnly);
	square.save(&buffer, "PNG");
	return bytes;
}

// Обложка шапки профиля: до 1280×480, JPEG, не больше ~400 КБ.
[[nodiscard]] QByteArray PrepareCover(const QImage &source) {
	if (source.isNull()) {
		return {};
	}
	const auto image = source.scaled(
		QSize(1280, 480),
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
	for (auto quality = 88; quality >= 40; quality -= 12) {
		auto bytes = QByteArray();
		auto buffer = QBuffer(&bytes);
		buffer.open(QIODevice::WriteOnly);
		image.save(&buffer, "JPG", quality);
		if (bytes.size() <= 400 * 1024) {
			return bytes;
		}
	}
	return {};
}

// Палитра: ряд цветных кружков. Первый, перечёркнутый, — «не менять».
class ColorPicker final : public Ui::RpWidget {
public:
	ColorPicker(
		QWidget *parent,
		std::vector<int> indices,
		Fn<std::vector<QColor>(int)> colorsFor,
		int selected)
	: RpWidget(parent)
	, _colorsFor(std::move(colorsFor))
	, _selected(selected) {
		_indices.push_back(-1);
		_indices.insert(end(_indices), begin(indices), end(indices));
		setCursor(style::cur_pointer);
	}

	[[nodiscard]] int selected() const {
		return _selected;
	}
	void setSelected(int index) {
		_selected = index;
		update();
	}
	[[nodiscard]] rpl::producer<> changes() const {
		return _changes.events();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto rows = (int(_indices.size()) + perRow(newWidth) - 1)
			/ perRow(newWidth);
		return rows * step() + padding();
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		PainterHighQualityEnabler hq(p);
		for (auto i = 0; i != int(_indices.size()); ++i) {
			const auto rect = circle(i);
			const auto index = _indices[i];
			if (index == _selected) {
				p.setPen(QPen(st::windowActiveTextFg->c, st::lineWidth * 2));
				p.setBrush(Qt::NoBrush);
				p.drawEllipse(rect.marginsAdded(QMargins(3, 3, 3, 3)));
			}
			p.setPen(Qt::NoPen);
			if (index < 0) {
				p.setPen(QPen(st::windowSubTextFg->c, st::lineWidth * 2));
				p.drawEllipse(rect);
				p.drawLine(rect.topRight(), rect.bottomLeft());
				continue;
			}
			const auto colors = _colorsFor(index);
			if (colors.empty()) {
				p.setBrush(st::windowSubTextFg);
				p.drawEllipse(rect);
			} else if (colors.size() == 1) {
				p.setBrush(colors.front());
				p.drawEllipse(rect);
			} else {
				// Двух-/трёхцветные — половинками, как в Telegram.
				p.setBrush(colors[0]);
				p.drawPie(rect, 45 * 16, 180 * 16);
				p.setBrush(colors[1]);
				p.drawPie(rect, 225 * 16, 180 * 16);
			}
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		for (auto i = 0; i != int(_indices.size()); ++i) {
			if (circle(i).marginsAdded(QMargins(4, 4, 4, 4)).contains(
					e->pos())) {
				setSelected(_indices[i]);
				_changes.fire({});
				return;
			}
		}
	}

private:
	[[nodiscard]] int size() const {
		return style::ConvertScale(28);
	}
	[[nodiscard]] int step() const {
		return size() + style::ConvertScale(10);
	}
	[[nodiscard]] int padding() const {
		return style::ConvertScale(6);
	}
	[[nodiscard]] int perRow(int width) const {
		return std::max((width - 2 * padding()) / step(), 1);
	}
	[[nodiscard]] QRect circle(int i) const {
		const auto columns = perRow(width());
		return QRect(
			padding() + (i % columns) * step(),
			padding() + (i / columns) * step(),
			size(),
			size());
	}

	std::vector<int> _indices;
	Fn<std::vector<QColor>(int)> _colorsFor;
	rpl::event_stream<> _changes;
	int _selected = -1;

};

// «Мои стили» — файлы .nexstyle в tdata/nexgram/styles.
[[nodiscard]] QString StylesFolder() {
	return cWorkingDir() + u"tdata/nexgram/styles/"_q;
}

struct SavedStyle {
	QString path;
	QString title;
	ProfileStyle style;
};

[[nodiscard]] std::vector<SavedStyle> SavedStyles() {
	auto result = std::vector<SavedStyle>();
	const auto files = QDir(StylesFolder()).entryInfoList(
		{ u"*.nexstyle"_q },
		QDir::Files,
		QDir::Time | QDir::Reversed);
	for (const auto &info : files) {
		auto file = QFile(info.absoluteFilePath());
		if (file.open(QIODevice::ReadOnly) && result.size() < 30) {
			const auto json = QJsonDocument::fromJson(file.readAll()).object();
			result.push_back({
				.path = info.absoluteFilePath(),
				.title = json.value(u"title"_q).toString(
					info.completeBaseName()),
				.style = ProfileStyle::FromJson(json),
			});
		}
	}
	return result;
}

void SaveStyle(const QString &title, const ProfileStyle &style) {
	auto json = style.toJson();
	json.insert(u"title"_q, title.left(30));
	QDir().mkpath(StylesFolder());
	auto file = QFile(StylesFolder()
		+ QString::number(QDateTime::currentMSecsSinceEpoch())
		+ u".nexstyle"_q);
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(json).toJson());
	}
}

[[nodiscard]] QImage StyleThumbnail(const ProfileStyle &style) {
	const auto cover = QImage::fromData(style.cover);
	return cover.isNull()
		? RenderPreset(Presets().front(), QSize(320, 160))
		: cover.scaled(
			QSize(480, 180),
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
}

// Плитки стилей по три в ряд. У своих в углу крестик — удалить.
class StylePicker final : public Ui::RpWidget {
public:
	struct Item {
		QString title;
		QImage image;
		bool removable = false;
	};

	StylePicker(QWidget *parent, std::vector<Item> items)
	: RpWidget(parent)
	, _items(std::move(items)) {
		setCursor(style::cur_pointer);
	}

	void setItems(std::vector<Item> items) {
		_items = std::move(items);
		resizeToWidth(width());
		update();
	}
	[[nodiscard]] rpl::producer<int> chosen() const {
		return _chosen.events();
	}
	[[nodiscard]] rpl::producer<int> removed() const {
		return _removed.events();
	}

private:
	[[nodiscard]] QRect tile(int i) const {
		const auto skip = style::ConvertScale(8);
		const auto w = (width() - 2 * skip) / 3;
		const auto h = style::ConvertScale(58);
		return QRect((i % 3) * (w + skip), (i / 3) * (h + skip), w, h);
	}
	[[nodiscard]] QRect cross(int i) const {
		const auto size = style::ConvertScale(20);
		const auto rect = tile(i);
		return QRect(rect.x() + rect.width() - size, rect.y(), size, size);
	}
	int resizeGetHeight(int newWidth) override {
		const auto rows = (int(_items.size()) + 2) / 3;
		return rows
			? (rows * style::ConvertScale(66) - style::ConvertScale(8))
			: 0;
	}
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		for (auto i = 0; i != int(_items.size()); ++i) {
			const auto &item = _items[i];
			const auto rect = tile(i);
			auto path = QPainterPath();
			path.addRoundedRect(rect, st::boxRadius, st::boxRadius);
			p.save();
			p.setClipPath(path);
			const auto size = item.image.size().scaled(
				rect.size(),
				Qt::KeepAspectRatioByExpanding);
			p.drawImage(QRect(rect.topLeft(), size), item.image);
			p.fillRect(rect, QColor(0, 0, 0, 60));
			p.setPen(Qt::white);
			p.setFont(st::semiboldFont);
			p.drawText(
				rect,
				Qt::AlignCenter,
				st::semiboldFont->elided(
					item.title,
					rect.width() - style::ConvertScale(16)));
			if (item.removable) {
				const auto place = QRectF(cross(i)).marginsRemoved(
					QMarginsF(6, 6, 6, 6));
				p.setPen(QPen(Qt::white, style::ConvertScale(2)));
				p.drawLine(place.topLeft(), place.bottomRight());
				p.drawLine(place.topRight(), place.bottomLeft());
			}
			p.restore();
		}
	}
	void mousePressEvent(QMouseEvent *e) override {
		for (auto i = 0; i != int(_items.size()); ++i) {
			if (_items[i].removable && cross(i).contains(e->pos())) {
				_removed.fire_copy(i);
				return;
			} else if (tile(i).contains(e->pos())) {
				_chosen.fire_copy(i);
				return;
			}
		}
	}

	std::vector<Item> _items;
	rpl::event_stream<int> _chosen;
	rpl::event_stream<int> _removed;

};

[[nodiscard]] std::vector<StylePicker::Item> PresetItems() {
	auto result = std::vector<StylePicker::Item>();
	for (const auto &preset : Presets()) {
		result.push_back({
			preset.title,
			RenderPreset(preset, QSize(320, 160)),
		});
	}
	return result;
}

[[nodiscard]] std::vector<StylePicker::Item> SavedItems() {
	auto result = std::vector<StylePicker::Item>();
	for (const auto &saved : SavedStyles()) {
		result.push_back({ saved.title, StyleThumbnail(saved.style), true });
	}
	return result;
}

// Живые образцы: анимации обложки (плитками) или рамки (кружками).
class LivePicker final : public Ui::RpWidget {
public:
	using Paint = Fn<void(QPainter &p, QRect rect, int index)>;

	struct Args {
		int count = 0;
		int columns = 3;
		int height = 0; // одной ячейки
		Paint paint;
		Fn<QString(int)> title;
		int selected = 0;
	};

	LivePicker(QWidget *parent, Args &&args)
	: RpWidget(parent)
	, _args(std::move(args)) {
		setCursor(style::cur_pointer);
		Animate(this, [] { return true; });
	}

	[[nodiscard]] int selected() const {
		return _args.selected;
	}
	void setSelected(int index) {
		_args.selected = index;
		update();
	}
	[[nodiscard]] rpl::producer<> changes() const {
		return _changes.events();
	}

private:
	[[nodiscard]] int skip() const {
		return style::ConvertScale(8);
	}
	[[nodiscard]] QRect cell(int i) const {
		const auto w = (width() - (_args.columns - 1) * skip())
			/ _args.columns;
		return QRect(
			(i % _args.columns) * (w + skip()),
			(i / _args.columns) * (_args.height + skip()),
			w,
			_args.height);
	}
	int resizeGetHeight(int newWidth) override {
		const auto rows = (_args.count + _args.columns - 1) / _args.columns;
		return rows * (_args.height + skip()) - skip();
	}
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto radius = st::boxRadius;
		for (auto i = 0; i != _args.count; ++i) {
			const auto rect = cell(i);
			auto path = QPainterPath();
			path.addRoundedRect(rect, radius, radius);
			p.save();
			p.setClipPath(path);
			auto gradient = QLinearGradient(rect.topLeft(), rect.bottomRight());
			gradient.setColorAt(0., QColor(0x3a, 0x2a, 0x68));
			gradient.setColorAt(1., QColor(0x1d, 0x4e, 0x78));
			p.fillRect(rect, gradient);
			_args.paint(p, rect, i);
			p.restore();
			if (i == _args.selected) {
				const auto line = style::ConvertScale(2);
				p.setPen(QPen(st::windowActiveTextFg->c, line));
				p.setBrush(Qt::NoBrush);
				p.drawRoundedRect(
					QRectF(rect).marginsRemoved(QMarginsF(
						line / 2.,
						line / 2.,
						line / 2.,
						line / 2.)),
					radius,
					radius);
			}
			p.setPen(Qt::white);
			p.setFont(st::normalFont);
			p.drawText(
				rect.marginsRemoved({ 0, 0, 0, style::ConvertScale(6) }),
				Qt::AlignHCenter | Qt::AlignBottom,
				st::normalFont->elided(
					_args.title(i),
					rect.width() - style::ConvertScale(8)));
		}
	}
	void mousePressEvent(QMouseEvent *e) override {
		for (auto i = 0; i != _args.count; ++i) {
			if (cell(i).contains(e->pos())) {
				setSelected(i);
				_changes.fire({});
				return;
			}
		}
	}

	Args _args;
	rpl::event_stream<> _changes;

};

[[nodiscard]] object_ptr<LivePicker> MakeEffectPicker(
		QWidget *parent,
		Effect selected) {
	return object_ptr<LivePicker>(parent, LivePicker::Args{
		.count = int(Effect::Count),
		.columns = 3,
		.height = style::ConvertScale(64),
		.paint = [](QPainter &p, QRect rect, int index) {
			PaintEffect(p, rect, Effect(index), crl::now());
		},
		.title = [](int index) { return EffectTitle(Effect(index)); },
		.selected = int(selected),
	});
}

[[nodiscard]] object_ptr<LivePicker> MakeFramePicker(
		QWidget *parent,
		QImage userpic,
		Frame selected) {
	return object_ptr<LivePicker>(parent, LivePicker::Args{
		.count = int(Frame::Count),
		.columns = 4,
		.height = style::ConvertScale(84),
		.paint = [=](QPainter &p, QRect rect, int index) {
			const auto size = style::ConvertScale(38);
			const auto place = QRect(
				rect.x() + (rect.width() - size) / 2,
				rect.y() + style::ConvertScale(14),
				size,
				size);
			auto circle = QPainterPath();
			circle.addEllipse(place);
			p.save();
			p.setClipPath(circle, Qt::IntersectClip);
			p.drawImage(place, userpic);
			p.restore();
			PaintFrame(p, place, Frame(index), crl::now());
		},
		.title = [](int index) { return FrameTitle(Frame(index)); },
		.selected = int(selected),
	});
}

[[nodiscard]] QString NightLabel(const NightStyle &night) {
	return night.enabled
		? u"с %1:00 до %2:00"_q.arg(night.from).arg(night.till)
		: u"выключен"_q;
}

} // namespace

ProfileStyle StyleFromPreset(
		const Preset &preset,
		ProfileStyle base) {
	base.cover = PrepareCover(RenderPreset(preset, QSize(1280, 480)));
	base.suffix = preset.suffix;
	base.color = preset.nameColor;
	base.live = preset.live;
	return base;
}

void AddPresetGrid(not_null<Ui::GenericBox*> box, Fn<void(int)> chosen) {
	const auto grid = box->addRow(
		object_ptr<StylePicker>(box, PresetItems()));
	grid->chosen() | rpl::on_next(chosen, grid->lifetime());
}

void AddBoxButton(
		not_null<Ui::GenericBox*> box,
		const QString &text,
		Fn<void()> callback) {
	box->addRow(
		object_ptr<Ui::SettingsButton>(
			box,
			rpl::single(text),
			st::settingsButtonNoIcon),
		style::margins())->setClickedCallback(std::move(callback));
}

void NightBox(
		not_null<Ui::GenericBox*> box,
		not_null<UserData*> user,
		Fn<void()> changed) {
	const auto profiles = Profiles::Find(&user->session());
	if (!profiles) {
		return;
	}
	struct State {
		ProfileStyle style;
		Card card;
	};
	const auto state = box->lifetime().make_state<State>();
	const auto night = profiles->night();
	state->style = night.style.empty()
		? StyleFromPreset(Presets()[7], ProfileStyle()) // «Полночь»
		: night.style;

	box->setTitle(rpl::single(u"Ночной стиль"_q));
	box->setWidth(st::boxWideWidth);
	const auto enabled = box->addRow(object_ptr<Ui::Checkbox>(
		box,
		u"Менять стиль на ночь"_q,
		night.enabled || night.style.empty(),
		st::defaultBoxCheckbox));
	box->addSkip(style::ConvertScale(12));

	const auto preview = box->addRow(object_ptr<Ui::RpWidget>(box));
	preview->resize(st::boxWideWidth, style::ConvertScale(132));
	const auto refresh = [=] {
		state->card = MakeCard(
			user,
			state->style.withIdentityOf(profiles->own()));
		preview->update();
	};
	refresh();
	preview->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(preview);
		PaintCard(p, preview->rect(), state->card, crl::now());
	}, preview->lifetime());
	Animate(preview, [=] { return state->card.live.any(); });
	box->addSkip(style::ConvertScale(12));

	const auto hours = [&](const QString &text, int value) {
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(text),
			QString::number(value)));
		field->setMaxLength(2);
		return field;
	};
	const auto from = hours(u"С какого часа (0–23)"_q, night.from);
	const auto till = hours(u"До какого часа (0–23)"_q, night.till);
	box->addSkip(style::ConvertScale(12));

	const auto presets = box->addRow(
		object_ptr<StylePicker>(box, PresetItems()));
	presets->chosen() | rpl::on_next([=](int index) {
		state->style = StyleFromPreset(Presets()[index], ProfileStyle());
		refresh();
	}, box->lifetime());

	// «Мои стили» здесь только выбираются, удалять их — в окне профиля.
	auto items = SavedItems();
	if (!items.empty()) {
		for (auto &item : items) {
			item.removable = false;
		}
		box->addSkip(style::ConvertScale(12));
		const auto saved = box->addRow(
			object_ptr<StylePicker>(box, std::move(items)));
		saved->chosen() | rpl::on_next([=](int index) {
			const auto list = SavedStyles();
			if (index < int(list.size())) {
				state->style = list[index].style;
				refresh();
			}
		}, box->lifetime());
	}

	const auto hour = [](not_null<Ui::InputField*> field) {
		auto ok = false;
		const auto value = field->getLastText().trimmed().toInt(&ok);
		return (ok && value >= 0 && value <= 23) ? value : -1;
	};
	box->addButton(rpl::single(u"Сохранить"_q), [=] {
		if (hour(from) < 0) {
			from->showError();
		} else if (hour(till) < 0 || hour(till) == hour(from)) {
			till->showError();
		} else {
			profiles->setNight({
				.enabled = enabled->checked(),
				.from = hour(from),
				.till = hour(till),
				.style = state->style,
			});
			changed();
			box->closeBox();
		}
	});
	box->addButton(rpl::single(u"Отмена"_q), [=] { box->closeBox(); });
}

namespace {

void StyleTitleBox(not_null<Ui::GenericBox*> box, Fn<void(QString)> done) {
	box->setTitle(rpl::single(u"Название стиля"_q));
	const auto field = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		rpl::single(u"Например, Зима"_q),
		QString()));
	field->setMaxLength(30);
	box->setFocusCallback([=] { field->setFocusFast(); });
	const auto submit = [=] {
		const auto title = field->getLastText().trimmed();
		if (title.isEmpty()) {
			field->showError();
			return;
		}
		done(title);
		box->closeBox();
	};
	field->submits() | rpl::on_next(submit, field->lifetime());
	box->addButton(rpl::single(u"Сохранить"_q), submit);
	box->addButton(rpl::single(u"Отмена"_q), [=] { box->closeBox(); });
}

// Окно выбора подарков для витрины (до 30, только отображение).
void GiftsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		std::vector<uint64> selected,
		Fn<void(std::vector<uint64>)> done) {
	using namespace Info::PeerGifts;
	const auto session = &controller->session();
	const auto profiles = Profiles::Find(session);
	if (!profiles) {
		return;
	}
	struct State {
		explicit State(not_null<Main::Session*> session)
		: delegate(session, GiftButtonMode::Full) {
		}
		Delegate delegate;
		std::vector<std::unique_ptr<GiftButton>> buttons;
		std::vector<uint64> selected;
		rpl::variable<QString> counter;
	};
	const auto state = box->lifetime().make_state<State>(session);
	state->selected = std::move(selected);
	const auto counterText = [=] {
		return u"Выбрано: %1 из 30. Нажми на подарок, чтобы добавить "
			"или убрать. Видно у тебя и у пользователей Nexgram."_q.arg(
				state->selected.size());
	};
	state->counter = counterText();

	box->setTitle(rpl::single(u"Подарки в витрине"_q));
	box->setWidth(st::boxWideWidth);
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		state->counter.value(),
		st::boxDividerLabel));
	const auto grid = box->addRow(
		object_ptr<Ui::RpWidget>(box),
		style::margins());

	const auto rebuild = [=] {
		state->buttons.clear();
		const auto &catalog = profiles->giftCatalog();
		const auto single = state->delegate.buttonSize();
		const auto extend = st::defaultDropdownMenu.wrap.shadow.extend;
		const auto skip = st::giftBoxGiftSkip;
		const auto padding = st::giftBoxPadding;
		const auto available = st::boxWideWidth
			- padding.left()
			- padding.right();
		const auto perRow = std::max(
			(available + skip.x()) / (single.width() + skip.x()),
			1);
		auto index = 0;
		for (const auto &gift : catalog) {
			auto button = std::make_unique<GiftButton>(grid, &state->delegate);
			const auto raw = button.get();
			raw->setDescriptor(
				GiftTypeStars{ .info = gift },
				GiftButtonMode::Full);
			raw->setGeometry(
				QRect(
					QPoint(
						padding.left()
							+ (index % perRow) * (single.width() + skip.x()),
						(index / perRow) * (single.height() + skip.y())),
					single),
				extend);
			raw->toggleSelected(
				ranges::contains(state->selected, gift.id),
				GiftSelectionMode::Border,
				anim::type::instant);
			const auto id = gift.id;
			raw->setClickedCallback([=] {
				auto &list = state->selected;
				const auto i = ranges::find(list, id);
				if (i != end(list)) {
					list.erase(i);
					raw->toggleSelected(false);
				} else if (list.size() < 30) {
					list.push_back(id);
					raw->toggleSelected(true);
				}
				state->counter = counterText();
			});
			raw->show();
			state->buttons.push_back(std::move(button));
			++index;
		}
		const auto rows = (index + perRow - 1) / perRow;
		grid->resize(
			st::boxWideWidth,
			std::max(rows * (single.height() + skip.y()), 1));
		if (catalog.empty()) {
			state->counter = u"Каталог подарков ещё загружается…"_q;
		} else {
			state->counter = counterText();
		}
	};
	profiles->giftCatalogUpdated(
	) | rpl::on_next(rebuild, grid->lifetime());
	profiles->requestGiftCatalog();
	rebuild();

	box->addButton(rpl::single(u"Готово"_q), [=] {
		done(state->selected);
		box->closeBox();
	});
	box->addButton(rpl::single(u"Отмена"_q), [=] { box->closeBox(); });
}

// Строка «Слушает» в профиле: обложка трека слева, название справа.
void AddNowPlayingRow(
		not_null<Ui::VerticalLayout*> layout,
		not_null<Profiles*> profiles,
		UserId userId) {
	struct State {
		rpl::variable<QString> text;
		QImage cover;
	};
	const auto wrap = layout->add(object_ptr<Ui::SlideWrap<Ui::RpWidget>>(
		layout,
		object_ptr<Ui::RpWidget>(layout)));
	const auto row = wrap->entity();
	const auto state = row->lifetime().make_state<State>();
	const auto side = style::ConvertScale(44);
	const auto padding = st::boxRowPadding;
	row->resize(row->width(), side + style::ConvertScale(12));

	const auto title = Ui::CreateChild<Ui::FlatLabel>(
		row,
		rpl::single(u"Слушает сейчас"_q),
		st::defaultFlatLabel);
	title->setTextColorOverride(st::windowSubTextFg->c);
	const auto track = Ui::CreateChild<Ui::FlatLabel>(
		row,
		state->text.value(),
		st::defaultFlatLabel);

	const auto refresh = [=] {
		state->text = profiles->nowPlaying(userId);
		const auto bytes = profiles->nowPlayingCover(userId);
		state->cover = bytes.isEmpty() ? QImage() : QImage::fromData(bytes);
		row->update();
	};
	row->widthValue() | rpl::on_next([=](int width) {
		const auto left = padding.left() + side + style::ConvertScale(12);
		const auto available = std::max(width - left - padding.right(), 10);
		title->resizeToWidth(available);
		track->resizeToWidth(available);
		title->moveToLeft(left, style::ConvertScale(6));
		track->moveToLeft(left, style::ConvertScale(6) + title->height());
	}, row->lifetime());
	row->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(row);
		auto hq = PainterHighQualityEnabler(p);
		const auto rect = QRect(
			padding.left(),
			style::ConvertScale(6),
			side,
			side);
		auto path = QPainterPath();
		path.addRoundedRect(rect, side / 6., side / 6.);
		if (state->cover.isNull()) {
			p.fillPath(path, st::windowBgOver);
			p.setPen(st::windowSubTextFg);
			p.drawText(rect, Qt::AlignCenter, u"🎵"_q);
		} else {
			p.setClipPath(path);
			p.drawImage(rect, state->cover);
		}
	}, row->lifetime());

	wrap->toggleOn(state->text.value() | rpl::map([](const QString &text) {
		return !text.isEmpty();
	}), anim::type::instant);
	profiles->updated(
	) | rpl::filter([=](UserId id) {
		return id == userId;
	}) | rpl::on_next(refresh, row->lifetime());
	refresh();
}

} // namespace

void AddProfileBlock(
		Ui::VerticalBlocks &blocks,
		not_null<Window::SessionController*> controller,
		not_null<UserData*> user) {
	const auto profiles = Profiles::Find(&user->session());
	if (!profiles) {
		return;
	}
	const auto userId = peerToUser(user->id);
	profiles->requestSynced({ userId });

	auto content = object_ptr<Ui::VerticalLayout>(blocks.layout());
	const auto layout = content.data();

	// «Слушает…» с обложкой трека.
	AddNowPlayingRow(layout, profiles, userId);

	// Чем занят в Discord и твоя заметка о пользователе.
	const auto infoText = [=] {
		auto lines = QStringList();
		const auto activity = profiles->activity(userId);
		if (!activity.isEmpty()) {
			lines.push_back(activity);
		}
		const auto note = profiles->note(userId);
		if (!note.isEmpty()) {
			lines.push_back(u"📝 Заметка: "_q + note);
		}
		return lines.join('\n');
	};
	const auto info = layout->lifetime().make_state<rpl::variable<QString>>(
		infoText());
	const auto infoWrap = layout->add(
		object_ptr<Ui::SlideWrap<Ui::FlatLabel>>(
			layout,
			object_ptr<Ui::FlatLabel>(
				layout,
				info->value(),
				st::defaultFlatLabel),
			st::boxRowPadding));
	infoWrap->toggleOn(info->value() | rpl::map([](const QString &text) {
		return !text.isEmpty();
	}), anim::type::instant);
	profiles->updated(
	) | rpl::filter([=](UserId id) {
		return id == userId;
	}) | rpl::on_next([=] {
		*info = infoText();
	}, infoWrap->lifetime());

	// HTML-карточка (если есть).
	const auto cardWrap = layout->add(object_ptr<Ui::RpWidget>(layout));
	const auto card = Ui::CreateChild<SafeCard>(cardWrap);
	card->setOpenLinks(false);
	card->setFrameShape(QFrame::NoFrame);
	card->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	card->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	card->setStyleSheet(u"QTextBrowser { background: transparent; }"_q);
	const auto relayout = [=](int width) {
		const auto html = profiles->style(userId).value_or(
			ProfileStyle()).cardHtml;
		if (html.isEmpty()) {
			cardWrap->resize(width, 0);
			card->hide();
			return;
		}
		card->show();
		const auto margin = st::settingsButtonNoIcon.padding.left();
		const auto inner = std::max(width - 2 * margin, 50);
		card->document()->setTextWidth(inner);
		const auto height = int(std::ceil(card->document()->size().height()));
		card->setGeometry(margin, 0, inner, height);
		cardWrap->resize(width, height);
	};
	const auto refresh = [=] {
		const auto html = profiles->style(userId).value_or(
			ProfileStyle()).cardHtml;
		card->setHtml(html);
		relayout(cardWrap->width());
	};
	cardWrap->widthValue() | rpl::on_next(relayout, cardWrap->lifetime());
	profiles->updated(
	) | rpl::filter([=](UserId id) {
		return id == userId;
	}) | rpl::on_next([=] {
		refresh();
	}, cardWrap->lifetime());
	refresh();

	// Кнопка «Оформление».
	const auto self = (userId == user->session().userId());
	const auto button = layout->add(object_ptr<Ui::SettingsButton>(
		layout,
		rpl::single(self
			? u"Моё оформление (Nexgram)"_q
			: u"Оформление (Nexgram, видишь только ты)"_q),
		st::settingsButtonNoIcon));
	button->setClickedCallback([=] {
		controller->show(Box(StyleBox, controller, user));
	});

	blocks.addSeparator();
	blocks.add(std::move(content));
}

void StyleBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		not_null<UserData*> user) {
	const auto profiles = Profiles::Find(&user->session());
	if (!profiles) {
		return;
	}
	const auto userId = peerToUser(user->id);
	const auto self = (userId == user->session().userId());
	struct State {
		ProfileStyle style; // то, что не хранится в полях ввода
		Info::Profile::EmojiStatusPanel panel;
		Card card;
		rpl::variable<QString> avatar;
		rpl::variable<QString> gif;
		rpl::variable<QString> cover;
		rpl::variable<QString> gifts;
		Fn<void()> refresh; // перерисовать превью
	};
	const auto state = box->lifetime().make_state<State>();
	state->style = self ? profiles->own() : profiles->local(userId);

	box->setTitle(rpl::single(self
		? u"Мой профиль"_q
		: (u"Оформление: "_q + user->name())));
	box->setWidth(st::boxWideWidth);

	// Превью закреплено сверху и меняется на ходу.
	const auto preview = box->setPinnedToTopContent(
		object_ptr<Ui::RpWidget>(box));
	preview->resize(st::boxWideWidth, style::ConvertScale(140));
	preview->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(preview);
		PaintCard(
			p,
			preview->rect().marginsRemoved({
				st::boxRowPadding.left(),
				0,
				st::boxRowPadding.right(),
				style::ConvertScale(8),
			}),
			state->card,
			crl::now());
	}, preview->lifetime());
	Animate(preview, [=] { return state->card.live.any(); });

	const auto title = [&](const QString &text) {
		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				rpl::single(text),
				st::defaultSubsectionTitle),
			st::boxRowPadding + style::margins(
				0,
				style::ConvertScale(18),
				0,
				style::ConvertScale(6)));
	};
	const auto hint = [&](const QString &text) {
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(text),
			st::boxDividerLabel));
	};
	const auto field = [&](
			const QString &placeholder,
			const QString &value,
			bool multiline = false) {
		return box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			(multiline
				? Ui::InputField::Mode::MultiLine
				: Ui::InputField::Mode::SingleLine),
			rpl::single(placeholder),
			value));
	};
	// Кнопка «Название … состояние» на всю ширину.
	const auto button = [&](
			const QString &text,
			rpl::producer<QString> label,
			Fn<void()> callback) {
		const auto result = box->addRow(
			object_ptr<Ui::SettingsButton>(
				box,
				std::move(label) | rpl::map([=](const QString &value) {
					return value.isEmpty() ? text : (text + u": "_q + value);
				}),
				st::settingsButtonNoIcon),
			style::margins());
		result->setClickedCallback(std::move(callback));
		return result;
	};
	const auto pickImage = [=](const QString &title, Fn<void(QImage)> done) {
		FileDialog::GetOpenPath(
			box.get(),
			title,
			FileDialog::ImagesFilter(),
			crl::guard(box, [=](FileDialog::OpenResult &&result) {
				const auto image = !result.remoteContent.isEmpty()
					? QImage::fromData(result.remoteContent)
					: !result.paths.isEmpty()
					? QImage(result.paths.front())
					: QImage();
				if (image.isNull()) {
					box->showToast(u"Не получилось открыть картинку."_q);
				} else {
					done(image);
				}
			}));
	};
	const auto chosen = [](bool has) {
		return has ? u"выбрана"_q : u"нет"_q;
	};
	const auto updateLabels = [=] {
		const auto &style = state->style;
		state->avatar = chosen(!style.avatar.isEmpty());
		state->cover = chosen(!style.cover.isEmpty());
		state->gif = style.avatarGif.isEmpty()
			? u"нет"_q
			: u"%1 КБ"_q.arg(style.avatarGif.size() / 1024);
		state->gifts = style.gifts.empty()
			? u"нет"_q
			: QString::number(style.gifts.size());
	};
	updateLabels();

	box->addSkip(style::ConvertScale(12));
	hint(self
		? u"Так тебя видят друзья с Nexgram, если включено «Показать "
			"друзьям». Остальные и серверы Telegram ничего не заметят."_q
		: u"Это видишь только ты."_q);

	// --- Готовые стили ------------------------------------------------------
	title(u"Готовые стили"_q);
	const auto presets = box->addRow(
		object_ptr<StylePicker>(box, PresetItems()));
	auto randomClicks = box->lifetime().make_state<rpl::event_stream<>>();
	button(u"Случайный стиль"_q, rpl::single(QString()), [=] {
		randomClicks->fire({});
	});

	title(u"Мои стили"_q);
	const auto saved = box->addRow(
		object_ptr<StylePicker>(box, SavedItems()));
	auto saveClicks = box->lifetime().make_state<rpl::event_stream<>>();
	button(u"Сохранить текущий в «Мои стили»"_q, rpl::single(QString()), [=] {
		saveClicks->fire({});
	});

	// --- Анимация ------------------------------------------------------------
	title(u"Анимация обложки"_q);
	const auto effect = box->addRow(
		MakeEffectPicker(box, state->style.live.effect));
	title(u"Рамка аватарки"_q);
	const auto frame = box->addRow(MakeFramePicker(
		box,
		MakeCard(user, state->style).userpic,
		state->style.live.frame));
	if (self) {
		const auto label = box->lifetime().make_state<
			rpl::variable<QString>
		>(NightLabel(profiles->night()));
		button(u"Ночной стиль"_q, label->value(), [=] {
			box->uiShow()->showBox(Box(NightBox, user, crl::guard(box, [=] {
				*label = NightLabel(profiles->night());
			})));
		});
	}

	// --- Имя -----------------------------------------------------------------
	title(u"Имя и о себе"_q);
	const auto name = field(u"Имя (пусто — настоящее)"_q, state->style.name);
	const auto suffix = field(
		u"Символы после имени: ⚡ ★ 👑"_q,
		state->style.suffix);
	const auto about = field(u"О себе"_q, state->style.about, true);
	const auto note = self
		? nullptr
		: field(
			u"Заметка о человеке (видишь только ты)"_q,
			profiles->note(userId),
			true);

	// --- Картинки --------------------------------------------------------------
	title(u"Картинки"_q);
	button(u"Аватарка"_q, state->avatar.value(), [=] {
		pickImage(u"Картинка для аватарки"_q, [=](QImage image) {
			state->style.avatar = PrepareAvatar(image);
			updateLabels();
			state->refresh();
		});
	});
	// GIF крутится в шапке профиля, первый кадр — обычная аватарка.
	button(u"Анимированная аватарка (GIF)"_q, state->gif.value(), [=] {
		FileDialog::GetOpenPath(
			box.get(),
			u"GIF для аватарки"_q,
			u"GIF (*.gif)"_q,
			crl::guard(box, [=](FileDialog::OpenResult &&result) {
				constexpr auto kLimit = 800 * 1024;
				auto bytes = result.remoteContent;
				if (bytes.isEmpty() && !result.paths.isEmpty()) {
					auto file = QFile(result.paths.front());
					if (file.open(QIODevice::ReadOnly)) {
						bytes = file.read(kLimit + 1);
					}
				}
				const auto first = QImage::fromData(bytes, "GIF");
				if (bytes.size() > kLimit) {
					box->showToast(u"GIF больше 800 КБ. Сожми его, "
						"например на ezgif.com, и выбери снова."_q);
				} else if (first.isNull()) {
					box->showToast(u"Это не GIF."_q);
				} else {
					state->style.avatarGif = bytes;
					state->style.avatar = PrepareAvatar(first);
					updateLabels();
					state->refresh();
				}
			}));
	});
	button(u"Обложка профиля"_q, state->cover.value(), [=] {
		pickImage(u"Картинка для обложки"_q, [=](QImage image) {
			state->style.cover = PrepareCover(image);
			updateLabels();
			state->refresh();
		});
	});
	button(u"Убрать все картинки"_q, rpl::single(QString()), [=] {
		state->style.avatar = QByteArray();
		state->style.avatarGif = QByteArray();
		state->style.cover = QByteArray();
		updateLabels();
		state->refresh();
	});

	// --- Цвета и узоры -----------------------------------------------------------
	// Цвет имени: 7 простых + 7 двухцветных + 7 трёхцветных (0..20).
	title(u"Цвет имени"_q);
	const auto chatStyle = controller->chatStyle();
	auto nameIndices = std::vector<int>();
	for (auto i = 0; i != 21; ++i) {
		nameIndices.push_back(i);
	}
	const auto color = box->addRow(object_ptr<ColorPicker>(
		box,
		nameIndices,
		[=](int index) {
			const auto &values = chatStyle->coloredValues(false, index);
			auto result = std::vector<QColor>{ values.outlines[0] };
			if (values.outlines[1].alpha() > 0) {
				result.push_back(values.outlines[1]);
			}
			return result;
		},
		state->style.color));

	title(u"Цвет профиля (если нет обложки)"_q);
	const auto peerColors = &user->session().api().peerColors();
	auto profileIndices = std::vector<int>();
	for (const auto index : peerColors->profileColorIndices()) {
		profileIndices.push_back(index);
	}
	const auto profileColor = box->addRow(object_ptr<ColorPicker>(
		box,
		profileIndices,
		[=](int index) {
			const auto set = peerColors->colorProfileFor(uint8(index));
			return set ? set->palette : std::vector<QColor>();
		},
		state->style.profileColor));

	// Эмодзи выбираются через родную панель Telegram, в режиме, где выбор
	// не отправляется на сервер.
	title(u"Эмодзи и узоры"_q);
	const auto emoji = [&](const QString &text, DocumentId ProfileStyle::*id) {
		const auto label = box->lifetime().make_state<
			rpl::variable<QString>
		>(state->style.*id ? u"выбран"_q : u"нет"_q);
		const auto anchor = std::make_shared<Ui::SettingsButton*>(nullptr);
		*anchor = button(text, label->value(), [=] {
			state->panel.someCustomChosen(
			) | rpl::take(1) | rpl::on_next([=](
					Info::Profile::EmojiStatusPanel::CustomChosen chosen) {
				state->style.*id = chosen.id.documentId;
				*label = chosen.id.documentId ? u"выбран"_q : u"нет"_q;
			}, box->lifetime());
			state->panel.show({
				.controller = controller,
				.button = *anchor,
				.backgroundEmojiMode = true,
			});
		});
	};
	emoji(u"Эмодзи-статус"_q, &ProfileStyle::emojiStatus);
	emoji(u"Узор в цвете имени"_q, &ProfileStyle::backgroundEmoji);
	emoji(u"Узор на фоне профиля"_q, &ProfileStyle::profileBackgroundEmoji);
	button(u"Подарки в витрине"_q, state->gifts.value(), [=] {
		controller->show(Box(
			GiftsBox,
			controller,
			state->style.gifts,
			crl::guard(box, [=](std::vector<uint64> gifts) {
				state->style.gifts = std::move(gifts);
				updateLabels();
			})));
	});

	const auto card = [&] {
		title(u"Для продвинутых"_q);
		return field(
			u"HTML-карточка: HTML и CSS, картинки только data:image"_q,
			state->style.cardHtml,
			true);
	}();

	const auto collect = [=] {
		auto style = state->style;
		style.name = name->getLastText().trimmed();
		style.suffix = suffix->getLastText().trimmed();
		style.color = color->selected();
		style.profileColor = profileColor->selected();
		style.about = about->getLastText().trimmed();
		style.cardHtml = card->getLastText().trimmed();
		style.live = {
			.effect = Effect(effect->selected()),
			.frame = Frame(frame->selected()),
		};
		return style;
	};
	const auto fill = [=](ProfileStyle style) {
		name->setText(style.name);
		suffix->setText(style.suffix);
		about->setText(style.about);
		card->setText(style.cardHtml);
		color->setSelected(style.color);
		profileColor->setSelected(style.profileColor);
		effect->setSelected(int(style.live.effect));
		frame->setSelected(int(style.live.frame));
		state->style = std::move(style);
		updateLabels();
		state->refresh();
	};
	button(u"Сохранить стиль в файл"_q, rpl::single(QString()), [=] {
		FileDialog::GetWritePath(
			box.get(),
			u"Сохранить оформление"_q,
			u"Оформление Nexgram (*.nexstyle)"_q,
			u"profile.nexstyle"_q,
			crl::guard(box, [=](const QString &path) {
				auto file = QFile(path);
				if (file.open(QIODevice::WriteOnly)) {
					file.write(QJsonDocument(collect().toJson()).toJson());
				}
			}));
	});
	button(u"Загрузить стиль из файла"_q, rpl::single(QString()), [=] {
		FileDialog::GetOpenPath(
			box.get(),
			u"Открыть оформление"_q,
			u"Оформление Nexgram (*.nexstyle);;Все файлы (*.*)"_q,
			crl::guard(box, [=](FileDialog::OpenResult &&result) {
				auto bytes = result.remoteContent;
				if (bytes.isEmpty() && !result.paths.isEmpty()) {
					auto file = QFile(result.paths.front());
					if (file.open(QIODevice::ReadOnly)) {
						// Обложка и GIF в base64 — это до пары мегабайт.
						bytes = file.read(4 * 1024 * 1024);
					}
				}
				const auto json = QJsonDocument::fromJson(bytes).object();
				if (json.isEmpty()) {
					box->showToast(u"В файле нет оформления Nexgram."_q);
				} else {
					fill(ProfileStyle::FromJson(json));
				}
			}));
	});

	state->refresh = [=] {
		state->card = MakeCard(user, collect());
		preview->update();
	};
	state->refresh();
	rpl::merge(
		name->changes() | rpl::to_empty,
		suffix->changes() | rpl::to_empty,
		about->changes() | rpl::to_empty,
		color->changes(),
		profileColor->changes(),
		effect->changes(),
		frame->changes()
	) | rpl::on_next([=] { state->refresh(); }, box->lifetime());
	const auto applyPreset = [=](const Preset &preset) {
		fill(StyleFromPreset(preset, collect()));
	};
	presets->chosen() | rpl::on_next([=](int index) {
		applyPreset(Presets()[index]);
	}, box->lifetime());
	randomClicks->events() | rpl::on_next([=] {
		applyPreset(RandomPreset());
	}, box->lifetime());
	saveClicks->events() | rpl::on_next([=] {
		box->uiShow()->showBox(Box(
			StyleTitleBox,
			crl::guard(box, [=](QString title) {
				SaveStyle(title, collect());
				saved->setItems(SavedItems());
			})));
	}, box->lifetime());
	saved->chosen() | rpl::on_next([=](int index) {
		const auto list = SavedStyles();
		if (index < int(list.size())) {
			fill(list[index].style);
		}
	}, box->lifetime());
	saved->removed() | rpl::on_next([=](int index) {
		const auto list = SavedStyles();
		if (index >= int(list.size())) {
			return;
		}
		const auto path = list[index].path;
		box->uiShow()->showBox(Ui::MakeConfirmBox({
			.text = u"Удалить стиль «%1»?"_q.arg(list[index].title),
			.confirmed = crl::guard(box, [=](Fn<void()> close) {
				QFile::remove(path);
				saved->setItems(SavedItems());
				close();
			}),
			.confirmText = u"Удалить"_q,
			.cancelText = u"Отмена"_q,
		}));
	}, box->lifetime());

	const auto apply = [=](ProfileStyle style) {
		if (self) {
			profiles->setOwn(std::move(style));
		} else {
			profiles->setLocal(userId, std::move(style));
		}
	};
	box->addButton(rpl::single(u"Сохранить"_q), [=] {
		apply(collect());
		if (note) {
			profiles->setNote(userId, note->getLastText());
		}
		box->closeBox();
	});
	box->addButton(rpl::single(u"Отмена"_q), [=] { box->closeBox(); });
	box->addLeftButton(rpl::single(u"Очистить всё"_q), [=] {
		fill(ProfileStyle());
	});
}

bool OpenStyleFile(
		not_null<Window::SessionController*> controller,
		const QString &path) {
	const auto user = controller->session().user();
	const auto profiles = Profiles::Find(&controller->session());
	auto file = QFile(path);
	if (!profiles || !file.open(QIODevice::ReadOnly)) {
		return false;
	}
	const auto json = QJsonDocument::fromJson(
		file.read(4 * 1024 * 1024)).object();
	if (json.isEmpty()) {
		return false;
	}
	const auto title = json.value(u"title"_q).toString(u"Стиль"_q).left(30);
	const auto style = ProfileStyle::FromJson(json).withIdentityOf(
		profiles->own());
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Стиль «%1»"_q.arg(title)));
		box->setWidth(st::boxWideWidth);
		const auto card = box->lifetime().make_state<Card>(
			MakeCard(user, style));
		const auto preview = box->addRow(object_ptr<Ui::RpWidget>(box));
		preview->resize(st::boxWideWidth, style::ConvertScale(132));
		preview->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(preview);
			PaintCard(p, preview->rect(), *card, crl::now());
		}, preview->lifetime());
		Animate(preview, [=] { return card->live.any(); });
		box->addSkip(style::ConvertScale(12));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(u"Так будет выглядеть твой профиль. Имя, аватарка и "
				"«О себе» останутся твои."_q),
			st::boxLabel));
		box->addButton(rpl::single(u"Поставить"_q), [=] {
			profiles->setOwn(style);
			box->closeBox();
			controller->showToast(u"Готово, стиль поставлен."_q);
		});
		box->addButton(rpl::single(u"Отмена"_q), [=] { box->closeBox(); });
		box->addLeftButton(rpl::single(u"В мои"_q), [=] {
			SaveStyle(title, style);
			controller->showToast(u"Стиль в «Моих стилях»."_q);
			box->closeBox();
		});
	}));
	return true;
}

rpl::producer<bool> SyncConnectedValue() {
	static auto Connected = rpl::variable<bool>(false);
	static auto Lifetime = rpl::lifetime();
	auto &backend = Discord::Backend::Instance();
	if (static auto Subscribed = false; !Subscribed) {
		Subscribed = true;
		backend.messages(
		) | rpl::filter([](const QJsonObject &message) {
			return message.value(u"type"_q).toString() == u"nex_sync_state"_q;
		}) | rpl::on_next([](const QJsonObject &message) {
			Connected = (message.value(u"state"_q).toString()
				== u"logged_in"_q);
		}, Lifetime);
	}
	backend.send(QJsonObject{ { u"type"_q, u"nex_sync_status"_q } });
	return Connected.value();
}

void SyncBox(not_null<Ui::GenericBox*> box) {
	struct State {
		rpl::variable<QString> status;
	};
	const auto state = box->lifetime().make_state<State>();
	auto &backend = Discord::Backend::Instance();

	box->setTitle(rpl::single(u"Показать друзьям"_q));
	box->setWidth(st::boxWideWidth);
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		rpl::single(u"Друзья с Nexgram увидят твои обложку, стиль и музыку.\n\n"
			"1. Нажми «Подключить» — откроется чат с ботом Nexgram.\n"
			"2. Нажми в нём Start, потом «Да, это я».\n\n"
			"Сервер узнаёт твой Telegram ID и хранит только оформление. "
			"Чтобы показать тебе чужое, Nexgram отправляет ему ID людей из "
			"списка чатов; сервер их не записывает."_q),
		st::boxDividerLabel));
	const auto server = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		rpl::single(u"Адрес сервера (менять не нужно)"_q),
		QString()));
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		state->status.value(),
		st::boxLabel));
	state->status = u"Загрузка состояния…"_q;

	backend.messages(
	) | rpl::on_next([=](const QJsonObject &message) {
		const auto type = message.value(u"type"_q).toString();
		if (type == u"nex_sync_state"_q) {
			if (server->getLastText().isEmpty()) {
				server->setText(message.value(u"server"_q).toString());
			}
			const auto s = message.value(u"state"_q).toString();
			state->status = (s == u"logged_in"_q)
				? (u"Подключено (Telegram ID "_q
					+ message.value(u"user_id"_q).toString()
					+ u")."_q)
				: (s == u"waiting"_q)
				? u"Нажми Start в чате с ботом, потом «Да, это я»…"_q
				: (s == u"no_server"_q)
				? u"Укажи адрес сервера."_q
				: (s == u"error"_q)
				? (u"Ошибка: "_q + message.value(u"error"_q).toString())
				: u"Не подключено."_q;
		} else if (type == u"nex_sync_link"_q) {
			// Ссылка на бота сервера — открывается прямо в Nexgram.
			UrlClickHandler::Open(message.value(u"url"_q).toString());
		}
	}, box->lifetime());
	backend.send(QJsonObject{ { u"type"_q, u"nex_sync_status"_q } });

	box->addButton(rpl::single(u"Подключить"_q), [=] {
		Discord::Backend::Instance().send(QJsonObject{
			{ u"type"_q, u"nex_sync_login"_q },
			{ u"server"_q, server->getLastText().trimmed() },
		});
		state->status = u"Связываюсь с сервером…"_q;
	});
	box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	box->addLeftButton(rpl::single(u"Выйти"_q), [=] {
		Discord::Backend::Instance().send(QJsonObject{
			{ u"type"_q, u"nex_sync_logout"_q },
		});
	});
}

void PluginsBox(not_null<Ui::GenericBox*> box) {
	struct State {
		rpl::variable<QString> list;
		QString folder;
	};
	const auto state = box->lifetime().make_state<State>();
	auto &backend = Discord::Backend::Instance();

	box->setTitle(rpl::single(u"Плагины Nexgram"_q));
	box->setWidth(st::boxWideWidth);
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		rpl::single(u"⚠️ Плагин — это обычная программа на Python с полным "
			"доступом к компьютеру и к твоему Discord. Ставь только те, "
			"которые написал сам или которым полностью доверяешь. "
			"Никогда не ставь плагины «от незнакомца из чата».\n\n"
			"Плагин — файл .py в папке плагинов. Файл, имя которого "
			"начинается с «_», не загружается (так плагин выключается). "
			"Команды плагинов пишутся в Discord-чате с точкой: .ping"_q),
		st::boxDividerLabel));
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		state->list.value(),
		st::boxLabel));
	state->list = u"Загрузка… (плагины работают, когда подключён Discord)"_q;

	backend.messages(
	) | rpl::on_next([=](const QJsonObject &message) {
		if (message.value(u"type"_q).toString() != u"nex_plugins"_q) {
			return;
		}
		state->folder = message.value(u"folder"_q).toString();
		auto lines = QStringList();
		for (const auto &value : message.value(u"plugins"_q).toArray()) {
			const auto plugin = value.toObject();
			const auto name = plugin.value(u"name"_q).toString();
			const auto file = plugin.value(u"file"_q).toString();
			const auto pluginState = plugin.value(u"state"_q).toString();
			if (pluginState == u"ok"_q) {
				auto commands = QStringList();
				for (const auto &command
						: plugin.value(u"commands"_q).toArray()) {
					commands.push_back(u"."_q + command.toString());
				}
				lines.push_back(u"✅ "_q + name + u" ("_q + file + u")"_q
					+ (commands.isEmpty()
						? QString()
						: (u"\n      команды: "_q + commands.join(u", "_q))));
			} else if (pluginState == u"disabled"_q) {
				lines.push_back(u"⏸ "_q + file + u" — выключен"_q);
			} else {
				lines.push_back(u"❌ "_q + file + u" — ошибка:\n"_q
					+ plugin.value(u"error"_q).toString().trimmed().right(300));
			}
		}
		state->list = lines.isEmpty()
			? (u"Плагинов нет. Положи .py-файл в папку и нажми "
				"«Перезагрузить».\nПапка: "_q + state->folder)
			: (lines.join(u"\n\n"_q) + u"\n\nПапка: "_q + state->folder);
	}, box->lifetime());
	backend.send(QJsonObject{ { u"type"_q, u"nex_plugins"_q } });

	box->addButton(rpl::single(u"Перезагрузить"_q), [=] {
		state->list = u"Перезагружаю…"_q;
		Discord::Backend::Instance().send(QJsonObject{
			{ u"type"_q, u"nex_plugins"_q },
			{ u"reload"_q, true },
		});
	});
	box->addButton(rpl::single(u"Закрыть"_q), [=] { box->closeBox(); });
	box->addLeftButton(rpl::single(u"Открыть папку"_q), [=] {
		const auto folder = state->folder.isEmpty()
			? (cWorkingDir() + u"tdata/nexgram/plugins"_q)
			: state->folder;
		QDir().mkpath(folder);
		QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
	});
}

} // namespace Nexgram

// Nexgram: тема всего приложения. См. nexgram_themes.h.
#include "nexgram/nexgram_themes.h"

#include "base/zlib_help.h"
#include "data/data_user.h"
#include "main/main_session.h"
#include "nexgram/nexgram_card.h"
#include "nexgram/nexgram_options.h"
#include "nexgram/nexgram_profile_ui.h"
#include "nexgram/nexgram_profiles.h"
#include "settings.h"
#include "storage/localstorage.h"
#include "ui/chat/chat_theme.h"
#include "ui/chat/chat_theme_readability.h"
#include "ui/color_contrast.h"
#include "ui/effects/animation_value.h"
#include "ui/image/image_prepare.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/style/style_palette_colorizer.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "window/themes/window_theme.h"
#include "window/themes/window_theme_preview.h"
#include "window/themes/window_themes_embedded.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_widgets.h"

#include <QtCore/QBuffer>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonObject>

namespace Nexgram {
namespace {

using namespace Window::Theme;

constexpr auto kBackgroundSize = QSize(1920, 1200);

[[nodiscard]] QString Folder() {
	return QDir(cWorkingDir() + u"tdata/nexgram/themes"_q).absolutePath()
		+ '/';
}

// Ключ отложенной темы: дневная и ночная темы у Telegram живут отдельно.
[[nodiscard]] QString StashOption() {
	return IsNightMode() ? u"theme_stash_night"_q : u"theme_stash_day"_q;
}

[[nodiscard]] bool OursApplied() {
	return Background()->themeObject().pathAbsolute.startsWith(Folder());
}

// Слишком тусклый или тёмный цвет плохо работает как акцент.
[[nodiscard]] QColor MakeAccent(const QColor &color, bool light) {
	auto hue = 0;
	auto saturation = 0;
	auto value = 0;
	color.getHsv(&hue, &saturation, &value);
	return QColor::fromHsv(
		std::max(hue, 0),
		std::clamp(saturation, 90, light ? 200 : 165),
		std::clamp(value, 165, light ? 205 : 215));
}

// Фон чатов: рисунок стиля, приглушённый, чтобы сообщения читались.
[[nodiscard]] QImage Mute(QImage image, bool light) {
	auto p = QPainter(&image);
	p.fillRect(
		image.rect(),
		light ? QColor(255, 255, 255, 120) : QColor(10, 10, 16, 130));
	return image;
}

// Цвета встроенной темы Telegram, перекрашенные под акцент.
[[nodiscard]] QByteArray ColorScheme(const AppTheme &theme) {
	const auto type = theme.light ? EmbeddedType::DayBlue : EmbeddedType::Night;
	const auto embedded = EmbeddedThemes();
	const auto scheme = ranges::find(embedded, type, &EmbeddedScheme::type);
	Assert(scheme != end(embedded));
	const auto original = ReadPaletteContent(scheme->path);
	if (!original) {
		return {};
	}
	const auto colorizer = ColorizerFrom(*scheme, theme.accent);
	auto result = QByteArray();
	const auto read = ReadPaletteValues(*original, [&](
			QLatin1String name,
			QLatin1String value) {
		auto text = QByteArray(value.data(), value.size());
		// «#rrggbb» красим, ссылки на другие цвета оставляем как есть.
		if (text.startsWith('#') && (text.size() == 7 || text.size() == 9)) {
			auto ok = false;
			const auto number = text.mid(1, 6).toUInt(&ok, 16);
			if (ok) {
				auto r = uchar(number >> 16);
				auto g = uchar(number >> 8);
				auto b = uchar(number);
				style::colorize(name, r, g, b, colorizer);
				text = '#' + QByteArray::number(
					(uint(r) << 16) | (uint(g) << 8) | uint(b),
					16).rightJustified(6, '0') + text.mid(7);
			}
		}
		result.append(name.data(), name.size()).append(": ");
		result.append(text).append(";\n");
		return true;
	});
	return read ? result : QByteArray();
}

// Сдвигать цвет к белому или чёрному, пока контраст с фоном не станет
// хорошим. 4.3 — чуть ниже нормы WCAG (4.5), но выше, чем у тем Telegram.
[[nodiscard]] QColor Readable(QColor text, const QColor &back) {
	constexpr auto kGood = 4.3;
	const auto target = (Ui::CountContrast(Qt::white, back)
		> Ui::CountContrast(Qt::black, back))
		? QColor(Qt::white)
		: QColor(Qt::black);
	for (auto i = 0; i != 24 && Ui::CountContrast(text, back) < kGood; ++i) {
		text = anim::color(text, target, 0.08);
	}
	return text;
}

// Подправить в тексте схемы то, что после покраски плохо читается.
[[nodiscard]] QByteArray MakeReadable(const QByteArray &scheme) {
	auto instance = Instance();
	if (!LoadFromContent(scheme, &instance, nullptr)) {
		return scheme;
	}
	const auto &c = instance.palette;
	struct Pair {
		QByteArray name;
		style::color text;
		style::color back;
	};
	const auto pairs = std::vector<Pair>{
		{ "windowSubTextFg", c.windowSubTextFg(), c.windowBg() },
		{ "windowSubTextFgOver", c.windowSubTextFgOver(), c.windowBgOver() },
		{ "windowActiveTextFg", c.windowActiveTextFg(), c.windowBg() },
		{ "dialogsTextFg", c.dialogsTextFg(), c.dialogsBg() },
		{ "dialogsDateFg", c.dialogsDateFg(), c.dialogsBg() },
		{ "historyLinkInFg", c.historyLinkInFg(), c.msgInBg() },
		{ "historyLinkOutFg", c.historyLinkOutFg(), c.msgOutBg() },
		{ "msgInDateFg", c.msgInDateFg(), c.msgInBg() },
		{ "msgOutDateFg", c.msgOutDateFg(), c.msgOutBg() },
	};
	auto fixes = base::flat_map<QByteArray, QByteArray>();
	const auto hex = [](const QColor &color) {
		return color.name(QColor::HexRgb).toLatin1();
	};
	for (const auto &pair : pairs) {
		const auto fixed = Readable(pair.text->c, pair.back->c);
		if (fixed != pair.text->c) {
			fixes[pair.name] = hex(fixed);
		}
	}
	// На кнопках и выделенном чате текст белый — темнее делаем сам фон.
	const auto deepen = [&](const QColor &label, QColor back) {
		const auto target = (Ui::CountContrast(label, Qt::black)
			> Ui::CountContrast(label, Qt::white))
			? QColor(Qt::black)
			: QColor(Qt::white);
		for (auto i = 0; i != 24 && Ui::CountContrast(label, back) < 4.; ++i) {
			back = anim::color(back, target, 0.05);
		}
		return back;
	};
	const auto button = deepen(c.activeButtonFg()->c, c.activeButtonBg()->c);
	if (button != c.activeButtonBg()->c) {
		fixes["activeButtonBg"] = hex(button);
		fixes["activeButtonBgOver"] = hex(button.lighter(108));
	}
	const auto active = deepen(
		c.dialogsNameFgActive()->c,
		c.dialogsBgActive()->c);
	if (active != c.dialogsBgActive()->c) {
		fixes["dialogsBgActive"] = hex(active);
	}

	auto result = QByteArray();
	for (const auto &line : scheme.split('\n')) {
		const auto name = line.left(line.indexOf(':'));
		const auto i = fixes.find(name);
		if (i != end(fixes)) {
			result.append(name).append(": ").append(i->second).append(";\n");
			fixes.erase(i);
		} else if (!line.isEmpty()) {
			result.append(line).append('\n');
		}
	}
	for (const auto &[name, value] : fixes) {
		result.append(name).append(": ").append(value).append(";\n");
	}
	return result;
}

// Файл темы Telegram: zip из цветов и фона.
[[nodiscard]] QByteArray Pack(const AppTheme &theme) {
	const auto scheme = ColorScheme(theme);
	if (scheme.isEmpty()) {
		return {};
	}
	const auto colors = MakeReadable(scheme);
	zlib::FileToWrite zip;
	const auto add = [&](const char *name, const QByteArray &content) {
		zip_fileinfo info = { { 0, 0, 0, 0, 0, 0 }, 0, 0, 0 };
		zip.openNewFile(
			name,
			&info,
			nullptr,
			0,
			nullptr,
			0,
			nullptr,
			Z_DEFLATED,
			Z_DEFAULT_COMPRESSION);
		zip.writeInFile(content.constData(), content.size());
		zip.closeFile();
	};
	if (!theme.background.isNull()) {
		auto bytes = QByteArray();
		auto buffer = QBuffer(&bytes);
		theme.background.save(&buffer, "JPG", 88);
		add("background.jpg", bytes);
	}
	add("colors.tdesktop-theme", colors);
	zip.close();
	return (zip.error() == ZIP_OK) ? zip.result() : QByteArray();
}

// Тема, готовая к применению. Текст в сообщениях проверяем так же, как
// Telegram проверяет свои темы с выбранным цветом.
[[nodiscard]] std::unique_ptr<Preview> Prepare(
		const AppTheme &theme,
		const QByteArray &content,
		const QString &path) {
	auto result = PreviewFromFile(content, path, {});
	if (!result) {
		return nullptr;
	}
	const auto reference = PrepareEmbeddedPalette(
		theme.light ? EmbeddedType::DayBlue : EmbeddedType::Night,
		std::nullopt);
	Ui::EnsureBubblesReadable(result->instance.palette, {
		.dark = !theme.light,
		.reference = reference.get(),
	});
	result->instance.cached.colors = result->instance.palette.save();
	return result;
}

[[nodiscard]] QColor AverageColor(const QImage &image) {
	return Ui::CountAverageColor(image.scaled(
		QSize(64, 64),
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation).convertToFormat(
			QImage::Format_ARGB32_Premultiplied));
}

} // namespace

AppTheme ThemeFromPreset(const Preset &preset, bool light) {
	// Из двух цветов стиля берём тот, что ярче: он и задаёт настроение.
	const auto weight = [](const QColor &color) {
		return color.hsvSaturation() + color.value();
	};
	const auto color = (weight(preset.from) > weight(preset.to))
		? preset.from
		: preset.to;
	return {
		.accent = MakeAccent(color, light),
		.background = Mute(RenderPreset(preset, kBackgroundSize), light),
		.light = light,
	};
}

AppTheme ThemeFromCover(const QImage &cover, bool light) {
	const auto size = cover.size().scaled(
		kBackgroundSize,
		Qt::KeepAspectRatioByExpanding);
	auto image = QImage(kBackgroundSize, QImage::Format_ARGB32_Premultiplied);
	{
		auto p = QPainter(&image);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		p.drawImage(
			QRect(
				(kBackgroundSize.width() - size.width()) / 2,
				(kBackgroundSize.height() - size.height()) / 2,
				size.width(),
				size.height()),
			cover);
	}
	// Обложка маленькая — размываем, чтобы не было видно растяжения.
	image = Images::BlurLargeImage(std::move(image), 24);
	return {
		.accent = MakeAccent(AverageColor(cover), light),
		.background = Mute(
			std::move(image).convertToFormat(QImage::Format_RGB32),
			light),
		.light = light,
	};
}

std::unique_ptr<style::palette> AppThemePalette(const AppTheme &theme) {
	const auto preview = Prepare(theme, Pack(theme), Folder() + u"test"_q);
	if (!preview) {
		return nullptr;
	}
	auto result = std::make_unique<style::palette>();
	result->finalize();
	*result = preview->instance.palette;
	return result;
}

bool ApplyAppTheme(const AppTheme &theme) {
	const auto content = Pack(theme);
	if (content.isEmpty()) {
		return false;
	}
	const auto was = OursApplied()
		? Background()->themeObject().pathAbsolute
		: QString();
	const auto path = Folder()
		+ QString::number(QDateTime::currentMSecsSinceEpoch())
		+ u".tdesktop-theme"_q;
	QDir().mkpath(Folder());
	auto file = QFile(path);
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(content) != content.size()) {
		return false;
	}
	file.close();
	auto preview = Prepare(theme, content, path);
	if (!preview) {
		QFile::remove(path);
		return false;
	}

	// Сейчас стоит не наша тема — откладываем её, а не перезаписываем.
	if (was.isEmpty()) {
		const auto stash = Local::stashTheme();
		if (!stash) {
			QFile::remove(path);
			return false;
		}
		SetOption(StashOption(), QJsonObject{
			{ u"theme"_q, QString::number(stash->theme, 16) },
			{ u"background"_q, QString::number(stash->background, 16) },
		});
	}
	Apply(std::move(preview));
	KeepApplied();
	if (!was.isEmpty()) {
		QFile::remove(was);
	}
	return true;
}

bool CanRestoreAppTheme() {
	return OursApplied() && Option(StashOption()).isObject();
}

void RestoreAppTheme() {
	if (!CanRestoreAppTheme()) {
		return;
	}
	const auto was = Background()->themeObject().pathAbsolute;
	const auto stash = Option(StashOption()).toObject();
	const auto key = [&](const QString &name) {
		return stash.value(name).toString().toULongLong(nullptr, 16);
	};
	Local::restoreTheme({
		.theme = key(u"theme"_q),
		.background = key(u"background"_q),
	}, [] { ReapplySaved(); });
	SetOption(StashOption(), QJsonValue());
	QFile::remove(was);
}

void ApplyRandomAppTheme(not_null<Window::SessionController*> controller) {
	// Без светлых: случайный яркий фон ночью — плохой сюрприз.
	controller->showToast(ApplyAppTheme(ThemeFromPreset(RandomPreset(), false))
		? u"Нажми ещё раз, если не понравилось. Вернуть прежнюю тему можно "
			"в плитке «Темы»."_q
		: u"Не получилось поставить тему."_q);
}

void ThemesBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	const auto profiles = Profiles::Find(&controller->session());

	box->setTitle(rpl::single(u"Темы"_q));
	box->setWidth(st::boxWideWidth);
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		rpl::single(u"Нажми на стиль, и весь Nexgram перекрасится: окна, "
			"сообщения и фон чатов. Видишь это только ты."_q),
		st::boxDividerLabel));
	box->addSkip(style::ConvertScale(14));
	const auto light = box->addRow(object_ptr<Ui::Checkbox>(
		box,
		u"Светлая тема"_q,
		false,
		st::defaultBoxCheckbox));
	const auto profile = box->addRow(object_ptr<Ui::Checkbox>(
		box,
		u"Поставить этот стиль и в профиль"_q,
		false,
		st::defaultBoxCheckbox));
	box->addSkip(style::ConvertScale(14));

	const auto apply = [=](const AppTheme &theme) {
		if (!ApplyAppTheme(theme)) {
			box->showToast(u"Не получилось поставить тему."_q);
			return false;
		}
		return true;
	};
	const auto applyPreset = [=](const Preset &preset) {
		if (apply(ThemeFromPreset(preset, light->checked()))
			&& profile->checked()
			&& profiles) {
			profiles->setOwn(StyleFromPreset(preset, profiles->own()));
		}
	};
	AddPresetGrid(box, [=](int index) { applyPreset(Presets()[index]); });
	AddBoxButton(box, u"Случайная тема"_q, [=] {
		applyPreset(RandomPreset());
	});
	AddBoxButton(box, u"Под обложку моего профиля"_q, [=] {
		const auto cover = profiles
			? QImage::fromData(profiles->ownActive().cover)
			: QImage();
		if (cover.isNull()) {
			box->showToast(u"Сначала поставь обложку в «Мой профиль»."_q);
		} else {
			apply(ThemeFromCover(cover, light->checked()));
		}
	});
	AddBoxButton(box, u"Вернуть прежнюю тему"_q, [=] {
		if (CanRestoreAppTheme()) {
			RestoreAppTheme();
		} else {
			box->showToast(u"Сейчас и так стоит твоя обычная тема."_q);
		}
	});
	box->addButton(rpl::single(u"Готово"_q), [=] { box->closeBox(); });
}

} // namespace Nexgram

// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ui/ayu_logo.h"

#include "ayu/ayu_settings.h"
#include "ui/rect.h"

#include "styles/style_ayu_styles.h"

#include <QSvgRenderer>
#include <QtCore/QBuffer>

namespace AyuAssets {
namespace {

constexpr auto kLogoSize = 256;
constexpr auto kLogoPadding = 12;

QString LastLoadedName;
QImage LastLoaded;
QImage LastLoadedPad;

// [Nexgram] Своя иконка: картинка пользователя, а пока её нет — плитка «+».
[[nodiscard]] QImage CreateCustomImage(
		const QSize resultImageSize,
		const QRect iconRect) {
	auto res = QImage(
		resultImageSize * style::DevicePixelRatio(),
		QImage::Format_ARGB32_Premultiplied);
	res.setDevicePixelRatio(style::DevicePixelRatio());
	res.fill(Qt::transparent);
	auto p = QPainter(&res);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	const auto loaded = QImage(customIconPath());
	if (!loaded.isNull()) {
		// Скругляем углы, как у встроенных иконок.
		auto path = QPainterPath();
		path.addRoundedRect(
			iconRect,
			iconRect.width() / 5.0,
			iconRect.height() / 5.0);
		p.setClipPath(path);
		p.drawImage(iconRect, loaded.scaled(
			iconRect.size() * style::DevicePixelRatio(),
			Qt::KeepAspectRatioByExpanding,
			Qt::SmoothTransformation));
	} else {
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(128, 128, 128, 90));
		p.drawEllipse(iconRect);
		auto pen = QPen(QColor(255, 255, 255, 230));
		pen.setWidthF(iconRect.width() / 12.0);
		pen.setCapStyle(Qt::RoundCap);
		p.setPen(pen);
		const auto c = QRectF(iconRect).center();
		const auto r = iconRect.width() / 4.5;
		p.drawLine(QPointF(c.x() - r, c.y()), QPointF(c.x() + r, c.y()));
		p.drawLine(QPointF(c.x(), c.y() - r), QPointF(c.x(), c.y() + r));
	}
	return res;
}

// [Nexgram] .ico из картинки: несколько размеров, каждый — PNG внутри ICO
// (так Windows понимает с Vista). Плагина ICO в Qt-сборке нет, пишем сами.
bool WriteIco(const QImage &source, const QString &path) {
	if (source.isNull()) {
		return false;
	}
	const auto sizes = std::vector<int>{ 16, 24, 32, 48, 64, 128, 256 };
	auto pngs = std::vector<QByteArray>();
	for (const auto size : sizes) {
		auto bytes = QByteArray();
		auto buffer = QBuffer(&bytes);
		buffer.open(QIODevice::WriteOnly);
		source.scaled(
			size,
			size,
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation).save(&buffer, "PNG");
		pngs.push_back(bytes);
	}
	auto ico = QByteArray();
	const auto put16 = [&](int v) {
		ico.append(char(v & 0xFF)).append(char((v >> 8) & 0xFF));
	};
	const auto put32 = [&](int v) {
		put16(v & 0xFFFF);
		put16((v >> 16) & 0xFFFF);
	};
	put16(0); // reserved
	put16(1); // тип: иконка
	put16(int(sizes.size()));
	auto offset = 6 + 16 * int(sizes.size());
	for (auto i = 0; i != int(sizes.size()); ++i) {
		const auto side = (sizes[i] >= 256) ? 0 : sizes[i]; // 0 = 256
		ico.append(char(side)).append(char(side));
		ico.append(char(0)).append(char(0)); // палитра, reserved
		put16(1);  // planes
		put16(32); // бит на пиксель
		put32(int(pngs[i].size()));
		put32(offset);
		offset += int(pngs[i].size());
	}
	for (const auto &png : pngs) {
		ico.append(png);
	}
	auto f = QFile(path);
	if (!f.open(QIODevice::WriteOnly)) {
		return false;
	}
	f.write(ico);
	return true;
}

[[nodiscard]] QImage CreateImage(
		const QString &name,
		const QSize resultImageSize,
		const int padding = 0) {
	const auto iconSize = resultImageSize.shrunkBy(
		QMargins(padding, padding, padding, padding));
	const auto iconRect = QRect(
		padding,
		padding,
		iconSize.width(),
		iconSize.height());

	if (name == CUSTOM_ICON) {
		return CreateCustomImage(resultImageSize, iconRect);
	}

	const auto pngPath = u":/gui/art/ayu/%1/app.png"_q.arg(name);
	if (QFile::exists(pngPath)) {
		const auto loaded = QImage(pngPath).scaled(
			iconSize,
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
		auto res = QImage(
			resultImageSize * style::DevicePixelRatio(),
			QImage::Format_ARGB32_Premultiplied);
		res.setDevicePixelRatio(style::DevicePixelRatio());
		res.fill(Qt::transparent);
		{
			auto p = QPainter(&res);
			p.drawImage(iconRect, loaded);
		}
		return res;
	}

	const auto svgPath = u":/gui/art/ayu/%1/app.svg"_q.arg(name);
	if (!QFile::exists(svgPath)) {
		return {};
	}

	auto svg = QSvgRenderer(svgPath);
	auto image = QImage(
		resultImageSize * style::DevicePixelRatio(),
		QImage::Format_ARGB32_Premultiplied);
	image.setDevicePixelRatio(style::DevicePixelRatio());
	image.fill(Qt::transparent);
	{
		auto p = QPainter(&image);

		auto path = QPainterPath();
		path.addRoundedRect(
			iconRect,
			iconSize.width() / 2.0f,
			iconSize.height() / 2.0f);

		p.save();

		p.setRenderHint(QPainter::Antialiasing, true);
		p.setClipPath(path);
		p.setRenderHint(QPainter::Antialiasing, false);

		svg.render(&p, iconRect);

		p.restore();
	}
	return image;
}

void LoadIcons() {
	const auto &settings = AyuSettings::getInstance();
	if (LastLoadedName != settings.appIcon()) {
		LastLoadedName = settings.appIcon();
		LastLoaded = CreateImage(settings.appIcon(), Size(kLogoSize));
		LastLoadedPad = CreateImage(
			settings.appIcon(),
			Size(kLogoSize),
			kLogoPadding);
	}
}

} // namespace

QString appIcoPath() {
	const auto &settings = AyuSettings::getInstance();
	return cWorkingDir()
		+ u"tdata/AyuGram-"_q
		+ settings.appIcon()
		+ u".ico"_q;
}

void loadAppIco() {
	const auto &settings = AyuSettings::getInstance();
	const auto iconPath = appIcoPath();

	auto f = QFile(iconPath);
	if (f.exists()) {
		f.setPermissions(QFile::WriteOther);
		f.remove();
	}
	f.close();
	if (settings.appIcon() == CUSTOM_ICON) {
		// [Nexgram] Своя иконка — собираем .ico из картинки пользователя.
		WriteIco(QImage(customIconPath()), iconPath);
		return;
	}
	QFile::copy(
		u":/gui/art/ayu/%1/app_icon.ico"_q.arg(settings.appIcon()),
		iconPath);
}

QString customIconPath() {
	return cWorkingDir() + u"tdata/nexgram_custom_icon.png"_q;
}

bool setCustomIcon(const QImage &image) {
	if (image.isNull()) {
		return false;
	}
	// Храним квадрат 512x512: обрезаем по центру, чтобы иконка не сплющилась.
	const auto side = std::min(image.width(), image.height());
	const auto square = image.copy(
		(image.width() - side) / 2,
		(image.height() - side) / 2,
		side,
		side).scaled(512, 512, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	return square.save(customIconPath(), "PNG");
}

void invalidateIcons() {
	LastLoadedName = QString();
}

QImage loadPreview(const QString &name) {
	return CreateImage(
		name,
		Size(st::iconPickerIconSize),
		st::iconPickerImagePadding);
}

QString currentAppLogoName() {
	return LastLoadedName;
}

QImage currentAppLogo() {
	LoadIcons();
	return LastLoaded;
}

QImage currentAppLogoPad() {
	LoadIcons();
	return LastLoadedPad;
}

} // namespace AyuAssets

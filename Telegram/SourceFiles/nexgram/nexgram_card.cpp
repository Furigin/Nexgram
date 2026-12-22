// Nexgram: карточка профиля и готовые стили. См. nexgram_card.h.
#include "nexgram/nexgram_card.h"

#include "api/api_peer_colors.h"
#include "apiwrap.h"
#include "data/data_peer_colors.h"
#include "data/data_user.h"
#include "main/main_session.h"
#include "nexgram/nexgram_profiles.h"
#include "ui/painter.h"
#include "ui/userpic_view.h"

#include "styles/style_layers.h"
#include "styles/style_widgets.h"

#include <QtCore/QRandomGenerator>

namespace Nexgram {
namespace {

[[nodiscard]] int UserpicSize() {
	return style::ConvertScale(72);
}

} // namespace

Card MakeCard(not_null<UserData*> user, const ProfileStyle &style) {
	const auto session = &user->session();
	const auto profiles = Profiles::Find(session);
	const auto id = peerToUser(user->id);
	auto result = Card();
	result.live = style.live;

	// Имя: своё или настоящее, плюс символы после него.
	auto name = style.name.isEmpty()
		? RealData(user).name()
		: style.name;
	if (!style.suffix.isEmpty()) {
		name += ' ' + style.suffix;
	}
	result.name.setText(st::boxTitle.style, name);

	const auto playing = profiles ? profiles->nowPlaying(id) : QString();
	const auto line = !playing.isEmpty()
		? (u"Слушает: "_q + playing)
		: !style.about.isEmpty()
		? style.about
		: RealData(user).about;
	result.line.setText(st::defaultTextStyle, line.simplified());

	// Аватарка: своя, иначе настоящая.
	result.userpic = style.avatar.isEmpty()
		? QImage()
		: QImage::fromData(style.avatar);
	if (result.userpic.isNull()) {
		auto view = Ui::PeerUserpicView();
		result.userpic = PeerData::GenerateUserpicImage(
			user,
			view,
			UserpicSize() * style::DevicePixelRatio());
	}

	result.cover = style.cover.isEmpty()
		? QImage()
		: QImage::fromData(style.cover);
	auto &colors = session->api().peerColors();
	const auto set = (style.profileColor >= 0)
		? colors.colorProfileFor(uint8(style.profileColor))
		: colors.colorProfileFor(user);
	if (set && !set->bg.empty()) {
		result.from = set->bg.back();
		result.to = set->bg.front();
	} else {
		result.from = QColor(0x7b, 0x5c, 0xff);
		result.to = QColor(0x2b, 0x8c, 0xff);
	}
	return result;
}

void PaintCard(QPainter &p, QRect rect, const Card &card, crl::time now) {
	auto hq = PainterHighQualityEnabler(p);
	const auto radius = st::boxRadius * 2;
	auto path = QPainterPath();
	path.addRoundedRect(rect, radius, radius);
	p.save();
	p.setClipPath(path);

	if (card.cover.isNull()) {
		auto gradient = QLinearGradient(rect.topLeft(), rect.bottomRight());
		gradient.setColorAt(0., card.from);
		gradient.setColorAt(1., card.to);
		p.fillRect(rect, gradient);
	} else {
		// Заполняем с обрезкой по центру.
		const auto size = card.cover.size().scaled(
			rect.size(),
			Qt::KeepAspectRatioByExpanding);
		p.drawImage(
			QRect(
				rect.x() + (rect.width() - size.width()) / 2,
				rect.y() + (rect.height() - size.height()) / 2,
				size.width(),
				size.height()),
			card.cover);
	}
	// Затемнение снизу — чтобы имя читалось на любой картинке.
	auto shade = QLinearGradient(rect.topLeft(), rect.bottomLeft());
	shade.setColorAt(0., QColor(0, 0, 0, 40));
	shade.setColorAt(1., QColor(0, 0, 0, 130));
	p.fillRect(rect, shade);
	PaintEffect(p, rect, card.live.effect, now);

	const auto padding = style::ConvertScale(20);
	const auto userpic = UserpicSize();
	const auto place = QRect(
		rect.x() + padding,
		rect.y() + (rect.height() - userpic) / 2,
		userpic,
		userpic);
	const auto border = style::ConvertScale(3);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(255, 255, 255, 230));
	if (card.live.frame == Frame::None) {
		p.drawEllipse(
			place.marginsAdded({ border, border, border, border }));
	}
	auto circle = QPainterPath();
	circle.addEllipse(place);
	p.setClipPath(circle, Qt::IntersectClip);
	p.drawImage(place, card.userpic);
	p.restore();
	PaintFrame(p, place, card.live.frame, now);

	const auto left = place.x() + userpic + padding;
	const auto width = rect.x() + rect.width() - padding - left;
	if (width <= 0) {
		return;
	}
	const auto nameHeight = st::boxTitle.style.font->height;
	const auto lineHeight = st::defaultTextStyle.font->height;
	const auto skip = card.line.isEmpty() ? 0 : style::ConvertScale(6);
	const auto full = nameHeight
		+ (card.line.isEmpty() ? 0 : (skip + lineHeight));
	const auto top = rect.y() + (rect.height() - full) / 2;
	p.setPen(Qt::white);
	card.name.draw(p, {
		.position = { left, top },
		.availableWidth = width,
		.elisionLines = 1,
	});
	if (!card.line.isEmpty()) {
		p.setPen(QColor(255, 255, 255, 215));
		card.line.draw(p, {
			.position = { left, top + nameHeight + skip },
			.availableWidth = width,
			.elisionLines = 1,
		});
	}
}

const std::vector<Preset> &Presets() {
	using Decor = Preset::Decor;
	static const auto result = std::vector<Preset>{
		{ u"Космос"_q, u"✨"_q, 2, 0x1a1040, 0x6a2fb5, Decor::Stars,
			{ Effect::Stars, Frame::Orbit } },
		{ u"Закат"_q, u"🌅"_q, 1, 0xff5f6d, 0xffb347, Decor::Hills,
			{ Effect::Fireflies, Frame::Gold } },
		{ u"Неон"_q, u"⚡"_q, 6, 0xff2d95, 0x5b2dff, Decor::Grid,
			{ Effect::Rain, Frame::Neon } },
		{ u"Сакура"_q, u"🌸"_q, 6, 0xf78fb3, 0xffd1dc, Decor::Petals,
			{ Effect::Petals, Frame::Pulse } },
		{ u"Океан"_q, u"🌊"_q, 5, 0x0f4c81, 0x2ec4d6, Decor::Waves,
			{ Effect::Bubbles, Frame::None } },
		{ u"Лес"_q, u"🌿"_q, 3, 0x134e4a, 0x6fbf73, Decor::Hills,
			{ Effect::Fireflies, Frame::None } },
		{ u"Золото"_q, u"👑"_q, 1, 0x7a4b00, 0xf6c453, Decor::Bubbles,
			{ Effect::Fireflies, Frame::Gold } },
		{ u"Полночь"_q, u"🌙"_q, 5, 0x0b1026, 0x33456f, Decor::Stars,
			{ Effect::Snow, Frame::None } },
		{ u"Мята"_q, u"🍀"_q, 4, 0x1f9e89, 0xb5ead7, Decor::Bubbles,
			{ Effect::Bubbles, Frame::Rainbow } },
	};
	return result;
}

Preset RandomPreset() {
	auto &random = *QRandomGenerator::global();
	// Два близких оттенка смотрятся лучше, чем совсем случайные.
	const auto hue = random.bounded(360);
	const auto shift = 25 + random.bounded(60);
	const auto symbols = QStringList{
		u"✨"_q, u"⚡"_q, u"🔥"_q, u"🌸"_q, u"🌊"_q, u"🍀"_q, u"👑"_q,
		u"🌙"_q, u"🎧"_q, u"💎"_q, u"🚀"_q, u"🦊"_q,
	};
	return {
		// Название задаёт рисунок, поэтому каждый раз новое.
		.title = QString::number(random.generate()),
		.suffix = symbols[random.bounded(int(symbols.size()))],
		.nameColor = random.bounded(7),
		.from = QColor::fromHsv(hue, 190, 110 + random.bounded(100)),
		.to = QColor::fromHsv(
			(hue + shift) % 360,
			150 + random.bounded(80),
			190 + random.bounded(60)),
		.decor = Preset::Decor(random.bounded(6)),
		.live = {
			.effect = Effect(1 + random.bounded(int(Effect::Count) - 1)),
			.frame = Frame(random.bounded(int(Frame::Count))),
		},
	};
}

QImage RenderPreset(const Preset &preset, QSize size) {
	auto result = QImage(size, QImage::Format_RGB32);
	auto p = QPainter(&result);
	p.setRenderHint(QPainter::Antialiasing);
	const auto w = double(size.width());
	const auto h = double(size.height());
	auto gradient = QLinearGradient(0, 0, w, h);
	gradient.setColorAt(0., preset.from);
	gradient.setColorAt(1., preset.to);
	p.fillRect(result.rect(), gradient);

	// Одинаковое зерно — одинаковый рисунок в превью и в профиле.
	// qHash не годится: в каждом запуске он даёт другое число.
	auto seed = uint(17);
	for (const auto ch : preset.title) {
		seed = seed * 31 + ch.unicode();
	}
	auto random = QRandomGenerator(seed);
	const auto rnd = [&](double from, double till) {
		return from + random.generateDouble() * (till - from);
	};
	const auto white = [](int alpha) { return QColor(255, 255, 255, alpha); };
	p.setPen(Qt::NoPen);

	using Decor = Preset::Decor;
	switch (preset.decor) {
	case Decor::Bubbles:
		for (auto i = 0; i != 26; ++i) {
			p.setBrush(white(int(rnd(16, 52))));
			const auto r = rnd(0.03, 0.22) * h;
			p.drawEllipse(QPointF(rnd(0, w), rnd(0, h)), r, r);
		}
		break;
	case Decor::Stars: {
		// Туманность и звёзды.
		for (auto i = 0; i != 3; ++i) {
			const auto center = QPointF(rnd(0, w), rnd(0, h));
			auto glow = QRadialGradient(center, 0.6 * h);
			glow.setColorAt(0., white(46));
			glow.setColorAt(1., white(0));
			p.fillRect(result.rect(), glow);
		}
		for (auto i = 0; i != 170; ++i) {
			p.setBrush(white(int(rnd(90, 255))));
			const auto r = rnd(0.002, 0.009) * h;
			p.drawEllipse(QPointF(rnd(0, w), rnd(0, h)), r, r);
		}
	} break;
	case Decor::Petals:
		for (auto i = 0; i != 46; ++i) {
			p.save();
			p.translate(rnd(0, w), rnd(0, h));
			p.rotate(rnd(0, 360));
			p.setBrush(white(int(rnd(70, 180))));
			const auto r = rnd(0.018, 0.05) * h;
			p.drawEllipse(QPointF(), r, r * 0.55);
			p.restore();
		}
		break;
	case Decor::Waves:
	case Decor::Hills:
		for (auto layer = 0; layer != 4; ++layer) {
			const auto wave = (preset.decor == Decor::Waves);
			const auto base = h * (0.45 + 0.15 * layer);
			const auto height = h * (wave ? 0.05 : 0.13);
			const auto length = w / rnd(1.4, 2.6) / (wave ? 2. : 1.);
			const auto shift = rnd(0, 6.28);
			auto path = QPainterPath(QPointF(0, h));
			for (auto x = 0.; x <= w + 8.; x += 8.) {
				path.lineTo(x, base
					+ height * std::sin(x / length * 6.28 + shift));
			}
			path.lineTo(w, h);
			p.setBrush(wave
				? white(34)
				: QColor(0, 0, 0, 30 + 14 * layer));
			p.drawPath(path);
		}
		break;
	case Decor::Grid: {
		// Сетка «в перспективу» и солнце над ней.
		const auto horizon = h * 0.55;
		p.setBrush(white(60));
		p.drawEllipse(QPointF(w * 0.72, horizon), h * 0.3, h * 0.3);
		p.setPen(QPen(white(110), std::max(h / 240., 1.)));
		for (auto i = -14; i <= 14; ++i) {
			p.drawLine(
				QPointF(w / 2 + i * w * 0.04, horizon),
				QPointF(w / 2 + i * w * 0.18, h));
		}
		for (auto i = 0; i != 9; ++i) {
			const auto y = horizon + (h - horizon) * i * i / 64.;
			p.drawLine(QPointF(0, y), QPointF(w, y));
		}
	} break;
	}
	return result;
}

} // namespace Nexgram

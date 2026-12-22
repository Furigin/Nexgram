// Nexgram: живой профиль. См. nexgram_effects.h.
#include "nexgram/nexgram_effects.h"

#include "base/timer.h"
#include "ui/effects/animation_value.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"

#include <QtGui/QConicalGradient>
#include <QtGui/QRadialGradient>

namespace Nexgram {
namespace {

constexpr auto kFrameInterval = crl::time(33);
constexpr auto kPi = 3.14159265358979;

struct Name {
	QString id;
	QString title;
};

[[nodiscard]] const std::vector<Name> &EffectNames() {
	static const auto result = std::vector<Name>{
		{ u"none"_q, u"Без анимации"_q },
		{ u"snow"_q, u"Снег"_q },
		{ u"stars"_q, u"Звёзды"_q },
		{ u"petals"_q, u"Лепестки"_q },
		{ u"bubbles"_q, u"Пузыри"_q },
		{ u"fireflies"_q, u"Светлячки"_q },
		{ u"rain"_q, u"Дождь"_q },
	};
	return result;
}

[[nodiscard]] const std::vector<Name> &FrameNames() {
	static const auto result = std::vector<Name>{
		{ u"none"_q, u"Нет"_q },
		{ u"neon"_q, u"Неон"_q },
		{ u"rainbow"_q, u"Радуга"_q },
		{ u"gold"_q, u"Золото"_q },
		{ u"fire"_q, u"Огонь"_q },
		{ u"orbit"_q, u"Орбита"_q },
		{ u"pulse"_q, u"Пульс"_q },
	};
	return result;
}

template <typename Type>
[[nodiscard]] Type FromId(const std::vector<Name> &names, const QString &id) {
	const auto i = ranges::find(names, id, &Name::id);
	return (i != end(names)) ? Type(int(i - begin(names))) : Type::None;
}

// Постоянное «случайное» число 0..1 для частицы i и её свойства k.
[[nodiscard]] double Rnd(uint32 i, uint32 k) {
	// Перемешивание splitmix64: соседние номера не должны слипаться.
	auto h = ((uint64(i) + 1) << 32) ^ (uint64(k) + 1);
	h += 0x9E3779B97F4A7C15ULL;
	h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ULL;
	h = (h ^ (h >> 27)) * 0x94D049BB133111EBULL;
	h ^= (h >> 31);
	return (h >> 11) / 9007199254740992.;
}

[[nodiscard]] double Frac(double value) {
	return value - std::floor(value);
}

[[nodiscard]] QColor Alpha(QColor color, double alpha) {
	color.setAlphaF(std::clamp(alpha, 0., 1.));
	return color;
}

} // namespace

QString EffectId(Effect effect) {
	return EffectNames()[int(effect)].id;
}

QString EffectTitle(Effect effect) {
	return EffectNames()[int(effect)].title;
}

Effect EffectFromId(const QString &id) {
	return FromId<Effect>(EffectNames(), id);
}

QString FrameId(Frame frame) {
	return FrameNames()[int(frame)].id;
}

QString FrameTitle(Frame frame) {
	return FrameNames()[int(frame)].title;
}

Frame FrameFromId(const QString &id) {
	return FromId<Frame>(FrameNames(), id);
}

void PaintEffect(QPainter &p, QRect rect, Effect effect, crl::time now) {
	if (effect == Effect::None || rect.isEmpty()) {
		return;
	}
	const auto t = now / 1000.;
	const auto w = double(rect.width());
	const auto h = double(rect.height());
	const auto unit = double(style::ConvertScale(100)) / 100.;
	// Частиц столько, чтобы и маленькая плитка, и шапка смотрелись одинаково.
	const auto count = [&](double area, int from, int till) {
		return std::clamp(int(w * h / (area * unit * unit)), from, till);
	};

	p.save();
	p.setClipRect(rect, Qt::IntersectClip);
	p.translate(rect.topLeft());
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	switch (effect) {
	case Effect::Snow:
		for (auto i = 0, n = count(1000, 16, 130); i != n; ++i) {
			const auto r = (1. + 2.2 * Rnd(i, 0)) * unit;
			// Крупные ближе — падают быстрее.
			const auto speed = (0.05 + 0.03 * Rnd(i, 1)) * r / unit
				* (140. * unit / h);
			const auto y = Frac(Rnd(i, 2) + t * speed) * (h + 2 * r) - r;
			const auto x = w * Rnd(i, 3)
				+ std::sin(t * (0.4 + Rnd(i, 4)) + 6.28 * Rnd(i, 5))
					* 9. * unit;
			p.setBrush(QColor(255, 255, 255, 110 + int(120 * Rnd(i, 6))));
			p.drawEllipse(QPointF(x, y), r, r);
		}
		break;
	case Effect::Stars: {
		for (auto i = 0, n = count(900, 18, 130); i != n; ++i) {
			const auto twinkle = 0.5
				+ 0.5 * std::sin(t * (0.8 + 2.2 * Rnd(i, 0)) + 6.28 * Rnd(i, 1));
			const auto r = (0.6 + 1.3 * Rnd(i, 2)) * unit;
			p.setBrush(QColor(255, 255, 255, 40 + int(210 * twinkle)));
			p.drawEllipse(QPointF(w * Rnd(i, 3), h * Rnd(i, 4)), r, r);
		}
		// Раз в несколько секунд пролетает падающая звезда.
		const auto period = 5.;
		const auto turn = uint32(t / period);
		const auto progress = Frac(t / period) * period / 0.9;
		if (progress < 1.) {
			const auto from = QPointF(
				w * (0.1 + 0.6 * Rnd(turn, 7)),
				h * 0.35 * Rnd(turn, 8));
			const auto shift = QPointF(150, 62) * unit;
			const auto head = from + shift * progress;
			const auto tail = head - shift * 0.35;
			auto gradient = QLinearGradient(tail, head);
			gradient.setColorAt(0., QColor(255, 255, 255, 0));
			gradient.setColorAt(1., Alpha(
				Qt::white,
				std::sin(progress * kPi)));
			p.setPen(QPen(gradient, 1.8 * unit, Qt::SolidLine, Qt::RoundCap));
			p.drawLine(tail, head);
		}
	} break;
	case Effect::Petals:
		for (auto i = 0, n = count(2000, 10, 60); i != n; ++i) {
			const auto r = (3.2 + 3.2 * Rnd(i, 0)) * unit;
			const auto speed = (0.09 + 0.07 * Rnd(i, 1)) * (140. * unit / h);
			const auto fall = Frac(Rnd(i, 2) + t * speed);
			const auto x = Frac(Rnd(i, 3) + t * 0.02) * (w + 40 * unit)
				- 20 * unit
				+ std::sin(t * 0.9 + 6.28 * Rnd(i, 4)) * 14 * unit;
			p.save();
			p.translate(x, fall * (h + 4 * r) - 2 * r);
			p.rotate(360. * Rnd(i, 5) + t * (30. + 60. * Rnd(i, 6)));
			// Лепесток «переворачивается» — меняет ширину.
			const auto flip = 0.35
				+ 0.65 * std::abs(std::sin(t * 1.3 + 6.28 * Rnd(i, 7)));
			p.setBrush(QColor(
				255,
				170 + int(50 * Rnd(i, 8)),
				200 + int(35 * Rnd(i, 8)),
				215));
			p.drawEllipse(QPointF(), r, r * 0.6 * flip);
			p.restore();
		}
		break;
	case Effect::Bubbles:
		for (auto i = 0, n = count(3000, 8, 40); i != n; ++i) {
			const auto r = (3. + 9. * Rnd(i, 0) * Rnd(i, 0)) * unit;
			const auto speed = (0.07 + 0.09 * Rnd(i, 1)) * (140. * unit / h);
			const auto y = h + r - Frac(Rnd(i, 2) + t * speed) * (h + 2 * r);
			const auto x = w * Rnd(i, 3)
				+ std::sin(t * 1.1 + 6.28 * Rnd(i, 4)) * 6 * unit;
			p.setPen(QPen(QColor(255, 255, 255, 150), 1.1 * unit));
			p.setBrush(QColor(255, 255, 255, 34));
			p.drawEllipse(QPointF(x, y), r, r);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(255, 255, 255, 170));
			p.drawEllipse(
				QPointF(x - r * 0.35, y - r * 0.38),
				r * 0.18,
				r * 0.18);
		}
		break;
	case Effect::Fireflies:
		for (auto i = 0, n = count(2300, 9, 48); i != n; ++i) {
			const auto x = w * (Rnd(i, 0)
				+ 0.07 * std::sin(t * (0.25 + 0.4 * Rnd(i, 1)) + 6.28 * Rnd(i, 2)));
			const auto y = h * (Rnd(i, 3)
				+ 0.12 * std::sin(t * (0.3 + 0.4 * Rnd(i, 4)) + 6.28 * Rnd(i, 5)));
			const auto glow = std::pow(
				0.5 + 0.5 * std::sin(t * (0.9 + Rnd(i, 6)) + 6.28 * Rnd(i, 7)),
				1.3);
			const auto r = (6. + 6. * Rnd(i, 8)) * unit;
			const auto center = QPointF(x, y);
			auto gradient = QRadialGradient(center, r);
			gradient.setColorAt(0., Alpha(QColor(255, 250, 190), glow));
			gradient.setColorAt(0.25, Alpha(QColor(255, 225, 110), 0.6 * glow));
			gradient.setColorAt(1., QColor(255, 210, 80, 0));
			p.setBrush(gradient);
			p.drawEllipse(center, r, r);
		}
		break;
	case Effect::Rain:
		for (auto i = 0, n = count(1500, 14, 90); i != n; ++i) {
			const auto length = (8. + 10. * Rnd(i, 0)) * unit;
			const auto speed = (1.1 + 0.7 * Rnd(i, 1)) * (140. * unit / h);
			const auto y = Frac(Rnd(i, 2) + t * speed) * (h + 2 * length)
				- length;
			const auto x = w * 1.1 * Rnd(i, 3) - y * 0.12;
			p.setPen(QPen(
				QColor(205, 225, 255, 70 + int(90 * Rnd(i, 4))),
				1.1 * unit,
				Qt::SolidLine,
				Qt::RoundCap));
			p.drawLine(QPointF(x, y), QPointF(x - length * 0.12, y + length));
		}
		break;
	case Effect::None:
	case Effect::Count: break;
	}
	p.restore();
}

void PaintFrame(QPainter &p, QRect userpic, Frame frame, crl::time now) {
	if (frame == Frame::None || userpic.isEmpty()) {
		return;
	}
	const auto t = now / 1000.;
	const auto size = double(userpic.width());
	const auto line = std::max(size * 0.05, 2.);
	const auto center = QRectF(userpic).center();
	const auto radius = size / 2. + line * 0.9;
	const auto ring = [&](const QBrush &brush, double width, double r) {
		p.setPen(QPen(brush, width));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(center, r, r);
	};
	const auto at = [&](double angle, double r) {
		return center + QPointF(std::cos(angle), std::sin(angle)) * r;
	};

	p.save();
	p.setRenderHint(QPainter::Antialiasing);
	switch (frame) {
	case Frame::Neon: {
		auto gradient = QConicalGradient(center, -t * 110.);
		gradient.setColorAt(0., QColor(0xff, 0x2d, 0xc4));
		gradient.setColorAt(0.5, QColor(0x27, 0xd3, 0xff));
		gradient.setColorAt(1., QColor(0xff, 0x2d, 0xc4));
		p.setOpacity(0.22 + 0.1 * std::sin(t * 3.));
		ring(gradient, line * 3.2, radius);
		p.setOpacity(1.);
		ring(gradient, line, radius);
	} break;
	case Frame::Rainbow: {
		auto gradient = QConicalGradient(center, -t * 70.);
		for (auto i = 0; i <= 12; ++i) {
			gradient.setColorAt(
				i / 12.,
				QColor::fromHsv((i * 30) % 360, 200, 255));
		}
		ring(gradient, line * 1.25, radius);
	} break;
	case Frame::Gold: {
		// Блик бежит по золотому кольцу.
		auto gradient = QConicalGradient(center, -t * 90.);
		gradient.setColorAt(0., QColor(0xff, 0xf6, 0xc8));
		gradient.setColorAt(0.08, QColor(0xf3, 0xc2, 0x3c));
		gradient.setColorAt(0.45, QColor(0xa8, 0x6f, 0x10));
		gradient.setColorAt(0.55, QColor(0xf0, 0xc0, 0x45));
		gradient.setColorAt(0.92, QColor(0xc2, 0x86, 0x1a));
		gradient.setColorAt(1., QColor(0xff, 0xf6, 0xc8));
		ring(gradient, line * 1.4, radius);
	} break;
	case Frame::Fire: {
		constexpr auto kTongues = 34;
		p.setPen(Qt::NoPen);
		for (auto layer = 0; layer != 2; ++layer) {
			const auto inner = (layer == 1);
			p.setBrush(inner
				? QColor(0xff, 0xd2, 0x4a, 230)
				: QColor(0xff, 0x5a, 0x1f, 190));
			for (auto i = 0; i != kTongues; ++i) {
				const auto angle = 2 * kPi * (i + 0.5 * layer) / kTongues;
				const auto flicker = 0.5 + 0.5 * std::sin(
					t * (5. + 5. * Rnd(i, 1 + layer)) + 6.28 * Rnd(i, 3));
				const auto length = size * (inner ? 0.05 : 0.09)
					* (0.5 + 1.1 * flicker);
				const auto half = kPi / kTongues * 1.35;
				auto path = QPainterPath(at(angle - half, size / 2.));
				path.quadTo(
					at(angle - half * 0.3, size / 2. + length * 0.6),
					at(angle + half * 0.4, size / 2. + length + line * 0.5));
				path.quadTo(
					at(angle + half, size / 2. + length * 0.5),
					at(angle + half, size / 2.));
				p.drawPath(path);
			}
		}
		ring(QColor(0xff, 0x9a, 0x2e), line * 0.6, size / 2. + line * 0.2);
	} break;
	case Frame::Orbit: {
		ring(QColor(255, 255, 255, 70), line * 0.35, radius);
		constexpr auto kTail = 16;
		for (auto i = 0; i != 3; ++i) {
			const auto color = QColor::fromHsv((200 + i * 70) % 360, 130, 255);
			const auto head = t * 1.7 + 2 * kPi * i / 3.;
			p.setPen(Qt::NoPen);
			for (auto j = kTail; j >= 0; --j) {
				const auto fade = 1. - j / double(kTail + 1);
				p.setBrush(Alpha(color, fade * fade));
				const auto r = line * (0.25 + 0.55 * fade);
				p.drawEllipse(at(head - j * 0.055, radius), r, r);
			}
		}
	} break;
	case Frame::Pulse: {
		const auto color = QColor(0xff, 0x4d, 0x7e);
		for (auto i = 0; i != 2; ++i) {
			const auto progress = Frac(t * 0.55 + i * 0.5);
			ring(
				Alpha(color, 0.75 * (1. - progress)),
				line * (1. - 0.6 * progress),
				radius + size * 0.13 * progress);
		}
		ring(color, line * 0.8, size / 2. + line * 0.5);
	} break;
	case Frame::None:
	case Frame::Count: break;
	}
	p.restore();
}

void Animate(not_null<Ui::RpWidget*> widget, Fn<bool()> needed) {
	const auto timer = widget->lifetime().make_state<base::Timer>();
	timer->setCallback([=] {
		if (!anim::Disabled()
			&& widget->isVisible()
			&& widget->window()->isActiveWindow()
			&& needed()) {
			widget->update();
		}
	});
	timer->callEach(kFrameInterval);
}

} // namespace Nexgram

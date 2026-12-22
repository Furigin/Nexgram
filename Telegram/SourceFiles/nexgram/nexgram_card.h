// Nexgram: карточка профиля (превью) и готовые стили.
//
// Одна и та же карточка рисуется в разделе «Nexgram» и в окне оформления,
// где меняется сразу при правке.
#pragma once

#include "nexgram/nexgram_effects.h"
#include "ui/text/text.h"

class UserData;

namespace Nexgram {

struct ProfileStyle;

struct Card {
	Ui::Text::String name;
	Ui::Text::String line;  // вторая строка: «Слушает …» или «О себе»
	QImage cover;           // обложка; если пусто — градиент
	QImage userpic;
	QColor from;
	QColor to;
	LiveLook live;
};

// Как будет выглядеть профиль пользователя с этим оформлением.
[[nodiscard]] Card MakeCard(
	not_null<UserData*> user,
	const ProfileStyle &style);

// now — время для анимации (crl::now()).
void PaintCard(QPainter &p, QRect rect, const Card &card, crl::time now);

// Готовый стиль: обложка рисуется кодом, поэтому ничего качать не нужно.
struct Preset {
	enum class Decor { Bubbles, Stars, Petals, Waves, Hills, Grid };

	QString title;
	QString suffix;
	int nameColor = 0; // 0..20, как в палитре
	QColor from;
	QColor to;
	Decor decor = Decor::Bubbles;
	LiveLook live;
};

[[nodiscard]] const std::vector<Preset> &Presets();
[[nodiscard]] Preset RandomPreset();
[[nodiscard]] QImage RenderPreset(const Preset &preset, QSize size);

} // namespace Nexgram

// Nexgram: живой профиль — анимация поверх обложки и рамка аватарки.
//
// Всё рисуется кодом по времени: у частиц нет состояния, положение считается
// заново для каждого кадра. Поэтому в оформлении (и на сервере) хранится
// только название эффекта, а у всех он выглядит одинаково.
#pragma once

namespace Ui {
class RpWidget;
} // namespace Ui

namespace Nexgram {

enum class Effect {
	None,
	Snow,
	Stars,
	Petals,
	Bubbles,
	Fireflies,
	Rain,
	Count,
};

enum class Frame {
	None,
	Neon,
	Rainbow,
	Gold,
	Fire,
	Orbit,
	Pulse,
	Count,
};

struct LiveLook {
	Effect effect = Effect::None;
	Frame frame = Frame::None;

	[[nodiscard]] bool any() const {
		return (effect != Effect::None) || (frame != Frame::None);
	}
};

// Имя в файле оформления и подпись в окне. Незнакомое имя (от более новой
// версии) читается как None.
[[nodiscard]] QString EffectId(Effect effect);
[[nodiscard]] QString EffectTitle(Effect effect);
[[nodiscard]] Effect EffectFromId(const QString &id);
[[nodiscard]] QString FrameId(Frame frame);
[[nodiscard]] QString FrameTitle(Frame frame);
[[nodiscard]] Frame FrameFromId(const QString &id);

void PaintEffect(QPainter &p, QRect rect, Effect effect, crl::time now);

// Рамка рисуется снаружи круга userpic.
void PaintFrame(QPainter &p, QRect userpic, Frame frame, crl::time now);

// Перерисовывать виджет ~30 раз в секунду, пока needed() и окно активно.
// Если анимации в Telegram выключены — не перерисовывает.
void Animate(not_null<Ui::RpWidget*> widget, Fn<bool()> needed);

} // namespace Nexgram

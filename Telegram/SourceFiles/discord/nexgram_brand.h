// Nexgram — форк AyuGram с чатами Discord.
//
// Видимое название приложения. Внутренние имена (AppName, AppFile, пути
// к данным, ID для Windows) намеренно остаются от AyuGram — иначе форк
// перестанет находить свои данные и сессию.
#pragma once

namespace Nexgram {

[[nodiscard]] inline QString DisplayName() {
	return u"Nexgram"_q;
}

} // namespace Nexgram

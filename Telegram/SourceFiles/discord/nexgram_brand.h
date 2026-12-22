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

// Версия Nexgram (своя, не AyuGram). Обновления сравниваются с тегом
// последнего релиза на GitHub: v0.5.0 и т.п.
[[nodiscard]] inline QString Version() {
	return u"0.7.0"_q;
}

// Репозиторий с исходниками и релизами.
[[nodiscard]] inline QString Repository() {
	return u"Furigin/Nexgram"_q;
}

} // namespace Nexgram

// Nexgram: кастомные эмодзи Discord в тексте сообщений.
//
// Бэкенд заменяет <:name:id> на ":name:" и сообщает, где в тексте эмодзи.
// Форк ставит на это место сущность CustomEmoji с данными
// "discord-emoji:<id>", а менеджер кастомных эмодзи Telegram (крючок в
// data_custom_emoji.cpp) рисует картинку из кэша бэкенда.
#pragma once

namespace Ui::Text {
class CustomEmoji;
} // namespace Ui::Text

namespace Discord {

[[nodiscard]] QString EmojiPrefix();
[[nodiscard]] QString EmojiData(const QString &emojiId);

// size — сторона эмодзи в логических пикселях.
[[nodiscard]] std::unique_ptr<Ui::Text::CustomEmoji> MakeCustomEmoji(
	QStringView data,
	int size);

} // namespace Discord

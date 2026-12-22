// Nexgram: свой фон для отдельного чата (только у тебя).
//
// Картинка из файла или градиент из 1–4 цветов. Работает для любых чатов,
// в том числе Discord. Ставится как обои чата Telegram, но локально:
// на сервер ничего не уходит. Можно экспортировать в файл .nexchat
// и делиться с друзьями.
#pragma once

#include "data/data_wall_paper.h"

class PeerData;

namespace Ui {
class GenericBox;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Nexgram {

struct ChatLook {
	std::vector<QColor> colors; // градиент (если нет картинки)
	QByteArray image;           // JPEG; если есть — главнее цветов
	int rotation = 0;           // поворот градиента, градусы

	[[nodiscard]] bool empty() const {
		return colors.empty() && image.isEmpty();
	}
	[[nodiscard]] QJsonObject toJson() const;
	[[nodiscard]] static ChatLook FromJson(const QJsonObject &json);
};

// Фон чата: что сохранено и применить к чату (идемпотентно, можно звать
// при каждом открытии чата).
[[nodiscard]] ChatLook ChatLookFor(PeerId peer);
void SetChatLook(not_null<PeerData*> peer, ChatLook look);
void ApplyChatLook(not_null<PeerData*> peer);

// Для window_session_controller.cpp: картинка локальных обоев по их id
// (пусто, если это не наши обои).
[[nodiscard]] QByteArray ChatLookBytes(WallPaperId id);

// Окно «Фон чата (Nexgram)».
void ChatThemeBox(
	not_null<Ui::GenericBox*> box,
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

// Открыть файл .nexchat из чата: предложить поставить этот фон чату.
[[nodiscard]] bool OpenChatLookFile(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	const QString &path);

} // namespace Nexgram

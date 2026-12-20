// Nexgram: кастомные эмодзи Discord. См. discord_emoji.h.
#include "discord/discord_emoji.h"

#include "settings.h" // cWorkingDir()
#include "ui/painter.h"
#include "ui/text/text_custom_emoji.h"

#include "styles/style_basic.h"

#include <QtGui/QImage>
#include <QtGui/QPainter>

namespace Discord {
namespace {

class Emoji final : public Ui::Text::CustomEmoji {
public:
	Emoji(QString data, QString path, int size)
	: _data(std::move(data))
	, _path(std::move(path))
	, _size(size) {
	}

	int width() override {
		return _size + 2 * st::emojiPadding;
	}
	QString entityData() override {
		return _data;
	}
	void paint(QPainter &p, const Context &context) override {
		if (_image.isNull()) {
			// Картинка 64x64 из кэша бэкенда, грузим при первой отрисовке.
			_image = QImage(_path);
			if (_image.isNull()) {
				return;
			}
		}
		const auto rect = QRect(
			context.position + QPoint(st::emojiPadding, 0),
			QSize(_size, _size));
		auto hq = PainterHighQualityEnabler(p);
		p.drawImage(rect, _image);
	}
	void unload() override {
		_image = QImage();
	}
	bool ready() override {
		return true;
	}
	bool readyInDefaultState() override {
		return true;
	}

private:
	const QString _data;
	const QString _path;
	const int _size = 0;
	QImage _image;

};

} // namespace

QString EmojiPrefix() {
	return u"discord-emoji:"_q;
}

QString EmojiData(const QString &emojiId) {
	return EmojiPrefix() + emojiId;
}

std::unique_ptr<Ui::Text::CustomEmoji> MakeCustomEmoji(
		QStringView data,
		int size) {
	const auto id = data.mid(EmojiPrefix().size()).toString();
	const auto path = cWorkingDir()
		+ u"tdata/discord/cache/emoji_"_q
		+ id
		+ u".png"_q;
	return std::make_unique<Emoji>(data.toString(), path, size);
}

} // namespace Discord

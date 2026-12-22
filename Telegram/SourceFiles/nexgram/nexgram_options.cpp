// Nexgram: простые настройки. См. nexgram_options.h.
#include "nexgram/nexgram_options.h"

#include "settings.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

namespace Nexgram {
namespace {

[[nodiscard]] QString Path() {
	return cWorkingDir() + u"tdata/nexgram/settings.json"_q;
}

[[nodiscard]] QJsonObject Read() {
	auto file = QFile(Path());
	return file.open(QIODevice::ReadOnly)
		? QJsonDocument::fromJson(file.readAll()).object()
		: QJsonObject();
}

} // namespace

QJsonValue Option(const QString &key) {
	return Read().value(key);
}

void SetOption(const QString &key, const QJsonValue &value) {
	auto json = Read();
	json.insert(key, value);
	QDir().mkpath(cWorkingDir() + u"tdata/nexgram"_q);
	auto file = QFile(Path());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(json).toJson());
	}
}

} // namespace Nexgram

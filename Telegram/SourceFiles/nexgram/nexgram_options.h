// Nexgram: простые настройки в tdata/nexgram/settings.json.
#pragma once

#include <QtCore/QJsonValue>

namespace Nexgram {

[[nodiscard]] QJsonValue Option(const QString &key);
void SetOption(const QString &key, const QJsonValue &value);

} // namespace Nexgram

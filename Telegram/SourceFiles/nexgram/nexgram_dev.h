// Nexgram: отладка. Если задана переменная окружения NEXGRAM_UI_SHOT=<папка>,
// через несколько секунд после запуска сохраняет в неё картинки окон Nexgram
// (только их — без чатов). Так можно проверить вид интерфейса после правок.
#pragma once

namespace Nexgram {

void ScheduleUiShots();

} // namespace Nexgram

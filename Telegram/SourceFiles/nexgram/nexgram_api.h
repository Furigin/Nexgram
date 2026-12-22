// Nexgram: api_id и api_hash приложения.
//
// Правила Telegram (п. 2.1) требуют у каждого клиента свой api_id — получить
// его можно на https://my.telegram.org → API development tools.
// Вписать: скопировать nexgram_api_local.h.example в nexgram_api_local.h
// (этот файл не попадает в git). Пересоберётся только nexgram_api.cpp.
#pragma once

namespace Nexgram {

[[nodiscard]] int ApiId();
[[nodiscard]] const char *ApiHash();

} // namespace Nexgram

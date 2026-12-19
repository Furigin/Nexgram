// Discord-чаты в AyuGram (форк).
//
// Идентификаторы фейковых собеседников Discord и «предохранитель»:
// проверка, что сериализованный запрос к серверам Telegram не содержит
// фейкового собеседника. Такие запросы не должны уходить на сервер никогда.
//
// Заголовок намеренно без зависимостей (только целые типы), чтобы его можно
// было подключать в сетевом слое.
#pragma once

#include <cstdint>

namespace Discord {

// Фейковые собеседники — это UserId из диапазона 0xFFFF00000000 + n,
// где n — номер канала Discord, который выдаёт бэкенд (1, 2, 3...).
// У настоящих пользователей Telegram ID пока порядка 10^10, сюда не достают.
inline constexpr uint64_t kFakeUserBase = 0xFFFF00000000ULL;
inline constexpr uint64_t kFakeUserMax = 0xFFFFFFFFFFFFULL; // 48 бит, предел PeerId

// Постоянный «магический» access_hash фейковых собеседников.
// По паре (id из нашего диапазона + этот hash) предохранитель узнаёт их в запросах.
inline constexpr uint64_t kMagicAccessHash = 0x0D15C0D0D15C0D00ULL;

[[nodiscard]] inline constexpr bool IsFakeUserId(uint64_t bareUserId) {
	return bareUserId >= kFakeUserBase && bareUserId <= kFakeUserMax;
}

[[nodiscard]] inline constexpr uint64_t FakeUserId(uint32_t channelNumber) {
	return kFakeUserBase + channelNumber;
}

// Ищет в буфере запроса (32-битные слова, little-endian) последовательность
// «user_id:long access_hash:long», где user_id из нашего диапазона,
// а access_hash — магический. Так сериализуются inputPeerUser, inputUser и т.п.
// Случайное совпадение 12 байт в обычных данных практически невозможно.
template <typename Buffer>
[[nodiscard]] bool ContainsFakePeer(const Buffer &words) {
	constexpr auto kIdHigh = int32_t(kFakeUserBase >> 32); // 0x0000FFFF
	constexpr auto kHashLow = int32_t(uint32_t(kMagicAccessHash & 0xFFFFFFFFULL));
	constexpr auto kHashHigh = int32_t(uint32_t(kMagicAccessHash >> 32));
	const auto size = int(words.size());
	for (auto i = 1; i + 2 < size; ++i) {
		if (words[i] == kIdHigh
			&& words[i + 1] == kHashLow
			&& words[i + 2] == kHashHigh) {
			return true;
		}
	}
	return false;
}

} // namespace Discord

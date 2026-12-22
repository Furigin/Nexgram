// Nexgram: api_id и api_hash приложения. См. nexgram_api.h.
#include "nexgram/nexgram_api.h"

#if __has_include("nexgram/nexgram_api_local.h")
#include "nexgram/nexgram_api_local.h"
#endif

namespace Nexgram {

int ApiId() {
#ifdef NEXGRAM_API_ID
	return NEXGRAM_API_ID;
#else
	return ::ApiId; // из параметров сборки (TDESKTOP_API_ID)
#endif
}

const char *ApiHash() {
#ifdef NEXGRAM_API_HASH
	return NEXGRAM_API_HASH;
#else
	return ::ApiHash;
#endif
}

} // namespace Nexgram

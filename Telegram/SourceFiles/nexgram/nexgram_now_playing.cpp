// Nexgram: «Сейчас играет». См. nexgram_now_playing.h.
#include "nexgram/nexgram_now_playing.h"

#include <atomic>
#include <thread>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>

namespace Nexgram {
namespace {

constexpr auto kPollInterval = std::chrono::seconds(10);

// Флаг остановки — общий с потоком: поток может пережить StopNowPlaying().
std::shared_ptr<std::atomic<bool>> Stop;
Fn<void(QString)> Callback;

// Что играет прямо сейчас (вызывается в фоновом потоке).
[[nodiscard]] QString ReadCurrent() {
	using namespace winrt::Windows::Media::Control;
	try {
		const auto manager
			= GlobalSystemMediaTransportControlsSessionManager::RequestAsync(
			).get();
		const auto session = manager.GetCurrentSession();
		if (!session) {
			return QString();
		}
		using Status
			= GlobalSystemMediaTransportControlsSessionPlaybackStatus;
		if (session.GetPlaybackInfo().PlaybackStatus() != Status::Playing) {
			return QString();
		}
		const auto props = session.TryGetMediaPropertiesAsync().get();
		const auto artist = QString::fromWCharArray(
			props.Artist().c_str()).trimmed();
		const auto title = QString::fromWCharArray(
			props.Title().c_str()).trimmed();
		if (title.isEmpty()) {
			return QString();
		}
		return artist.isEmpty() ? title : (artist + u" — "_q + title);
	} catch (...) {
		// Нет медиа-сессий, служба недоступна и т.п. — просто «ничего».
		return QString();
	}
}

} // namespace

void StartNowPlaying(Fn<void(QString)> callback) {
	Callback = std::move(callback);
	if (Stop && !Stop->load()) {
		return; // уже запущено, только обновили колбэк
	}
	const auto stop = std::make_shared<std::atomic<bool>>(false);
	Stop = stop;
	std::thread([=] {
		try {
			winrt::init_apartment(winrt::apartment_type::multi_threaded);
		} catch (...) {
		}
		auto last = QString();
		auto first = true;
		while (!stop->load()) {
			const auto now = ReadCurrent();
			if (first || now != last) {
				first = false;
				last = now;
				crl::on_main([=] {
					if (!stop->load() && Callback) {
						Callback(now);
					}
				});
			}
			// Спим по секунде, чтобы быстро выйти по Stop.
			for (auto i = 0; i != 10 && !stop->load(); ++i) {
				std::this_thread::sleep_for(kPollInterval / 10);
			}
		}
		winrt::uninit_apartment();
	}).detach();
}

void StopNowPlaying() {
	if (Stop) {
		Stop->store(true);
		Stop = nullptr;
	}
	Callback = nullptr;
}

} // namespace Nexgram

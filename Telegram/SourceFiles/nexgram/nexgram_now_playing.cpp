// Nexgram: «Сейчас играет». См. nexgram_now_playing.h.
#include "nexgram/nexgram_now_playing.h"

#include <atomic>
#include <thread>

#include <QtCore/QBuffer>
#include <QtGui/QImage>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

namespace Nexgram {
namespace {

constexpr auto kPollInterval = std::chrono::seconds(10);
constexpr auto kCoverSide = 96;

// Флаг остановки — общий с потоком: поток может пережить StopNowPlaying().
std::shared_ptr<std::atomic<bool>> Stop;
Fn<void(QString, QByteArray)> Callback;

struct Track {
	QString text;
	QByteArray cover;
};

// Обложка трека: квадрат 96×96, JPEG (несколько килобайт).
[[nodiscard]] QByteArray ReadCover(
		const winrt::Windows::Media::Control::
			GlobalSystemMediaTransportControlsSessionMediaProperties &props) {
	using namespace winrt::Windows::Storage::Streams;
	try {
		const auto thumbnail = props.Thumbnail();
		if (!thumbnail) {
			return QByteArray();
		}
		const auto stream = thumbnail.OpenReadAsync().get();
		const auto size = uint32(std::min<uint64>(stream.Size(), 8 << 20));
		if (!size) {
			return QByteArray();
		}
		auto reader = DataReader(stream);
		reader.LoadAsync(size).get();
		auto bytes = std::vector<uint8_t>(size);
		reader.ReadBytes(bytes);
		const auto image = QImage::fromData(bytes.data(), int(size));
		if (image.isNull()) {
			return QByteArray();
		}
		const auto side = std::min(image.width(), image.height());
		const auto square = image.copy(
			(image.width() - side) / 2,
			(image.height() - side) / 2,
			side,
			side).scaled(
				kCoverSide,
				kCoverSide,
				Qt::IgnoreAspectRatio,
				Qt::SmoothTransformation);
		auto result = QByteArray();
		auto buffer = QBuffer(&result);
		buffer.open(QIODevice::WriteOnly);
		square.convertToFormat(QImage::Format_RGB32).save(&buffer, "JPG", 80);
		return result;
	} catch (...) {
		return QByteArray();
	}
}

// Что играет прямо сейчас (вызывается в фоновом потоке). Берём плеер,
// который реально играет: «текущий» у Windows может быть, например,
// поставленным на паузу YouTube, пока играет Яндекс Музыка.
[[nodiscard]] Track ReadCurrent(const QString &lastText, bool withCover) {
	using namespace winrt::Windows::Media::Control;
	using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
	try {
		const auto manager
			= GlobalSystemMediaTransportControlsSessionManager::RequestAsync(
			).get();
		auto playing = GlobalSystemMediaTransportControlsSession(nullptr);
		const auto current = manager.GetCurrentSession();
		if (current
			&& current.GetPlaybackInfo().PlaybackStatus() == Status::Playing) {
			playing = current;
		} else {
			for (const auto &session : manager.GetSessions()) {
				if (session.GetPlaybackInfo().PlaybackStatus()
						== Status::Playing) {
					playing = session;
					break;
				}
			}
		}
		if (!playing) {
			return {};
		}
		const auto props = playing.TryGetMediaPropertiesAsync().get();
		const auto artist = QString::fromWCharArray(
			props.Artist().c_str()).trimmed();
		const auto title = QString::fromWCharArray(
			props.Title().c_str()).trimmed();
		if (title.isEmpty()) {
			return {};
		}
		auto result = Track{
			.text = artist.isEmpty() ? title : (artist + u" — "_q + title),
		};
		// Обложку читаем только при смене трека.
		if (withCover && result.text != lastText) {
			result.cover = ReadCover(props);
		}
		return result;
	} catch (...) {
		// Нет медиа-сессий, служба недоступна и т.п. — просто «ничего».
		return {};
	}
}

} // namespace

void StartNowPlaying(Fn<void(QString, QByteArray)> callback) {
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
			const auto now = ReadCurrent(last, true);
			if (first || now.text != last) {
				first = false;
				last = now.text;
				crl::on_main([=] {
					if (!stop->load() && Callback) {
						Callback(now.text, now.cover);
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

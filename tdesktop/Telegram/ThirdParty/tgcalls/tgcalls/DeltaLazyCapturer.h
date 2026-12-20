#ifndef TGCALLS_DELTA_LAZY_CAPTURER_H
#define TGCALLS_DELTA_LAZY_CAPTURER_H

#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace tgcalls {

// Has a capturer only while video is on. Creating a capturer opens the camera,
// and not every platform closes it again when a capturer is only paused.
template <typename Capturer>
class DeltaLazyCapturer final {
public:
	using Open = std::function<std::unique_ptr<Capturer>(const std::string &deviceId)>;
	using Close = std::function<void(Capturer &)>;

	DeltaLazyCapturer(std::string deviceId, Open open, Close close)
	: _deviceId(std::move(deviceId))
	, _open(std::move(open))
	, _close(std::move(close)) {
	}
	~DeltaLazyCapturer() {
		close();
	}
	DeltaLazyCapturer(const DeltaLazyCapturer &) = delete;
	DeltaLazyCapturer &operator=(const DeltaLazyCapturer &) = delete;

	void setEnabled(bool enabled) {
		if (_enabled == enabled) {
			return;
		}
		_enabled = enabled;
		reopen();
	}

	void setDevice(std::string deviceId) {
		_deviceId = std::move(deviceId);
		reopen();
	}

private:
	// The old capturer goes first, two of them may want the same device.
	void reopen() {
		close();
		if (_enabled) {
			_capturer = _open(_deviceId);
		}
	}

	void close() {
		if (_capturer) {
			_close(*_capturer);
			_capturer = nullptr;
		}
	}

	std::string _deviceId;
	Open _open;
	Close _close;
	std::unique_ptr<Capturer> _capturer;
	bool _enabled = false;

};

} // namespace tgcalls

#endif // TGCALLS_DELTA_LAZY_CAPTURER_H

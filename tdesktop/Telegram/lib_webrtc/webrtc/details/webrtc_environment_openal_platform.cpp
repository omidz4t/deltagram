// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "webrtc/details/webrtc_environment_openal_platform.h"

#include "base/debug_log.h"

#ifdef WEBRTC_ANDROID
#include <rtc_base/logging.h>
#include <rtc_base/system/warn_current_thread_is_deadlocked.h>
#endif

#ifdef WEBRTC_USE_PIPEWIRE
#include <modules/desktop_capture/linux/wayland/base_capturer_pipewire.h>
#include <modules/portal/pipewire_utils.h>
#endif // WEBRTC_USE_PIPEWIRE

namespace Webrtc::Platform {

EnvironmentOpenALPlatform::EnvironmentOpenALPlatform(not_null<EnvironmentDelegate*> delegate)
: _audioFallback(delegate)
, _cameraFallback(delegate) {
#ifdef WEBRTC_USE_PIPEWIRE
	if (!webrtc::InitializePipeWire()) {
		LOG(("Audio Info: Failed to load pipewire 0.3 stubs."));
	}
#endif // WEBRTC_USE_PIPEWIRE
}

EnvironmentOpenALPlatform::~EnvironmentOpenALPlatform() {
}

QString EnvironmentOpenALPlatform::defaultId(DeviceType type) {
	return (type == DeviceType::Camera)
		? _cameraFallback.defaultId(type)
		: _audioFallback.defaultId(type);
}

DeviceInfo EnvironmentOpenALPlatform::device(DeviceType type, const QString &id) {
	return (type == DeviceType::Camera)
		? _cameraFallback.device(type, id)
		: _audioFallback.device(type, id);
}

std::vector<DeviceInfo> EnvironmentOpenALPlatform::devices(DeviceType type) {
	return (type == DeviceType::Camera)
		? _cameraFallback.devices(type)
		: _audioFallback.devices(type);
}

bool EnvironmentOpenALPlatform::refreshFullListOnChange(DeviceType type) {
	return (type == DeviceType::Camera)
		? _cameraFallback.refreshFullListOnChange(type)
		: _audioFallback.refreshFullListOnChange(type);
}

bool EnvironmentOpenALPlatform::desktopCaptureAllowed() const {
#ifdef WEBRTC_ANDROID
	return false;
#else
	return true;
#endif
}

std::optional<QString> EnvironmentOpenALPlatform::uniqueDesktopCaptureSource() const {
#ifdef WEBRTC_USE_PIPEWIRE
	if (webrtc::DesktopCapturer::IsRunningUnderWayland()) {
		return u"desktop_capturer_pipewire"_q;
	}
#endif // WEBRTC_USE_PIPEWIRE
	return std::nullopt;
}

void EnvironmentOpenALPlatform::defaultIdRequested(DeviceType type) {
	if (type == DeviceType::Camera) {
		_cameraFallback.defaultIdRequested(type);
	} else {
		_audioFallback.defaultIdRequested(type);
	}
}

void EnvironmentOpenALPlatform::devicesRequested(DeviceType type) {
	if (type == DeviceType::Camera) {
		_cameraFallback.devicesRequested(type);
	} else {
		_audioFallback.devicesRequested(type);
	}
}

DeviceResolvedId EnvironmentOpenALPlatform::threadSafeResolveId(
		const DeviceResolvedId &lastResolvedId,
		const QString &savedId) {
	return (lastResolvedId.type == DeviceType::Camera)
		? _cameraFallback.threadSafeResolveId(lastResolvedId, savedId)
		: _audioFallback.threadSafeResolveId(lastResolvedId, savedId);
}

std::unique_ptr<Environment> CreateEnvironment(
		not_null<EnvironmentDelegate*> delegate) {
	return std::make_unique<EnvironmentOpenALPlatform>(delegate);
}

} // namespace Webrtc::Platform

#ifdef WEBRTC_ANDROID
namespace webrtc {

// Android's Java WebRTC SDK is not part of this native build.
void WarnThatTheCurrentThreadIsProbablyDeadlocked() {
	RTC_LOG(LS_WARNING) << "The current WebRTC thread may be deadlocked.";
}

} // namespace webrtc
#endif

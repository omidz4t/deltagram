#include "VideoCameraCapturer.h"

#include "api/video/i420_buffer.h"
#include "api/video/video_frame_buffer.h"
#include "api/video/video_rotation.h"
#include "modules/video_capture/video_capture_factory.h"
#include "rtc_base/checks.h"
#include "rtc_base/logging.h"

#if defined(WEBRTC_LINUX) && !defined(WEBRTC_ANDROID) // Breaks compilation on MSVC because of ERROR define.
#include <modules/video_capture/video_capture_options.h>
#endif // WEBRTC_LINUX

#if defined(WEBRTC_ANDROID)
#include <QtCore/QCoreApplication>
#include <QtCore/QPermissions>
#include <QtGui/QImage>
#include <QtMultimedia/QCamera>
#include <QtMultimedia/QMediaCaptureSession>
#include <QtMultimedia/QMediaDevices>
#include <QtMultimedia/QVideoSink>
#include "libyuv/convert.h"
#include "rtc_base/thread.h"
#include "rtc_base/time_utils.h"
#include <mutex>
#endif

#include <stdint.h>
#include <memory>
#include <algorithm>

namespace tgcalls {
namespace {

constexpr auto kPreferredWidth = 1280;
constexpr auto kPreferredHeight = 720;
constexpr auto kPreferredFps = 30;

#if defined(WEBRTC_LINUX) && !defined(WEBRTC_ANDROID)
[[nodiscard]] webrtc::VideoCaptureOptions GetVideoCaptureOptions() {
	auto result = webrtc::VideoCaptureOptions();
	result.set_allow_v4l2(true);
#ifdef WEBRTC_USE_PIPEWIRE
	//result.set_allow_pipewire(true);
	// This requires a call to result.Init(callback)
	// and waiting for the callback to finish.
#endif
	return result;
}
#endif

} // namespace

VideoCameraCapturer::VideoCameraCapturer(
	std::shared_ptr<rtc::VideoSinkInterface<webrtc::VideoFrame>> sink)
: _sink(sink) {
}

VideoCameraCapturer::~VideoCameraCapturer() {
	destroy();
}

void VideoCameraCapturer::failed() {
	_failed = true;
	if (_error) {
		_error();
	}
}

#if defined(WEBRTC_ANDROID)

struct VideoCameraCapturer::AndroidCapture {
	// This mutex protects access to the owning WebRTC thread during teardown.
	std::mutex mutex;
	VideoCameraCapturer *owner = nullptr;
	rtc::Thread *thread = nullptr;
	std::shared_ptr<rtc::VideoSinkInterface<webrtc::VideoFrame>> sink;
	std::atomic<bool> retired = false;
	std::atomic<float> aspectRatio = 0.;
	QObject *session = nullptr; // Qt application thread only.
};

void VideoCameraCapturer::create() {
	_failed = false;
	const auto app = QCoreApplication::instance();
	const auto thread = rtc::Thread::Current();
	if (!app || !thread) {
		failed();
		return;
	}
	_dimensions = { kPreferredWidth, kPreferredHeight };
	const auto capture = _camera = std::make_shared<AndroidCapture>();
	capture->owner = this;
	capture->thread = thread;
	capture->sink = _sink;
	capture->aspectRatio = _aspectRatio.load();
	const auto deviceId = QByteArray::fromStdString(_requestedDeviceId);
	QMetaObject::invokeMethod(app, [capture, deviceId, app] {
		const auto fail = [weak = std::weak_ptr(capture)] {
			if (const auto state = weak.lock()) {
				const auto lock = std::lock_guard(state->mutex);
				if (!state->retired) {
					state->thread->PostTask([state] {
						if (!state->retired) {
							state->owner->failed();
						}
					});
				}
			}
		};
		if (capture->retired) {
			return;
		}
		if (app->checkPermission(QCameraPermission()) != Qt::PermissionStatus::Granted) {
			fail();
			return;
		}
		auto device = QMediaDevices::defaultVideoInput();
		for (const auto &candidate : QMediaDevices::videoInputs()) {
			if (candidate.id() == deviceId) {
				device = candidate;
				break;
			}
		}
		if (device.isNull()) {
			fail();
			return;
		}
		const auto session = new QMediaCaptureSession(app);
		const auto camera = new QCamera(device, session);
		const auto output = new QVideoSink(session);
		capture->session = session;
		auto selected = QCameraFormat();
		auto score = std::numeric_limits<double>::max();
		for (const auto &format : device.videoFormats()) {
			const auto size = format.resolution();
			const auto distance = std::abs(size.width() - kPreferredWidth)
				+ std::abs(size.height() - kPreferredHeight)
				+ 30. * std::abs(format.maxFrameRate() - kPreferredFps);
			if (distance < score) {
				score = distance;
				selected = format;
			}
		}
		if (!selected.isNull()) {
			camera->setCameraFormat(selected);
		}
		QObject::connect(camera, &QCamera::errorOccurred, session, fail);
		QObject::connect(output, &QVideoSink::videoFrameChanged, session,
			[weak = std::weak_ptr(capture)](const QVideoFrame &frame) {
				const auto state = weak.lock();
				if (!state || state->retired || !frame.isValid()) {
					return;
				}
				auto image = frame.toImage().convertToFormat(QImage::Format_RGBA8888);
				const auto ratio = state->aspectRatio.load();
				if (ratio > 0.001f && !image.isNull()) {
					const auto width = std::min(image.width(), int(std::round(image.height() * ratio)));
					const auto height = std::min(image.height(), int(std::round(image.width() / ratio)));
					if (width > 0 && height > 0) {
						image = image.copy((image.width() - width) / 2,
							(image.height() - height) / 2, width, height);
					}
				}
				if (image.isNull()) {
					return;
				}
				const auto pixels = webrtc::I420Buffer::Create(image.width(), image.height());
				if (libyuv::ABGRToI420(image.constBits(), image.bytesPerLine(),
						pixels->MutableDataY(), pixels->StrideY(),
						pixels->MutableDataU(), pixels->StrideU(),
						pixels->MutableDataV(), pixels->StrideV(),
						image.width(), image.height()) == 0 && !state->retired) {
					state->sink->OnFrame(webrtc::VideoFrame::Builder()
						.set_video_frame_buffer(pixels)
						.set_timestamp_us(rtc::TimeMicros())
						.build());
				}
			});
		session->setCamera(camera);
		session->setVideoSink(output);
		camera->start();
	}, Qt::QueuedConnection);
}

void VideoCameraCapturer::destroy() {
	_failed = false;
	const auto capture = std::exchange(_camera, nullptr);
	if (!capture) {
		return;
	}
	{
		const auto lock = std::lock_guard(capture->mutex);
		capture->retired = true;
	}
	if (const auto app = QCoreApplication::instance()) {
		QMetaObject::invokeMethod(app, [capture] {
			delete capture->session;
			capture->session = nullptr;
		}, Qt::QueuedConnection);
	}
}

#else // WEBRTC_ANDROID

void VideoCameraCapturer::create() {
	_failed = false;

#if defined(WEBRTC_LINUX) && !defined(WEBRTC_ANDROID)
	auto options = GetVideoCaptureOptions();
	const auto info = std::unique_ptr<
		webrtc::VideoCaptureModule::DeviceInfo
	>(webrtc::VideoCaptureFactory::CreateDeviceInfo(&options));
#else // WEBRTC_LINUX
	const auto info = std::unique_ptr<
		webrtc::VideoCaptureModule::DeviceInfo
	>(webrtc::VideoCaptureFactory::CreateDeviceInfo());
#endif // WEBRTC_LINUX

	if (!info) {
		failed();
		return;
	}
	const auto count = info->NumberOfDevices();
	if (count <= 0) {
		failed();
		return;
	}
	const auto getId = [&](int index) {
		constexpr auto kLengthLimit = 256;
		char name[kLengthLimit] = { 0 };
		char id[kLengthLimit] = { 0 };
		return (info->GetDeviceName(index, name, kLengthLimit, id, kLengthLimit) == 0)
			? std::string(id)
			: std::string();
	};
	auto preferredId = std::string();
	for (auto i = 0; i != count; ++i) {
		const auto id = getId(i);
		if ((_requestedDeviceId == id)
			|| (preferredId.empty()
				&& (_requestedDeviceId.empty() || _requestedDeviceId == "default"))) {
			preferredId = id;
		}
	}
	if (create(info.get(), preferredId)) {
		return;
	}
	for (auto i = 0; i != count; ++i) {
		if (create(info.get(), getId(i))) {
			return;
		}
	}
	failed();
}

bool VideoCameraCapturer::create(
		webrtc::VideoCaptureModule::DeviceInfo *info,
		const std::string &deviceId) {
	const auto deviceString = deviceId.c_str();
#if defined(WEBRTC_LINUX) && !defined(WEBRTC_ANDROID)
	auto options = GetVideoCaptureOptions();
	_module = webrtc::VideoCaptureFactory::Create(&options, deviceString);
#else // WEBRTC_LINUX
	_module = webrtc::VideoCaptureFactory::Create(deviceString);
#endif // WEBRTC_LINUX

	if (!_module) {
		RTC_LOG(LS_ERROR)
			<< "Failed to create VideoCameraCapturer '" << deviceId << "'.";
		return false;
	}
	_module->RegisterCaptureDataCallback(this);

	auto requested = webrtc::VideoCaptureCapability();
	requested.videoType = webrtc::VideoType::kI420;
	requested.width = kPreferredWidth;
	requested.height = kPreferredHeight;
	requested.maxFPS = kPreferredFps;
	info->GetBestMatchedCapability(
		_module->CurrentDeviceName(),
		requested,
		_capability);
	if (!_capability.width || !_capability.height || !_capability.maxFPS) {
		_capability.width = kPreferredWidth;
		_capability.height = kPreferredHeight;
		_capability.maxFPS = kPreferredFps;
	}
#ifndef WEBRTC_WIN
	_capability.videoType = webrtc::VideoType::kI420;
#endif // WEBRTC_WIN
	if (_module->StartCapture(_capability) != 0) {
		RTC_LOG(LS_ERROR)
			<< "Failed to start VideoCameraCapturer '" << _requestedDeviceId << "'.";
		destroy();
		return false;
	}
	_dimensions = std::make_pair(_capability.width, _capability.height);
	return true;
}

#endif // WEBRTC_ANDROID

void VideoCameraCapturer::setState(VideoState state) {
	if (_state == state) {
		return;
	}
	_state = state;
	if (_state == VideoState::Active) {
		create();
	} else {
		destroy();
	}
}

void VideoCameraCapturer::setDeviceId(std::string deviceId) {
	if (_requestedDeviceId == deviceId) {
		return;
	}
	destroy();
	_requestedDeviceId = deviceId;
	if (_state == VideoState::Active) {
		create();
	}
}

void VideoCameraCapturer::setPreferredCaptureAspectRatio(float aspectRatio) {
	_aspectRatio = aspectRatio;
#if defined(WEBRTC_ANDROID)
	if (_camera) {
		_camera->aspectRatio = aspectRatio;
	}
#endif
}

void VideoCameraCapturer::setOnFatalError(std::function<void()> error) {
	_error = std::move(error);
	if (_failed && _error) {
		_error();
	}
}

std::pair<int, int> VideoCameraCapturer::resolution() const {
	return _dimensions;
}

#if !defined(WEBRTC_ANDROID)
void VideoCameraCapturer::destroy() {
	_failed = false;
	if (!_module) {
		return;
	}

	_module->StopCapture();
	_module->DeRegisterCaptureDataCallback();
	_module = nullptr;
}
#endif // !WEBRTC_ANDROID

void VideoCameraCapturer::OnFrame(const webrtc::VideoFrame &frame) {
#if defined(WEBRTC_ANDROID)
	// QVideoSink supplies frames directly to the shared track sink.
	(void)frame;
#else
	if (_state != VideoState::Active) {
		return;
	} else if (_aspectRatio <= 0.001) {
		_sink->OnFrame(frame);
		return;
	}
	const auto originalWidth = frame.width();
	const auto originalHeight = frame.height();
	auto width = (originalWidth > _aspectRatio * originalHeight)
		? int(std::round(_aspectRatio * originalHeight))
		: originalWidth;
	auto height = (originalWidth > _aspectRatio * originalHeight)
		? originalHeight
		: int(std::round(originalHeight / _aspectRatio));
	if ((width >= originalWidth && height >= originalHeight) || !width || !height) {
		_sink->OnFrame(frame);
		return;
	}

	width &= ~int(1);
	height &= ~int(1);
	const auto left = (originalWidth - width) / 2;
	const auto top = (originalHeight - height) / 2;
	rtc::scoped_refptr<webrtc::I420Buffer> croppedBuffer =
		webrtc::I420Buffer::Create(width, height);
	croppedBuffer->CropAndScaleFrom(
		*frame.video_frame_buffer()->ToI420(),
		left,
		top,
		width,
		height);
	webrtc::VideoFrame::Builder croppedBuilder =
		webrtc::VideoFrame::Builder()
		.set_video_frame_buffer(croppedBuffer)
		.set_rotation(webrtc::kVideoRotation_0)
		.set_timestamp_us(frame.timestamp_us())
		.set_id(frame.id());
	if (frame.has_update_rect()) {
		croppedBuilder.set_update_rect(frame.update_rect().ScaleWithFrame(
			frame.width(),
			frame.height(),
			left,
			top,
			width,
			height,
			width,
			height));
	}
	_sink->OnFrame(croppedBuilder.build());
#endif // WEBRTC_ANDROID
}

}  // namespace tgcalls

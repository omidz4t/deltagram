// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "base/platform/base_platform_system_media_controls.h"

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QJniObject>
#include <QtCore/QTimer>
#include <QtGui/QImage>

#include <map>

namespace base::Platform {
namespace {

using Command = SystemMediaControls::Command;
using Callback = Fn<void(int, jlong)>;
std::map<jlong, Callback> Requests;
jlong NextSession = 0;

template <typename Callback>
void OnAndroidThread(const QJniObject &session, Callback callback) {
	if (session.isValid()) {
		QNativeInterface::QAndroidApplication::runOnAndroidMainThread(
			[session, callback = std::move(callback)] {
				callback(session);
			});
	}
}

} // namespace

struct SystemMediaControls::Private {
	QJniObject session;
	jlong id = ++NextSession;
	QString name;
	QString title;
	QString artist;
	int duration = 0;
	int position = 0;
	float rate = 1.f;
	PlaybackStatus status = PlaybackStatus::Stopped;
	bool enabled = false;
	bool next = false;
	bool previous = false;
	bool playPause = false;
	bool stop = false;
	bool seek = false;
	QTimer positionTimer;
	rpl::event_stream<Command> commands;
	rpl::event_stream<float64> seeks;
	rpl::event_stream<> positionRequests;

	void updateActions() {
		OnAndroidThread(session, [
			playPause = jboolean(playPause),
			next = jboolean(next),
			previous = jboolean(previous),
			stop = jboolean(stop),
			seek = jboolean(seek)
		](const QJniObject &session) {
			session.callMethod<void>("controls", playPause, next, previous, stop, seek);
		});
	}

	void updatePlayback() {
		// Matches android.media.session.PlaybackState.
		const auto state = (status == PlaybackStatus::Playing) ? 3
			: (status == PlaybackStatus::Paused) ? 2 : 1;
		OnAndroidThread(session, [
			state = jint(state), rate = jfloat(rate), position = jlong(position)
		](const QJniObject &session) {
			session.callMethod<void>("setPlayback", state, rate, position);
		});
	}
};

SystemMediaControls::SystemMediaControls()
: _private(std::make_unique<Private>()) {
}

SystemMediaControls::~SystemMediaControls() {
	Requests.erase(_private->id);
	OnAndroidThread(_private->session, [](const QJniObject &session) {
		session.callMethod<void>("release");
	});
}

bool SystemMediaControls::init() {
	if (_private->session.isValid()) {
		return true;
	}
	const auto activity = QNativeInterface::QAndroidApplication::context();
	if (!activity.isValid()) {
		return false;
	}
	QNativeInterface::QAndroidApplication::runOnAndroidMainThread([&] {
		_private->session = QJniObject(
			"org/deltagram/android/PlaybackSession",
			"(Landroid/app/Activity;JLjava/lang/String;)V",
			activity.object(),
			_private->id,
			QJniObject::fromString(_private->name).object());
	}).waitForFinished();
	if (!_private->session.isValid()) {
		return false;
	}
	Requests.emplace(_private->id, [this](int action, jlong position) {
		if (!_private->enabled) {
			return;
		}
		const auto command = [&] {
			switch (action) {
			case 1: return Command::Play;
			case 2: return Command::Pause;
			case 3: return Command::Next;
			case 4: return Command::Previous;
			case 5: return Command::Stop;
			}
			return Command::None;
		}();
		if (command != Command::None) {
			_private->commands.fire_copy(command);
		} else if (action == 6 && _private->seek && _private->duration > 0) {
			_private->seeks.fire_copy(std::clamp(
				float64(position) / _private->duration, 0., 1.));
		}
	});
	QObject::connect(&_private->positionTimer, &QTimer::timeout, [this] {
		_private->positionRequests.fire({});
	});
	return true;
}

bool SystemMediaControls::Supported() {
	return QNativeInterface::QAndroidApplication::isActivityContext();
}

bool SystemMediaControls::seekingSupported() const { return true; }
bool SystemMediaControls::volumeSupported() const { return false; }
void SystemMediaControls::setApplicationName(const QString &name) { _private->name = name; }

void SystemMediaControls::setEnabled(bool enabled) {
	if (_private->enabled == enabled) {
		return;
	}
	_private->enabled = enabled;
	OnAndroidThread(_private->session, [enabled](const QJniObject &session) {
		session.callMethod<void>("setEnabled", jboolean(enabled));
	});
	if (enabled) {
		_private->positionTimer.start(1000);
	} else {
		_private->positionTimer.stop();
	}
}

void SystemMediaControls::setIsNextEnabled(bool value) {
	_private->next = value;
	_private->updateActions();
}
void SystemMediaControls::setIsPreviousEnabled(bool value) {
	_private->previous = value;
	_private->updateActions();
}
void SystemMediaControls::setIsPlayPauseEnabled(bool value) {
	_private->playPause = value;
	_private->updateActions();
}
void SystemMediaControls::setIsStopEnabled(bool value) {
	_private->stop = value;
	_private->updateActions();
}
void SystemMediaControls::setIsSeekEnabled(bool value) {
	_private->seek = value;
	_private->updateActions();
}
void SystemMediaControls::setPlaybackStatus(PlaybackStatus status) {
	_private->status = status;
	_private->updatePlayback();
}
void SystemMediaControls::setLoopStatus(LoopStatus) {}
void SystemMediaControls::setShuffle(bool) {}
void SystemMediaControls::setTitle(const QString &title) { _private->title = title; }
void SystemMediaControls::setArtist(const QString &artist) { _private->artist = artist; }
void SystemMediaControls::setDuration(int duration) { _private->duration = duration; }
void SystemMediaControls::setPosition(int position) {
	_private->position = position;
	_private->updatePlayback();
}
void SystemMediaControls::setPlaybackRate(float64 rate) {
	_private->rate = rate;
	_private->updatePlayback();
}
void SystemMediaControls::setPlaybackRateRange(float64, float64) {}
void SystemMediaControls::setVolume(float64) {}

void SystemMediaControls::setThumbnail(const QImage &thumbnail) {
	auto data = QByteArray();
	auto buffer = QBuffer(&data);
	if (!thumbnail.isNull() && buffer.open(QIODevice::WriteOnly)) {
		thumbnail.scaled(512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation
		).save(&buffer, "PNG");
	}
	OnAndroidThread(_private->session, [data = std::move(data)](const QJniObject &session) {
		const auto bytes = QJniArray<jbyte>::fromContainer(data);
		session.callMethod<void>("setArt", bytes);
	});
}

void SystemMediaControls::clearThumbnail() {
	setThumbnail(QImage());
}

void SystemMediaControls::clearMetadata() {
	_private->title.clear();
	_private->artist.clear();
	_private->duration = 0;
	clearThumbnail();
	updateDisplay();
}

void SystemMediaControls::updateDisplay() {
	OnAndroidThread(_private->session, [
		title = _private->title, artist = _private->artist, duration = jlong(_private->duration)
	](const QJniObject &session) {
		session.callMethod<void>("setMetadata", title, artist, duration);
	});
}

rpl::producer<Command> SystemMediaControls::commandRequests() const {
	return _private->commands.events();
}
rpl::producer<float64> SystemMediaControls::seekRequests() const {
	return _private->seeks.events();
}
rpl::producer<float64> SystemMediaControls::playbackRateChangeRequests() const {
	return rpl::never<float64>();
}
rpl::producer<float64> SystemMediaControls::volumeChangeRequests() const {
	return rpl::never<float64>();
}
rpl::producer<> SystemMediaControls::updatePositionRequests() const {
	return _private->positionRequests.events();
}

} // namespace base::Platform

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_PlaybackSession_dispatch(
		JNIEnv *, jclass, jlong token, jint command, jlong position) {
	if (const auto app = QCoreApplication::instance()) {
		QMetaObject::invokeMethod(app, [=] {
			const auto i = base::Platform::Requests.find(token);
			if (i != base::Platform::Requests.end()) {
				i->second(command, position);
			}
		}, Qt::QueuedConnection);
	}
}

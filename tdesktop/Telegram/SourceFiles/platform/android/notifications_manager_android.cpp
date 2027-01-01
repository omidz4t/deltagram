/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "platform/platform_notifications_manager.h"

#include "core/application.h"
#include "data/data_forum_topic.h"
#include "data/data_peer.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_domain.h"

#include <QtCore/QJniObject>
#include <QtCore/QTimer>
#include <QtGui/QGuiApplication>

#include <array>
#include <limits>
#include <map>

namespace Platform::Notifications {
namespace {

using System = Window::Notifications::System;

QJniObject Activity() {
	return QNativeInterface::QAndroidApplication::context();
}

class AndroidManager final : public Window::Notifications::NativeManager {
public:
	explicit AndroidManager(not_null<System*> system) : NativeManager(system) {
		QObject::connect(&_poll, &QTimer::timeout, &_poll, [=, this] {
			processOpened();
		});
		QObject::connect(qGuiApp, &QGuiApplication::applicationStateChanged,
			&_poll, [=, this](Qt::ApplicationState state) {
				if (state == Qt::ApplicationActive) {
					processOpened();
					updatePolling();
				} else {
					_poll.stop();
				}
			});
		updatePolling();
	}

	~AndroidManager() override {
		doClearAllFast();
	}

private:
	void processOpened() {
		if (!Core::IsAppLaunched() || !Core::App().domain().started()) {
			return;
		}
		auto result = QJniArray<jlong>();
		while ((result = QJniObject::callStaticMethod<QJniArray<jlong>>(
				"org/deltagram/android/NotificationTap", "nextTarget")).size() == 6) {
			const auto values = result.toContainer();
			const auto id = jint(values[0]);
			const auto notification = NotificationId{
				.contextId = ContextId{
					.sessionId = uint64(values[1]),
					.peerId = PeerId(uint64(values[2])),
					.topicRootId = MsgId(values[3]),
					.monoforumPeerId = PeerId(uint64(values[4])),
				},
				.msgId = MsgId(values[5]),
			};
			const auto item = _posted.find(id);
			if (item != end(_posted) && item->second == notification) {
				_posted.erase(item);
			}
			notificationActivated(notification);
		}
	}

	void updatePolling() {
		if (qGuiApp->applicationState() != Qt::ApplicationActive) {
			_poll.stop();
		} else if (!_poll.isActive()) {
			_poll.start(300);
		}
	}

	void doShowNativeNotification(
			NotificationInfo &&info,
			Ui::PeerUserpicView &) override {
		if (_lastId == std::numeric_limits<jint>::max()) {
			doClearAllFast();
			_lastId = 0;
		}
		const auto id = ++_lastId;
		const auto text = info.subtitle.isEmpty()
			? info.message
			: (info.subtitle + u": "_q + info.message);
		const auto key = ContextId{
			.sessionId = Window::Notifications::SessionId(&info.peer->session()),
			.peerId = info.peer->id,
			.topicRootId = info.topicRootId,
			.monoforumPeerId = info.monoforumPeerId,
		};
		const auto target = QJniArray<jlong>::fromContainer(std::array{
			jlong(id),
			jlong(key.sessionId),
			jlong(key.peerId.value),
			jlong(key.topicRootId.bare),
			jlong(key.monoforumPeerId.value),
			jlong(info.itemId.bare),
		});
		const auto posted = Activity().callMethod<jboolean>(
			"showMessageNotification", id, info.title, text, target);
		if (posted) {
			_posted.emplace(id, NotificationId{ key, info.itemId });
			if (_posted.size() > 64) {
				cancel(_posted.begin()->first);
				_posted.erase(_posted.begin());
			}
			updatePolling();
		}
	}

	void cancel(jint id) {
		Activity().callMethod<void>("cancelMessageNotification", id);
	}

	template <typename Filter>
	void clearMatching(Filter filter) {
		for (auto it = _posted.begin(); it != _posted.end();) {
			if (filter(it->second)) {
				cancel(it->first);
				it = _posted.erase(it);
			} else {
				++it;
			}
		}
		updatePolling();
	}

	void doClearAllFast() override {
		clearMatching([](NotificationId) { return true; });
	}

	void doClearFromItem(not_null<HistoryItem*> item) override {
		const auto id = NotificationId{ ItemContextId(item), item->id };
		clearMatching([=](NotificationId entry) { return entry == id; });
	}

	void doClearFromTopic(not_null<Data::ForumTopic*> topic) override {
		const auto context = ContextId{
			.sessionId = Window::Notifications::SessionId(&topic->session()),
			.peerId = topic->history()->peer->id,
			.topicRootId = topic->rootId(),
		};
		clearMatching([=](NotificationId id) { return id.contextId == context; });
	}

	void doClearFromSublist(not_null<Data::SavedSublist*> sublist) override {
		const auto context = SublistContextId(sublist);
		clearMatching([=](NotificationId id) { return id.contextId == context; });
	}

	void doClearFromHistory(not_null<History*> history) override {
		const auto sessionId = Window::Notifications::SessionId(&history->session());
		const auto peerId = history->peer->id;
		clearMatching([=](NotificationId id) {
			return id.contextId.sessionId == sessionId && id.contextId.peerId == peerId;
		});
	}

	void doClearFromSession(not_null<Main::Session*> session) override {
		const auto sessionId = Window::Notifications::SessionId(session);
		clearMatching([=](NotificationId id) { return id.contextId.sessionId == sessionId; });
	}

	bool doSkipToast() const override { return false; }
	void doMaybePlaySound(Fn<void()>) override {}
	void doMaybeFlashBounce(Fn<void()>) override {}

	QTimer _poll;
	std::map<jint, NotificationId> _posted;
	jint _lastId = 0;
};

} // namespace

bool SkipToastForCustom() { return false; }
void MaybePlaySoundForCustom(Fn<void()> play) { play(); }
void MaybeFlashBounceForCustom(Fn<void()> flash) { flash(); }
bool WaitForInputForCustom() { return false; }
bool Supported() { return true; }
bool Enforced() { return false; }
bool ByDefault() { return true; }
bool VolumeSupported() { return false; }

void Create(System *system) {
	system->setManager([=] { return std::make_unique<AndroidManager>(system); });
}

} // namespace Platform::Notifications

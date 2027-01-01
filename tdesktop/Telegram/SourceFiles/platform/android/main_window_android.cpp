/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "platform/android/main_window_android.h"

#include "core/application.h"
#include "window/window_controller.h"

#include <QJniObject>
#include <QPointer>
#include <QScreen>
#include <QThread>
#include <QtGui/QWindow>
#include <qpa/qplatformwindow.h>

#include <map>

namespace Platform {
namespace {

constexpr auto kChatActivityClass = "org/deltagram/android/ChatActivity";
auto NextChatActivity = jlong(0);
std::map<jlong, QPointer<Window::MainWindow>> ChatWindows;

template <typename Callback>
void WithChatWindow(jlong token, Callback callback) {
	if (const auto app = QCoreApplication::instance()) {
		QMetaObject::invokeMethod(app, [=] {
			const auto i = ChatWindows.find(token);
			if (i != ChatWindows.end() && i->second && !Core::Quitting()) {
				callback(i->second.data());
			}
		}, Qt::QueuedConnection);
	}
}

} // namespace

MainWindow::MainWindow(not_null<Window::Controller *> controller)
: Window::MainWindow(controller) {
	setWindowFlag(Qt::FramelessWindowHint);
}

void OpenChatActivity(not_null<Window::MainWindow*> window) {
	using Type = Window::SeparateType;
	const auto type = window->controller().id().type;
	if (type != Type::Chat && type != Type::Forum && type != Type::Community) {
		return;
	}
	// Qt Android's WId is the JNI reference to the window's QtWindow view.
	const auto view = reinterpret_cast<jobject>(window->winId());
	if (!view) {
		return;
	}
	const auto token = ++NextChatActivity;
	ChatWindows.emplace(token, window.get());
	const auto activity = QNativeInterface::QAndroidApplication::context();
	const auto hosted = QJniObject::callStaticMethod<jboolean>(
		kChatActivityClass,
		"openWindow",
		"(Landroid/app/Activity;JLandroid/view/View;)Z",
		activity.object(),
		token,
		view);
	if (!hosted) {
		ChatWindows.erase(token);
		return;
	}
	QObject::connect(window.get(), &QObject::destroyed, [=] {
		ChatWindows.erase(token);
		QJniObject::callStaticMethod<void>(kChatActivityClass, "closeWindow", token);
	});
}

void ActivateChatActivity(not_null<Window::MainWindow*> window) {
	for (const auto &[token, chat] : ChatWindows) {
		if (chat == window.get()) {
			QJniObject::callStaticMethod<void>(kChatActivityClass, "showWindow", token);
			return;
		}
	}
}

void MainWindow::updateWindowIcon() {
	setWindowIcon(Window::CreateIcon());
}

int32 ScreenNameChecksum(const QString &name) {
	return Window::DefaultScreenNameChecksum(name);
}

int32 ScreenNameChecksum(const QScreen *screen) {
	return screen ? ScreenNameChecksum(screen->name()) : 0;
}

QString ScreenDisplayLabel(const QScreen *screen) {
	return screen ? screen->name() : QString();
}

} // namespace Platform

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_ChatActivity_windowSizeChanged(
		JNIEnv *, jclass, jlong token, jint width, jint height) {
	Platform::WithChatWindow(token, [=](not_null<Window::MainWindow*> window) {
		const auto ratio = window->devicePixelRatioF();
		window->setGeometry(QRect(0, 0, qRound(width / ratio), qRound(height / ratio)));
	});
}

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_ChatActivity_windowClosed(
		JNIEnv *, jclass, jlong token, jboolean fromBack) {
	Platform::WithChatWindow(token, [=](not_null<Window::MainWindow*> window) {
		const auto controller = &window->controller();
		const auto close = crl::guard(window.get(), [=] {
			Core::App().closeWindow(controller);
		});
		if (fromBack) {
			controller->preventOrInvoke(close);
		} else {
			close();
		}
	});
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_qtproject_qt_android_DeltagramChatHost_popupOwner(
		JNIEnv *env, jclass, jobject view, jlong focused) {
	const auto app = QCoreApplication::instance();
	if (!app || QThread::currentThread() != app->thread()) {
		return 0;
	}
	for (const auto window : QGuiApplication::allWindows()) {
		const auto handle = window->handle();
		if (!handle || !env->IsSameObject(
				reinterpret_cast<jobject>(handle->winId()), view)) {
			continue;
		}
		const auto type = window->type();
		if (type != Qt::Popup && type != Qt::ToolTip
			&& type != Qt::Dialog && type != Qt::Tool) {
			return 0;
		}
		auto parent = window->transientParent();
		if (!parent) {
			return focused;
		}
		while (parent->transientParent()) {
			parent = parent->transientParent();
		}
		for (const auto &[token, chat] : Platform::ChatWindows) {
			if (chat && chat->windowHandle() == parent) {
				return token;
			}
		}
		return 0;
	}
	return 0;
}

// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "base/system_unlock.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJniObject>

namespace base {
namespace {

jlong NextUnlock = 0;
jlong PendingUnlock = 0;
Fn<void(SystemUnlockResult)> UnlockDone;

void FinishUnlock(jlong token, bool confirmed) {
	if (token == PendingUnlock && UnlockDone) {
		PendingUnlock = 0;
		const auto done = std::exchange(UnlockDone, {});
		done(confirmed ? SystemUnlockResult::Success : SystemUnlockResult::Cancelled);
	}
}

} // namespace

rpl::producer<SystemUnlockAvailability> SystemUnlockStatus(bool) {
	const QJniObject activity = QNativeInterface::QAndroidApplication::context();
	return rpl::single(SystemUnlockAvailability{
		.known = true,
		.available = activity.isValid() && activity.callMethod<jboolean>("canConfirmDeviceUnlock"),
	});
}

void SuggestSystemUnlock(
		not_null<QWidget*> parent,
		const QString &text,
		Fn<void(SystemUnlockResult)> done) {
	const QJniObject activity = QNativeInterface::QAndroidApplication::context();
	if (!activity.isValid() || PendingUnlock) {
		done(SystemUnlockResult::Cancelled);
		return;
	}
	const auto token = PendingUnlock = ++NextUnlock;
	UnlockDone = std::move(done);
	QNativeInterface::QAndroidApplication::runOnAndroidMainThread([=] {
		if (!activity.callMethod<jboolean>("confirmDeviceUnlock", text, token)) {
			if (const auto app = QCoreApplication::instance()) {
				QMetaObject::invokeMethod(app, [=] { FinishUnlock(token, false); },
					Qt::QueuedConnection);
			}
		}
	});
}

} // namespace base

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_DeltagramActivity_deviceUnlockResult(
		JNIEnv *, jclass, jlong token, jboolean confirmed) {
	if (const auto app = QCoreApplication::instance()) {
		QMetaObject::invokeMethod(app, [=] { base::FinishUnlock(token, confirmed); },
			Qt::QueuedConnection);
	}
}

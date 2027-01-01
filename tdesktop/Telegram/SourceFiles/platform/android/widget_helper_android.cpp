/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "platform/platform_widget_helper.h"

#include "platform/posix/widget_channel_posix.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJniObject>

namespace Platform::WidgetHelper {

bool Enabled() {
	return QNativeInterface::QAndroidApplication::isActivityContext();
}

QString UnsupportedReason() {
	return u"the widget helper needs an Android application context"_q;
}

Launched Launch(const QStringList &arguments) {
	Q_UNUSED(arguments);
	const QJniObject activity = QNativeInterface::QAndroidApplication::context();
	if (!activity.isValid()) {
		return { .error = UnsupportedReason() };
	}
	auto channel = CreatePosixChannel();
	if (!channel.error.empty()) {
		return { .error = QString::fromStdString(channel.error) };
	}
	const auto connection = QJniObject::callStaticObjectMethod(
		"org/deltagram/android/WidgetProcess",
		"open",
		"(Landroid/content/Context;I)Lorg/deltagram/android/WidgetProcess$Connection;",
		activity.object(),
		jint(channel.child->descriptor()));
	channel.child.reset();
	if (!connection.isValid()) {
		return { .error = u"the isolated Android widget service could not be connected"_q };
	}
	return {
		.stream = std::move(channel.parent),
		.complete = [connection](crl::time exitWait, crl::time killWait) {
			const auto finished = connection.callMethod<jboolean>(
				"finish", jlong(exitWait), jlong(killWait));
			return Completion{
				.detail = finished ? QString() : u"the isolated widget service did not exit"_q,
				.reaped = bool(finished),
			};
		},
	};
}

} // namespace Platform::WidgetHelper

/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "_other/widget_helper.h"
#include "platform/posix/widget_channel_posix.h"

#include <android/log.h>
#include <jni.h>
#include <unistd.h>

extern "C" JNIEXPORT void JNICALL
Java_org_deltagram_android_WidgetProcess_serve(JNIEnv *, jclass, jint descriptor) {
	auto stream = Platform::WidgetHelper::PosixStream(descriptor);
	if ((getuid() % 100000) < 90000 || (geteuid() % 100000) < 90000) {
		return;
	}
	const auto reason = WidgetHelper::Serve(
		stream,
		std::to_string(TDESKTOP_APP_VERSION),
		{});
	if (!reason.empty()) {
		__android_log_write(ANDROID_LOG_WARN, "DeltagramWidget", reason.c_str());
	}
}

// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include <QtCore/QDate>
#include <QtCore/QJniObject>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QSysInfo>

#include "base/platform/base_platform_info.h"

namespace Platform {

QString DeviceModelPretty() {
	const auto model = QJniObject::getStaticObjectField<jstring>(
		"android/os/Build",
		"MODEL").toString().simplified();
	return model.isEmpty() ? QStringLiteral("Android") : model;
}

QString SystemVersionPretty() {
	const auto version = QSysInfo::productVersion();
	return version.isEmpty()
		? QStringLiteral("Android")
		: QStringLiteral("Android %1").arg(version);
}

QString SystemCountry() {
	return QLocale::territoryToCode(QLocale::system().territory());
}

QString SystemLanguage() {
	const auto locale = QLocale::system();
	const auto languages = locale.uiLanguages();
	return languages.isEmpty()
		? QLocale::languageToCode(locale.language())
		: languages.front();
}

QDate WhenSystemBecomesOutdated() { return {}; }
int AutoUpdateVersion() { return 0; }
QString AutoUpdateKey() { return QStringLiteral("android"); }
bool IsX11() { return false; }
bool IsWayland() { return false; }
bool IsXwayland() { return false; }
QString GetLibcName() { return QStringLiteral("bionic"); }
QString GetLibcVersion() { return {}; }
QString GetWindowManager() { return {}; }

void Start(QJsonObject) {
}

void Finish() {
}

} // namespace Platform

/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "platform/platform_specific.h"

#include "platform/platform_file_utilities.h"
#include "platform/platform_translate_provider.h"

#include "base/platform/base_platform_process.h"
#include "base/qt_signal_producer.h"
#include "data/data_location.h"
#include "window/main_window.h"

#include <QtCore/QDir>
#include <QtCore/QJniObject>
#include <QtCore/QLocale>
#include <QtCore/QPermissions>
#include <QtCore/QSet>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QInputMethod>
#include <QtCore/QFile>
#include <QtWidgets/QApplication>
#include <sys/socket.h>
#include <signal.h>
#include <unistd.h>

namespace Platform {
namespace {

QPermission PermissionFor(PermissionType type) {
	return (type == PermissionType::Camera)
		? QPermission(QCameraPermission())
		: QPermission(QMicrophonePermission());
}

PermissionStatus ConvertPermissionStatus(Qt::PermissionStatus status) {
	switch (status) {
	case Qt::PermissionStatus::Granted: return PermissionStatus::Granted;
	case Qt::PermissionStatus::Undetermined: return PermissionStatus::CanRequest;
	case Qt::PermissionStatus::Denied: return PermissionStatus::Denied;
	}
	return PermissionStatus::Denied;
}

void LaunchSettings(const QString &action, bool forApp) {
	QNativeInterface::QAndroidApplication::runOnAndroidMainThread([=] {
		const QJniObject context = QNativeInterface::QAndroidApplication::context();
		auto intent = QJniObject(
			"android/content/Intent",
			"(Ljava/lang/String;)V",
			QJniObject::fromString(action).object());
		if (forApp) {
			const auto name = context.callMethod<QString>("getPackageName");
			const auto uri = QJniObject::callStaticObjectMethod(
				"android/net/Uri",
				"parse",
				"(Ljava/lang/String;)Landroid/net/Uri;",
				QJniObject::fromString(u"package:"_q + name).object());
			intent.callObjectMethod(
				"setData",
				"(Landroid/net/Uri;)Landroid/content/Intent;",
				uri.object());
		}
		context.callMethod<void>(
			"startActivity",
			"(Landroid/content/Intent;)V",
			intent.object());
	});
}

QSet<QWidget*> ProtectedWindows;

void UpdateSecureFlag() {
	const auto enabled = !ProtectedWindows.empty();
	QNativeInterface::QAndroidApplication::runOnAndroidMainThread([=] {
		const QJniObject activity = QNativeInterface::QAndroidApplication::context();
		const auto window = activity.callObjectMethod(
			"getWindow",
			"()Landroid/view/Window;");
		if (window.isValid()) {
			constexpr auto kSecure = jint(0x2000);
			window.callMethod<void>(enabled ? "addFlags" : "clearFlags", kSecure);
		}
		QJniObject::callStaticMethod<void>(
			"org/deltagram/android/ChatActivity", "updateSecureFlags", jboolean(enabled));
	});
}

} // namespace

void start() {}
void finish() {}

bool CheckAppTranslocation() { return true; }

void SetApplicationIcon(const QIcon &icon) {
	qApp->setWindowIcon(icon);
}

QString SingleInstanceLocalServerName(const QString &hash) {
	const auto directory = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
	QDir().mkpath(directory);
	return directory + u"/deltagram-"_q + hash;
}

bool LocalSocketPeerAllowed(qintptr descriptor) {
	auto credentials = ucred();
	auto size = socklen_t(sizeof(credentials));
	return !getsockopt(int(descriptor), SOL_SOCKET, SO_PEERCRED, &credentials, &size)
		&& size == sizeof(credentials)
		&& credentials.uid == geteuid();
}

PermissionStatus GetPermissionStatus(PermissionType type) {
	return ConvertPermissionStatus(qApp->checkPermission(PermissionFor(type)));
}

void RequestPermission(PermissionType type, Fn<void(PermissionStatus)> done) {
	qApp->requestPermission(PermissionFor(type), qApp, [done = std::move(done)](
			const QPermission &result) {
		done(ConvertPermissionStatus(result.status()));
	});
}

void OpenSystemSettingsForPermission(PermissionType) {
	LaunchSettings(u"android.settings.APPLICATION_DETAILS_SETTINGS"_q, true);
}

bool OpenSystemSettings(SystemSettingsType type) {
	if (type != SystemSettingsType::Audio) {
		return false;
	}
	LaunchSettings(u"android.settings.SOUND_SETTINGS"_q, false);
	return true;
}

void IgnoreApplicationActivationRightNow() {}

rpl::producer<bool> ApplicationHiddenValue() {
	return rpl::single(qApp->applicationState() != Qt::ApplicationActive)
		| rpl::then(base::qt_signal_producer(qApp, &QGuiApplication::applicationStateChanged)
			| rpl::map([](Qt::ApplicationState state) {
				return state != Qt::ApplicationActive;
			}));
}

int64 ClipboardChangeCount() {
	static auto count = int64(0);
	static const auto connection = QObject::connect(
		QGuiApplication::clipboard(),
		&QClipboard::dataChanged,
		qApp,
		[] { ++count; });
	return count;
}

bool AutostartSupported() { return false; }
void AutostartRequestStateFromSystem(Fn<void(bool)> done) { done(false); }
void AutostartToggle(bool, Fn<void(bool)> done) { if (done) done(false); }
bool AutostartSkip() { return true; }
bool TrayIconSupported() { return false; }
bool IsTranslateProviderAvailable() { return false; }
std::unique_ptr<Ui::TranslateProvider> CreateTranslateProvider() { return nullptr; }
bool SkipTaskbarSupported() { return false; }
bool ScreenshotProtectionSupported() { return true; }
bool AmbientScreenshotProtectionSupported() { return false; }

void SetWindowScreenshotProtection(not_null<QWidget*> window, bool enabled) {
	auto raw = window.get();
	if (enabled && !ProtectedWindows.contains(raw)) {
		ProtectedWindows.insert(raw);
		QObject::connect(raw, &QObject::destroyed, qApp, [raw] {
			ProtectedWindows.remove(raw);
			UpdateSecureFlag();
		});
	} else if (!enabled) {
		ProtectedWindows.remove(raw);
	}
	UpdateSecureFlag();
}

void WriteCrashDumpDetails() {}
void NewVersionLaunched(int) {}
QImage DefaultApplicationIcon() { return Window::Logo(); }
QString ApplicationIconName() { return u"org.deltagram.android"_q; }
bool PreventsQuit(Core::QuitReason) { return false; }
QString ExecutablePathForShortcuts() { return {}; }

void LaunchMaps(const Data::LocationPoint &point, Fn<void()> fail) {
	const auto url = QUrl(u"geo:%1,%2"_q.arg(point.latAsString(), point.lonAsString()));
	if (!QDesktopServices::openUrl(url) && fail) {
		fail();
	}
}

QString LocalizedCurrencyName(const QString &currency, const QString &languageId) {
	const auto locale = QLocale(languageId);
	return locale.currencySymbol(QLocale::CurrencyIsoCode) == currency
		? locale.currencySymbol(QLocale::CurrencyDisplayName)
		: currency;
}

CoreCounts CountCores() {
	return { .physical = std::max(QThread::idealThreadCount(), 1) };
}

std::vector<QString> KeyboardLanguages() {
	const auto method = QGuiApplication::inputMethod();
	return method ? std::vector<QString>{ method->locale().bcp47Name() }
		: std::vector<QString>();
}

void ActivateThisProcess() {
	if (const auto window = QGuiApplication::focusWindow()) {
		window->requestActivate();
	}
}

uint64 ActivationWindowId(not_null<QWidget*> window) {
	return window->winId();
}

void ActivateOtherProcess(uint64 processId, uint64 windowId) {
	base::Platform::ActivateProcessWindow(processId, windowId);
}

bool WaitForProcessExit(uint64 processId, crl::time timeout) {
	const auto deadline = crl::now() + timeout;
	while (::kill(pid_t(processId), 0) == 0) {
		if (crl::now() >= deadline) {
			return false;
		}
		QThread::msleep(25);
	}
	return errno == ESRCH;
}

namespace File::Unfused {

bool UnsafeShowOpenWith(const QString &filepath) {
	auto opened = false;
	QNativeInterface::QAndroidApplication::runOnAndroidMainThread([&] {
		const QJniObject activity = QNativeInterface::QAndroidApplication::context();
		opened = activity.isValid()
			&& activity.callMethod<jboolean>("openFileWith", filepath);
	}).waitForFinished();
	return opened;
}

} // namespace File::Unfused

namespace ThirdParty {

void start() {}

} // namespace ThirdParty

} // namespace Platform

void psCheckLocalSocket(const QString &serverName) {
	QFile::remove(serverName);
}

QString psAppDataPath() {
	return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + '/';
}

void psSendToMenu(bool, bool) {}
int psCleanup() { return 0; }
int psFixPrevious() { return 0; }

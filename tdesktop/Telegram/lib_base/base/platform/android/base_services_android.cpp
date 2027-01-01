// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "base/battery_saving.h"
#include "base/platform/base_platform_file_utilities.h"
#include "base/platform/base_platform_global_shortcuts.h"
#include "base/platform/base_platform_haptic.h"
#include "base/platform/base_platform_last_input.h"
#include "base/platform/base_platform_layout_switch.h"
#include "base/platform/base_platform_network_reachability.h"
#include "base/platform/base_platform_power_save_blocker.h"
#include "base/platform/base_platform_process.h"
#include "base/platform/base_platform_url_scheme.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJniObject>
#include <QtCore/QTimer>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QKeySequence>
#include <unistd.h>

namespace base::Platform {
namespace {

QJniObject AndroidContext() {
	return QNativeInterface::QAndroidApplication::context();
}

QJniObject PowerManager() {
	const auto context = AndroidContext();
	return context.callObjectMethod(
		"getSystemService",
		"(Ljava/lang/String;)Ljava/lang/Object;",
		QJniObject::fromString(u"power"_q).object());
}

class AndroidBatterySaving final : public AbstractBatterySaving {
public:
	explicit AndroidBatterySaving(Fn<void()> callback)
	: _manager(PowerManager())
	, _value(read()) {
		QObject::connect(&_timer, &QTimer::timeout, &_timer, [=, this] {
			const auto current = read();
			if (current != _value) {
				_value = current;
				callback();
			}
		});
		_timer.start(2000);
	}

	std::optional<bool> enabled() const override {
		return _value;
	}

private:
	std::optional<bool> read() const {
		if (!_manager.isValid()) {
			return std::nullopt;
		}
		return bool(_manager.callMethod<jboolean>("isPowerSaveMode"));
	}

	QJniObject _manager;
	std::optional<bool> _value;
	QTimer _timer;
};

void SetKeepScreenOn(bool enabled) {
	QNativeInterface::QAndroidApplication::runOnAndroidMainThread([=] {
		const auto window = AndroidContext().callObjectMethod(
			"getWindow",
			"()Landroid/view/Window;");
		if (window.isValid()) {
			constexpr auto kKeepScreenOn = jint(128);
			window.callMethod<void>(
				enabled ? "addFlags" : "clearFlags",
				kKeepScreenOn);
		}
	});
}

int DisplayBlockers = 0;
int CpuBlockers = 0;
QJniObject WakeLock;

} // namespace

std::unique_ptr<AbstractBatterySaving> CreateBatterySaving(Fn<void()> callback) {
	return std::make_unique<AndroidBatterySaving>(std::move(callback));
}

std::unique_ptr<NetworkReachability> NetworkReachability::Create() {
	// The shared implementation subscribes to Qt's Android reachability backend.
	return nullptr;
}

void Haptic() {
	QNativeInterface::QAndroidApplication::runOnAndroidMainThread([] {
		const auto window = AndroidContext().callObjectMethod(
			"getWindow",
			"()Landroid/view/Window;");
		if (const auto view = window.callObjectMethod(
				"getDecorView", "()Landroid/view/View;"); view.isValid()) {
			constexpr auto kVirtualKey = jint(1);
			view.callMethod<jboolean>("performHapticFeedback", kVirtualKey);
		}
	});
}

bool IsSwipeBackEnabled() {
	return true;
}

void BlockPowerSave(PowerSaveBlockType type, const QString &, QPointer<QWindow>) {
	if (type == PowerSaveBlockType::PreventDisplaySleep) {
		if (DisplayBlockers++ == 0) {
			SetKeepScreenOn(true);
		}
	} else if (CpuBlockers++ == 0) {
		constexpr auto kPartialWakeLock = jint(1);
		WakeLock = PowerManager().callObjectMethod(
			"newWakeLock",
			"(ILjava/lang/String;)Landroid/os/PowerManager$WakeLock;",
			kPartialWakeLock,
			QJniObject::fromString(u"Deltagram:ActiveWork"_q).object());
		if (WakeLock.isValid()) {
			WakeLock.callMethod<void>("acquire");
		}
	}
}

void UnblockPowerSave(PowerSaveBlockType type, QPointer<QWindow>) {
	if (type == PowerSaveBlockType::PreventDisplaySleep) {
		if (DisplayBlockers && --DisplayBlockers == 0) {
			SetKeepScreenOn(false);
		}
	} else if (CpuBlockers && --CpuBlockers == 0 && WakeLock.isValid()) {
		WakeLock.callMethod<void>("release");
		WakeLock = {};
	}
}

void ShowInFolder(const QString &filepath) {
	QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(filepath).absolutePath()));
}

QString FileNameFromUserString(QString name) {
	return name;
}

bool DeleteDirectory(QString path) {
	const auto info = QFileInfo(path);
	return info.isSymLink() ? QFile::remove(path) : QDir(path).removeRecursively();
}

void RemoveQuarantine(const QString &) {
}

QString CurrentExecutablePath(int argc, char *argv[]) {
	return argc ? QFile::decodeName(argv[0]) : QString();
}

QString BundledResourcesPath() {
	return u":/"_q;
}

bool RenameWithOverwrite(const QString &from, const QString &to) {
	return ::rename(QFile::encodeName(from).constData(),
		QFile::encodeName(to).constData()) == 0;
}

void FlushFileData(QFile &file) {
	if (file.flush() && file.handle() >= 0) {
		::fsync(file.handle());
	}
}

void ActivateProcessWindow(int64 pid, WId id) {
	if (pid == QCoreApplication::applicationPid()) {
		ActivateThisProcessWindow(id);
	}
}

void ActivateThisProcessWindow(WId id) {
	for (const auto window : QGuiApplication::topLevelWindows()) {
		if (window->winId() == id) {
			window->show();
			window->requestActivate();
			return;
		}
	}
}

std::optional<crl::time> LastUserInputTime() {
	return std::nullopt;
}

bool SwitchKeyboardLayoutToEnglish() {
	return false;
}

bool CheckUrlScheme(const UrlSchemeDescriptor &) {
	return false;
}

void RegisterUrlScheme(const UrlSchemeDescriptor &) {
}

void UnregisterUrlScheme(const UrlSchemeDescriptor &) {
}

namespace GlobalShortcuts {

bool Available() { return false; }
bool Allowed() { return false; }
void Start(Fn<void(GlobalShortcutKeyGeneric, bool)>) {}
void Stop() {}
QString KeyName(GlobalShortcutKeyGeneric descriptor) {
	return QKeySequence(int(descriptor)).toString();
}
bool IsToggleFullScreenKey(not_null<QKeyEvent *>) { return false; }

} // namespace GlobalShortcuts
} // namespace base::Platform

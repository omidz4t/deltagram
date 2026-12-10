/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/delta_theme.h"

#include "base/timer.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "data/data_user.h"
#include "delta/account_backend.h"
#include "delta/delta_bridge.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "storage/localstorage.h"
#include "window/themes/window_theme.h"
#include "window/themes/window_themes_embedded.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtGui/QColor>

namespace Delta {
namespace {

struct SavedProfileTheme {
	QString path;
	bool nightMode = false;
	bool systemAccent = false;
	QString accent;

	[[nodiscard]] bool operator==(const SavedProfileTheme &other) const = default;
};

struct ThemeSyncState {
	bool loaded = false;
	bool initialized = false;
	bool applying = false;
	bool shareAll = false;
	QString activeKey;
	QHash<QString, SavedProfileTheme> profiles;
	rpl::event_stream<bool> shareChanges;
	rpl::lifetime lifetime;
	std::unique_ptr<base::Timer> saveDebounce;
};

[[nodiscard]] ThemeSyncState &State() {
	static ThemeSyncState instance;
	return instance;
}

[[nodiscard]] QString SettingsPath() {
	const auto dir = cWorkingDir().isEmpty()
		? QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
		: (cWorkingDir() + u"tdata"_q);
	return dir + u"/delta_profile_themes.json"_q;
}

[[nodiscard]] std::optional<Window::Theme::EmbeddedType> EmbeddedTypeForPath(
		const QString &path) {
	for (const auto &scheme : Window::Theme::EmbeddedThemes()) {
		if (scheme.path == path) {
			return scheme.type;
		}
	}
	return std::nullopt;
}

[[nodiscard]] SavedProfileTheme CaptureCurrentTheme() {
	SavedProfileTheme result;
	const auto &obj = Window::Theme::Background()->themeObject();
	result.path = obj.pathAbsolute;
	result.nightMode = Window::Theme::IsNightMode();
	const auto &settings = Core::App().settings();
	result.systemAccent = settings.systemAccentColorEnabled();
	if (const auto type = EmbeddedTypeForPath(result.path)) {
		if (const auto color = settings.themesAccentColors().get(*type)) {
			result.accent = color->name(QColor::HexRgb);
		}
	}
	return result;
}

void EnsureLoaded() {
	auto &state = State();
	if (state.loaded) {
		return;
	}
	state.loaded = true;
	QFile file(SettingsPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(file.readAll());
	if (!doc.isObject()) {
		return;
	}
	const auto root = doc.object();
	state.shareAll = root.value(u"shareThemeAcrossProfiles"_q).toBool(false);
	const auto profilesObj = root.value(u"profiles"_q).toObject();
	for (auto i = profilesObj.constBegin(); i != profilesObj.constEnd(); ++i) {
		const auto o = i.value().toObject();
		SavedProfileTheme t;
		t.path = o.value(u"path"_q).toString();
		t.nightMode = o.value(u"nightMode"_q).toBool(false);
		t.systemAccent = o.value(u"systemAccent"_q).toBool(false);
		t.accent = o.value(u"accent"_q).toString();
		state.profiles.insert(i.key(), std::move(t));
	}
}

void Persist() {
	auto &state = State();
	const auto path = SettingsPath();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QJsonObject profilesObj;
	for (auto i = state.profiles.constBegin(); i != state.profiles.constEnd(); ++i) {
		QJsonObject o;
		o.insert(u"path"_q, i.value().path);
		o.insert(u"nightMode"_q, i.value().nightMode);
		o.insert(u"systemAccent"_q, i.value().systemAccent);
		o.insert(u"accent"_q, i.value().accent);
		profilesObj.insert(i.key(), o);
	}
	QJsonObject root;
	root.insert(u"shareThemeAcrossProfiles"_q, state.shareAll);
	root.insert(u"profiles"_q, profilesObj);
	QSaveFile file(path);
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
		file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
		file.commit();
		QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
	}
}

void ApplyTheme(const SavedProfileTheme &target) {
	if (CaptureCurrentTheme() == target) {
		return;
	}
	auto &state = State();
	state.applying = true;
	const auto guard = gsl::finally([&] {
		state.applying = false;
	});

	auto &settings = Core::App().settings();
	settings.setSystemAccentColorEnabled(target.systemAccent);
	if (const auto type = EmbeddedTypeForPath(target.path)) {
		const auto color = QColor(target.accent);
		if (!target.accent.isEmpty() && color.isValid()) {
			settings.themesAccentColors().set(*type, color);
		} else {
			settings.themesAccentColors().clear(*type);
		}
	}
	if (Window::Theme::IsNightMode() != target.nightMode) {
		Window::Theme::ToggleNightMode(target.path);
		Window::Theme::KeepApplied();
	} else {
		Window::Theme::ApplyDefaultWithPath(target.path);
		Window::Theme::KeepApplied();
	}
	Local::writeSettings();
}

} // namespace

bool ShareThemeAcrossProfiles() {
	EnsureLoaded();
	return State().shareAll;
}

void SetShareThemeAcrossProfiles(bool share) {
	EnsureLoaded();
	auto &state = State();
	if (state.shareAll == share) {
		return;
	}
	state.shareAll = share;
	if (!share && !state.activeKey.isEmpty()) {
		state.profiles.insert(state.activeKey, CaptureCurrentTheme());
	}
	Persist();
	state.shareChanges.fire_copy(share);
}

rpl::producer<bool> ShareThemeAcrossProfilesChanges() {
	EnsureLoaded();
	return State().shareChanges.events();
}

QString CoreProfileThemeKey(int accountId) {
	return (accountId > 0)
		? u"core:%1"_q.arg(accountId)
		: QString();
}

QString TelegramProfileThemeKey(std::uint64_t userId) {
	return (userId > 0)
		? u"tg:%1"_q.arg(userId)
		: QString();
}

void SaveCurrentThemeForActiveProfile() {
	EnsureLoaded();
	auto &state = State();
	if (state.applying || state.shareAll || state.activeKey.isEmpty()) {
		return;
	}
	const auto current = CaptureCurrentTheme();
	const auto existing = state.profiles.constFind(state.activeKey);
	if (existing != state.profiles.cend() && *existing == current) {
		return;
	}
	state.profiles.insert(state.activeKey, current);
	Persist();
}

void SyncProfileTheme(const QString &profileKey) {
	EnsureLoaded();
	InitProfileThemeSync();
	if (profileKey.isEmpty()) {
		return;
	}
	auto &state = State();
	state.activeKey = profileKey;
	if (state.shareAll) {
		return;
	}
	const auto found = state.profiles.constFind(profileKey);
	if (found != state.profiles.cend()) {
		ApplyTheme(*found);
	} else {
		state.profiles.insert(profileKey, CaptureCurrentTheme());
		Persist();
	}
}

void InitProfileThemeSync() {
	EnsureLoaded();
	auto &state = State();
	if (state.initialized) {
		return;
	}
	state.initialized = true;
	state.saveDebounce = std::make_unique<base::Timer>([] {
		SaveCurrentThemeForActiveProfile();
	});

	Window::Theme::Background()->updates(
	) | rpl::on_next([](const Window::Theme::BackgroundUpdate &update) {
		auto &s = State();
		if (s.applying || s.shareAll || s.activeKey.isEmpty()) {
			return;
		}
		if (update.type == Window::Theme::BackgroundUpdate::Type::ApplyingTheme
			|| update.paletteChanged()) {
			if (s.saveDebounce) {
				s.saveDebounce->callOnce(150);
			}
		}
	}, state.lifetime);

	Core::App().domain().activeValue(
	) | rpl::on_next([](Main::Account *account) {
		if (!account || !account->sessionExists()) {
			return;
		}
		if (UsesCoreBackend(account)) {
			if (const auto id = ActiveAccountId(); id > 0) {
				SyncProfileTheme(CoreProfileThemeKey(id));
			}
		} else {
			const auto uid = account->session().userId().bare;
			if (uid > 0) {
				SyncProfileTheme(TelegramProfileThemeKey(uid));
			}
		}
	}, state.lifetime);
}

std::vector<QColor> CallThemeGradientForAccount(int accountId) {
	EnsureLoaded();
	auto &state = State();
	SavedProfileTheme theme;
	const auto key = CoreProfileThemeKey(accountId);
	if (!state.shareAll && accountId > 0 && state.profiles.contains(key)) {
		theme = state.profiles.value(key);
	} else {
		theme = CaptureCurrentTheme();
	}

	QColor accent;
	if (!theme.accent.isEmpty()) {
		accent = QColor(theme.accent);
	}
	if (!accent.isValid()) {
		for (const auto &scheme : Window::Theme::EmbeddedThemes()) {
			if (scheme.path == theme.path) {
				accent = scheme.accentColor;
				break;
			}
		}
	}
	if (!accent.isValid()) {
		accent = QColor(0x40, 0xa7, 0xe3);
	}

	const auto mix = [](const QColor &base, const QColor &tint, float ratio) {
		const auto inv = 1.0f - ratio;
		return QColor(
			std::clamp(int(std::lround(base.red() * inv + tint.red() * ratio)), 0, 255),
			std::clamp(int(std::lround(base.green() * inv + tint.green() * ratio)), 0, 255),
			std::clamp(int(std::lround(base.blue() * inv + tint.blue() * ratio)), 0, 255));
	};

	const auto isDark = theme.nightMode
		|| theme.path.contains(u"night"_q, Qt::CaseInsensitive)
		|| theme.path.contains(u"tinted"_q, Qt::CaseInsensitive);
	if (isDark) {
		return {
			mix(QColor(0x16, 0x1b, 0x24), accent, 0.28f),
			mix(QColor(0x0c, 0x10, 0x17), accent, 0.12f),
		};
	}
	return {
		mix(QColor(0x1c, 0x26, 0x36), accent, 0.52f),
		mix(QColor(0x10, 0x17, 0x24), accent, 0.26f),
	};
}

} // namespace Delta

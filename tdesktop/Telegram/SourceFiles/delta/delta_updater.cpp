/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/delta_updater.h"

#include "base/timer.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "core/version.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <array>
#include <cstdio>
#ifndef Q_OS_WIN
#include <sys/stat.h>
#endif // !Q_OS_WIN

namespace Delta {
namespace {

constexpr auto kReleasesApiUrl
	= "https://api.github.com/repos/omidz4t/deltagram/releases?per_page=10";

struct SemVer {
	int major = 0;
	int minor = 0;
	int patch = 0;
	bool valid = false;

	[[nodiscard]] bool operator>(const SemVer &other) const {
		if (major != other.major) return major > other.major;
		if (minor != other.minor) return minor > other.minor;
		return patch > other.patch;
	}
};

[[nodiscard]] SemVer ParseSemVer(const QString &raw) {
	static const auto kRe = QRegularExpression(
		u"^v?(\\d+)\\.(\\d+)(?:\\.(\\d+))?"_q);
	const auto m = kRe.match(raw.trimmed());
	if (!m.hasMatch()) {
		return {};
	}
	return SemVer{
		.major = m.captured(1).toInt(),
		.minor = m.captured(2).toInt(),
		.patch = m.captured(3).isEmpty() ? 0 : m.captured(3).toInt(),
		.valid = true,
	};
}

[[nodiscard]] bool IsAllowedGitHubHost(const QUrl &url) {
	if (url.scheme() != u"https"_q) {
		return false;
	}
	const auto host = url.host().toLower();
	return host == u"api.github.com"_q
		|| host == u"github.com"_q
		|| host.endsWith(u".githubusercontent.com"_q);
}

[[nodiscard]] QNetworkRequest MakeGitHubRequest(
		const QUrl &url,
		const QString &currentVer,
		bool jsonApi) {
	QNetworkRequest req(url);
	req.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::NoLessSafeRedirectPolicy);
	req.setAttribute(
		QNetworkRequest::CookieLoadControlAttribute,
		QNetworkRequest::Manual);
	req.setAttribute(
		QNetworkRequest::CookieSaveControlAttribute,
		QNetworkRequest::Manual);
	req.setRawHeader(
		"User-Agent",
		("Deltagram/" + currentVer).toUtf8());
	if (jsonApi) {
		req.setRawHeader("Accept", "application/vnd.github+json");
	}
	return req;
}

[[nodiscard]] QString UpdaterConfigPath() {
	const auto cfg = QStandardPaths::writableLocation(
		QStandardPaths::GenericConfigLocation);
	const auto root = cfg.isEmpty()
		? (QDir::homePath() + u"/.config"_q)
		: cfg;
	return root + u"/deltagram/updater_settings.json"_q;
}

[[nodiscard]] QString UpdatesCacheDir() {
	const auto cache = QStandardPaths::writableLocation(
		QStandardPaths::GenericCacheLocation);
	const auto root = cache.isEmpty()
		? (QDir::homePath() + u"/.cache"_q)
		: cache;
	return root + u"/deltagram/updates"_q;
}

[[nodiscard]] QString CurrentVersionString() {
	const auto overrideVer = qEnvironmentVariable("DELTA_TEL_TEST_CURRENT_VERSION").trimmed();
	if (!overrideVer.isEmpty()) {
		return overrideVer;
	}
	const auto ver = QString::fromLatin1(AppVersionStr).trimmed();
	return ver.isEmpty() ? u"0.2.1"_q : ver;
}

[[nodiscard]] QString ParseSha256Text(const QString &text) {
	static const auto kHex = QRegularExpression(u"\\b([0-9a-fA-F]{64})\\b"_q);
	const auto m = kHex.match(text);
	return m.hasMatch() ? m.captured(1).toLower() : QString();
}

} // namespace

struct Updater::Impl {
	QNetworkAccessManager nam;
	rpl::variable<UpdateStatus> status;
	bool autoUpdate = true;
	bool includePrereleases = true;
	bool autoChecksStarted = false;
	std::unique_ptr<base::Timer> startupTimer;
	std::unique_ptr<base::Timer> periodicTimer;

	QNetworkReply *activeReply = nullptr;
	std::unique_ptr<QFile> partFile;
	std::unique_ptr<QCryptographicHash> hasher;
	QString expectedSha256;
	QString pendingVersion;
	QString pendingReleaseUrl;
	QString pendingBinaryUrl;
	QString pendingPartPath;
	QString pendingFinalPath;

	Impl() {
		loadSettings();
		UpdateStatus init;
		init.state = UpdateState::Idle;
		init.currentVersion = CurrentVersionString();
		status = init;
	}

	~Impl() {
		abortActive();
	}

	void loadSettings() {
		QFile f(UpdaterConfigPath());
		if (!f.open(QIODevice::ReadOnly)) {
			return;
		}
		const auto doc = QJsonDocument::fromJson(f.readAll());
		if (!doc.isObject()) {
			return;
		}
		const auto obj = doc.object();
		if (obj.contains(u"auto_update"_q)) {
			autoUpdate = obj.value(u"auto_update"_q).toBool(true);
		}
		if (obj.contains(u"include_prereleases"_q)) {
			includePrereleases = obj.value(u"include_prereleases"_q).toBool(true);
		}
	}

	void saveSettings() const {
		const auto path = UpdaterConfigPath();
		QDir().mkpath(QFileInfo(path).absolutePath());
		QJsonObject obj;
		obj.insert(u"auto_update"_q, autoUpdate);
		obj.insert(u"include_prereleases"_q, includePrereleases);
		QSaveFile f(path);
		if (f.open(QIODevice::WriteOnly)) {
			f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
			f.commit();
		}
	}

	void abortActive() {
		if (activeReply) {
			activeReply->disconnect();
			activeReply->abort();
			activeReply->deleteLater();
			activeReply = nullptr;
		}
		if (partFile) {
			partFile->close();
			partFile.reset();
		}
		if (!pendingPartPath.isEmpty()) {
			QFile::remove(pendingPartPath);
			pendingPartPath.clear();
		}
		hasher.reset();
	}

	void setFailed(const QString &msg) {
		abortActive();
		auto s = status.current();
		s.state = UpdateState::Failed;
		s.error = msg;
		status = s;
	}

	void startBinaryDownload() {
		const QUrl url(pendingBinaryUrl);
		if (!IsAllowedGitHubHost(url)) {
			setFailed(u"Untrusted release download URL."_q);
			return;
		}
		const auto dir = UpdatesCacheDir();
		QDir().mkpath(dir);
		const auto cleanTag = pendingVersion.startsWith('v')
			? pendingVersion
			: (u"v"_q + pendingVersion);
		pendingFinalPath = dir + u"/deltagram-"_q + cleanTag
#ifdef Q_OS_MAC
			+ u".dmg"_q
#endif // Q_OS_MAC
			;
		pendingPartPath = pendingFinalPath + u".part"_q;

		// Reuse already-verified cached download if present!
		if (QFileInfo::exists(pendingFinalPath)) {
			QFile existing(pendingFinalPath);
			if (existing.open(QIODevice::ReadOnly)) {
				QCryptographicHash h(QCryptographicHash::Sha256);
				if (h.addData(&existing)
					&& QString::fromLatin1(h.result().toHex()).toLower() == expectedSha256) {
#ifndef Q_OS_WIN
					::chmod(QFile::encodeName(pendingFinalPath).constData(), 0755);
#endif // !Q_OS_WIN
					UpdateStatus ready;
					ready.state = UpdateState::Ready;
					ready.currentVersion = CurrentVersionString();
					ready.latestVersion = pendingVersion;
					ready.releaseUrl = pendingReleaseUrl;
					ready.readyFilePath = pendingFinalPath;
					ready.percent = 100;
					status = ready;
					return;
				}
			}
			QFile::remove(pendingFinalPath);
		}

		QFile::remove(pendingPartPath);
		partFile = std::make_unique<QFile>(pendingPartPath);
		if (!partFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			setFailed(u"Could not create update download file."_q);
			return;
		}
		hasher = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);

		UpdateStatus dl;
		dl.state = UpdateState::Downloading;
		dl.currentVersion = CurrentVersionString();
		dl.latestVersion = pendingVersion;
		dl.releaseUrl = pendingReleaseUrl;
		dl.percent = 0;
		status = dl;

		auto *reply = nam.get(MakeGitHubRequest(url, CurrentVersionString(), false));
		activeReply = reply;

		QObject::connect(reply, &QNetworkReply::readyRead, [this, reply] {
			if (activeReply != reply || !partFile || !hasher) {
				return;
			}
			const auto chunk = reply->readAll();
			if (!chunk.isEmpty()) {
				if (partFile->write(chunk) != chunk.size()) {
					setFailed(u"Disk write error while downloading update."_q);
					return;
				}
				hasher->addData(chunk);
			}
		});

		QObject::connect(reply, &QNetworkReply::downloadProgress, [this, reply](
				qint64 received,
				qint64 total) {
			if (activeReply != reply) {
				return;
			}
			auto s = status.current();
			s.state = UpdateState::Downloading;
			s.downloadedBytes = received;
			s.totalBytes = total;
			s.percent = (total > 0)
				? int(std::clamp((received * 100) / total, qint64(0), qint64(100)))
				: 0;
			status = s;
		});

		QObject::connect(reply, &QNetworkReply::finished, [this, reply] {
			if (activeReply != reply) {
				reply->deleteLater();
				return;
			}
			activeReply = nullptr;
			const auto netErr = reply->error();
			const auto errStr = reply->errorString();
			const auto finalUrl = reply->url();
			if (partFile && hasher) {
				const auto tail = reply->readAll();
				if (!tail.isEmpty()) {
					partFile->write(tail);
					hasher->addData(tail);
				}
			}
			reply->deleteLater();

			if (netErr != QNetworkReply::NoError) {
				setFailed(u"Download failed: "_q + errStr);
				return;
			}
			if (!IsAllowedGitHubHost(finalUrl)) {
				setFailed(u"Redirected to untrusted host."_q);
				return;
			}
			if (!partFile || !hasher) {
				setFailed(u"Download state lost."_q);
				return;
			}
			partFile->flush();
			partFile->close();
			const auto actualSha = QString::fromLatin1(hasher->result().toHex()).toLower();
			partFile.reset();
			hasher.reset();

			if (actualSha != expectedSha256) {
				QFile::remove(pendingPartPath);
				pendingPartPath.clear();
				setFailed(u"SHA-256 checksum mismatch."_q);
				return;
			}

#ifndef Q_OS_WIN
			::chmod(QFile::encodeName(pendingPartPath).constData(), 0755);
#endif // !Q_OS_WIN
			QFile::remove(pendingFinalPath);
			if (!QFile::rename(pendingPartPath, pendingFinalPath)) {
				QFile::remove(pendingPartPath);
				pendingPartPath.clear();
				setFailed(u"Could not finalize update file."_q);
				return;
			}
			pendingPartPath.clear();

			UpdateStatus ready;
			ready.state = UpdateState::Ready;
			ready.currentVersion = CurrentVersionString();
			ready.latestVersion = pendingVersion;
			ready.releaseUrl = pendingReleaseUrl;
			ready.readyFilePath = pendingFinalPath;
			ready.percent = 100;
			status = ready;
		});
	}

	void checkNow(bool downloadIfAvailable) {
		abortActive();
		UpdateStatus checking;
		checking.state = UpdateState::Checking;
		checking.currentVersion = CurrentVersionString();
		status = checking;

		const QUrl apiUrl(QString::fromLatin1(kReleasesApiUrl));
		auto *reply = nam.get(MakeGitHubRequest(apiUrl, CurrentVersionString(), true));
		activeReply = reply;

		QObject::connect(reply, &QNetworkReply::finished, [this, reply, downloadIfAvailable] {
			if (activeReply != reply) {
				reply->deleteLater();
				return;
			}
			activeReply = nullptr;
			const auto netErr = reply->error();
			const auto errStr = reply->errorString();
			const auto body = reply->readAll();
			reply->deleteLater();

			if (netErr != QNetworkReply::NoError) {
				setFailed(u"Could not check GitHub Releases: "_q + errStr);
				return;
			}
			const auto doc = QJsonDocument::fromJson(body);
			if (!doc.isArray()) {
				setFailed(u"Unexpected response from GitHub Releases."_q);
				return;
			}

			const auto currentVer = ParseSemVer(CurrentVersionString());
			SemVer bestVer;
			QString bestTag;
			QString bestHtmlUrl;
			QString bestBinUrl;
			QString bestShaUrl;

			for (const auto &entry : doc.array()) {
				const auto rel = entry.toObject();
				if (rel.value(u"draft"_q).toBool()) {
					continue;
				}
				if (rel.value(u"prerelease"_q).toBool() && !includePrereleases) {
					continue;
				}
				const auto tag = rel.value(u"tag_name"_q).toString();
				const auto ver = ParseSemVer(tag);
				if (!ver.valid) {
					continue;
				}
				QString binUrl;
				QString shaUrl;
				for (const auto &assetVal : rel.value(u"assets"_q).toArray()) {
					const auto asset = assetVal.toObject();
					const auto name = asset.value(u"name"_q).toString();
					const auto dlUrl = asset.value(u"browser_download_url"_q).toString();
#ifdef Q_OS_MAC
					if (name.endsWith(u"-macos-arm64.dmg"_q)) {
						binUrl = dlUrl;
					} else if (name.endsWith(u"-macos-arm64.dmg.sha256"_q)) {
						shaUrl = dlUrl;
					}
#elif defined Q_OS_WIN
					if (name.endsWith(u"-windows-x64.zip"_q)) {
						binUrl = dlUrl;
					} else if (name.endsWith(u"-windows-x64.zip.sha256"_q)) {
						shaUrl = dlUrl;
					}
#else // Q_OS_MAC / Q_OS_WIN
					if (name == u"deltagram"_q) {
						binUrl = dlUrl;
					} else if (name == u"deltagram.sha256"_q) {
						shaUrl = dlUrl;
					}
#endif // !Q_OS_MAC && !Q_OS_WIN
				}
				if (binUrl.isEmpty() || shaUrl.isEmpty()) {
					continue;
				}
				if (!bestVer.valid || ver > bestVer) {
					bestVer = ver;
					bestTag = tag;
					bestHtmlUrl = rel.value(u"html_url"_q).toString();
					bestBinUrl = binUrl;
					bestShaUrl = shaUrl;
				}
			}

			if (!bestVer.valid || !(bestVer > currentVer)) {
				UpdateStatus latest;
				latest.state = UpdateState::UpToDate;
				latest.currentVersion = CurrentVersionString();
				latest.latestVersion = bestTag.isEmpty() ? CurrentVersionString() : bestTag;
				status = latest;
				return;
			}

			pendingVersion = bestTag;
			pendingReleaseUrl = bestHtmlUrl;
			pendingBinaryUrl = bestBinUrl;

			if (!downloadIfAvailable) {
				UpdateStatus avail;
				avail.state = UpdateState::Ready;
				avail.currentVersion = CurrentVersionString();
				avail.latestVersion = bestTag;
				avail.releaseUrl = bestHtmlUrl;
				status = avail;
				return;
			}

			const QUrl shaQurl(bestShaUrl);
			if (!IsAllowedGitHubHost(shaQurl)) {
				setFailed(u"Untrusted checksum URL."_q);
				return;
			}
			auto *shaReply = nam.get(MakeGitHubRequest(shaQurl, CurrentVersionString(), false));
			activeReply = shaReply;
			QObject::connect(shaReply, &QNetworkReply::finished, [this, shaReply] {
				if (activeReply != shaReply) {
					shaReply->deleteLater();
					return;
				}
				activeReply = nullptr;
				const auto err = shaReply->error();
				const auto errMsg = shaReply->errorString();
				const auto shaBody = QString::fromUtf8(shaReply->readAll());
				shaReply->deleteLater();
				if (err != QNetworkReply::NoError) {
					setFailed(u"Could not fetch SHA-256 checksum: "_q + errMsg);
					return;
				}
				expectedSha256 = ParseSha256Text(shaBody);
				if (expectedSha256.size() != 64) {
					setFailed(u"Invalid SHA-256 checksum format in release."_q);
					return;
				}
				startBinaryDownload();
			});
		});
	}
};

Updater &Updater::Instance() {
	static Updater instance;
	return instance;
}

Updater::Updater()
: _impl(std::make_unique<Impl>()) {
}

Updater::~Updater() = default;

bool Updater::autoUpdateEnabled() const {
	return _impl->autoUpdate;
}

void Updater::setAutoUpdateEnabled(bool enabled) {
	if (_impl->autoUpdate == enabled) {
		return;
	}
	_impl->autoUpdate = enabled;
	_impl->saveSettings();
	if (enabled) {
		checkNow(true);
	} else {
		stop();
	}
}

bool Updater::includePrereleases() const {
	return _impl->includePrereleases;
}

void Updater::setIncludePrereleases(bool include) {
	if (_impl->includePrereleases == include) {
		return;
	}
	_impl->includePrereleases = include;
	_impl->saveSettings();
	checkNow(true);
}

QString Updater::currentVersion() const {
	return CurrentVersionString();
}

UpdateStatus Updater::status() const {
	return _impl->status.current();
}

rpl::producer<UpdateStatus> Updater::statusValue() const {
	return _impl->status.value();
}

void Updater::startAutomaticChecks() {
	if (_impl->autoChecksStarted) {
		return;
	}
	_impl->autoChecksStarted = true;
	if (const auto app = QCoreApplication::instance()) {
		QObject::connect(app, &QCoreApplication::aboutToQuit, [this] {
			if (_impl->startupTimer) {
				_impl->startupTimer->cancel();
			}
			if (_impl->periodicTimer) {
				_impl->periodicTimer->cancel();
			}
			_impl->abortActive();
		});
	}
	_impl->startupTimer = std::make_unique<base::Timer>([this] {
		if (!_impl->autoUpdate) {
			return;
		}
		const auto st = _impl->status.current().state;
		if (st == UpdateState::Idle || st == UpdateState::Failed) {
			checkNow(true);
		}
	});
	_impl->periodicTimer = std::make_unique<base::Timer>([this] {
		if (!_impl->autoUpdate) {
			return;
		}
		const auto st = _impl->status.current().state;
		if (st != UpdateState::Checking
			&& st != UpdateState::Downloading
			&& st != UpdateState::Ready) {
			checkNow(true);
		}
	});
	if (_impl->autoUpdate) {
		_impl->startupTimer->callOnce(5 * crl::time(1000));
	}
	_impl->periodicTimer->callEach(2 * 60 * 60 * crl::time(1000));
}

void Updater::checkNow(bool downloadIfAvailable) {
	_impl->checkNow(downloadIfAvailable);
}

void Updater::stop() {
	_impl->abortActive();
	UpdateStatus idle;
	idle.state = UpdateState::Idle;
	idle.currentVersion = CurrentVersionString();
	_impl->status = idle;
}

bool Updater::installAndRestart(QString *errorOut) {
	const auto cur = _impl->status.current();
	if (cur.state != UpdateState::Ready || cur.readyFilePath.isEmpty()
		|| !QFileInfo::exists(cur.readyFilePath)) {
		if (errorOut) *errorOut = u"No downloaded update is ready."_q;
		return false;
	}

#ifdef Q_OS_MAC
	if (!QProcess::startDetached(u"/usr/bin/open"_q, { cur.readyFilePath })) {
		if (errorOut) *errorOut = u"Could not open downloaded DMG."_q;
		return false;
	}
	return true;
#elif defined Q_OS_WIN
	const auto exePath = QCoreApplication::applicationFilePath();
	const auto appDir = QCoreApplication::applicationDirPath();
	if (!QFileInfo(appDir).isWritable()) {
		if (!cur.releaseUrl.isEmpty()) {
			File::OpenUrl(cur.releaseUrl);
		}
		if (errorOut) {
			*errorOut = u"Install location is read-only — opened release page."_q;
		}
		return false;
	}
	const auto script = u"$pid=%1; $zip='%2'; $dst='%3'; $exe='%4'; "
		"while (Get-Process -Id $pid -ErrorAction SilentlyContinue) { Start-Sleep -Milliseconds 150 }; "
		"$tmp = Join-Path $env:TEMP ('deltagram-upd-' + [guid]::NewGuid().ToString('N')); "
		"Expand-Archive -LiteralPath $zip -DestinationPath $tmp -Force; "
		"$src = Get-ChildItem -LiteralPath $tmp -Directory | Select-Object -First 1; "
		"if ($src) { Copy-Item -Path (Join-Path $src.FullName '*') -Destination $dst -Recurse -Force } "
		"else { Copy-Item -Path (Join-Path $tmp '*') -Destination $dst -Recurse -Force }; "
		"Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue; "
		"Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue; "
		"Start-Process -FilePath $exe"_q
		.arg(QCoreApplication::applicationPid())
		.arg(QString(cur.readyFilePath).replace('\'', u"''"_q))
		.arg(QString(appDir).replace('\'', u"''"_q))
		.arg(QString(exePath).replace('\'', u"''"_q));
	if (!QProcess::startDetached(
			u"powershell.exe"_q,
			{ u"-NoProfile"_q, u"-ExecutionPolicy"_q, u"Bypass"_q, u"-WindowStyle"_q, u"Hidden"_q, u"-Command"_q, script })) {
		if (errorOut) *errorOut = u"Could not launch Windows update script."_q;
		return false;
	}
	Core::Quit();
	return true;
#else // Q_OS_MAC / Q_OS_WIN
	const auto exePath = qEnvironmentVariable("DELTA_TEL_EXECUTABLE");
	if (exePath.isEmpty() || !QFileInfo::exists(exePath)) {
		if (!cur.releaseUrl.isEmpty()) {
			File::OpenUrl(cur.releaseUrl);
		}
		if (errorOut) {
			*errorOut = u"Not running from a portable Deltagram binary — opened release page."_q;
		}
		return false;
	}

	const QFileInfo exeInfo(exePath);
	const auto parentDir = exeInfo.absolutePath();
	if (!QFileInfo(parentDir).isWritable()) {
		if (!cur.releaseUrl.isEmpty()) {
			File::OpenUrl(cur.releaseUrl);
		}
		if (errorOut) {
			*errorOut = u"Install location is read-only — opened release page."_q;
		}
		return false;
	}

	const auto staged = parentDir + u"/.deltagram-update.tmp"_q;
	QFile::remove(staged);
	if (!QFile::copy(cur.readyFilePath, staged)) {
		if (errorOut) *errorOut = u"Could not stage update binary."_q;
		return false;
	}
	::chmod(QFile::encodeName(staged).constData(), 0755);

	// Atomic POSIX rename replaces the running binary safely on disk.
	if (::rename(
			QFile::encodeName(staged).constData(),
			QFile::encodeName(exePath).constData()) != 0) {
		QFile::remove(staged);
		if (errorOut) *errorOut = u"Could not replace executable atomically."_q;
		return false;
	}

	QFile::remove(cur.readyFilePath);
	// Wait for the current process to exit and release its single-instance
	// socket before exec'ing the replaced binary with the original arguments.
	auto relaunchArgs = QStringList{
		u"-c"_q,
		u"pid=$1; exe=$2; shift 2; i=0; while [ $i -lt 100 ] && kill -0 \"$pid\" 2>/dev/null; do sleep 0.1; i=$((i+1)); done; exec \"$exe\" \"$@\""_q,
		u"deltagram-relaunch"_q,
		QString::number(QCoreApplication::applicationPid()),
		exePath,
	};
	for (const auto &arg : QCoreApplication::arguments().mid(1)) {
		relaunchArgs.push_back(arg);
	}
	QProcess::startDetached(u"/bin/sh"_q, relaunchArgs);
	Core::Quit();
	return true;
#endif // !Q_OS_MAC
}

} // namespace Delta

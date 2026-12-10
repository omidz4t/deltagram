/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/delta_core_manager.h"

#include "core/application.h"
#include "core/version.h"
#include "ui/style/style_core.h"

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
#include <QtCore/QTemporaryDir>
#include <QtCore/QUrl>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#ifndef Q_OS_WIN
#include <sys/stat.h>
#endif // !Q_OS_WIN

namespace Delta {
namespace {

constexpr auto kBundledCoreVersion = "v2.69.0";

[[nodiscard]] QString CoreKindKey(CoreKind kind) {
	return (kind == CoreKind::Madcore) ? u"madcore"_q : u"chatmail"_q;
}

[[nodiscard]] CoreKind ParseCoreKind(const QString &key) {
	return (key.trimmed().toLower() == u"madcore"_q)
		? CoreKind::Madcore
		: CoreKind::Chatmail;
}

[[nodiscard]] QString ReleasesApiUrl(CoreKind kind) {
	return (kind == CoreKind::Madcore)
		? u"https://api.github.com/repos/omidz4t/madcore/releases?per_page=15"_q
		: u"https://api.github.com/repos/chatmail/core/releases?per_page=15"_q;
}

[[nodiscard]] QString PlatformRpcAssetName() {
#if defined Q_OS_WIN
	return u"deltachat-rpc-server-win64.exe"_q;
#elif defined Q_OS_MAC
#if defined Q_PROCESSOR_ARM_64 || defined __aarch64__
	return u"deltachat-rpc-server-aarch64-macos"_q;
#else // arm64
	return u"deltachat-rpc-server-x86_64-macos"_q;
#endif // !arm64
#elif defined Q_OS_LINUX
#if defined Q_PROCESSOR_ARM_64 || defined __aarch64__
	return u"deltachat-rpc-server-aarch64-linux"_q;
#else // arm64
	return u"deltachat-rpc-server-x86_64-linux"_q;
#endif // !arm64
#else
	return u"deltachat-rpc-server-x86_64-linux"_q;
#endif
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

[[nodiscard]] QNetworkRequest MakeGitHubRequest(const QUrl &url, bool jsonApi) {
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
	const auto ver = QString::fromLatin1(AppVersionStr).trimmed();
	req.setRawHeader("User-Agent", ("Deltagram/" + (ver.isEmpty() ? u"0.7.0"_q : ver)).toUtf8());
	if (jsonApi) {
		req.setRawHeader("Accept", "application/vnd.github+json");
	}
	return req;
}

[[nodiscard]] QString CoreConfigPath() {
	const auto cfg = QStandardPaths::writableLocation(
		QStandardPaths::GenericConfigLocation);
	const auto root = cfg.isEmpty()
		? (QDir::homePath() + u"/.config"_q)
		: cfg;
	return root + u"/deltagram/core_engine.json"_q;
}

[[nodiscard]] QString CoresInstallDir() {
	const auto data = QStandardPaths::writableLocation(
		QStandardPaths::GenericDataLocation);
	const auto root = data.isEmpty()
		? (QDir::homePath() + u"/.local/share"_q)
		: data;
	return root + u"/deltagram/cores"_q;
}

[[nodiscard]] QString BundledRpcPath() {
#ifdef Q_OS_WIN
	const auto bundled = QCoreApplication::applicationDirPath()
		+ u"/deltachat-rpc-server.exe"_q;
#else // Q_OS_WIN
	const auto bundled = QCoreApplication::applicationDirPath()
		+ u"/deltachat-rpc-server"_q;
#endif // !Q_OS_WIN
	return QFileInfo::exists(bundled) ? bundled : QString();
}

[[nodiscard]] QString ExtractSha256ForAsset(
		const QString &sumsText,
		const QString &assetName) {
	for (const auto &rawLine : sumsText.split('\n')) {
		const auto line = rawLine.trimmed();
		if (line.isEmpty()) {
			continue;
		}
		static const auto kRe = QRegularExpression(
			u"^([0-9a-fA-F]{64})\\s+\\*?(.+)$"_q);
		const auto m = kRe.match(line);
		if (m.hasMatch()) {
			const auto file = QFileInfo(m.captured(2).trimmed()).fileName();
			if (file == assetName) {
				return m.captured(1).toLower();
			}
		}
	}
	return QString();
}

[[nodiscard]] bool SmokeTestCoreBinary(
		const QString &binaryPath,
		QString *detectedVersion,
		QString *errorOut) {
	QTemporaryDir tmp;
	if (!tmp.isValid()) {
		if (errorOut) *errorOut = u"Could not create temp directory for core check."_q;
		return false;
	}
	QProcess proc;
	QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
	env.remove(u"LD_LIBRARY_PATH"_q);
	env.insert(u"DC_ACCOUNTS_PATH"_q, tmp.path());
	proc.setProcessEnvironment(env);
	proc.setProcessChannelMode(QProcess::SeparateChannels);
	proc.start(binaryPath, {});
	if (!proc.waitForStarted(4000)) {
		if (errorOut) {
			*errorOut = u"Downloaded core binary failed to start: "_q
				+ proc.errorString();
		}
		return false;
	}
	const auto req = QByteArray(
		"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"get_system_info\",\"params\":[]}\n");
	proc.write(req);
	proc.waitForBytesWritten(2000);
	QByteArray buf;
	bool ok = false;
	for (auto i = 0; i < 40 && !ok; ++i) {
		if (proc.waitForReadyRead(150)) {
			buf.append(proc.readAllStandardOutput());
			const auto nl = buf.indexOf('\n');
			if (nl >= 0) {
				const auto line = buf.left(nl);
				const auto doc = QJsonDocument::fromJson(line);
				const auto res = doc.object().value(u"result"_q).toObject();
				if (!res.isEmpty()) {
					if (detectedVersion) {
						*detectedVersion = res.value(u"deltachat_core_version"_q).toString();
					}
					ok = true;
				}
			}
		} else if (proc.state() == QProcess::NotRunning) {
			break;
		}
	}
	proc.terminate();
	if (!proc.waitForFinished(1500)) {
		proc.kill();
		proc.waitForFinished(1000);
	}
	if (!ok && errorOut) {
		const auto err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
		*errorOut = err.isEmpty()
			? u"Downloaded core binary did not respond to JSON-RPC."_q
			: (u"Core verification failed: "_q + err.left(180));
	}
	return ok;
}

void RelaunchCurrentApp() {
	const auto envExe = qEnvironmentVariable("DELTA_TEL_EXECUTABLE");
	const auto exePath = (!envExe.isEmpty() && QFileInfo::exists(envExe))
		? envExe
		: QCoreApplication::applicationFilePath();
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
}

} // namespace

QString CoreDisplayName(CoreKind kind) {
	return (kind == CoreKind::Madcore)
		? u"Madcore"_q
		: u"Chatmail Core"_q;
}

QString CoreSubtitle(CoreKind kind) {
	return (kind == CoreKind::Madcore)
		? u"Performance-focused fork (not security tested)"_q
		: u"Official upstream Delta Chat core"_q;
}

QString CoreIconResource(CoreKind kind) {
	return (kind == CoreKind::Madcore)
		? u":/gui/art/core_madcore.png"_q
		: u":/gui/art/core_chatmail.png"_q;
}

QImage CoreIconImage(CoreKind kind, int logicalSize) {
	const auto ratio = style::DevicePixelRatio();
	const auto px = std::max(1, logicalSize * ratio);
	QImage src(CoreIconResource(kind));
	if (src.isNull()) {
		return QImage();
	}
	auto scaled = src.scaled(
		px,
		px,
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation);
	auto out = QImage(px, px, QImage::Format_ARGB32_Premultiplied);
	out.fill(Qt::transparent);
	{
		QPainter p(&out);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		QPainterPath clip;
		clip.addRoundedRect(QRectF(0, 0, px, px), px * 0.22, px * 0.22);
		p.setClipPath(clip);
		p.drawImage(
			QRect((px - scaled.width()) / 2, (px - scaled.height()) / 2,
				scaled.width(), scaled.height()),
			scaled);
	}
	out.setDevicePixelRatio(ratio);
	return out;
}

bool IsCustomCoreBinary(const QString &path) {
	if (path.isEmpty()) {
		return false;
	}
	const auto base = QDir::cleanPath(CoresInstallDir());
	const auto clean = QDir::cleanPath(path);
	return clean.startsWith(base + '/');
}

struct CoreManager::Impl {
	QNetworkAccessManager nam;
	rpl::variable<ActiveCoreInfo> active;
	rpl::variable<CoreDownloadStatus> dlStatus;

	QNetworkReply *activeReply = nullptr;
	std::unique_ptr<QFile> partFile;
	std::unique_ptr<QCryptographicHash> hasher;
	QString expectedSha256;
	QString pendingPartPath;
	QString pendingFinalPath;
	CoreRelease pendingRelease;

	Impl() {
		loadConfig();
	}

	~Impl() {
		abortDownload();
	}

	void loadConfig() {
		ActiveCoreInfo info;
		info.kind = CoreKind::Chatmail;
		info.version = QString::fromLatin1(kBundledCoreVersion);
		info.binaryPath = BundledRpcPath();
		info.isCustom = false;

		QFile f(CoreConfigPath());
		if (f.open(QIODevice::ReadOnly)) {
			const auto doc = QJsonDocument::fromJson(f.readAll());
			if (doc.isObject()) {
				const auto obj = doc.object();
				const auto binPath = obj.value(u"binaryPath"_q).toString();
				if (!binPath.isEmpty() && QFileInfo::exists(binPath)) {
					info.kind = ParseCoreKind(obj.value(u"kind"_q).toString());
					info.version = obj.value(u"version"_q).toString();
					info.binaryPath = binPath;
					info.isCustom = true;
				}
			}
		}
		active = info;
	}

	bool saveConfig(const ActiveCoreInfo &info) {
		const auto path = CoreConfigPath();
		QDir().mkpath(QFileInfo(path).absolutePath());
		if (!info.isCustom) {
			QFile::remove(path);
			active = info;
			return true;
		}
		QJsonObject obj;
		obj.insert(u"kind"_q, CoreKindKey(info.kind));
		obj.insert(u"version"_q, info.version);
		obj.insert(u"binaryPath"_q, info.binaryPath);
		QSaveFile f(path);
		if (!f.open(QIODevice::WriteOnly)) {
			return false;
		}
		f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
		if (!f.commit()) {
			return false;
		}
		active = info;
		return true;
	}

	void abortDownload() {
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

	void setDownloadFailed(const QString &msg) {
		abortDownload();
		auto s = dlStatus.current();
		s.state = CoreDownloadState::Failed;
		s.error = msg;
		dlStatus = s;
	}

	void startBinaryDownload() {
		const QUrl url(pendingRelease.downloadUrl);
		if (!IsAllowedGitHubHost(url)) {
			setDownloadFailed(u"Untrusted release download URL."_q);
			return;
		}
		auto safeTag = pendingRelease.tag;
		safeTag.replace(QRegularExpression(u"[^a-zA-Z0-9._-]"_q), u"_"_q);
		const auto targetDir = CoresInstallDir()
			+ '/' + CoreKindKey(pendingRelease.kind)
			+ '-' + safeTag;
		QDir().mkpath(targetDir);
#ifdef Q_OS_WIN
		pendingFinalPath = targetDir + u"/deltachat-rpc-server.exe"_q;
#else // Q_OS_WIN
		pendingFinalPath = targetDir + u"/deltachat-rpc-server"_q;
#endif // !Q_OS_WIN
		pendingPartPath = pendingFinalPath + u".part"_q;

		// Reuse existing verified binary if already downloaded
		if (QFileInfo::exists(pendingFinalPath)) {
			bool shaOk = expectedSha256.isEmpty();
			if (!shaOk) {
				QFile existing(pendingFinalPath);
				if (existing.open(QIODevice::ReadOnly)) {
					QCryptographicHash h(QCryptographicHash::Sha256);
					if (h.addData(&existing)
						&& QString::fromLatin1(h.result().toHex()).toLower() == expectedSha256) {
						shaOk = true;
					}
				}
			}
			if (shaOk) {
#ifndef Q_OS_WIN
				::chmod(QFile::encodeName(pendingFinalPath).constData(), 0755);
#endif // !Q_OS_WIN
				QString verErr;
				if (SmokeTestCoreBinary(pendingFinalPath, nullptr, &verErr)) {
					CoreDownloadStatus ready;
					ready.state = CoreDownloadState::Ready;
					ready.kind = pendingRelease.kind;
					ready.version = pendingRelease.tag;
					ready.readyBinaryPath = pendingFinalPath;
					ready.percent = 100;
					dlStatus = ready;
					return;
				}
			}
			QFile::remove(pendingFinalPath);
		}

		QFile::remove(pendingPartPath);
		partFile = std::make_unique<QFile>(pendingPartPath);
		if (!partFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			setDownloadFailed(u"Could not create core download file."_q);
			return;
		}
		hasher = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);

		CoreDownloadStatus dl;
		dl.state = CoreDownloadState::Downloading;
		dl.kind = pendingRelease.kind;
		dl.version = pendingRelease.tag;
		dl.totalBytes = pendingRelease.sizeBytes;
		dl.percent = 0;
		dlStatus = dl;

		auto *reply = nam.get(MakeGitHubRequest(url, false));
		activeReply = reply;

		QObject::connect(reply, &QNetworkReply::readyRead, [this, reply] {
			if (activeReply != reply || !partFile || !hasher) {
				return;
			}
			const auto chunk = reply->readAll();
			if (!chunk.isEmpty()) {
				if (partFile->write(chunk) != chunk.size()) {
					setDownloadFailed(u"Disk write error while downloading core."_q);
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
			auto s = dlStatus.current();
			s.state = CoreDownloadState::Downloading;
			s.downloadedBytes = received;
			s.totalBytes = (total > 0) ? total : pendingRelease.sizeBytes;
			s.percent = (s.totalBytes > 0)
				? int(std::clamp((received * 100) / s.totalBytes, qint64(0), qint64(100)))
				: 0;
			dlStatus = s;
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
				setDownloadFailed(u"Download failed: "_q + errStr);
				return;
			}
			if (!IsAllowedGitHubHost(finalUrl)) {
				setDownloadFailed(u"Redirected to untrusted host."_q);
				return;
			}
			if (!partFile || !hasher) {
				setDownloadFailed(u"Download state lost."_q);
				return;
			}
			partFile->flush();
			partFile->close();
			const auto actualSha = QString::fromLatin1(hasher->result().toHex()).toLower();
			partFile.reset();
			hasher.reset();

			if (!expectedSha256.isEmpty() && actualSha != expectedSha256) {
				QFile::remove(pendingPartPath);
				pendingPartPath.clear();
				setDownloadFailed(u"SHA-256 checksum mismatch."_q);
				return;
			}

#ifndef Q_OS_WIN
			::chmod(QFile::encodeName(pendingPartPath).constData(), 0755);
#endif // !Q_OS_WIN
			QFile::remove(pendingFinalPath);
			if (!QFile::rename(pendingPartPath, pendingFinalPath)) {
				QFile::remove(pendingPartPath);
				pendingPartPath.clear();
				setDownloadFailed(u"Could not finalize core binary."_q);
				return;
			}
			pendingPartPath.clear();

			auto verifying = dlStatus.current();
			verifying.state = CoreDownloadState::Verifying;
			verifying.percent = 100;
			dlStatus = verifying;

			QString smokeErr;
			if (!SmokeTestCoreBinary(pendingFinalPath, nullptr, &smokeErr)) {
				QFile::remove(pendingFinalPath);
				setDownloadFailed(smokeErr);
				return;
			}

			CoreDownloadStatus ready;
			ready.state = CoreDownloadState::Ready;
			ready.kind = pendingRelease.kind;
			ready.version = pendingRelease.tag;
			ready.readyBinaryPath = pendingFinalPath;
			ready.percent = 100;
			dlStatus = ready;
		});
	}
};

CoreManager &CoreManager::Instance() {
	static CoreManager instance;
	return instance;
}

CoreManager::CoreManager()
: _impl(std::make_unique<Impl>()) {
}

CoreManager::~CoreManager() = default;

ActiveCoreInfo CoreManager::activeCore() const {
	return _impl->active.current();
}

rpl::producer<ActiveCoreInfo> CoreManager::activeCoreValue() const {
	return _impl->active.value();
}

QString CoreManager::resolveRpcBinary() const {
	const auto envProgram = qEnvironmentVariable("DELTA_TEL_RPC");
	if (!envProgram.isEmpty()) {
		return envProgram;
	}
	const auto cur = _impl->active.current();
	if (cur.isCustom && !cur.binaryPath.isEmpty() && QFileInfo::exists(cur.binaryPath)) {
		return cur.binaryPath;
	}
	return BundledRpcPath();
}

void CoreManager::recordRunningCoreVersion(const QString &version) {
	if (version.isEmpty()) {
		return;
	}
	auto cur = _impl->active.current();
	if (!cur.isCustom && cur.version != version) {
		cur.version = version;
		_impl->active = cur;
	}
}

void CoreManager::fetchReleases(
		CoreKind kind,
		Fn<void(std::vector<CoreRelease>, QString error)> done) {
	const QUrl url(ReleasesApiUrl(kind));
	auto *reply = _impl->nam.get(MakeGitHubRequest(url, true));
	const auto wantedAsset = PlatformRpcAssetName();

	QObject::connect(reply, &QNetworkReply::finished, [reply, kind, wantedAsset, done = std::move(done)] {
		const auto netErr = reply->error();
		const auto errStr = reply->errorString();
		const auto body = reply->readAll();
		reply->deleteLater();

		if (netErr != QNetworkReply::NoError) {
			if (done) done({}, u"Could not load releases: "_q + errStr);
			return;
		}
		const auto doc = QJsonDocument::fromJson(body);
		if (!doc.isArray()) {
			if (done) done({}, u"Unexpected GitHub Releases response."_q);
			return;
		}

		std::vector<CoreRelease> releases;
		for (const auto &entry : doc.array()) {
			const auto rel = entry.toObject();
			if (rel.value(u"draft"_q).toBool()) {
				continue;
			}
			const auto tag = rel.value(u"tag_name"_q).toString();
			if (tag.isEmpty()) {
				continue;
			}
			QString dlUrl;
			QString shaUrl;
			qint64 sizeBytes = 0;
			for (const auto &assetVal : rel.value(u"assets"_q).toArray()) {
				const auto asset = assetVal.toObject();
				const auto name = asset.value(u"name"_q).toString();
				const auto urlStr = asset.value(u"browser_download_url"_q).toString();
				if (name == wantedAsset) {
					dlUrl = urlStr;
					sizeBytes = asset.value(u"size"_q).toVariant().toLongLong();
				} else if (name == u"SHA256SUMS"_q) {
					shaUrl = urlStr;
				}
			}
			if (dlUrl.isEmpty()) {
				continue;
			}
			CoreRelease item;
			item.kind = kind;
			item.tag = tag;
			item.title = rel.value(u"name"_q).toString();
			if (item.title.isEmpty()) {
				item.title = tag;
			}
			item.downloadUrl = dlUrl;
			item.sha256Url = shaUrl;
			item.assetName = wantedAsset;
			item.sizeBytes = sizeBytes;
			item.prerelease = rel.value(u"prerelease"_q).toBool();
			releases.push_back(std::move(item));
		}

		if (releases.empty()) {
			if (done) {
				done({}, u"No releases with %1 found yet."_q.arg(wantedAsset));
			}
			return;
		}
		if (done) {
			done(std::move(releases), QString());
		}
	});
}

void CoreManager::downloadAndPrepare(const CoreRelease &release) {
	_impl->abortDownload();
	_impl->pendingRelease = release;
	_impl->expectedSha256.clear();

	CoreDownloadStatus start;
	start.state = CoreDownloadState::Downloading;
	start.kind = release.kind;
	start.version = release.tag;
	start.totalBytes = release.sizeBytes;
	start.percent = 0;
	_impl->dlStatus = start;

	if (release.sha256Url.isEmpty()) {
		_impl->startBinaryDownload();
		return;
	}

	const QUrl shaUrl(release.sha256Url);
	if (!IsAllowedGitHubHost(shaUrl)) {
		_impl->setDownloadFailed(u"Untrusted checksum URL."_q);
		return;
	}
	auto *shaReply = _impl->nam.get(MakeGitHubRequest(shaUrl, false));
	_impl->activeReply = shaReply;
	QObject::connect(shaReply, &QNetworkReply::finished, [this, shaReply] {
		if (_impl->activeReply != shaReply) {
			shaReply->deleteLater();
			return;
		}
		_impl->activeReply = nullptr;
		const auto err = shaReply->error();
		const auto body = QString::fromUtf8(shaReply->readAll());
		shaReply->deleteLater();
		if (err == QNetworkReply::NoError) {
			_impl->expectedSha256 = ExtractSha256ForAsset(
				body,
				_impl->pendingRelease.assetName);
		}
		_impl->startBinaryDownload();
	});
}

void CoreManager::cancelDownload() {
	_impl->abortDownload();
	CoreDownloadStatus idle;
	idle.state = CoreDownloadState::Idle;
	_impl->dlStatus = idle;
}

CoreDownloadStatus CoreManager::downloadStatus() const {
	return _impl->dlStatus.current();
}

rpl::producer<CoreDownloadStatus> CoreManager::downloadStatusValue() const {
	return _impl->dlStatus.value();
}

bool CoreManager::activateAndRestart(
		CoreKind kind,
		const QString &version,
		const QString &binaryPath,
		QString *errorOut) {
	if (binaryPath.isEmpty() || !QFileInfo::exists(binaryPath)) {
		if (errorOut) *errorOut = u"Core binary not found."_q;
		return false;
	}
	ActiveCoreInfo info;
	info.kind = kind;
	info.version = version;
	info.binaryPath = binaryPath;
	info.isCustom = true;
	if (!_impl->saveConfig(info)) {
		if (errorOut) *errorOut = u"Could not save core configuration."_q;
		return false;
	}
	RelaunchCurrentApp();
	return true;
}

bool CoreManager::resetToBundledAndRestart(QString *errorOut) {
	ActiveCoreInfo info;
	info.kind = CoreKind::Chatmail;
	info.version = QString::fromLatin1(kBundledCoreVersion);
	info.binaryPath = BundledRpcPath();
	info.isCustom = false;
	if (!_impl->saveConfig(info)) {
		if (errorOut) *errorOut = u"Could not reset core configuration."_q;
		return false;
	}
	RelaunchCurrentApp();
	return true;
}

} // namespace Delta

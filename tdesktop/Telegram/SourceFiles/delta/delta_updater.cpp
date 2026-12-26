/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/delta_updater.h"

#include "base/timer.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "core/version.h"

#include <QtCore/QByteArrayView>
#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaObject>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <array>
#include <atomic>
#include <cstdio>
#include <functional>
#ifndef Q_OS_WIN
#include <sys/stat.h>
#endif // !Q_OS_WIN

namespace Delta {
namespace {

constexpr auto kReleasesApiUrl
	= "https://api.github.com/repos/omidz4t/deltagram/releases?per_page=10";
constexpr qint64 kDownloadReadBufferSize = 512 * 1024;
constexpr qint64 kDownloadChunkSize = 128 * 1024;
constexpr qint64 kProgressThrottleMs = 200;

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

class UpdateWorker final : public QObject {
public:
	using PublishFn = std::function<void(uint64_t, UpdateStatus)>;

	UpdateWorker(
		std::shared_ptr<std::atomic<uint64_t>> generation,
		PublishFn publish)
	: _generation(std::move(generation))
	, _publish(std::move(publish))
	, _readBuf(kDownloadChunkSize, Qt::Uninitialized) {
	}

	~UpdateWorker() override {
		abortActive();
	}

	void abortActive() {
		if (_activeReply) {
			_activeReply->disconnect();
			_activeReply->abort();
			_activeReply->deleteLater();
			_activeReply = nullptr;
		}
		if (_partFile) {
			_partFile->close();
			_partFile.reset();
		}
		if (!_pendingPartPath.isEmpty()) {
			QFile::remove(_pendingPartPath);
			_pendingPartPath.clear();
		}
		_hasher.reset();
	}

	void startCheck(
			uint64_t gen,
			bool downloadIfAvailable,
			bool includePrereleases,
			const QString &currentVersion) {
		abortActive();
		if (isStale(gen)) {
			return;
		}
		if (!_nam) {
			_nam = new QNetworkAccessManager(this);
		}
		_currentVersion = currentVersion;

		const QUrl apiUrl(QString::fromLatin1(kReleasesApiUrl));
		auto *reply = _nam->get(MakeGitHubRequest(apiUrl, _currentVersion, true));
		_activeReply = reply;

		QObject::connect(reply, &QNetworkReply::finished, this, [
			this,
			reply,
			gen,
			downloadIfAvailable,
			includePrereleases
		] {
			if (_activeReply != reply) {
				reply->deleteLater();
				return;
			}
			_activeReply = nullptr;
			const auto netErr = reply->error();
			const auto errStr = reply->errorString();
			const auto body = reply->readAll();
			reply->deleteLater();

			if (isStale(gen)) {
				return;
			}
			if (netErr != QNetworkReply::NoError) {
				setFailed(gen, u"Could not check GitHub Releases: "_q + errStr);
				return;
			}
			const auto doc = QJsonDocument::fromJson(body);
			if (!doc.isArray()) {
				setFailed(gen, u"Unexpected response from GitHub Releases."_q);
				return;
			}

			const auto currentVer = ParseSemVer(_currentVersion);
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
				latest.currentVersion = _currentVersion;
				latest.latestVersion = bestTag.isEmpty() ? _currentVersion : bestTag;
				emitStatus(gen, std::move(latest));
				return;
			}

			_pendingVersion = bestTag;
			_pendingReleaseUrl = bestHtmlUrl;
			_pendingBinaryUrl = bestBinUrl;

			if (!downloadIfAvailable) {
				UpdateStatus avail;
				avail.state = UpdateState::Ready;
				avail.currentVersion = _currentVersion;
				avail.latestVersion = bestTag;
				avail.releaseUrl = bestHtmlUrl;
				emitStatus(gen, std::move(avail));
				return;
			}

			const QUrl shaQurl(bestShaUrl);
			if (!IsAllowedGitHubHost(shaQurl)) {
				setFailed(gen, u"Untrusted checksum URL."_q);
				return;
			}
			auto *shaReply = _nam->get(MakeGitHubRequest(shaQurl, _currentVersion, false));
			_activeReply = shaReply;
			QObject::connect(shaReply, &QNetworkReply::finished, this, [this, shaReply, gen] {
				if (_activeReply != shaReply) {
					shaReply->deleteLater();
					return;
				}
				_activeReply = nullptr;
				const auto err = shaReply->error();
				const auto errMsg = shaReply->errorString();
				const auto shaBody = QString::fromUtf8(shaReply->readAll());
				shaReply->deleteLater();
				if (isStale(gen)) {
					return;
				}
				if (err != QNetworkReply::NoError) {
					setFailed(gen, u"Could not fetch SHA-256 checksum: "_q + errMsg);
					return;
				}
				_expectedSha256 = ParseSha256Text(shaBody);
				if (_expectedSha256.size() != 64) {
					setFailed(gen, u"Invalid SHA-256 checksum format in release."_q);
					return;
				}
				startBinaryDownload(gen);
			});
		});
	}

private:
	[[nodiscard]] bool isStale(uint64_t gen) const {
		return (_generation->load(std::memory_order_acquire) != gen)
			|| QThread::currentThread()->isInterruptionRequested();
	}

	void emitStatus(uint64_t gen, UpdateStatus s) {
		if (!isStale(gen) && _publish) {
			_publish(gen, std::move(s));
		}
	}

	void setFailed(uint64_t gen, const QString &msg) {
		abortActive();
		UpdateStatus failed;
		failed.state = UpdateState::Failed;
		failed.currentVersion = _currentVersion;
		failed.latestVersion = _pendingVersion;
		failed.releaseUrl = _pendingReleaseUrl;
		failed.error = msg;
		emitStatus(gen, std::move(failed));
	}

	[[nodiscard]] bool drainReply(QNetworkReply *reply, uint64_t gen) {
		while (reply->bytesAvailable() > 0) {
			if (isStale(gen)) {
				abortActive();
				return false;
			}
			const auto n = reply->read(_readBuf.data(), _readBuf.size());
			if (n <= 0) {
				break;
			}
			if (_partFile->write(_readBuf.constData(), n) != n) {
				setFailed(gen, u"Disk write error while downloading update."_q);
				return false;
			}
			_hasher->addData(QByteArrayView(_readBuf.constData(), n));
		}
		return true;
	}

	void startBinaryDownload(uint64_t gen) {
		const QUrl url(_pendingBinaryUrl);
		if (!IsAllowedGitHubHost(url)) {
			setFailed(gen, u"Untrusted release download URL."_q);
			return;
		}
		const auto dir = UpdatesCacheDir();
		QDir().mkpath(dir);
		const auto cleanTag = _pendingVersion.startsWith('v')
			? _pendingVersion
			: (u"v"_q + _pendingVersion);
		_pendingFinalPath = dir + u"/deltagram-"_q + cleanTag
#ifdef Q_OS_MAC
			+ u".dmg"_q
#endif // Q_OS_MAC
			;
		_pendingPartPath = _pendingFinalPath + u".part"_q;

		if (QFileInfo::exists(_pendingFinalPath)) {
			QFile existing(_pendingFinalPath);
			auto matched = false;
			if (existing.open(QIODevice::ReadOnly)) {
				QCryptographicHash h(QCryptographicHash::Sha256);
				auto readOk = true;
				while (!existing.atEnd()) {
					if (isStale(gen)) {
						return;
					}
					const auto n = existing.read(_readBuf.data(), _readBuf.size());
					if (n < 0) {
						readOk = false;
						break;
					}
					if (n > 0) {
						h.addData(QByteArrayView(_readBuf.constData(), n));
					}
				}
				matched = readOk
					&& (QString::fromLatin1(h.result().toHex()).toLower()
						== _expectedSha256);
			}
			if (matched) {
#ifndef Q_OS_WIN
				::chmod(QFile::encodeName(_pendingFinalPath).constData(), 0755);
#endif // !Q_OS_WIN
				UpdateStatus ready;
				ready.state = UpdateState::Ready;
				ready.currentVersion = _currentVersion;
				ready.latestVersion = _pendingVersion;
				ready.releaseUrl = _pendingReleaseUrl;
				ready.readyFilePath = _pendingFinalPath;
				ready.percent = 100;
				emitStatus(gen, std::move(ready));
				return;
			}
			QFile::remove(_pendingFinalPath);
		}

		QFile::remove(_pendingPartPath);
		_partFile = std::make_unique<QFile>(_pendingPartPath);
		if (!_partFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			setFailed(gen, u"Could not create update download file."_q);
			return;
		}
		_hasher = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
		_progressTimer.start();
		_lastReportedPercent = -1;

		UpdateStatus dl;
		dl.state = UpdateState::Downloading;
		dl.currentVersion = _currentVersion;
		dl.latestVersion = _pendingVersion;
		dl.releaseUrl = _pendingReleaseUrl;
		dl.percent = 0;
		emitStatus(gen, std::move(dl));

		auto *reply = _nam->get(MakeGitHubRequest(url, _currentVersion, false));
		reply->setReadBufferSize(kDownloadReadBufferSize);
		_activeReply = reply;

		QObject::connect(reply, &QNetworkReply::readyRead, this, [this, reply, gen] {
			if (_activeReply != reply || !_partFile || !_hasher) {
				return;
			}
			if (!drainReply(reply, gen)) {
				return;
			}
		});

		QObject::connect(reply, &QNetworkReply::downloadProgress, this, [this, reply, gen](
				qint64 received,
				qint64 total) {
			if (_activeReply != reply || isStale(gen)) {
				return;
			}
			const auto percent = (total > 0)
				? int(std::clamp((received * 100) / total, qint64(0), qint64(100)))
				: 0;
			const auto milestone = (_lastReportedPercent < 0)
				|| (percent / 10 != _lastReportedPercent / 10)
				|| (percent == 100 && _lastReportedPercent != 100);
			if (!milestone && _progressTimer.elapsed() < kProgressThrottleMs) {
				return;
			}
			_progressTimer.restart();
			_lastReportedPercent = percent;

			UpdateStatus s;
			s.state = UpdateState::Downloading;
			s.currentVersion = _currentVersion;
			s.latestVersion = _pendingVersion;
			s.releaseUrl = _pendingReleaseUrl;
			s.downloadedBytes = received;
			s.totalBytes = total;
			s.percent = percent;
			emitStatus(gen, std::move(s));
		});

		QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, gen] {
			if (_activeReply != reply) {
				reply->deleteLater();
				return;
			}
			_activeReply = nullptr;
			const auto netErr = reply->error();
			const auto errStr = reply->errorString();
			const auto finalUrl = reply->url();
			if (_partFile && _hasher) {
				if (!drainReply(reply, gen)) {
					reply->deleteLater();
					return;
				}
			}
			reply->deleteLater();

			if (isStale(gen)) {
				abortActive();
				return;
			}
			if (netErr != QNetworkReply::NoError) {
				setFailed(gen, u"Download failed: "_q + errStr);
				return;
			}
			if (!IsAllowedGitHubHost(finalUrl)) {
				setFailed(gen, u"Redirected to untrusted host."_q);
				return;
			}
			if (!_partFile || !_hasher) {
				setFailed(gen, u"Download state lost."_q);
				return;
			}
			if (!_partFile->flush()) {
				setFailed(gen, u"Disk flush error while downloading update."_q);
				return;
			}
			_partFile->close();
			const auto actualSha = QString::fromLatin1(_hasher->result().toHex()).toLower();
			_partFile.reset();
			_hasher.reset();

			if (actualSha != _expectedSha256) {
				QFile::remove(_pendingPartPath);
				_pendingPartPath.clear();
				setFailed(gen, u"SHA-256 checksum mismatch."_q);
				return;
			}

#ifndef Q_OS_WIN
			::chmod(QFile::encodeName(_pendingPartPath).constData(), 0755);
#endif // !Q_OS_WIN
			QFile::remove(_pendingFinalPath);
			if (!QFile::rename(_pendingPartPath, _pendingFinalPath)) {
				QFile::remove(_pendingPartPath);
				_pendingPartPath.clear();
				setFailed(gen, u"Could not finalize update file."_q);
				return;
			}
			_pendingPartPath.clear();

			UpdateStatus ready;
			ready.state = UpdateState::Ready;
			ready.currentVersion = _currentVersion;
			ready.latestVersion = _pendingVersion;
			ready.releaseUrl = _pendingReleaseUrl;
			ready.readyFilePath = _pendingFinalPath;
			ready.percent = 100;
			emitStatus(gen, std::move(ready));
		});
	}

	std::shared_ptr<std::atomic<uint64_t>> _generation;
	PublishFn _publish;
	QNetworkAccessManager *_nam = nullptr;
	QNetworkReply *_activeReply = nullptr;
	std::unique_ptr<QFile> _partFile;
	std::unique_ptr<QCryptographicHash> _hasher;
	QByteArray _readBuf;
	QElapsedTimer _progressTimer;
	int _lastReportedPercent = -1;
	QString _currentVersion;
	QString _expectedSha256;
	QString _pendingVersion;
	QString _pendingReleaseUrl;
	QString _pendingBinaryUrl;
	QString _pendingPartPath;
	QString _pendingFinalPath;
};

} // namespace

struct Updater::Impl {
	QObject mainProxy;
	std::shared_ptr<std::atomic<uint64_t>> generation
		= std::make_shared<std::atomic<uint64_t>>(0);
	QThread workerThread;
	UpdateWorker *worker = nullptr;
	rpl::variable<UpdateStatus> status;
	bool autoUpdate = true;
	bool includePrereleases = true;
	bool autoChecksStarted = false;
	bool shuttingDown = false;
	std::unique_ptr<base::Timer> startupTimer;
	std::unique_ptr<base::Timer> periodicTimer;

	Impl() {
		loadSettings();
		UpdateStatus init;
		init.state = UpdateState::Idle;
		init.currentVersion = CurrentVersionString();
		status = init;
		if (const auto app = QCoreApplication::instance()) {
			QObject::connect(app, &QCoreApplication::aboutToQuit, &mainProxy, [this] {
				if (startupTimer) {
					startupTimer->cancel();
				}
				if (periodicTimer) {
					periodicTimer->cancel();
				}
				shutdownWorker();
			});
		}
	}

	~Impl() {
		shutdownWorker();
	}

	void ensureWorker() {
		if (shuttingDown || worker) {
			return;
		}
		auto *w = new UpdateWorker(
			generation,
			[this](uint64_t gen, UpdateStatus next) {
				QMetaObject::invokeMethod(
					&mainProxy,
					[this, gen, s = std::move(next)]() mutable {
						if (!shuttingDown
							&& generation->load(std::memory_order_acquire) == gen) {
							status = std::move(s);
						}
					},
					Qt::QueuedConnection);
			});
		w->moveToThread(&workerThread);
		QObject::connect(
			&workerThread,
			&QThread::finished,
			w,
			[w] { delete w; },
			Qt::DirectConnection);
		worker = w;
		workerThread.setObjectName(u"DeltaUpdater"_q);
		workerThread.start(QThread::LowPriority);
	}

	void shutdownWorker() {
		shuttingDown = true;
		generation->fetch_add(1, std::memory_order_acq_rel);
		if (!workerThread.isRunning()) {
			if (const auto w = std::exchange(worker, nullptr)) {
				delete w;
			}
			return;
		}
		workerThread.requestInterruption();
		if (const auto w = std::exchange(worker, nullptr)) {
			QMetaObject::invokeMethod(
				w,
				[w] {
					w->abortActive();
					QThread::currentThread()->quit();
				},
				Qt::QueuedConnection);
		} else {
			workerThread.quit();
		}
		workerThread.wait(5000);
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
		generation->fetch_add(1, std::memory_order_acq_rel);
		if (worker && workerThread.isRunning()) {
			QMetaObject::invokeMethod(
				worker,
				[w = worker] { w->abortActive(); },
				Qt::QueuedConnection);
		}
	}

	void checkNow(bool downloadIfAvailable) {
		if (shuttingDown) {
			return;
		}
		const auto gen = generation->fetch_add(1, std::memory_order_acq_rel) + 1;
		const auto currentVer = CurrentVersionString();
		const auto includePre = includePrereleases;

		UpdateStatus checking;
		checking.state = UpdateState::Checking;
		checking.currentVersion = currentVer;
		status = checking;

		ensureWorker();
		if (worker) {
			QMetaObject::invokeMethod(
				worker,
				[w = worker, gen, downloadIfAvailable, includePre, currentVer] {
					w->startCheck(gen, downloadIfAvailable, includePre, currentVer);
				},
				Qt::QueuedConnection);
		}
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

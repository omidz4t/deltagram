/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include "base/basic_types.h"

#include <QtCore/QString>
#include <QtGui/QImage>
#include <rpl/producer.h>

#include <memory>
#include <vector>

namespace Delta {

enum class CoreKind {
	Chatmail,
	Madcore,
	Custom,
};

struct CoreRelease {
	CoreKind kind = CoreKind::Chatmail;
	QString tag;
	QString title;
	QString downloadUrl;
	QString sha256Url;
	QString assetName;
	qint64 sizeBytes = 0;
	bool prerelease = false;
};

struct ActiveCoreInfo {
	CoreKind kind = CoreKind::Chatmail;
	QString version;
	QString binaryPath;
	bool isCustom = false;

	[[nodiscard]] bool operator==(const ActiveCoreInfo &other) const = default;
};

enum class CoreDownloadState {
	Idle,
	Downloading,
	Verifying,
	Ready,
	Failed,
};

struct CoreDownloadStatus {
	CoreDownloadState state = CoreDownloadState::Idle;
	CoreKind kind = CoreKind::Chatmail;
	QString version;
	QString readyBinaryPath;
	QString error;
	qint64 downloadedBytes = 0;
	qint64 totalBytes = 0;
	int percent = 0;
};

[[nodiscard]] QString CoreDisplayName(CoreKind kind);
[[nodiscard]] QString CoreSubtitle(CoreKind kind);
[[nodiscard]] QString CoreIconResource(CoreKind kind);
[[nodiscard]] QImage CoreIconImage(CoreKind kind, int logicalSize);
[[nodiscard]] bool IsCustomCoreBinary(const QString &path);

class CoreManager final {
public:
	static CoreManager &Instance();

	[[nodiscard]] ActiveCoreInfo activeCore() const;
	[[nodiscard]] rpl::producer<ActiveCoreInfo> activeCoreValue() const;
	[[nodiscard]] QString resolveRpcBinary() const;
	void recordRunningCoreVersion(const QString &version);

	void fetchReleases(
		CoreKind kind,
		Fn<void(std::vector<CoreRelease>, QString error)> done);

	void downloadAndPrepare(const CoreRelease &release);
	void cancelDownload();

	[[nodiscard]] CoreDownloadStatus downloadStatus() const;
	[[nodiscard]] rpl::producer<CoreDownloadStatus> downloadStatusValue() const;

	void verifyLocalBinaryAsync(
		const QString &binaryPath,
		Fn<void(bool ok, QString detectedVersion, QString error)> done);
	void cancelVerify();
	[[nodiscard]] bool activateAndRestart(
		CoreKind kind,
		const QString &version,
		const QString &binaryPath,
		QString *errorOut = nullptr);
	[[nodiscard]] bool resetToBundledAndRestart(QString *errorOut = nullptr);

private:
	CoreManager();
	~CoreManager();

	struct Impl;
	std::unique_ptr<Impl> _impl;

};

} // namespace Delta

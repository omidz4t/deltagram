/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include <QtCore/QString>
#include <rpl/producer.h>

namespace Delta {

enum class UpdateState {
	Idle,
	Checking,
	UpToDate,
	Downloading,
	Ready,
	Failed,
};

struct UpdateStatus {
	UpdateState state = UpdateState::Idle;
	QString currentVersion;
	QString latestVersion;
	QString releaseUrl;
	QString readyFilePath;
	QString error;
	qint64 downloadedBytes = 0;
	qint64 totalBytes = 0;
	int percent = 0;
};

class Updater final {
public:
	static Updater &Instance();

	[[nodiscard]] bool autoUpdateEnabled() const;
	void setAutoUpdateEnabled(bool enabled);

	[[nodiscard]] bool includePrereleases() const;
	void setIncludePrereleases(bool include);

	[[nodiscard]] QString currentVersion() const;
	[[nodiscard]] UpdateStatus status() const;
	[[nodiscard]] rpl::producer<UpdateStatus> statusValue() const;

	void startAutomaticChecks();
	void checkNow(bool downloadIfAvailable = true);
	void stop();
	[[nodiscard]] bool installAndRestart(QString *errorOut = nullptr);

private:
	Updater();
	~Updater();

	struct Impl;
	std::unique_ptr<Impl> _impl;

};

} // namespace Delta

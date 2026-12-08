/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QStandardPaths>

namespace Delta {

[[nodiscard]] inline QString CoreAccountsPathFile() {
	return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
		+ QStringLiteral("/deltagram/accounts_path");
}

[[nodiscard]] inline QString ResolveCoreAccountsPath() {
	const auto args = QCoreApplication::arguments();
	for (auto i = 0; i + 1 < args.size(); ++i) {
		if (args[i] == QStringLiteral("-delta-accounts")
			|| args[i] == QStringLiteral("--delta-accounts")) {
			return args[i + 1];
		}
	}
	const auto env = qEnvironmentVariable("DELTAGRAM_ACCOUNTS",
		qEnvironmentVariable("DELTA_TEL_ACCOUNTS"));
	if (!env.isEmpty()) {
		return env;
	}
	auto file = QFile(CoreAccountsPathFile());
	if (file.open(QIODevice::ReadOnly)) {
		const auto saved = QString::fromUtf8(file.readAll()).trimmed();
		if (!saved.isEmpty()) {
			return saved;
		}
	}
	const auto dataRoot = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
	const auto defaultPath = (dataRoot.isEmpty()
		? (QDir::homePath() + QStringLiteral("/.local/share"))
		: dataRoot)
		+ QStringLiteral("/deltagram/accounts");
	return qEnvironmentVariable("DC_ACCOUNTS_PATH", defaultPath);
}

} // namespace Delta

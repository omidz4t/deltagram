#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QString>
#include <QtCore/QUuid>

#include <algorithm>
#include <optional>
#include <vector>

// Decides which mini-app data may be deleted. When unsure, data is kept.
namespace Delta {

struct WebxdcStorageKey {
	int accountId = 0;
	int msgId = 0;

	friend bool operator==(
		const WebxdcStorageKey &,
		const WebxdcStorageKey &) = default;
};

[[nodiscard]] inline std::optional<int> WebxdcPositiveId(
		const QJsonValue &value) {
	const auto id = value.toInt();
	return (value.isDouble() && id > 0 && value.toDouble() == id)
		? std::optional<int>(id)
		: std::nullopt;
}

[[nodiscard]] inline QString WebxdcFolderName(WebxdcStorageKey key) {
	return QStringLiteral("acc%1-msg%2").arg(key.accountId).arg(key.msgId);
}

[[nodiscard]] inline std::optional<WebxdcStorageKey> ParseWebxdcFolderName(
		const QString &name) {
	static const auto kName = QRegularExpression(
		QStringLiteral("\\Aacc([1-9][0-9]*)-msg([1-9][0-9]*)\\z"));
	const auto match = kName.match(name);
	const auto result = WebxdcStorageKey{
		.accountId = match.captured(1).toInt(),
		.msgId = match.captured(2).toInt(),
	};
	return (result.accountId > 0 && result.msgId > 0)
		? std::optional<WebxdcStorageKey>(result)
		: std::nullopt;
}

// Returns nothing for a reply that doesn't clearly answer the request.
[[nodiscard]] inline std::optional<std::vector<int>> WebxdcMissingMessages(
		const QJsonObject &reply,
		const std::vector<int> &requested) {
	const auto result = reply.value(QStringLiteral("result"));
	if (reply.contains(QStringLiteral("error")) || !result.isArray()) {
		return std::nullopt;
	}
	auto missing = requested;
	for (const auto &value : result.toArray()) {
		const auto id = WebxdcPositiveId(value);
		const auto i = id
			? std::find(missing.begin(), missing.end(), *id)
			: missing.end();
		if (i == missing.end()) {
			return std::nullopt; // Unknown or repeated.
		}
		missing.erase(i);
	}
	return missing;
}

// A link could lead the deletion out of the accounts folder.
[[nodiscard]] inline bool IsOwnWebxdcFolder(
		const QString &root,
		const QString &name) {
	const auto rootInfo = QFileInfo(root);
	const auto info = QFileInfo(root + '/' + name);
	return ParseWebxdcFolderName(name).has_value()
		&& rootInfo.isDir()
		&& !rootInfo.isSymLink()
		&& info.isDir()
		&& !info.isSymLink()
		&& (info.canonicalFilePath()
			== rootInfo.canonicalFilePath() + '/' + name);
}

[[nodiscard]] inline QString WebxdcStorageIdPath(const QString &folder) {
	return folder + QStringLiteral("/deltagram-storage-id");
}

[[nodiscard]] inline std::optional<QByteArray> ReadWebxdcStorageId(
		const QString &folder) {
	auto file = QFile(WebxdcStorageIdPath(folder));
	if (QFileInfo(file.fileName()).isSymLink()
		|| !file.open(QIODevice::ReadOnly)) {
		return std::nullopt;
	}
	const auto text = file.read(64);
	const auto uuid = QUuid::fromString(QString::fromLatin1(text));
	return (uuid.version() == QUuid::Random
		&& text == uuid.toString().toLatin1())
		? std::optional<QByteArray>(uuid.toRfc4122())
		: std::nullopt;
}

// An unreadable id is never replaced, that would orphan the data behind it.
[[nodiscard]] inline std::optional<QByteArray> ResolveWebxdcStorageId(
		const QString &folder) {
	const auto path = WebxdcStorageIdPath(folder);
	const auto info = QFileInfo(path);
	if (info.exists() || info.isSymLink()) {
		return ReadWebxdcStorageId(folder);
	}
	const auto text = QUuid::createUuid().toString().toLatin1();
	auto file = QSaveFile(path);
	if (!file.open(QIODevice::WriteOnly)
		|| file.write(text) != text.size()
		|| !file.commit()) {
		return std::nullopt;
	}
	return ReadWebxdcStorageId(folder);
}

// The folder may be replaced between planning a deletion and doing it.
[[nodiscard]] inline bool OwnsWebxdcStorage(
		const QString &root,
		const QString &name,
		const QByteArray &storageId) {
	return IsOwnWebxdcFolder(root, name)
		&& ReadWebxdcStorageId(root + '/' + name) == storageId;
}

inline bool RemoveWebxdcFolder(
		const QString &root,
		const QString &name,
		const QByteArray &storageId) {
	return OwnsWebxdcStorage(root, name, storageId)
		&& QDir(root + '/' + name).removeRecursively();
}

} // namespace Delta

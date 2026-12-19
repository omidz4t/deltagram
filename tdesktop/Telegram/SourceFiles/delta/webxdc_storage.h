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
#include <functional>
#include <map>
#include <optional>
#include <vector>

#ifdef Q_OS_UNIX
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif // Q_OS_UNIX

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

enum class WebxdcIdState {
	Missing,
	Unreadable,
	Valid,
};

struct WebxdcStoredId {
	WebxdcIdState state = WebxdcIdState::Unreadable;
	QByteArray id;
};

// Never waits: a pipe with this name could block the startup.
[[nodiscard]] inline WebxdcStoredId LoadWebxdcStorageId(
		const QString &folder) {
	constexpr auto kLimit = 64;
	const auto path = WebxdcStorageIdPath(folder);
	auto text = QByteArray();
#ifdef Q_OS_UNIX
	const auto native = QFile::encodeName(path);
	struct stat info = {};
	if (::lstat(native.constData(), &info) != 0) {
		return { (errno == ENOENT)
			? WebxdcIdState::Missing
			: WebxdcIdState::Unreadable };
	} else if (!S_ISREG(info.st_mode)) {
		return {};
	}
	const auto fd = ::open(
		native.constData(),
		O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		return {};
	}
	if (!::fstat(fd, &info) && S_ISREG(info.st_mode)) {
		text.resize(kLimit);
		const auto read = ::read(fd, text.data(), text.size());
		text.resize(std::max(int(read), 0));
	}
	::close(fd);
#else // Q_OS_UNIX
	const auto info = QFileInfo(path);
	if (!info.exists() && !info.isSymLink()) {
		return { WebxdcIdState::Missing };
	}
	auto file = QFile(path);
	if (info.isFile()
		&& !info.isSymLink()
		&& file.open(QIODevice::ReadOnly)) {
		text = file.read(kLimit);
	}
#endif // Q_OS_UNIX
	const auto uuid = QUuid::fromString(QString::fromLatin1(text));
	return (uuid.version() == QUuid::Random
		&& text == uuid.toString().toLatin1())
		? WebxdcStoredId{ WebxdcIdState::Valid, uuid.toRfc4122() }
		: WebxdcStoredId();
}

[[nodiscard]] inline std::optional<QByteArray> ReadWebxdcStorageId(
		const QString &folder) {
	const auto stored = LoadWebxdcStorageId(folder);
	return (stored.state == WebxdcIdState::Valid)
		? std::optional<QByteArray>(stored.id)
		: std::nullopt;
}

// An unreadable id is never replaced, that would orphan the data behind it.
[[nodiscard]] inline std::optional<QByteArray> ResolveWebxdcStorageId(
		const QString &folder) {
	if (LoadWebxdcStorageId(folder).state != WebxdcIdState::Missing) {
		return ReadWebxdcStorageId(folder);
	}
	const auto path = WebxdcStorageIdPath(folder);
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

struct WebxdcRemoval {
	QString root;
	WebxdcStorageKey key;
	QByteArray storageId;
};

using WebxdcExistingCall = std::function<void(
	int accountId,
	const QJsonArray &msgIds,
	std::function<void(QJsonObject)> done)>;

// Copied folders share an id, then removing one would empty the other. An
// id that can't be read could be such a copy, so then nothing is listed.
[[nodiscard]] inline std::vector<WebxdcRemoval> StoredWebxdcFolders(
		const QString &root) {
	auto result = std::vector<WebxdcRemoval>();
	auto used = std::map<QByteArray, int>();
	const auto names = QDir(root).entryList(
		QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks | QDir::Hidden);
	for (const auto &name : names) {
		const auto stored = LoadWebxdcStorageId(root + '/' + name);
		if (stored.state == WebxdcIdState::Unreadable) {
			return {};
		} else if (stored.state == WebxdcIdState::Missing) {
			continue;
		}
		++used[stored.id];
		const auto key = ParseWebxdcFolderName(name);
		if (key && IsOwnWebxdcFolder(root, name)) {
			result.push_back({ root, *key, stored.id });
		}
	}
	result.erase(
		std::remove_if(result.begin(), result.end(), [&](const auto &entry) {
			return used[entry.storageId] > 1;
		}),
		result.end());
	return result;
}

// Core answers for one profile at a time, with message ids alone, so each
// answer may only decide about the folders of the profile it was asked for.
inline void FindWebxdcRemovals(
		const QString &root,
		const WebxdcExistingCall &call,
		std::function<void(std::vector<WebxdcRemoval>)> found) {
	auto accounts = std::map<int, std::vector<WebxdcRemoval>>();
	for (const auto &entry : StoredWebxdcFolders(root)) {
		accounts[entry.key.accountId].push_back(entry);
	}
	for (const auto &[accountId, entries] : accounts) {
		auto requested = std::vector<int>();
		auto list = QJsonArray();
		for (const auto &entry : entries) {
			requested.push_back(entry.key.msgId);
			list.append(entry.key.msgId);
		}
		call(accountId, list, [=, entries = entries](QJsonObject reply) {
			const auto missing = WebxdcMissingMessages(reply, requested);
			if (!missing) {
				return;
			}
			auto result = std::vector<WebxdcRemoval>();
			for (const auto &entry : entries) {
				if (std::find(
						missing->begin(),
						missing->end(),
						entry.key.msgId) != missing->end()) {
					result.push_back(entry);
				}
			}
			if (!result.empty()) {
				found(std::move(result));
			}
		});
	}
}

// For a message that Core says is deleted.
[[nodiscard]] inline std::optional<WebxdcRemoval> FindWebxdcRemoval(
		const QString &root,
		WebxdcStorageKey key) {
	for (const auto &entry : StoredWebxdcFolders(root)) {
		if (entry.key == key) {
			return entry;
		}
	}
	return std::nullopt;
}

// Asked again right before each try, the folders may change meanwhile.
[[nodiscard]] inline bool MayRemoveWebxdcStorage(
		const WebxdcRemoval &removal) {
	const auto now = FindWebxdcRemoval(removal.root, removal.key);
	return now && (now->storageId == removal.storageId);
}

} // namespace Delta

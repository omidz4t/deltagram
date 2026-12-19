#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QImageIOHandler>
#include <QImageReader>
#include <QSize>
#include <QString>

#include <list>
#include <utility>

namespace Delta {

// Identifies the contents of a file on disk without reading it. A photo id
// names a message, not its file, so it can't stand in for this.
struct PhotoStamp {
	QString path;
	qint64 size = -1;
	qint64 modified = 0;

	[[nodiscard]] explicit operator bool() const {
		return size >= 0;
	}
	friend inline bool operator==(
		const PhotoStamp &,
		const PhotoStamp &) = default;
};

[[nodiscard]] inline PhotoStamp ReadPhotoStamp(const QString &path) {
	if (path.isEmpty()) {
		return {};
	}
	const auto info = QFileInfo(path);
	if (!info.isFile()) {
		return {};
	}
	return {
		.path = path,
		.size = info.size(),
		.modified = info.lastModified().toMSecsSinceEpoch(),
	};
}

// Dimensions as shown, with the EXIF rotation applied, from the header only.
// Empty for an SVG: Qt would load the whole document, without sanitizing it.
[[nodiscard]] inline QSize ReadPhotoDimensions(const QString &path) {
	auto reader = QImageReader(path);
	reader.setDecideFormatFromContent(true);
	if (reader.format().toLower().startsWith("svg")) {
		return {};
	}
	const auto size = reader.size();
	const auto rotated = reader.transformation()
		& QImageIOHandler::TransformationRotate90;
	return (size.isValid() && rotated) ? size.transposed() : size;
}

// Recently decoded photos with their original bytes, least recently used
// first out. The limit counts both the pixels and the bytes.
class PhotoCache final {
public:
	using Content = std::pair<QImage, QByteArray>;

	explicit PhotoCache(qint64 limit) : _limit(limit) {
	}
	PhotoCache(const PhotoCache &) = delete;
	PhotoCache &operator=(const PhotoCache &) = delete;

	// Calls decode(path) only when the file is not here as it is on disk now.
	template <typename Decode>
	[[nodiscard]] Content read(
			quint64 id,
			const QString &path,
			Decode &&decode) {
		// Taken before reading, so a file replaced meanwhile won't match.
		const auto stamp = ReadPhotoStamp(path);
		auto result = find(id, stamp);
		if (stamp && result.first.isNull()) {
			result = decode(path);
			put(id, stamp, result);
		}
		return result;
	}

	// An entry made from other file contents is dropped, not returned.
	[[nodiscard]] Content find(quint64 id, const PhotoStamp &stamp) {
		const auto i = _index.constFind(id);
		if (i == _index.cend()) {
			return {};
		}
		const auto entry = *i;
		if (!stamp || entry->stamp != stamp) {
			remove(id);
			return {};
		}
		_entries.splice(_entries.begin(), _entries, entry);
		return entry->content;
	}

	void put(quint64 id, const PhotoStamp &stamp, const Content &content) {
		remove(id);
		const auto cost = qint64(content.first.sizeInBytes())
			+ content.second.size();
		if (!stamp || content.first.isNull() || cost > _limit) {
			return;
		}
		_entries.push_front({ id, stamp, content, cost });
		_index.insert(id, _entries.begin());
		_used += cost;
		while (_used > _limit) {
			remove(_entries.back().id);
		}
	}

	void remove(quint64 id) {
		const auto i = _index.find(id);
		if (i != _index.end()) {
			const auto entry = *i;
			_index.erase(i);
			_used -= entry->cost;
			_entries.erase(entry);
		}
	}

	void clear() {
		_index.clear();
		_entries.clear();
		_used = 0;
	}

	[[nodiscard]] qint64 used() const {
		return _used;
	}

private:
	struct Entry {
		quint64 id = 0;
		PhotoStamp stamp;
		Content content;
		qint64 cost = 0;
	};

	const qint64 _limit = 0;
	qint64 _used = 0;
	std::list<Entry> _entries;
	QHash<quint64, std::list<Entry>::iterator> _index;

};

} // namespace Delta

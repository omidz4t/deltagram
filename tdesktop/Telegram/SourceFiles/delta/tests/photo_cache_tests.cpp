#include "photo_cache.h"

#include <QtTest/QtTest>

using namespace Delta;
using namespace Qt::StringLiterals;

namespace {

void WriteFile(const QString &path, const QByteArray &bytes) {
	auto file = QFile(path);
	QVERIFY(file.open(QIODevice::WriteOnly));
	QCOMPARE(file.write(bytes), bytes.size());
}

void SetModified(const QString &path, qint64 msecs) {
	auto file = QFile(path);
	QVERIFY(file.open(QIODevice::ReadWrite));
	QVERIFY(file.setFileTime(
		QDateTime::fromMSecsSinceEpoch(msecs),
		QFileDevice::FileModificationTime));
}

// 4 bytes a pixel, so 40 * side bytes of pixels.
[[nodiscard]] PhotoCache::Content MakeContent(
		int side,
		const QByteArray &bytes = {}) {
	auto image = QImage(10, side, QImage::Format_RGB32);
	image.fill(Qt::red);
	return { image, bytes };
}

[[nodiscard]] PhotoStamp Stamp(const QString &path) {
	return { .path = path, .size = 1, .modified = 1 };
}

// Orientation 6: stored on its side, shown rotated by 90 degrees.
[[nodiscard]] QByteArray WithExifRotation(const QString &jpeg) {
	auto file = QFile(jpeg);
	if (!file.open(QIODevice::ReadOnly)) {
		return {};
	}
	const auto exif = QByteArray::fromHex(
		"ffe10022" "457869660000" "4d4d002a00000008"
		"0001" "0112000300000001" "00060000" "00000000");
	return file.readAll().insert(2, exif);
}

} // namespace

class PhotoCacheTests final : public QObject {
	Q_OBJECT

private slots:
	void stampFollowsTheFile() {
		auto dir = QTemporaryDir();
		const auto path = dir.filePath(u"a.jpg"_s);
		QVERIFY(!ReadPhotoStamp(path));
		QVERIFY(!ReadPhotoStamp(QString()));
		QVERIFY(!ReadPhotoStamp(dir.path()));

		WriteFile(path, "one");
		SetModified(path, 1'000'000'000'000);
		const auto first = ReadPhotoStamp(path);
		QVERIFY(first);
		QVERIFY(first == ReadPhotoStamp(path));

		// Same size and path, written later.
		WriteFile(path, "two");
		SetModified(path, 1'000'000'000'001);
		QVERIFY(first != ReadPhotoStamp(path));

		// Same time and path, another size.
		WriteFile(path, "three");
		SetModified(path, 1'000'000'000'000);
		QVERIFY(first != ReadPhotoStamp(path));

		// Same size and time, another path.
		const auto other = dir.filePath(u"b.jpg"_s);
		WriteFile(other, "one");
		SetModified(other, 1'000'000'000'000);
		QVERIFY(first != ReadPhotoStamp(other));
	}

	void returnsPixelsAndOriginalBytes() {
		auto cache = PhotoCache(1000);
		const auto content = MakeContent(10, "original");
		cache.put(1, Stamp(u"a"_s), content);
		const auto found = cache.find(1, Stamp(u"a"_s));
		QCOMPARE(found.first.cacheKey(), content.first.cacheKey());
		QCOMPARE(found.second, QByteArray("original"));
		QCOMPARE(cache.used(), qint64(400 + 8));
		QVERIFY(cache.find(2, Stamp(u"a"_s)).first.isNull());
	}

	void dropsAnEntryOfOtherContents() {
		auto cache = PhotoCache(1000);
		cache.put(1, Stamp(u"a"_s), MakeContent(10));
		auto changed = Stamp(u"a"_s);
		changed.modified = 2;
		QVERIFY(cache.find(1, changed).first.isNull());
		QCOMPARE(cache.used(), qint64(0));

		cache.put(1, Stamp(u"a"_s), MakeContent(10));
		QVERIFY(cache.find(1, PhotoStamp()).first.isNull());
		QCOMPARE(cache.used(), qint64(0));
	}

	void evictsLeastRecentlyUsed() {
		auto cache = PhotoCache(1200);
		cache.put(1, Stamp(u"1"_s), MakeContent(10));
		cache.put(2, Stamp(u"2"_s), MakeContent(10));
		cache.put(3, Stamp(u"3"_s), MakeContent(10));
		QCOMPARE(cache.used(), qint64(1200));
		QVERIFY(!cache.find(1, Stamp(u"1"_s)).first.isNull());
		cache.put(4, Stamp(u"4"_s), MakeContent(10));
		QVERIFY(cache.find(2, Stamp(u"2"_s)).first.isNull());
		QVERIFY(!cache.find(1, Stamp(u"1"_s)).first.isNull());
		QVERIFY(!cache.find(3, Stamp(u"3"_s)).first.isNull());
		QVERIFY(!cache.find(4, Stamp(u"4"_s)).first.isNull());
		QCOMPARE(cache.used(), qint64(1200));
	}

	void keepsTheByteLimit() {
		auto cache = PhotoCache(1000);
		cache.put(1, Stamp(u"1"_s), MakeContent(10));
		// The original bytes count too: 800 + 201 is over the limit.
		cache.put(2, Stamp(u"2"_s), MakeContent(20, QByteArray(201, 'x')));
		QVERIFY(cache.find(2, Stamp(u"2"_s)).first.isNull());
		QVERIFY(!cache.find(1, Stamp(u"1"_s)).first.isNull());
		cache.put(2, Stamp(u"2"_s), MakeContent(20, QByteArray(200, 'x')));
		QVERIFY(!cache.find(2, Stamp(u"2"_s)).first.isNull());
		QCOMPARE(cache.used(), qint64(1000));
	}

	void replacesWithoutCountingTwice() {
		auto cache = PhotoCache(1000);
		cache.put(1, Stamp(u"a"_s), MakeContent(10));
		cache.put(1, Stamp(u"b"_s), MakeContent(20));
		QCOMPARE(cache.used(), qint64(800));
		QVERIFY(!cache.find(1, Stamp(u"b"_s)).first.isNull());
		// An image that can't be stored still replaces the old one.
		cache.put(1, Stamp(u"c"_s), {});
		QCOMPARE(cache.used(), qint64(0));
		QVERIFY(cache.find(1, Stamp(u"b"_s)).first.isNull());
	}

	void decodesOncePerFileContents() {
		auto dir = QTemporaryDir();
		const auto path = dir.filePath(u"a.jpg"_s);
		WriteFile(path, "one");
		SetModified(path, 1'000'000'000'000);

		auto cache = PhotoCache(1000);
		auto decoded = 0;
		auto result = MakeContent(10, "first");
		const auto read = [&] {
			return cache.read(1, path, [&](const QString &) {
				++decoded;
				return result;
			});
		};
		QCOMPARE(read().second, QByteArray("first"));
		QCOMPARE(read().second, QByteArray("first"));
		QCOMPARE(decoded, 1);

		// Replaced by a file of the same size.
		WriteFile(path, "two");
		SetModified(path, 1'000'000'000'001);
		result = MakeContent(10, "second");
		QCOMPARE(read().second, QByteArray("second"));
		QCOMPARE(decoded, 2);

		// A missing file drops its entry and is not decoded.
		QVERIFY(QFile::remove(path));
		QVERIFY(read().first.isNull());
		QCOMPARE(decoded, 2);
		QCOMPARE(cache.used(), qint64(0));
	}

	void removesAndClears() {
		auto cache = PhotoCache(1000);
		cache.put(1, Stamp(u"1"_s), MakeContent(10));
		cache.put(2, Stamp(u"2"_s), MakeContent(10));
		cache.remove(1);
		cache.remove(7);
		QVERIFY(cache.find(1, Stamp(u"1"_s)).first.isNull());
		QCOMPARE(cache.used(), qint64(400));
		cache.clear();
		QVERIFY(cache.find(2, Stamp(u"2"_s)).first.isNull());
		QCOMPARE(cache.used(), qint64(0));
	}

	void readsDimensionsAsShown() {
		auto dir = QTemporaryDir();
		auto image = QImage(40, 30, QImage::Format_RGB32);
		image.fill(Qt::red);

		const auto plain = dir.filePath(u"plain.jpg"_s);
		QVERIFY(image.save(plain, "JPG"));
		QCOMPARE(ReadPhotoDimensions(plain), QSize(40, 30));

		const auto rotated = dir.filePath(u"rotated.jpg"_s);
		WriteFile(rotated, WithExifRotation(plain));
		QCOMPARE(QImageReader(rotated).size(), QSize(40, 30));
		QCOMPARE(ReadPhotoDimensions(rotated), QSize(30, 40));

		const auto svg = dir.filePath(u"svg.jpg"_s);
		WriteFile(svg, "<svg xmlns=\"http://www.w3.org/2000/svg\""
			" width=\"40\" height=\"30\"></svg>");
		QVERIFY(ReadPhotoDimensions(svg).isEmpty());

		// The extension does not decide the format.
		const auto renamed = dir.filePath(u"png.jpg"_s);
		QVERIFY(image.save(renamed, "PNG"));
		QCOMPARE(ReadPhotoDimensions(renamed), QSize(40, 30));

		const auto broken = dir.filePath(u"broken.jpg"_s);
		WriteFile(broken, "not an image");
		QVERIFY(ReadPhotoDimensions(broken).isEmpty());
	}
};

QTEST_GUILESS_MAIN(PhotoCacheTests)
#include "photo_cache_tests.moc"

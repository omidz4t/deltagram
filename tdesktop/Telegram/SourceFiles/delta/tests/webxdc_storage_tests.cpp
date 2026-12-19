#include "../webxdc_storage.h"

#include <QtCore/QTemporaryDir>
#include <QtTest/QtTest>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif // Q_OS_UNIX

using namespace Delta;

namespace {

[[nodiscard]] QJsonObject Reply(const QJsonValue &result) {
	return QJsonObject{ { QStringLiteral("result"), result } };
}

} // namespace

class WebxdcStorageTests final : public QObject {
	Q_OBJECT

private slots:
	void deletesOnlyWhatCoreDoesNotHave() {
		const auto missing = WebxdcMissingMessages(
			Reply(QJsonArray{ 12, 112 }),
			{ 1, 12, 112, 2 });
		QVERIFY(missing.has_value());
		QCOMPARE(*missing, (std::vector<int>{ 1, 2 }));
	}

	void emptyAnswerMeansAllAreGone() {
		const auto missing = WebxdcMissingMessages(
			Reply(QJsonArray()),
			{ 3, 4 });
		QVERIFY(missing.has_value());
		QCOMPARE(*missing, (std::vector<int>{ 3, 4 }));
	}

	void malformedAnswerKeepsEverything() {
		const auto asked = std::vector<int>{ 3, 4 };
		QVERIFY(!WebxdcMissingMessages(QJsonObject(), asked));
		QVERIFY(!WebxdcMissingMessages(Reply(QJsonValue::Null), asked));
		QVERIFY(!WebxdcMissingMessages(Reply(QJsonObject()), asked));
		QVERIFY(!WebxdcMissingMessages(Reply(3), asked));
		for (const auto &bad : {
				QJsonValue(QStringLiteral("3")),
				QJsonValue(3.5),
				QJsonValue(5),
				QJsonValue(-3),
				QJsonValue(QJsonValue::Null) }) {
			auto list = QJsonArray();
			list.append(3);
			list.append(bad);
			QVERIFY(!WebxdcMissingMessages(Reply(list), asked));
		}
		QVERIFY(!WebxdcMissingMessages(Reply(QJsonArray{ 3, 3 }), asked));
		QVERIFY(!WebxdcMissingMessages(Reply(QJsonArray{ 3, 4, 3 }), asked));
		auto mixed = Reply(QJsonArray());
		mixed.insert(QStringLiteral("error"), QJsonObject());
		QVERIFY(!WebxdcMissingMessages(mixed, asked));
	}

	void contextMustBeAPositiveNumber() {
		QCOMPARE(WebxdcPositiveId(QJsonValue(7)).value_or(0), 7);
		QVERIFY(!WebxdcPositiveId(QJsonValue(QJsonValue::Undefined)));
		QVERIFY(!WebxdcPositiveId(QJsonValue(QJsonValue::Null)));
		QVERIFY(!WebxdcPositiveId(QJsonValue(QStringLiteral("7"))));
		QVERIFY(!WebxdcPositiveId(QJsonValue(true)));
		QVERIFY(!WebxdcPositiveId(QJsonValue(0)));
		QVERIFY(!WebxdcPositiveId(QJsonValue(-7)));
		QVERIFY(!WebxdcPositiveId(QJsonValue(7.5)));
		QVERIFY(!WebxdcPositiveId(QJsonValue(4294967303.)));
	}

	void overlappingIdsStayApart() {
		const auto first = WebxdcStorageKey{ 1, 12 };
		const auto second = WebxdcStorageKey{ 11, 2 };
		QVERIFY(WebxdcFolderName(first) != WebxdcFolderName(second));
		QVERIFY(ParseWebxdcFolderName(WebxdcFolderName(first)) == first);
		QVERIFY(ParseWebxdcFolderName(WebxdcFolderName(second)) == second);
	}

	void foreignNamesAreIgnored() {
		for (const auto &name : {
				"", "acc1", "acc0-msg1", "acc1-msg0", "acc01-msg1",
				"acc1-msg1x", "xacc1-msg1", "acc1-msg1\n", "acc-1-msg1",
				"acc99999999999-msg1", "acc1-msg1/..", "ACC1-msg1" }) {
			QVERIFY(!ParseWebxdcFolderName(QString::fromLatin1(name)));
		}
	}

	void storageIdIsStableAndUnique() {
		const auto root = QTemporaryDir();
		const auto a = makeFolder(root.path(), QStringLiteral("acc1-msg1"));
		const auto b = makeFolder(root.path(), QStringLiteral("acc1-msg2"));
		const auto id = ResolveWebxdcStorageId(a);
		QVERIFY(id.has_value());
		QCOMPARE(id->size(), 16);
		QVERIFY(ResolveWebxdcStorageId(a) == id);
		QVERIFY(ResolveWebxdcStorageId(b) != id);
		QVERIFY(QDir().rename(a, root.path() + QStringLiteral("/moved")));
		QVERIFY(ReadWebxdcStorageId(
			root.path() + QStringLiteral("/moved")) == id);
		makeFolder(root.path(), QStringLiteral("acc1-msg1"));
		QVERIFY(ResolveWebxdcStorageId(a) != id);
	}

	void brokenStorageIdIsNotReplaced() {
		const auto root = QTemporaryDir();
		const auto folder = makeFolder(
			root.path(),
			QStringLiteral("acc1-msg1"));
		auto file = QFile(WebxdcStorageIdPath(folder));
		QVERIFY(file.open(QIODevice::WriteOnly));
		QCOMPARE(file.write("broken"), 6);
		file.close();
		QVERIFY(!ResolveWebxdcStorageId(folder));
		QVERIFY(file.open(QIODevice::ReadOnly));
		QCOMPARE(file.readAll(), QByteArray("broken"));
	}

	void storageIdHasOneExactForm() {
		const auto root = QTemporaryDir();
		const auto folder = makeFolder(
			root.path(),
			QStringLiteral("acc1-msg1"));
		auto file = QFile(WebxdcStorageIdPath(folder));
		const auto good = QByteArray("{3f2504e0-4f89-41d3-9a0c-0305e82c3301}");
		QVERIFY(file.open(QIODevice::WriteOnly));
		QCOMPARE(file.write(good), good.size());
		file.close();
		QVERIFY(ReadWebxdcStorageId(folder).has_value());
		for (const auto &bad : {
				good + "\n",
				good + "x",
				good + good,
				good.toUpper(),
				good.mid(1, good.size() - 2),
				good.chopped(1),
				QByteArray() }) {
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			QCOMPARE(file.write(bad), bad.size());
			file.close();
			QVERIFY(!ReadWebxdcStorageId(folder));
		}
	}

	void replacedFolderIsKept() {
		const auto root = QTemporaryDir();
		const auto name = QStringLiteral("acc1-msg1");
		const auto folder = makeFolder(root.path(), name);
		const auto scheduled = ResolveWebxdcStorageId(folder);
		QVERIFY(scheduled.has_value());
		QVERIFY(OwnsWebxdcStorage(root.path(), name, *scheduled));
		QVERIFY(QDir(folder).removeRecursively());
		QVERIFY(!OwnsWebxdcStorage(root.path(), name, *scheduled));
		makeFolder(root.path(), name);
		QVERIFY(ResolveWebxdcStorageId(folder).has_value());
		QVERIFY(!OwnsWebxdcStorage(root.path(), name, *scheduled));
		QVERIFY(!RemoveWebxdcFolder(root.path(), name, *scheduled));
		QVERIFY(QDir(folder).exists());
	}

	void removesOnlyTheMatchingFolder() {
		const auto root = QTemporaryDir();
		const auto name = QStringLiteral("acc1-msg1");
		const auto folder = makeFolder(root.path(), name);
		const auto id = ResolveWebxdcStorageId(folder);
		QVERIFY(id.has_value());
		QVERIFY(!RemoveWebxdcFolder(root.path(), name, QByteArray(16, 'x')));
		QVERIFY(QDir(folder).exists());
		QVERIFY(RemoveWebxdcFolder(root.path(), name, *id));
		QVERIFY(!QDir(folder).exists());
	}

	void pipesDoNotBlock() {
#ifdef Q_OS_UNIX
		const auto root = QTemporaryDir();
		const auto folder = makeFolder(
			root.path(),
			QStringLiteral("acc1-msg1"));
		const auto path = QFile::encodeName(WebxdcStorageIdPath(folder));
		QCOMPARE(::mkfifo(path.constData(), 0600), 0);
		QVERIFY(!ReadWebxdcStorageId(folder));
		QVERIFY(!ResolveWebxdcStorageId(folder));
#endif // Q_OS_UNIX
	}

	void answersDecideOnlyForTheirProfile() {
		const auto root = QTemporaryDir();
		for (const auto name : { "acc1-msg5", "acc2-msg5", "acc2-msg6" }) {
			QVERIFY(ResolveWebxdcStorageId(makeFolder(
				root.path(),
				QString::fromLatin1(name))).has_value());
		}
		auto held = std::map<int, std::function<void(QJsonObject)>>();
		auto asked = std::map<int, int>();
		auto found = std::vector<WebxdcRemoval>();
		FindWebxdcRemovals(root.path(), [&](
				int accountId,
				const QJsonArray &msgIds,
				std::function<void(QJsonObject)> done) {
			asked[accountId] = int(msgIds.size());
			held[accountId] = std::move(done);
		}, [&](std::vector<WebxdcRemoval> list) {
			found.insert(found.end(), list.begin(), list.end());
		});
		QCOMPARE(asked[1], 1);
		QCOMPARE(asked[2], 2);
		held[2](QJsonObject());
		QVERIFY(found.empty());
		held[1](Reply(QJsonArray()));
		QCOMPARE(int(found.size()), 1);
		QVERIFY(found.front().key == (WebxdcStorageKey{ 1, 5 }));
		held[2](Reply(QJsonArray{ 5 }));
		QCOMPARE(int(found.size()), 2);
		QVERIFY(found.back().key == (WebxdcStorageKey{ 2, 6 }));
	}

	void lateAnswerKeepsAReplacedFolder() {
		const auto root = QTemporaryDir();
		const auto name = QStringLiteral("acc1-msg1");
		const auto folder = makeFolder(root.path(), name);
		const auto old = ResolveWebxdcStorageId(folder);
		QVERIFY(old.has_value());
		auto held = std::function<void(QJsonObject)>();
		auto found = std::vector<WebxdcRemoval>();
		FindWebxdcRemovals(root.path(), [&](
				int,
				const QJsonArray &,
				std::function<void(QJsonObject)> done) {
			held = std::move(done);
		}, [&](std::vector<WebxdcRemoval> list) {
			found = std::move(list);
		});
		QVERIFY(QDir(folder).removeRecursively());
		makeFolder(root.path(), name);
		QVERIFY(ResolveWebxdcStorageId(folder).has_value());
		held(Reply(QJsonArray()));
		QCOMPARE(int(found.size()), 1);
		QVERIFY(found.front().storageId == *old);
		QVERIFY(!OwnsWebxdcStorage(root.path(), name, *old));
		QVERIFY(!RemoveWebxdcFolder(root.path(), name, *old));
		QVERIFY(QDir(folder).exists());
	}

	void sharedIdsAreNeverRemoved() {
		const auto root = QTemporaryDir();
		const auto first = makeFolder(
			root.path(),
			QStringLiteral("acc1-msg1"));
		const auto second = makeFolder(
			root.path(),
			QStringLiteral("acc1-msg2"));
		QVERIFY(ResolveWebxdcStorageId(first).has_value());
		QVERIFY(FindWebxdcRemoval(root.path(), { 1, 1 }).has_value());
		QVERIFY(QFile::copy(
			WebxdcStorageIdPath(first),
			WebxdcStorageIdPath(second)));
		QVERIFY(!FindWebxdcRemoval(root.path(), { 1, 1 }));
		QVERIFY(!FindWebxdcRemoval(root.path(), { 1, 2 }));
		auto called = false;
		FindWebxdcRemovals(root.path(), [&](auto&&...) {
			called = true;
		}, [](auto&&) {});
		QVERIFY(!called);
	}

	void lateDuplicateStopsTheRemoval() {
		const auto root = QTemporaryDir();
		const auto first = makeFolder(
			root.path(),
			QStringLiteral("acc1-msg1"));
		QVERIFY(ResolveWebxdcStorageId(first).has_value());
		auto held = std::function<void(QJsonObject)>();
		auto found = std::vector<WebxdcRemoval>();
		FindWebxdcRemovals(root.path(), [&](
				int,
				const QJsonArray &,
				std::function<void(QJsonObject)> done) {
			held = std::move(done);
		}, [&](std::vector<WebxdcRemoval> list) {
			found = std::move(list);
		});
		held(Reply(QJsonArray()));
		QCOMPARE(int(found.size()), 1);
		QVERIFY(MayRemoveWebxdcStorage(found.front()));
		const auto second = makeFolder(
			root.path(),
			QStringLiteral("acc2-msg9"));
		QVERIFY(QFile::copy(
			WebxdcStorageIdPath(first),
			WebxdcStorageIdPath(second)));
		QVERIFY(!MayRemoveWebxdcStorage(found.front()));
		QVERIFY(QDir(second).removeRecursively());
		QVERIFY(MayRemoveWebxdcStorage(found.front()));
	}

	void unreadableIdStopsAllRemovals() {
		const auto root = QTemporaryDir();
		const auto good = makeFolder(
			root.path(),
			QStringLiteral("acc1-msg1"));
		QVERIFY(ResolveWebxdcStorageId(good).has_value());
		const auto removal = FindWebxdcRemoval(root.path(), { 1, 1 });
		QVERIFY(removal.has_value());

		const auto other = makeFolder(
			root.path(),
			QStringLiteral("acc2-msg2"));
		QVERIFY(LoadWebxdcStorageId(other).state == WebxdcIdState::Missing);
		QVERIFY(MayRemoveWebxdcStorage(*removal));

		auto file = QFile(WebxdcStorageIdPath(other));
		QVERIFY(file.open(QIODevice::WriteOnly));
		file.close();
		QVERIFY(LoadWebxdcStorageId(other).state
			== WebxdcIdState::Unreadable);
		QVERIFY(!MayRemoveWebxdcStorage(*removal));
		QVERIFY(StoredWebxdcFolders(root.path()).empty());
		QVERIFY(file.remove());
		QVERIFY(QDir().mkpath(WebxdcStorageIdPath(other)));
		QVERIFY(!MayRemoveWebxdcStorage(*removal));
		QVERIFY(QDir().rmdir(WebxdcStorageIdPath(other)));
		QVERIFY(MayRemoveWebxdcStorage(*removal));
	}

	void linksAreNeverFollowed() {
#ifdef Q_OS_UNIX
		const auto outside = QTemporaryDir();
		const auto root = QTemporaryDir();
		const auto name = QStringLiteral("acc1-msg1");
		const auto target = makeFolder(outside.path(), name);
		const auto id = ResolveWebxdcStorageId(target);
		QVERIFY(id.has_value());
		QVERIFY(QFile::link(target, root.path() + '/' + name));
		QVERIFY(!RemoveWebxdcFolder(root.path(), name, *id));
		const auto linked = root.path() + QStringLiteral("/root");
		QVERIFY(QFile::link(outside.path(), linked));
		QVERIFY(!RemoveWebxdcFolder(linked, name, *id));
		QVERIFY(QDir(target).exists());
#endif // Q_OS_UNIX
	}

private:
	static QString makeFolder(const QString &root, const QString &name) {
		const auto result = root + '/' + name;
		return QDir().mkpath(result) ? result : QString();
	}

};

QTEST_GUILESS_MAIN(WebxdcStorageTests)
#include "webxdc_storage_tests.moc"

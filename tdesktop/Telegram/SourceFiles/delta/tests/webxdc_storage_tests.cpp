#include "../webxdc_storage.h"

#include <QtCore/QTemporaryDir>
#include <QtTest/QtTest>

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
		QVERIFY(ResolveWebxdcStorageId(folder).has_value());
		auto file = QFile(WebxdcStorageIdPath(folder));
		QVERIFY(file.open(QIODevice::ReadOnly));
		const auto good = file.readAll();
		file.close();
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

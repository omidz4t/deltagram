#include "../webxdc_send.h"

#include <QtTest/QtTest>

using namespace Delta;

namespace {

[[nodiscard]] QString Text(const char *utf8) {
	return QString::fromUtf8(utf8);
}

[[nodiscard]] QJsonObject Chat() {
	return QJsonObject{
		{ QStringLiteral("id"), 12 },
		{ QStringLiteral("name"), QStringLiteral("Family") },
		{ QStringLiteral("chatType"), QStringLiteral("Group") },
		{ QStringLiteral("canSend"), true },
		{ QStringLiteral("isContactRequest"), false },
		{ QStringLiteral("isSelfTalk"), false },
	};
}

[[nodiscard]] QJsonObject Reply(const QJsonValue &result) {
	return QJsonObject{ { QStringLiteral("result"), result } };
}

[[nodiscard]] QJsonObject ChatWith(const char *key, const QJsonValue &value) {
	auto chat = Chat();
	chat.insert(QString::fromLatin1(key), value);
	return Reply(chat);
}

} // namespace

class WebxdcSendTests final : public QObject {
	Q_OBJECT

private slots:
	void ordinaryFileNamesAreKept() {
		for (const auto name : {
				"report.pdf",
				"two words.tar.gz",
				"no extension",
				"\xC3\xA9t\xC3\xA9.txt",
				"\xD7\x90\xD7\x91.txt" }) {
			QCOMPARE(
				WebxdcFileName(Text(name)).value_or(QString()),
				Text(name));
		}
	}

	void fileNamesTakeTheFormThatCoreKeeps() {
		const auto check = [](const char *raw, const char *expected) {
			QCOMPARE(
				WebxdcFileName(Text(raw)).value_or(QString()),
				Text(expected));
		};
		check("../../etc/passwd", "passwd");
		check("C:\\dir\\a.txt", "a.txt");
		check("12:30?.png", "12_30_.png");
		check("a.exe. . ", "a.exe");
		check("a.pdf        .exe", "a.pdf .exe");
		check(".bashrc", "file.bashrc");
		check("con.txt", "_con.txt");
	}

	void disguisedFileNamesAreRefused() {
		for (const auto name : {
				"",
				"/",
				"...",
				"evil\xE2\x80\xAE" "fdp.exe",
				"a.pdf\xE2\x80\x8B.exe",
				"a.ex\x01" "e",
				"a\n.exe",
				"a.pdf\xC2\xA0.exe",
				"a.pdf\xE3\x85\xA4.exe",
				"a\xE2\x80\x8D.exe" }) {
			QVERIFY(!WebxdcFileName(Text(name)));
		}
		QVERIFY(!WebxdcFileName(QString(201, 'a')));
		QVERIFY(!WebxdcFileName(QString(150, QChar(0x05D0))));
	}

	void extensionIsTheLastOne() {
		QCOMPARE(WebxdcFileExtension(Text("a.pdf.exe")), Text("exe"));
		QCOMPARE(WebxdcFileExtension(Text("a")), QString());
	}

	void hiddenCharactersAreShown() {
		QCOMPARE(
			WebxdcVisibleText(Text("a\xE2\x80\xAE" "b"), true),
			Text("a<U+202E>b"));
		QCOMPARE(
			WebxdcVisibleText(Text("a\xE2\x80\x8D" "b"), true),
			Text("a<U+200D>b"));
		QCOMPARE(
			WebxdcVisibleText(Text("a\r\nb"), true),
			Text("a<U+000D>\nb"));
		QCOMPARE(WebxdcVisibleText(Text("a\nb"), false), Text("a<U+000A>b"));
		QCOMPARE(
			WebxdcVisibleText(Text("e\xCC\x81\xCC\x81\xCC\x81"), true),
			Text("e\xCC\x81\xCC\x81<U+0301>"));
	}

	void ordinaryTextIsUnchanged() {
		for (const auto text : {
				"Hello,\n\tworld!",
				"\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB",
				"\xE2\x9D\xA4\xEF\xB8\x8F",
				"\xD9\x85\xDB\x8C\xE2\x80\x8C\xD8\xAE" }) {
			QCOMPARE(WebxdcVisibleText(Text(text), true), Text(text));
		}
	}

	void textThatCannotBeShownIsRefused() {
		QVERIFY(WebxdcShownText(QString(4000, 'a')).has_value());
		QVERIFY(!WebxdcShownText(QString(4001, 'a')));
		QVERIFY(WebxdcShownText(QString(1000, QChar(0x202E))).has_value());
		QVERIFY(!WebxdcShownText(QString(1001, QChar(0x202E))));
	}

	void namesCannotLeaveTheirQuotes() {
		QCOMPARE(
			WebxdcShownName(Text("x\" to \xE2\x80\x9Cy\n z")),
			Text("x' to 'y z"));
		QCOMPARE(
			WebxdcShownName(QString(65, 'a')),
			QString(64, 'a') + Text("..."));
	}

	void destinationNeedsAClearYes() {
		QVERIFY(ParseWebxdcDestination(Reply(Chat()), 12).has_value());
		QVERIFY(!ParseWebxdcDestination(Reply(Chat()), 13));
		QVERIFY(!ParseWebxdcDestination(QJsonObject(), 12));
		QVERIFY(!ParseWebxdcDestination(Reply(QJsonValue::Null), 12));
		QVERIFY(!ParseWebxdcDestination(ChatWith("canSend", false), 12));
		QVERIFY(!ParseWebxdcDestination(ChatWith("canSend", 1), 12));
		QVERIFY(!ParseWebxdcDestination(
			ChatWith("isContactRequest", true),
			12));
		QVERIFY(!ParseWebxdcDestination(
			ChatWith("isSelfTalk", QJsonValue::Null),
			12));
		QVERIFY(!ParseWebxdcDestination(
			ChatWith("chatType", QStringLiteral("InBroadcast")),
			12));
		QVERIFY(!ParseWebxdcDestination(
			ChatWith("name", QStringLiteral(" ")),
			12));
		auto failed = Reply(Chat());
		failed.insert(QStringLiteral("error"), QJsonObject());
		QVERIFY(!ParseWebxdcDestination(failed, 12));
	}

	void changedDestinationIsNoticed() {
		const auto shown = ParseWebxdcDestination(Reply(Chat()), 12);
		QVERIFY(shown == ParseWebxdcDestination(Reply(Chat()), 12));
		QVERIFY(shown != ParseWebxdcDestination(
			ChatWith("name", QStringLiteral("Family ")),
			12));
		QVERIFY(shown != ParseWebxdcDestination(
			ChatWith("chatType", QStringLiteral("Single")),
			12));
		QVERIFY(shown != ParseWebxdcDestination(
			ChatWith("isSelfTalk", true),
			12));
	}

	void destinationNamesItsKind() {
		const auto text = [](const QJsonObject &reply) {
			const auto chat = ParseWebxdcDestination(reply, 12);
			return chat ? WebxdcDestinationText(*chat) : QString();
		};
		QCOMPARE(text(Reply(Chat())), Text("the group \"Family\""));
		QCOMPARE(
			text(ChatWith("chatType", QStringLiteral("Single"))),
			Text("your direct chat with \"Family\""));
		QCOMPARE(
			text(ChatWith("isSelfTalk", true)),
			Text("your own saved messages (\"Family\")"));
	}

	void senderNameMayBeMissing() {
		const auto name = [](const QJsonValue &value) {
			return ParseWebxdcSenderName(Reply(value));
		};
		QVERIFY(name(QStringLiteral(" Ann ")) == Text("Ann"));
		QVERIFY(name(QJsonValue::Null) == QString());
		QVERIFY(name(QStringLiteral(" ")) == QString());
		QVERIFY(!name(5));
		QVERIFY(!name(QJsonObject()));
		QVERIFY(!ParseWebxdcSenderName(QJsonObject()));
		QVERIFY(!ParseWebxdcSenderName(QJsonObject{
			{ QStringLiteral("error"), QJsonObject() } }));
	}

	void senderAddressIsTheFirstTransport() {
		const auto transport = [](const char *address) {
			return QJsonObject{
				{ QStringLiteral("addr"), QString::fromLatin1(address) } };
		};
		auto list = QJsonArray();
		QVERIFY(!ParseWebxdcSenderAddress(Reply(list)));
		list.append(transport("a@example.org"));
		list.append(transport("b@example.org"));
		QVERIFY(ParseWebxdcSenderAddress(Reply(list))
			== Text("a@example.org"));
		QVERIFY(!ParseWebxdcSenderAddress(QJsonObject()));
		QVERIFY(!ParseWebxdcSenderAddress(Reply(QJsonValue::Null)));
	}

};

QTEST_GUILESS_MAIN(WebxdcSendTests)
#include "webxdc_send_tests.moc"

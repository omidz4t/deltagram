#include "../webxdc_send_flow.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QProcess>
#include <QtCore/QTemporaryDir>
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
		{ QStringLiteral("isEncrypted"), true },
		{ QStringLiteral("contactIds"), QJsonArray{ 1, 11, 10 } },
		{ QStringLiteral("mailingListAddress"), QJsonValue::Null },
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

[[nodiscard]] QJsonObject DirectChat(int contactId) {
	auto chat = Chat();
	chat.insert(QStringLiteral("chatType"), QStringLiteral("Single"));
	chat.insert(QStringLiteral("contactIds"), QJsonArray{ contactId });
	return Reply(chat);
}

[[nodiscard]] QJsonObject Contact(
		int id,
		const char *name,
		const char *address) {
	return Reply(QJsonObject{
		{ QStringLiteral("id"), id },
		{ QStringLiteral("displayName"), QStringLiteral("Me") },
		{ QStringLiteral("authName"), QString::fromLatin1(name) },
		{ QStringLiteral("address"), QString::fromLatin1(address) },
	});
}

[[nodiscard]] QJsonObject AppMessage() {
	return Reply(QJsonObject{
		{ QStringLiteral("id"), 20 },
		{ QStringLiteral("chatId"), 12 },
		{ QStringLiteral("viewType"), QStringLiteral("Webxdc") },
	});
}

// Answers from a list and remembers what was asked.
struct FakeCore {
	std::vector<QJsonObject> replies;
	std::vector<std::pair<QString, QJsonArray>> requests;
	std::function<void()> beforeReply;

	[[nodiscard]] WebxdcCall call() {
		return [=, this](
				const QString &method,
				const QJsonArray &params,
				std::function<void(QJsonObject)> done) {
			requests.emplace_back(method, params);
			const auto index = requests.size() - 1;
			if (beforeReply) {
				beforeReply();
			}
			done(index < replies.size() ? replies[index] : QJsonObject());
		};
	}

	[[nodiscard]] int count(const char *method) const {
		return int(std::count_if(
			requests.begin(),
			requests.end(),
			[&](const auto &request) {
				return request.first == QString::fromLatin1(method);
			}));
	}
};

const auto kKey = WebxdcSendKey{ .accountId = 3, .chatId = 12, .msgId = 20 };

[[nodiscard]] std::optional<WebxdcSnapshot> Load(FakeCore &core) {
	auto result = std::optional<WebxdcSnapshot>();
	LoadWebxdcSnapshot(core.call(), [] { return true; }, kKey, [&](
			std::optional<WebxdcSnapshot> value) {
		result = value;
	});
	return result;
}

[[nodiscard]] WebxdcSendResult Send(
		FakeCore &core,
		const WebxdcSnapshot &shown,
		std::function<bool()> valid = [] { return true; }) {
	auto result = WebxdcSendResult::Sent;
	auto calls = 0;
	SendWebxdcMessage(core.call(), valid, kKey, shown, QJsonObject{
		{ QStringLiteral("text"), QStringLiteral("hi") },
	}, [&](WebxdcSendResult value) {
		result = value;
		++calls;
	});
	return (calls == 1) ? result : WebxdcSendResult::Unknown;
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
				"a\xE2\x80\x8D.exe",
				"report.p\xEF\xB8\x8F" "df",
				"\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB.png" }) {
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
		QCOMPARE(
			WebxdcVisibleText(Text("A\xEF\xB8\x8F\xE2\x80\x8D" "B"), true),
			Text("A<U+FE0F><U+200D>B"));
		QCOMPARE(
			WebxdcVisibleText(Text("\xE2\x88\x80\xEF\xB8\x8F"), true),
			Text("\xE2\x88\x80<U+FE0F>"));
		QCOMPARE(
			WebxdcVisibleText(Text("1\xEF\xB8\x8F" "2"), true),
			Text("1<U+FE0F>2"));
	}

	void ordinaryTextIsUnchanged() {
		for (const auto text : {
				"Hello,\n\tworld!",
				"\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB",
				"\xE2\x9D\xA4\xEF\xB8\x8F",
				"\xE2\x80\xBC\xEF\xB8\x8F",
				"1\xEF\xB8\x8F\xE2\x83\xA3",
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
		QVERIFY(!ParseWebxdcDestination(ChatWith("isSelfTalk", true), 12));
		QVERIFY(!ParseWebxdcDestination(
			ChatWith("isEncrypted", QJsonValue::Null),
			12));
		QVERIFY(!ParseWebxdcDestination(
			ChatWith("contactIds", QJsonArray{ 10, 10 }),
			12));
		QVERIFY(!ParseWebxdcDestination(
			ChatWith("contactIds", QJsonArray{ QStringLiteral("10") }),
			12));
		QVERIFY(!ParseWebxdcDestination(ChatWith("mailingListAddress", 1), 12));
		QVERIFY(!ParseWebxdcDestination(DirectChat(1), 12));
		QVERIFY(ParseWebxdcDestination(DirectChat(10), 12).has_value());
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
		QVERIFY(shown == ParseWebxdcDestination(
			ChatWith("contactIds", QJsonArray{ 11, 10, 1 }),
			12));
		for (const auto &changed : {
				ChatWith("name", QStringLiteral("Family ")),
				ChatWith("chatType", QStringLiteral("OutBroadcast")),
				ChatWith("contactIds", QJsonArray{ 1, 10, 12 }),
				ChatWith("isEncrypted", false),
				ChatWith("mailingListAddress", QStringLiteral("a@b.c")) }) {
			const auto now = ParseWebxdcDestination(changed, 12);
			QVERIFY(now.has_value());
			QVERIFY(now != shown);
		}
	}

	void contactsNeedAnAddress() {
		const auto bob = ParseWebxdcContact(
			Contact(10, " Bob ", "bob@example.org"),
			10);
		QVERIFY(bob.has_value());
		QCOMPARE(bob->name, Text("Bob"));
		QCOMPARE(bob->address, Text("bob@example.org"));
		QVERIFY(!ParseWebxdcContact(Contact(10, "Bob", "b@c.d"), 11));
		QVERIFY(!ParseWebxdcContact(Contact(10, "Bob", ""), 10));
		QVERIFY(!ParseWebxdcContact(QJsonObject(), 10));
		QVERIFY(ParseWebxdcContact(Contact(1, "", "b@c.d"), 1).has_value());
	}

	void questionTellsChatsApart() {
		const auto sender = WebxdcContact{ Text("Ann"), Text("ann@a.org") };
		const auto text = [&](
				const QJsonObject &reply,
				std::optional<WebxdcContact> contact) {
			return WebxdcDestinationText({
				.chat = *ParseWebxdcDestination(reply, 12),
				.contact = contact,
				.sender = sender,
			});
		};
		QCOMPARE(
			text(Reply(Chat()), {}),
			Text("the group \"Family\" (members: 3)"));
		QVERIFY(text(DirectChat(10), WebxdcContact{ {}, Text("bob@a.org") })
			!= text(DirectChat(11), WebxdcContact{ {}, Text("bob@b.org") }));
		QCOMPARE(
			WebxdcSenderText(sender),
			Text("your profile \"Ann\" (ann@a.org)"));
		QCOMPARE(
			WebxdcSenderText({ QString(), Text("ann@a.org") }),
			Text("your profile ann@a.org"));
		const auto longest = QString(310, 'a') + Text("@evil.org");
		QVERIFY(WebxdcSenderText({ QString(), longest }).endsWith(
			Text("@evil.org")));
	}

	void requestsAreExact() {
		auto core = FakeCore{ .replies = {
			AppMessage(),
			Contact(1, "Ann", "ann@a.org"),
			DirectChat(10),
			Contact(10, "Bob", "bob@a.org"),
		} };
		const auto shown = Load(core);
		QVERIFY(shown.has_value());
		QCOMPARE(int(core.requests.size()), 4);
		QCOMPARE(core.requests[0].first, Text("get_message"));
		QCOMPARE(core.requests[0].second, (QJsonArray{ 3, 20 }));
		QCOMPARE(core.requests[1].first, Text("get_contact"));
		QCOMPARE(core.requests[1].second, (QJsonArray{ 3, 1 }));
		QCOMPARE(core.requests[2].first, Text("get_full_chat_by_id"));
		QCOMPARE(core.requests[2].second, (QJsonArray{ 3, 12 }));
		QCOMPARE(core.requests[3].first, Text("get_contact"));
		QCOMPARE(core.requests[3].second, (QJsonArray{ 3, 10 }));
	}

	void sendsOnceWhenNothingChanged() {
		const auto load = std::vector<QJsonObject>{
			AppMessage(),
			Contact(1, "Ann", "ann@a.org"),
			Reply(Chat()),
		};
		auto first = FakeCore{ .replies = load };
		const auto shown = Load(first);
		QVERIFY(shown.has_value());

		auto good = load;
		good.push_back(Reply(Chat()));
		good.push_back(Reply(44));
		auto core = FakeCore{ .replies = good };
		QCOMPARE(Send(core, *shown), WebxdcSendResult::Sent);
		QCOMPARE(core.count("send_msg"), 1);
		QCOMPARE(core.requests.back().second, (QJsonArray{ 3, 12, QJsonObject{
			{ QStringLiteral("text"), QStringLiteral("hi") },
		} }));

		for (const auto &answer : {
				Reply(QJsonValue::Null),
				Reply(0),
				QJsonObject(),
				QJsonObject{ { QStringLiteral("error"), QJsonObject() } } }) {
			auto replies = good;
			replies.back() = answer;
			auto unclear = FakeCore{ .replies = replies };
			QCOMPARE(Send(unclear, *shown), WebxdcSendResult::Unknown);
			QCOMPARE(unclear.count("send_msg"), 1);
		}

		const auto refuse = [&](int index, const QJsonObject &reply) {
			auto replies = good;
			replies[index] = reply;
			auto changed = FakeCore{ .replies = replies };
			return (Send(changed, *shown) == WebxdcSendResult::NotSent)
				&& !changed.count("send_msg");
		};
		QVERIFY(refuse(0, QJsonObject()));
		QVERIFY(refuse(1, Contact(1, "Eve", "ann@a.org")));
		QVERIFY(refuse(1, Contact(1, "Ann", "eve@a.org")));
		QVERIFY(refuse(2, ChatWith("contactIds", QJsonArray{ 1, 10 })));
		QVERIFY(refuse(3, ChatWith("contactIds", QJsonArray{ 1, 10 })));
		QVERIFY(refuse(3, ChatWith("canSend", false)));

		for (auto allowed = 0; allowed != 4; ++allowed) {
			auto cancelled = FakeCore{ .replies = good };
			auto left = allowed;
			const auto result = Send(cancelled, *shown, [&] {
				return left-- > 0;
			});
			QCOMPARE(result, WebxdcSendResult::NotSent);
			QCOMPARE(cancelled.count("send_msg"), 0);
		}
	}

	void appMustLiveInTheChat() {
		QVERIFY(IsWebxdcMessage(AppMessage(), 20, 12));
		QVERIFY(!IsWebxdcMessage(AppMessage(), 21, 12));
		QVERIFY(!IsWebxdcMessage(AppMessage(), 20, 13));
		QVERIFY(!IsWebxdcMessage(QJsonObject(), 20, 12));
	}

	void fileLimitsMatch() {
		QCOMPARE(
			kWebxdcMaxEncodedFileSize,
			int(QByteArray(kWebxdcMaxFileSize, 'a').toBase64().size()));
	}

	void realCoreAcceptsEveryRequest() {
		const auto program = qEnvironmentVariable("DELTA_TEST_CORE_RPC");
		if (program.isEmpty()) {
			QSKIP("DELTA_TEST_CORE_RPC is not set.");
		}
		const auto folder = QTemporaryDir();
		auto environment = QProcessEnvironment::systemEnvironment();
		environment.insert(
			QStringLiteral("DC_ACCOUNTS_PATH"),
			folder.path() + QStringLiteral("/accounts"));
		auto process = QProcess();
		process.setProcessEnvironment(environment);
		process.start(program, QStringList());
		QVERIFY(process.waitForStarted(10000));
		auto id = 0;
		const auto ask = [&](const char *method, const QJsonArray &params) {
			++id;
			process.write(QJsonDocument(QJsonObject{
				{ QStringLiteral("jsonrpc"), QStringLiteral("2.0") },
				{ QStringLiteral("id"), id },
				{ QStringLiteral("method"), QString::fromLatin1(method) },
				{ QStringLiteral("params"), params },
			}).toJson(QJsonDocument::Compact) + '\n');
			while (process.canReadLine() || process.waitForReadyRead(10000)) {
				while (process.canReadLine()) {
					const auto reply = QJsonDocument::fromJson(
						process.readLine()).object();
					if (reply.value(QStringLiteral("id")).toInt() == id) {
						return reply;
					}
				}
			}
			return QJsonObject();
		};
		const auto result = [&](const char *method, const QJsonArray &params) {
			return ask(method, params).value(QStringLiteral("result"));
		};
		const auto account = result("add_account", {}).toInt();
		QVERIFY(account > 0);
		ask("add_pseudo_transport", { account, Text("ann@example.org") });
		const auto other = result("add_account", {}).toInt();
		ask("add_pseudo_transport", { other, Text("bob@example.org") });
		const auto card = result("make_vcard", { other, QJsonArray{ 1 } });
		const auto bob = result(
			"import_vcard_contents",
			{ account, card }).toArray().first().toInt();
		const auto chats = std::vector<int>{
			result("create_chat_by_contact_id", { account, 1 }).toInt(),
			result("create_chat_by_contact_id", { account, bob }).toInt(),
			result("create_group_chat", { account, Text("G"), false }).toInt(),
			result("create_broadcast", { account, Text("News") }).toInt(),
		};
		const auto path = folder.path() + QStringLiteral("/a.txt");
		auto file = QFile(path);
		QVERIFY(file.open(QIODevice::WriteOnly));
		file.close();
		const auto call = WebxdcCall([&](
				const QString &method,
				const QJsonArray &params,
				std::function<void(QJsonObject)> done) {
			done(ask(method.toLatin1().constData(), params));
		});
		const auto valid = [] { return true; };
		for (const auto chat : chats) {
			const auto msg = sendApp(result, folder.path(), account, chat);
			QVERIFY(msg > 0);
			const auto key = WebxdcSendKey{ account, chat, msg };
			auto shown = std::optional<WebxdcSnapshot>();
			LoadWebxdcSnapshot(call, valid, key, [&](auto value) {
				shown = value;
			});
			QVERIFY(shown.has_value());
			QCOMPARE(shown->sender.address, Text("ann@example.org"));
			auto sent = WebxdcSendResult::NotSent;
			SendWebxdcMessage(call, valid, key, *shown, QJsonObject{
				{ QStringLiteral("file"), path },
				{ QStringLiteral("filename"), Text("two words.txt") },
			}, [&](WebxdcSendResult value) {
				sent = value;
			});
			QCOMPARE(sent, WebxdcSendResult::Sent);
		}
		process.closeWriteChannel();
		QVERIFY(process.waitForFinished(10000));
	}

private:
	template <typename Result>
	static int sendApp(
			const Result &result,
			const QString &folder,
			int account,
			int chat) {
		// The smallest archive with an empty index.html.
		const auto path = folder + QStringLiteral("/app.xdc");
		auto file = QFile(path);
		if (!file.open(QIODevice::WriteOnly)) {
			return 0;
		}
		file.write(QByteArray::fromHex(
			"504b0304140000000000000021500000000000000000000000000a000000"
			"696e6465782e68746d6c504b010214031400000000000000215000000000"
			"00000000000000000a0000000000000000000000800100000000696e6465"
			"782e68746d6c504b0506000000000100010038000000280000000000"));
		file.close();
		return result("send_msg", { account, chat, QJsonObject{
			{ QStringLiteral("file"), path },
			{ QStringLiteral("filename"), QStringLiteral("app.xdc") },
			{ QStringLiteral("viewtype"), QStringLiteral("Webxdc") },
		} }).toInt();
	}

};

QTEST_GUILESS_MAIN(WebxdcSendTests)
#include "webxdc_send_tests.moc"

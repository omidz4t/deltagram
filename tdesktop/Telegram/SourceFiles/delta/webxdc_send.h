#pragma once

#include <QtCore/QChar>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QString>

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

// What a user sees before a mini-app sends a message in their name.
// Everything a mini-app provides is hostile here: when unsure, refuse.
namespace Delta {

inline constexpr auto kWebxdcMaxSendText = 4000;
inline constexpr auto kWebxdcMaxShownText = 8000;
inline constexpr auto kWebxdcMaxFileName = 200;
inline constexpr auto kWebxdcMaxLabelName = 64;
inline constexpr auto kWebxdcMaxAddress = 320;
inline constexpr auto kWebxdcMaxFileSize = 40 * 1024 * 1024;
inline constexpr auto kWebxdcMaxEncodedFileSize
	= ((kWebxdcMaxFileSize + 2) / 3) * 4;
inline constexpr auto kWebxdcFirstRealContact = 10;

// Characters that aren't drawn, or that change how the others are drawn.
[[nodiscard]] inline bool WebxdcHiddenCharacter(char32_t code) {
	switch (QChar::category(code)) {
	case QChar::Other_Control:
	case QChar::Other_Format:
	case QChar::Other_Surrogate:
	case QChar::Other_PrivateUse:
	case QChar::Other_NotAssigned:
	case QChar::Separator_Line:
	case QChar::Separator_Paragraph:
		return true;
	default:
		break;
	}
	return (code == 0x034F)
		|| (code == 0x115F)
		|| (code == 0x1160)
		|| (code == 0x17B4)
		|| (code == 0x17B5)
		|| (code >= 0x180B && code <= 0x180F)
		|| (code == 0x2800)
		|| (code == 0x3164)
		|| (code >= 0xFE00 && code <= 0xFE0E)
		|| (code == 0xFFA0)
		|| (code == 0xFFFC)
		|| (code >= 0xE0100 && code <= 0xE01EF);
}

// The emoji that aren't in the Symbol_Other category.
[[nodiscard]] inline bool WebxdcEmojiBase(char32_t code) {
	return (QChar::category(code) == QChar::Symbol_Other)
		|| (code == 0x203C)
		|| (code == 0x2049)
		|| (code == 0x2194)
		|| (code >= 0x25FB && code <= 0x25FE)
		|| (code == 0x2934)
		|| (code == 0x2935)
		|| (code == 0x3030)
		|| (code == 0x303D);
}

[[nodiscard]] inline bool WebxdcKeycapBase(char32_t code) {
	return (code >= U'0' && code <= U'9') || code == U'#' || code == U'*';
}

// Emoji and some scripts need joiners, elsewhere they only hide data.
[[nodiscard]] inline bool WebxdcJoinerAllowedAfter(char32_t previous) {
	if (!previous || WebxdcHiddenCharacter(previous)) {
		return false;
	}
	const auto category = QChar::category(previous);
	if (previous == 0xFE0F
		|| category == QChar::Symbol_Other
		|| category == QChar::Symbol_Modifier) {
		return true;
	}
	switch (QChar::script(previous)) {
	case QChar::Script_Unknown:
	case QChar::Script_Inherited:
	case QChar::Script_Common:
	case QChar::Script_Latin:
	case QChar::Script_Greek:
	case QChar::Script_Cyrillic:
		return false;
	default:
		return true;
	}
}

// Shows the code of each character that would not be seen otherwise.
[[nodiscard]] inline QString WebxdcVisibleText(
		const QString &value,
		bool multiline) {
	auto result = QString();
	auto previous = char32_t(0);
	auto marks = 0;
	const auto codes = value.toUcs4();
	for (auto i = 0; i < codes.size(); ++i) {
		const auto code = char32_t(codes[i]);
		const auto next = (i + 1 < codes.size())
			? char32_t(codes[i + 1])
			: char32_t(0);
		const auto mark = (QChar::category(code) == QChar::Mark_NonSpacing);
		marks = mark ? (marks + 1) : 0;
		const auto joiner = (code == 0x200C) || (code == 0x200D);
		const auto base = previous
			&& !QChar::isSpace(previous)
			&& !QChar::isPunct(previous);
		const auto shown = (code == U'\n' || code == U'\t')
			? multiline
			: joiner
			? WebxdcJoinerAllowedAfter(previous)
			: (code == 0xFE0F)
			? (WebxdcEmojiBase(previous)
				|| (WebxdcKeycapBase(previous) && next == 0x20E3))
			: mark
			? (!WebxdcHiddenCharacter(code) && base && marks <= 2)
			: !WebxdcHiddenCharacter(code);
		if (shown) {
			result.append(QString::fromUcs4(&code, 1));
		} else {
			result.append(QStringLiteral("<U+%1>").arg(
				QString::number(uint(code), 16).toUpper(),
				4,
				QChar('0')));
		}
		previous = shown ? code : char32_t(0);
	}
	return result;
}

// Nothing if the user could not be shown all of it.
[[nodiscard]] inline std::optional<QString> WebxdcShownText(
		const QString &text) {
	if (text.size() > kWebxdcMaxSendText) {
		return std::nullopt;
	}
	const auto result = WebxdcVisibleText(text, true);
	return (result.size() <= kWebxdcMaxShownText)
		? std::optional<QString>(result)
		: std::nullopt;
}

// For names of chats, profiles and mini-apps inside of our own sentences.
[[nodiscard]] inline QString WebxdcShownName(const QString &value) {
	const auto shortened = (value.size() > 4 * kWebxdcMaxLabelName);
	auto codes = WebxdcVisibleText(
		(shortened ? value.left(4 * kWebxdcMaxLabelName) : value).simplified(),
		false).toUcs4();
	const auto cut = shortened || (codes.size() > kWebxdcMaxLabelName);
	auto result = QString();
	for (auto i = 0; i < codes.size() && i < kWebxdcMaxLabelName; ++i) {
		const auto code = char32_t(codes[i]);
		const auto quote = (code == U'"')
			|| (code >= U'\u201C' && code <= U'\u201F');
		result.append(quote
			? QStringLiteral("'")
			: QString::fromUcs4(&code, 1));
	}
	return cut ? (result + QStringLiteral("...")) : result;
}

// The exact name to show and to send, already in the form Core keeps.
[[nodiscard]] inline std::optional<QString> WebxdcFileName(
		const QString &raw) {
	if (raw.size() > kWebxdcMaxFileName) {
		return std::nullopt;
	}
	auto name = raw.mid(1 + std::max(
		raw.lastIndexOf('/'),
		raw.lastIndexOf('\\')));
	if (WebxdcVisibleText(name, false) != name) {
		return std::nullopt;
	}
	for (const auto ch : std::as_const(name)) {
		if ((ch.isSpace() && ch != ' ')
			|| ch == QChar(0xFE0F)
			|| ch == QChar(0x200C)
			|| ch == QChar(0x200D)) {
			return std::nullopt;
		}
	}
	static const auto kReplaced = QRegularExpression(
		QStringLiteral("[<>:\"|?*]"));
	static const auto kReserved = QRegularExpression(
		QStringLiteral("\\A(con|prn|aux|nul|com[0-9]|lpt[0-9])(\\.|\\z)"),
		QRegularExpression::CaseInsensitiveOption);
	name = name.replace(kReplaced, QStringLiteral("_")).simplified();
	while (name.endsWith('.') || name.endsWith(' ')) {
		name.chop(1);
	}
	if (name.isEmpty()) {
		return std::nullopt;
	} else if (name.startsWith('.')) {
		name = QStringLiteral("file") + name;
	} else if (kReserved.match(name).hasMatch()) {
		name = QStringLiteral("_") + name;
	}
	return (name.toUtf8().size() <= kWebxdcMaxFileName)
		? std::optional<QString>(name)
		: std::nullopt;
}

// Shown on its own line, so right-to-left names can't disguise it.
[[nodiscard]] inline QString WebxdcFileExtension(const QString &name) {
	const auto dot = name.lastIndexOf('.');
	return (dot >= 0) ? name.mid(dot + 1) : QString();
}

[[nodiscard]] inline std::optional<int> WebxdcCoreId(
		const QJsonValue &value) {
	const auto id = value.toInt();
	return (value.isDouble() && id > 0 && value.toDouble() == id)
		? std::optional<int>(id)
		: std::nullopt;
}

[[nodiscard]] inline std::optional<QJsonObject> WebxdcCoreObject(
		const QJsonObject &reply) {
	const auto value = reply.value(QStringLiteral("result"));
	return (!reply.contains(QStringLiteral("error")) && value.isObject())
		? std::optional<QJsonObject>(value.toObject())
		: std::nullopt;
}

struct WebxdcDestination {
	int chatId = 0;
	QString name;
	QString type;
	bool self = false;
	bool encrypted = false;
	std::vector<int> contactIds;
	QString listAddress;

	friend bool operator==(
		const WebxdcDestination &,
		const WebxdcDestination &) = default;
};

// Nothing unless Core clearly says that this chat takes messages.
[[nodiscard]] inline std::optional<WebxdcDestination> ParseWebxdcDestination(
		const QJsonObject &reply,
		int chatId) {
	const auto chat = WebxdcCoreObject(reply);
	if (!chat) {
		return std::nullopt;
	}
	const auto id = WebxdcCoreId(chat->value(QStringLiteral("id")));
	const auto canSend = chat->value(QStringLiteral("canSend"));
	const auto request = chat->value(QStringLiteral("isContactRequest"));
	const auto self = chat->value(QStringLiteral("isSelfTalk"));
	const auto encrypted = chat->value(QStringLiteral("isEncrypted"));
	const auto contacts = chat->value(QStringLiteral("contactIds"));
	const auto list = chat->value(QStringLiteral("mailingListAddress"));
	if (!id
		|| *id != chatId
		|| !canSend.isBool()
		|| !canSend.toBool()
		|| !request.isBool()
		|| request.toBool()
		|| !self.isBool()
		|| !encrypted.isBool()
		|| !contacts.isArray()
		|| (!list.isString() && !list.isNull())) {
		return std::nullopt;
	}
	auto result = WebxdcDestination{
		.chatId = chatId,
		.name = chat->value(QStringLiteral("name")).toString(),
		.type = chat->value(QStringLiteral("chatType")).toString(),
		.self = self.toBool(),
		.encrypted = encrypted.toBool(),
		.contactIds = {},
		.listAddress = list.toString(),
	};
	for (const auto &value : contacts.toArray()) {
		const auto contact = WebxdcCoreId(value);
		if (!contact) {
			return std::nullopt;
		}
		result.contactIds.push_back(*contact);
	}
	auto &ids = result.contactIds;
	std::sort(ids.begin(), ids.end());
	const auto single = (result.type == QStringLiteral("Single"));
	const auto consistent = result.self
		? (single && ids == std::vector<int>{ 1 })
		: single
		? (ids.size() == 1 && ids.front() >= kWebxdcFirstRealContact)
		: (result.type == QStringLiteral("Group")
			|| result.type == QStringLiteral("Mailinglist")
			|| result.type == QStringLiteral("OutBroadcast"));
	return (consistent
		&& !result.name.trimmed().isEmpty()
		&& result.listAddress.size() <= kWebxdcMaxAddress
		&& std::adjacent_find(ids.begin(), ids.end()) == ids.end())
		? std::optional<WebxdcDestination>(std::move(result))
		: std::nullopt;
}

struct WebxdcContact {
	QString name;
	QString address;

	friend bool operator==(
		const WebxdcContact &,
		const WebxdcContact &) = default;
};

// The own contact is always called "Me", its real name is the authName.
[[nodiscard]] inline std::optional<WebxdcContact> ParseWebxdcContact(
		const QJsonObject &reply,
		int contactId) {
	const auto contact = WebxdcCoreObject(reply);
	if (!contact) {
		return std::nullopt;
	}
	const auto id = WebxdcCoreId(contact->value(QStringLiteral("id")));
	const auto name = contact->value(QStringLiteral("authName"));
	const auto address = contact->value(
		QStringLiteral("address")).toString().trimmed();
	return (id
		&& *id == contactId
		&& name.isString()
		&& !address.isEmpty()
		&& address.size() <= kWebxdcMaxAddress)
		? std::optional<WebxdcContact>(WebxdcContact{
			.name = name.toString().trimmed(),
			.address = address,
		})
		: std::nullopt;
}

// A mini-app may only send to the chat that it lives in.
[[nodiscard]] inline bool IsWebxdcMessage(
		const QJsonObject &reply,
		int msgId,
		int chatId) {
	const auto message = WebxdcCoreObject(reply);
	return message
		&& (WebxdcCoreId(message->value(QStringLiteral("id"))) == msgId)
		&& (WebxdcCoreId(message->value(QStringLiteral("chatId"))) == chatId)
		&& (message->value(QStringLiteral("viewType")).toString()
			== QStringLiteral("Webxdc"));
}

// Everything the user is told before a decision.
struct WebxdcSnapshot {
	WebxdcDestination chat;
	std::optional<WebxdcContact> contact; // Only for a direct chat.
	WebxdcContact sender;

	friend bool operator==(
		const WebxdcSnapshot &,
		const WebxdcSnapshot &) = default;
};

[[nodiscard]] inline QString WebxdcShownAddress(const QString &address) {
	return WebxdcVisibleText(address, false);
}

[[nodiscard]] inline QString WebxdcSenderText(const WebxdcContact &sender) {
	const auto address = WebxdcShownAddress(sender.address);
	return sender.name.isEmpty()
		? QStringLiteral("your profile %1").arg(address)
		: QStringLiteral("your profile \"%1\" (%2)").arg(
			WebxdcShownName(sender.name),
			address);
}

[[nodiscard]] inline QString WebxdcDestinationText(
		const WebxdcSnapshot &snapshot) {
	const auto &chat = snapshot.chat;
	const auto name = WebxdcShownName(chat.name);
	const auto count = QString::number(int(chat.contactIds.size()));
	if (chat.self) {
		return QStringLiteral("your own saved messages");
	} else if (chat.type == QStringLiteral("Group")) {
		return QStringLiteral("the group \"%1\" (members: %2)").arg(
			name,
			count);
	} else if (chat.type == QStringLiteral("OutBroadcast")) {
		return QStringLiteral("your channel \"%1\" (subscribers now: %2, "
			"later ones may see it too)").arg(name, count);
	} else if (chat.type == QStringLiteral("Mailinglist")) {
		return chat.listAddress.isEmpty()
			? QStringLiteral("the mailing list \"%1\"").arg(name)
			: QStringLiteral("the mailing list \"%1\" (%2)").arg(
				name,
				WebxdcShownAddress(chat.listAddress));
	}
	return QStringLiteral("your direct chat with \"%1\" (%2)").arg(
		name,
		WebxdcShownAddress(snapshot.contact
			? snapshot.contact->address
			: QStringLiteral("unknown")));
}

} // namespace Delta

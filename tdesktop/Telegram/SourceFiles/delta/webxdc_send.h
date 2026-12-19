#pragma once

#include <QtCore/QChar>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QString>

#include <algorithm>
#include <optional>
#include <utility>

// What a user sees before a mini-app sends a message in their name.
// Everything a mini-app provides is hostile here: when unsure, refuse.
namespace Delta {

inline constexpr auto kWebxdcMaxSendText = 4000;
inline constexpr auto kWebxdcMaxShownText = 8000;
inline constexpr auto kWebxdcMaxFileName = 200;
inline constexpr auto kWebxdcMaxLabelName = 64;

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
	for (const auto unit : value.toUcs4()) {
		const auto code = char32_t(unit);
		const auto mark = (QChar::category(code) == QChar::Mark_NonSpacing);
		marks = mark ? (marks + 1) : 0;
		const auto joiner = (code == 0x200C) || (code == 0x200D);
		const auto base = previous
			&& !QChar::isSpace(previous)
			&& !QChar::isPunct(previous);
		const auto keycap = (code == 0xFE0F)
			&& (previous == U'#' || previous == U'*');
		const auto shown = (code == U'\n' || code == U'\t')
			? multiline
			: joiner
			? WebxdcJoinerAllowedAfter(previous)
			: mark
			? (!WebxdcHiddenCharacter(code)
				&& (base || keycap)
				&& marks <= 2)
			: !WebxdcHiddenCharacter(code);
		if (shown) {
			result.append(QString::fromUcs4(&code, 1));
		} else {
			result.append(QStringLiteral("<U+%1>").arg(
				QString::number(unit, 16).toUpper(),
				4,
				QChar('0')));
		}
		previous = code;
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
		if (ch.isSpace() && ch != ' ') {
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

struct WebxdcDestination {
	int chatId = 0;
	QString name;
	QString type;
	bool self = false;

	friend bool operator==(
		const WebxdcDestination &,
		const WebxdcDestination &) = default;
};

// Nothing unless Core clearly says that this chat takes messages.
[[nodiscard]] inline std::optional<WebxdcDestination> ParseWebxdcDestination(
		const QJsonObject &reply,
		int chatId) {
	const auto value = reply.value(QStringLiteral("result"));
	if (reply.contains(QStringLiteral("error")) || !value.isObject()) {
		return std::nullopt;
	}
	const auto chat = value.toObject();
	const auto id = chat.value(QStringLiteral("id"));
	const auto canSend = chat.value(QStringLiteral("canSend"));
	const auto request = chat.value(QStringLiteral("isContactRequest"));
	const auto self = chat.value(QStringLiteral("isSelfTalk"));
	const auto result = WebxdcDestination{
		.chatId = chatId,
		.name = chat.value(QStringLiteral("name")).toString(),
		.type = chat.value(QStringLiteral("chatType")).toString(),
		.self = self.toBool(),
	};
	const auto known = (result.type == QStringLiteral("Single"))
		|| (result.type == QStringLiteral("Group"))
		|| (result.type == QStringLiteral("Mailinglist"))
		|| (result.type == QStringLiteral("OutBroadcast"));
	return (chatId > 0
		&& id.isDouble()
		&& id.toDouble() == chatId
		&& canSend.isBool()
		&& canSend.toBool()
		&& request.isBool()
		&& !request.toBool()
		&& self.isBool()
		&& known
		&& !result.name.trimmed().isEmpty())
		? std::optional<WebxdcDestination>(result)
		: std::nullopt;
}

[[nodiscard]] inline QString WebxdcDestinationText(
		const WebxdcDestination &chat) {
	const auto name = WebxdcShownName(chat.name);
	if (chat.self) {
		return QStringLiteral("your own saved messages (\"%1\")").arg(name);
	} else if (chat.type == QStringLiteral("Group")) {
		return QStringLiteral("the group \"%1\"").arg(name);
	} else if (chat.type == QStringLiteral("Mailinglist")) {
		return QStringLiteral("the mailing list \"%1\"").arg(name);
	} else if (chat.type == QStringLiteral("OutBroadcast")) {
		return QStringLiteral("your channel \"%1\"").arg(name);
	}
	return QStringLiteral("your direct chat with \"%1\"").arg(name);
}

// From a get_config reply for the displayname. An empty result means that
// the profile has no name, nothing means that Core did not answer clearly.
[[nodiscard]] inline std::optional<QString> ParseWebxdcSenderName(
		const QJsonObject &reply) {
	const auto value = reply.value(QStringLiteral("result"));
	if (reply.contains(QStringLiteral("error"))
		|| (!value.isString() && !value.isNull())) {
		return std::nullopt;
	}
	return value.toString().trimmed();
}

// From a list_transports reply, the first one is used for sending.
[[nodiscard]] inline std::optional<QString> ParseWebxdcSenderAddress(
		const QJsonObject &reply) {
	const auto value = reply.value(QStringLiteral("result"));
	if (reply.contains(QStringLiteral("error")) || !value.isArray()) {
		return std::nullopt;
	}
	const auto address = value.toArray().first().toObject().value(
		QStringLiteral("addr")).toString().trimmed();
	return address.isEmpty()
		? std::nullopt
		: std::optional<QString>(address);
}

} // namespace Delta

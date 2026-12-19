#pragma once

#include "webxdc_send.h"

#include <functional>
#include <memory>

// The requests to Core for a message of a mini-app, in their exact order.
namespace Delta {

using WebxdcCall = std::function<void(
	const QString &method,
	const QJsonArray &params,
	std::function<void(QJsonObject)> done)>;

struct WebxdcSendKey {
	int accountId = 0;
	int chatId = 0;
	int msgId = 0;
};

// Gives nothing as soon as one answer is unclear or `valid` turns false.
inline void LoadWebxdcSnapshot(
		WebxdcCall call,
		std::function<bool()> valid,
		WebxdcSendKey key,
		std::function<void(std::optional<WebxdcSnapshot>)> done) {
	const auto account = key.accountId;
	call(QStringLiteral("get_message"), { account, key.msgId }, [=](
			QJsonObject reply) {
		if (!valid() || !IsWebxdcMessage(reply, key.msgId, key.chatId)) {
			done(std::nullopt);
			return;
		}
		call(QStringLiteral("get_contact"), { account, 1 }, [=](
				QJsonObject reply) {
			const auto own = WebxdcCoreObject(reply);
			const auto sender = own
				? ParseWebxdcContact(*own, 1)
				: std::nullopt;
			if (!valid() || !sender) {
				done(std::nullopt);
				return;
			}
			const auto snapshot = std::make_shared<WebxdcSnapshot>();
			snapshot->sender = *sender;
			const auto chatDone = [=](QJsonObject reply) {
				const auto chat = ParseWebxdcDestination(reply, key.chatId);
				if (!valid() || !chat) {
					done(std::nullopt);
					return;
				}
				snapshot->chat = *chat;
				auto ids = QJsonArray();
				for (const auto id : WebxdcPeopleToShow(*chat)) {
					ids.append(id);
				}
				if (ids.isEmpty()) {
					done(*snapshot);
					return;
				}
				const auto params = QJsonArray{ account, ids };
				call(QStringLiteral("get_contacts_by_ids"), params, [=](
						QJsonObject reply) {
					const auto people = ParseWebxdcPeople(
						reply,
						snapshot->chat);
					if (!valid() || !people) {
						done(std::nullopt);
						return;
					}
					snapshot->people = *people;
					done(*snapshot);
				});
			};
			call(
				QStringLiteral("get_full_chat_by_id"),
				{ account, key.chatId },
				chatDone);
		});
	});
}

enum class WebxdcSendResult {
	Sent,
	NotSent,
	Unknown,
};

// WHY: the chat is asked for once more right before sending, because Core
// reads the recipients itself. Separate requests can't be atomic, a change
// in the moment between these two can't be noticed.
inline void SendWebxdcMessage(
		WebxdcCall call,
		std::function<bool()> valid,
		WebxdcSendKey key,
		WebxdcSnapshot shown,
		QJsonObject message,
		std::function<void(WebxdcSendResult)> done) {
	LoadWebxdcSnapshot(call, valid, key, [=](
			std::optional<WebxdcSnapshot> now) {
		if (!now || *now != shown) {
			done(WebxdcSendResult::NotSent);
			return;
		}
		call(
			QStringLiteral("get_full_chat_by_id"),
			{ key.accountId, key.chatId },
			[=](QJsonObject reply) {
				const auto chat = ParseWebxdcDestination(reply, key.chatId);
				if (!valid() || !chat || *chat != shown.chat) {
					done(WebxdcSendResult::NotSent);
					return;
				}
				call(
					QStringLiteral("send_msg"),
					{ key.accountId, key.chatId, message },
					[=](QJsonObject reply) {
						// Core may save the message before it reports an error.
						const auto sent = !reply.contains(
							QStringLiteral("error"))
							&& WebxdcCoreId(
								reply.value(QStringLiteral("result")));
						done(sent
							? WebxdcSendResult::Sent
							: WebxdcSendResult::Unknown);
					});
			});
	});
}

} // namespace Delta

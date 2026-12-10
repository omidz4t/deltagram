/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include "base/basic_types.h"

#include <QtCore/QJsonObject>
#include <QtCore/QStringList>

class UserData;

namespace Window {
class SessionController;
} // namespace Window

namespace Delta {

enum class CallPrivacyOption {
	Everybody,
	MyContacts,
	Nobody,
};

struct CoreCallPrivacy {
	CallPrivacyOption whoCanCall = CallPrivacyOption::Everybody;
	QStringList whoAlwaysAllow;
	QStringList whoNeverAllow;

	CallPrivacyOption p2p = CallPrivacyOption::Everybody;
	QStringList p2pAlwaysAllow;
	QStringList p2pNeverAllow;
};

[[nodiscard]] CoreCallPrivacy GetCoreCallPrivacy(int accountId);
void SetCoreCallPrivacy(int accountId, CoreCallPrivacy privacy);
[[nodiscard]] rpl::producer<> CoreCallPrivacyChanges();
[[nodiscard]] QString CoreCallPrivacySummary(int accountId);

[[nodiscard]] UserData *UserForChatId(int chatId);
[[nodiscard]] UserData *UserForCallChat(
	int accountId,
	int chatId,
	const QString &name = QString(),
	const QString &avatarPath = QString());

void StartCoreCall(
	not_null<UserData*> peer,
	bool withVideo);

void StartCoreCall(
	not_null<Window::SessionController*> controller,
	not_null<UserData*> peer,
	bool withVideo);

void HandleCoreCallEvent(int accountId, const QJsonObject &event);

void EndActiveCoreCall();

[[nodiscard]] bool HasActiveCoreCall();

} // namespace Delta

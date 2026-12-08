/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include "base/basic_types.h"

#include <QJsonArray>
#include <QString>

namespace Window {
class SessionController;
} // namespace Window

namespace Delta {

void OpenWebxdc(
	not_null<Window::SessionController*> controller,
	int accountId,
	int chatId,
	int msgId,
	const QString &href = {});

void NotifyWebxdcStatusUpdate(int accountId, int msgId, int statusUpdateSerial);
void NotifyWebxdcRealtimeData(int accountId, int msgId, const QJsonArray &data);
void NotifyWebxdcInstanceDeleted(int accountId, int msgId);
void NotifyWebxdcChatDeleted(int accountId, int chatId);
void CloseWebxdcForAccount(int accountId);
void CloseAllWebxdc();

} // namespace Delta

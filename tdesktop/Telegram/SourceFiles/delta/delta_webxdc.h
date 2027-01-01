/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include "base/basic_types.h"

#include <QImage>
#include <QJsonArray>
#include <QString>

#include <memory>

class DeltaRpc;
class HistoryItem;

namespace Window {
class SessionController;
} // namespace Window

namespace Delta {

[[nodiscard]] bool HasWebxdcInfoLink(not_null<HistoryItem*> item);
[[nodiscard]] QImage WebxdcNotificationIcon(not_null<HistoryItem*> item);

// Deletion, a profile switch or the lock cancel the returned request.
[[nodiscard]] int RequestWebxdcOpen(int accountId, int chatId, int msgId);

// Zero means there was no request before this call.
void OpenWebxdc(
	not_null<Window::SessionController*> controller,
	int accountId,
	int chatId,
	int msgId,
	const QString &href = {},
	int request = 0);

#ifdef Q_OS_ANDROID
void OpenWebxdcShortcut(int accountId, int msgId);
#endif // Q_OS_ANDROID

void NotifyWebxdcStatusUpdate(int accountId, int msgId, int statusUpdateSerial);
void NotifyWebxdcRealtimeData(int accountId, int msgId, const QJsonArray &data);
void NotifyWebxdcInstanceDeleted(int accountId, int msgId);
void NotifyWebxdcChatDeleted(int accountId, int chatId);
void CloseWebxdcForAccount(int accountId);
void CloseAllWebxdc();

// Removes the data of mini-apps that Core doesn't have, for all profiles.
void CleanupWebxdcStorage(std::shared_ptr<DeltaRpc> rpc);

} // namespace Delta

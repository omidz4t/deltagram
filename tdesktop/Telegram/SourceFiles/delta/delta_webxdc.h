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

// Removes the data of mini-apps that Core doesn't have, for all profiles.
void CleanupWebxdcStorage(std::shared_ptr<DeltaRpc> rpc);

} // namespace Delta

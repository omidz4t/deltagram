/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Platform {

void ActivateThisProcess();
[[nodiscard]] uint64 ActivationWindowId(not_null<QWidget*> window);
void ActivateOtherProcess(uint64 processId, uint64 windowId);
[[nodiscard]] bool WaitForProcessExit(uint64 processId, crl::time timeout);

} // namespace Platform

void psCheckLocalSocket(const QString &serverName);
QString psAppDataPath();
void psSendToMenu(bool send, bool silent = false);
int psCleanup();
int psFixPrevious();

inline QByteArray psDownloadPathBookmark(const QString &) {
	return {};
}

inline void psDownloadPathEnableAccess() {
}

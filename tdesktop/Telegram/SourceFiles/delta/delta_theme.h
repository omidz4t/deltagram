/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include <QtGui/QColor>
#include <QString>
#include <cstdint>
#include <vector>

namespace Delta {

[[nodiscard]] bool ShareThemeAcrossProfiles();
void SetShareThemeAcrossProfiles(bool share);
[[nodiscard]] rpl::producer<bool> ShareThemeAcrossProfilesChanges();

[[nodiscard]] QString CoreProfileThemeKey(int accountId);
[[nodiscard]] QString TelegramProfileThemeKey(std::uint64_t userId);

void InitProfileThemeSync();
void SyncProfileTheme(const QString &profileKey);
void SaveCurrentThemeForActiveProfile();
[[nodiscard]] std::vector<QColor> CallThemeGradientForAccount(int accountId);

} // namespace Delta

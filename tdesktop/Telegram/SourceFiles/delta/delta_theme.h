/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include <QString>
#include <cstdint>

namespace Delta {

[[nodiscard]] bool ShareThemeAcrossProfiles();
void SetShareThemeAcrossProfiles(bool share);
[[nodiscard]] rpl::producer<bool> ShareThemeAcrossProfilesChanges();

[[nodiscard]] QString CoreProfileThemeKey(int accountId);
[[nodiscard]] QString TelegramProfileThemeKey(std::uint64_t userId);

void InitProfileThemeSync();
void SyncProfileTheme(const QString &profileKey);
void SaveCurrentThemeForActiveProfile();

} // namespace Delta

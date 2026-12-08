/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include "settings/settings_type.h"

class QJsonArray;

namespace Settings {

[[nodiscard]] Type RelaysId();
void SetCachedRelays(const QJsonArray &transports);

} // namespace Settings

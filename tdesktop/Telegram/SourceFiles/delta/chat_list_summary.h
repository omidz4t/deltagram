#pragma once

#include "base/basic_types.h"

#include <QString>

class HistoryItem;

namespace Delta {

[[nodiscard]] QString ChatListSummary(not_null<const HistoryItem*> item);

} // namespace Delta

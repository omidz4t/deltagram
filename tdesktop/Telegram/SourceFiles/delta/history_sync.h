#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

namespace Delta {

// Given Core's oldest-first message ID list for a chat, compute the missing
// tail IDs (oldest-first) that follow the newest message already attached to
// History::blocks. Returns std::nullopt if no attached anchor is found within
// maxTail entries (meaning the caller should reload the bottom page instead).
template <typename IsAttachedFn, typename IsDeletedFn>
[[nodiscard]] inline std::optional<std::vector<int>> CoreHistoryTailToAppend(
		const std::vector<int> &rawIds,
		IsAttachedFn &&isAttached,
		IsDeletedFn &&isDeleted,
		std::size_t maxTail = 50) {
	auto tail = std::vector<int>();
	auto foundAnchor = false;
	for (auto i = rawIds.size(); i != 0; --i) {
		const auto id = rawIds[i - 1];
		if (id <= 0 || isDeleted(id)) {
			continue;
		}
		if (isAttached(id)) {
			foundAnchor = true;
			break;
		}
		if (tail.size() >= maxTail) {
			return std::nullopt;
		}
		tail.push_back(id);
	}
	if (!foundAnchor) {
		return std::nullopt;
	}
	std::reverse(tail.begin(), tail.end());
	return tail;
}

// When a chat was confirmed empty (loadedAtTop && loadedAtBottom && isEmpty),
// collect up to maxTail non-deleted message IDs (oldest-first) to append in
// Core's authoritative order. Returns std::nullopt if more than maxTail exist.
template <typename IsDeletedFn>
[[nodiscard]] inline std::optional<std::vector<int>> CoreHistoryEmptyTailToAppend(
		const std::vector<int> &rawIds,
		IsDeletedFn &&isDeleted,
		std::size_t maxTail = 50) {
	auto tail = std::vector<int>();
	for (const auto id : rawIds) {
		if (id <= 0 || isDeleted(id)) {
			continue;
		}
		if (tail.size() >= maxTail) {
			return std::nullopt;
		}
		tail.push_back(id);
	}
	return tail;
}

} // namespace Delta

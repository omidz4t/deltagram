/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include "base/basic_types.h"

#include <vector>

namespace Delta {

inline std::vector<Fn<void()>> &ProfileReturnStack() {
	static std::vector<Fn<void()>> stack;
	return stack;
}

inline void PushProfileReturn(Fn<void()> back) {
	ProfileReturnStack().push_back(std::move(back));
}

[[nodiscard]] inline bool HasProfileReturn() {
	return !ProfileReturnStack().empty();
}

inline bool PopAndRunProfileReturn() {
	auto &stack = ProfileReturnStack();
	if (stack.empty()) {
		return false;
	}
	auto fn = std::move(stack.back());
	stack.pop_back();
	if (fn) {
		fn();
	}
	return true;
}

inline void ClearProfileReturn() {
	ProfileReturnStack().clear();
}

} // namespace Delta

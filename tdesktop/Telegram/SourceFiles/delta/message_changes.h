#pragma once

#include <QHash>

#include <cstdint>

namespace Delta {

// Tells whether a message changed after an answer about it was requested.
class MessageChanges final {
public:
	[[nodiscard]] std::uint64_t now() const {
		return _revision;
	}
	void changed(int messageId) {
		_changed.insert(messageId, ++_revision);
	}
	[[nodiscard]] bool changedSince(int messageId, std::uint64_t asked) const {
		return _changed.value(messageId) > asked;
	}
	// The revision keeps growing, so older requests stay older.
	void clear() {
		_changed.clear();
	}

private:
	QHash<int, std::uint64_t> _changed;
	std::uint64_t _revision = 0;

};

} // namespace Delta

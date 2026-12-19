#pragma once

#include <QtCore/QString>

#include <optional>

// Who may ask the user, how often, and what the mini-app hears about it.
namespace Delta {

inline constexpr auto kWebxdcMaxQuestions = 5;

// Shared by all mini-apps, so that questions can't be stacked.
struct WebxdcQuestionSlot {
	int openId = 0;
	int autoIncrement = 0;
};

class WebxdcSendDecision final {
public:
	enum class Start {
		Started,
		Busy,
		TooMany,
	};

	struct Outcome {
		QString callId;
		bool resolved = false; // Otherwise the promise is rejected.
		bool asked = false;
		bool send = false;
	};

	explicit WebxdcSendDecision(WebxdcQuestionSlot &slot) : _slot(slot) {
	}
	~WebxdcSendDecision() {
		[[maybe_unused]] const auto outcome = cancel();
	}
	WebxdcSendDecision(const WebxdcSendDecision &) = delete;
	WebxdcSendDecision &operator=(const WebxdcSendDecision &) = delete;

	[[nodiscard]] Start start(const QString &callId) {
		if (_slot.openId) {
			return Start::Busy;
		} else if (_questions >= kWebxdcMaxQuestions) {
			return Start::TooMany;
		}
		_id = _slot.openId = ++_slot.autoIncrement;
		_callId = callId;
		_asked = false;
		return Start::Started;
	}

	[[nodiscard]] int id() const {
		return _id;
	}
	[[nodiscard]] bool active(int id) const {
		return id && (_id == id);
	}
	[[nodiscard]] bool asked() const {
		return _id && _asked;
	}

	// Counted before the answer, so the limit can't tell what it was.
	[[nodiscard]] bool ask(int id) {
		if (!active(id) || _asked) {
			return false;
		}
		_asked = true;
		++_questions;
		return true;
	}

	// Only a yes to the question that is open may send something.
	[[nodiscard]] std::optional<Outcome> decide(int id, bool agreed) {
		if (!active(id) || !_asked) {
			return std::nullopt;
		}
		return finish(agreed);
	}

	// Something was wrong before the user could be asked.
	[[nodiscard]] std::optional<Outcome> fail(int id) {
		if (!active(id) || _asked) {
			return std::nullopt;
		}
		return finish(false);
	}

	// The page or the mini-app is gone.
	[[nodiscard]] std::optional<Outcome> cancel() {
		return _id ? std::make_optional(finish(false)) : std::nullopt;
	}

private:
	[[nodiscard]] Outcome finish(bool send) {
		const auto result = Outcome{
			.callId = _callId,
			.resolved = _asked, // Once asked, the answer is not reported.
			.asked = _asked,
			.send = send && _asked,
		};
		if (_slot.openId == _id) {
			_slot.openId = 0;
		}
		_id = 0;
		_asked = false;
		return result;
	}

	WebxdcQuestionSlot &_slot;
	QString _callId;
	int _id = 0;
	int _questions = 0;
	bool _asked = false;

};

} // namespace Delta

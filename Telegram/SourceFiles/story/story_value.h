/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Story {

// The whole type system of a pack variable: bool, number, string, null.
// Lists are deliberately absent, see STORY_MARKUP.md section 4.
struct Value {
	enum class Type : uchar {
		Null,
		Boolean,
		Number,
		Text,
	};

	Type type = Type::Null;
	bool boolean = false;
	float64 number = 0.;
	QString text;

	[[nodiscard]] static Value Null() {
		return Value();
	}
	[[nodiscard]] static Value Boolean(bool value) {
		auto result = Value{ .type = Type::Boolean };
		result.boolean = value;
		return result;
	}
	[[nodiscard]] static Value Number(float64 value) {
		auto result = Value{ .type = Type::Number };
		result.number = value;
		return result;
	}
	[[nodiscard]] static Value Text(const QString &value) {
		auto result = Value{ .type = Type::Text };
		result.text = value;
		return result;
	}

	[[nodiscard]] bool truthy() const {
		switch (type) {
		case Type::Null: return false;
		case Type::Boolean: return boolean;
		case Type::Number: return (number != 0.);
		case Type::Text: return !text.isEmpty();
		}
		return false;
	}

	[[nodiscard]] QString typeName() const {
		switch (type) {
		case Type::Null: return u"null"_q;
		case Type::Boolean: return u"boolean"_q;
		case Type::Number: return u"number"_q;
		case Type::Text: return u"string"_q;
		}
		return u"?"_q;
	}

	[[nodiscard]] QString toString() const {
		switch (type) {
		case Type::Null: return u"null"_q;
		case Type::Boolean: return boolean ? u"true"_q : u"false"_q;
		case Type::Number: return QString::number(number);
		case Type::Text: return text;
		}
		return QString();
	}

	friend inline bool operator==(const Value &a, const Value &b) {
		if (a.type != b.type) {
			return false;
		}
		switch (a.type) {
		case Type::Null: return true;
		case Type::Boolean: return (a.boolean == b.boolean);
		case Type::Number: return (a.number == b.number);
		case Type::Text: return (a.text == b.text);
		}
		return false;
	}
};

} // namespace Story

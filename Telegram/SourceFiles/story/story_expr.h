/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "story/story_value.h"

namespace Story {

class State;

// The tiny condition language of STORY_MARKUP.md section 4: identifiers,
// literals, == != < > <= >= && || ! and parentheses. No calls, no
// assignment. Parsed once when the pack loads, so a malformed condition is
// a load error rather than a surprise at play time.
class Expr final {
public:
	enum class Op : uchar {
		None,
		Not,
		Equal,
		NotEqual,
		Less,
		Greater,
		LessOrEqual,
		GreaterOrEqual,
		And,
		Or,
		OpenParen,
	};

	Expr() = default;

	// An empty source parses into an expression that is always true, which
	// is what a node without an "if" needs.
	[[nodiscard]] static Expr Parse(const QString &source, QString &error);

	[[nodiscard]] bool empty() const {
		return _rpn.empty();
	}
	[[nodiscard]] const QString &source() const {
		return _source;
	}

	[[nodiscard]] bool evaluate(const State &state) const;

	// Every identifier the expression reads, for the undeclared-variable
	// check in the verifier.
	[[nodiscard]] std::vector<QString> idents() const;

private:
	struct Token {
		enum class Kind : uchar {
			Literal,
			Ident,
			Operator,
		};
		Kind kind = Kind::Literal;
		Op op = Op::None;
		Value value;
		QString ident;
	};

	QString _source;
	std::vector<Token> _rpn;

};

} // namespace Story

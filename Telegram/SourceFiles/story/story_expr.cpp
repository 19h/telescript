/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "story/story_expr.h"

#include "story/story_state.h"

namespace Story {
namespace {

[[nodiscard]] int Precedence(Expr::Op op) {
	switch (op) {
	case Expr::Op::Or: return 1;
	case Expr::Op::And: return 2;
	case Expr::Op::Equal:
	case Expr::Op::NotEqual: return 3;
	case Expr::Op::Less:
	case Expr::Op::Greater:
	case Expr::Op::LessOrEqual:
	case Expr::Op::GreaterOrEqual: return 4;
	case Expr::Op::Not: return 5;
	default: return 0;
	}
}

[[nodiscard]] bool RightAssociative(Expr::Op op) {
	return (op == Expr::Op::Not);
}

[[nodiscard]] int Arity(Expr::Op op) {
	return (op == Expr::Op::Not) ? 1 : 2;
}

[[nodiscard]] bool IdentStart(QChar ch) {
	return ch.isLetter() || (ch == '_');
}

[[nodiscard]] bool IdentPart(QChar ch) {
	return ch.isLetterOrNumber() || (ch == '_');
}

} // namespace

Expr Expr::Parse(const QString &source, QString &error) {
	error = QString();

	auto result = Expr();
	result._source = source;
	if (source.trimmed().isEmpty()) {
		return result;
	}

	auto output = std::vector<Token>();
	auto operators = std::vector<Op>();
	auto expectValue = true;

	const auto fail = [&](const QString &text) {
		error = u"\"%1\": %2"_q.arg(source, text);
		return Expr();
	};
	const auto popWhile = [&](auto predicate) {
		while (!operators.empty()
			&& operators.back() != Op::OpenParen
			&& predicate(operators.back())) {
			output.push_back({
				.kind = Token::Kind::Operator,
				.op = operators.back(),
			});
			operators.pop_back();
		}
	};

	auto i = 0;
	const auto size = int(source.size());
	while (i < size) {
		const auto ch = source[i];
		if (ch.isSpace()) {
			++i;
			continue;
		} else if (ch == '(') {
			if (!expectValue) {
				return fail(u"unexpected \"(\""_q);
			}
			operators.push_back(Op::OpenParen);
			++i;
			continue;
		} else if (ch == ')') {
			if (expectValue) {
				return fail(u"unexpected \")\""_q);
			}
			popWhile([](Op) { return true; });
			if (operators.empty()) {
				return fail(u"unbalanced \")\""_q);
			}
			operators.pop_back();
			++i;
			continue;
		} else if (ch == '"' || ch == '\'') {
			if (!expectValue) {
				return fail(u"unexpected string"_q);
			}
			const auto quote = ch;
			auto text = QString();
			auto closed = false;
			for (++i; i < size; ++i) {
				if (source[i] == quote) {
					closed = true;
					++i;
					break;
				}
				text.append(source[i]);
			}
			if (!closed) {
				return fail(u"unterminated string"_q);
			}
			output.push_back({
				.kind = Token::Kind::Literal,
				.value = Value::Text(text),
			});
			expectValue = false;
			continue;
		} else if (ch.isDigit()
			|| (ch == '-' && expectValue && (i + 1 < size)
				&& source[i + 1].isDigit())) {
			auto text = QString(ch);
			for (++i; i < size; ++i) {
				if (source[i].isDigit() || source[i] == '.') {
					text.append(source[i]);
				} else {
					break;
				}
			}
			auto ok = false;
			const auto number = text.toDouble(&ok);
			if (!ok) {
				return fail(u"bad number \"%1\""_q.arg(text));
			}
			output.push_back({
				.kind = Token::Kind::Literal,
				.value = Value::Number(number),
			});
			expectValue = false;
			continue;
		} else if (IdentStart(ch)) {
			auto text = QString();
			for (; i < size && IdentPart(source[i]); ++i) {
				text.append(source[i]);
			}
			if (text == u"true"_q || text == u"false"_q) {
				output.push_back({
					.kind = Token::Kind::Literal,
					.value = Value::Boolean(text == u"true"_q),
				});
			} else if (text == u"null"_q) {
				output.push_back({
					.kind = Token::Kind::Literal,
					.value = Value::Null(),
				});
			} else {
				output.push_back({
					.kind = Token::Kind::Ident,
					.ident = text,
				});
			}
			expectValue = false;
			continue;
		}

		auto op = Op::None;
		auto length = 2;
		const auto two = source.mid(i, 2);
		if (two == u"=="_q) {
			op = Op::Equal;
		} else if (two == u"!="_q) {
			op = Op::NotEqual;
		} else if (two == u"<="_q) {
			op = Op::LessOrEqual;
		} else if (two == u">="_q) {
			op = Op::GreaterOrEqual;
		} else if (two == u"&&"_q) {
			op = Op::And;
		} else if (two == u"||"_q) {
			op = Op::Or;
		} else {
			length = 1;
			if (ch == '<') {
				op = Op::Less;
			} else if (ch == '>') {
				op = Op::Greater;
			} else if (ch == '!') {
				op = Op::Not;
			} else {
				return fail(u"unexpected \"%1\""_q.arg(ch));
			}
		}
		if (expectValue && op != Op::Not) {
			return fail(u"operator in place of a value"_q);
		} else if (!expectValue && op == Op::Not) {
			return fail(u"unexpected \"!\""_q);
		}
		const auto precedence = Precedence(op);
		popWhile([&](Op other) {
			const auto value = Precedence(other);
			return (value > precedence)
				|| ((value == precedence) && !RightAssociative(op));
		});
		operators.push_back(op);
		expectValue = true;
		i += length;
	}
	if (expectValue) {
		return fail(u"expression ends with an operator"_q);
	}
	popWhile([](Op) { return true; });
	if (!operators.empty()) {
		return fail(u"unbalanced \"(\""_q);
	}

	// A well formed expression leaves exactly one value on the stack.
	auto depth = 0;
	for (const auto &token : output) {
		if (token.kind == Token::Kind::Operator) {
			const auto arity = Arity(token.op);
			if (depth < arity) {
				return fail(u"not enough operands"_q);
			}
			depth -= (arity - 1);
		} else {
			++depth;
		}
	}
	if (depth != 1) {
		return fail(u"leftover operands"_q);
	}

	result._rpn = std::move(output);
	return result;
}

std::vector<QString> Expr::idents() const {
	auto result = std::vector<QString>();
	for (const auto &token : _rpn) {
		if (token.kind == Token::Kind::Ident) {
			if (!ranges::contains(result, token.ident)) {
				result.push_back(token.ident);
			}
		}
	}
	return result;
}

bool Expr::evaluate(const State &state) const {
	if (_rpn.empty()) {
		return true;
	}
	auto stack = std::vector<Value>();
	stack.reserve(_rpn.size());
	const auto compare = [](Op op, const Value &a, const Value &b) {
		if (op == Op::Equal) {
			return Value::Boolean(a == b);
		} else if (op == Op::NotEqual) {
			return Value::Boolean(!(a == b));
		}
		// Ordering is only defined for numbers; anything else is false
		// rather than a play time error.
		if (a.type != Value::Type::Number
			|| b.type != Value::Type::Number) {
			return Value::Boolean(false);
		}
		switch (op) {
		case Op::Less: return Value::Boolean(a.number < b.number);
		case Op::Greater: return Value::Boolean(a.number > b.number);
		case Op::LessOrEqual: return Value::Boolean(a.number <= b.number);
		case Op::GreaterOrEqual:
			return Value::Boolean(a.number >= b.number);
		default: break;
		}
		return Value::Boolean(false);
	};
	for (const auto &token : _rpn) {
		switch (token.kind) {
		case Token::Kind::Literal:
			stack.push_back(token.value);
			break;
		case Token::Kind::Ident:
			stack.push_back(state.get(token.ident));
			break;
		case Token::Kind::Operator: {
			if (token.op == Op::Not) {
				if (stack.empty()) {
					return false;
				}
				const auto value = stack.back();
				stack.back() = Value::Boolean(!value.truthy());
				break;
			}
			if (stack.size() < 2) {
				return false;
			}
			const auto b = stack.back();
			stack.pop_back();
			const auto a = stack.back();
			stack.pop_back();
			if (token.op == Op::And) {
				stack.push_back(Value::Boolean(a.truthy() && b.truthy()));
			} else if (token.op == Op::Or) {
				stack.push_back(Value::Boolean(a.truthy() || b.truthy()));
			} else {
				stack.push_back(compare(token.op, a, b));
			}
		} break;
		}
	}
	return !stack.empty() && stack.back().truthy();
}

} // namespace Story

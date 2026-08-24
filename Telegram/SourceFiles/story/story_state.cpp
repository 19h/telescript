/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "story/story_state.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>

namespace Story {
namespace {

[[nodiscard]] bool ValidIdent(const QString &key) {
	if (key.isEmpty() || !(key[0].isLower() || key[0] == '_')) {
		return false;
	}
	for (const auto ch : key) {
		if (!ch.isLower() && !ch.isDigit() && ch != '_') {
			return false;
		}
	}
	return true;
}

} // namespace

bool StateField::accepts(const Value &value) const {
	if (value.type == Value::Type::Null) {
		if (!nullable
			&& !ranges::contains(allowed, Value::Null())) {
			return false;
		}
		return true;
	} else if (value.type != type) {
		return false;
	} else if (!allowed.empty() && !ranges::contains(allowed, value)) {
		return false;
	} else if (hasRange && value.type == Value::Type::Number) {
		if (value.number < min || value.number > max) {
			return false;
		}
	}
	return true;
}

void State::reset(const StateSchema &schema) {
	_values.clear();
	for (const auto &[key, field] : schema) {
		_values.emplace(key, field.defaultValue);
	}
}

Value State::get(const QString &key) const {
	const auto i = _values.find(key);
	return (i != _values.end()) ? i->second : Value::Null();
}

bool State::apply(
		const StateSchema &schema,
		const Assignment &assignment,
		QString &error) {
	const auto i = schema.find(assignment.key);
	if (i == schema.end()) {
		error = u"variable \"%1\" is not declared"_q.arg(assignment.key);
		return false;
	}
	const auto &field = i->second;
	auto value = assignment.value;
	if (assignment.relative) {
		if (field.type != Value::Type::Number) {
			error = u"variable \"%1\" is not a number, cannot add"_q.arg(
				assignment.key);
			return false;
		}
		const auto current = get(assignment.key);
		const auto base = (current.type == Value::Type::Number)
			? current.number
			: 0.;
		value = Value::Number(base + assignment.addend);
	}
	if (field.hasRange && value.type == Value::Type::Number) {
		value = Value::Number(std::clamp(value.number, field.min, field.max));
	}
	if (!field.accepts(value)) {
		error = u"variable \"%1\" refuses %2 (%3)"_q.arg(
			assignment.key,
			value.toString(),
			value.typeName());
		return false;
	}
	_values[assignment.key] = value;
	return true;
}

bool State::load(
		const StateSchema &schema,
		const QJsonObject &values,
		QString &error) {
	reset(schema);
	for (auto i = values.begin(); i != values.end(); ++i) {
		const auto key = i.key();
		const auto j = schema.find(key);
		if (j == schema.end()) {
			error = u"saved variable \"%1\" is not declared"_q.arg(key);
			return false;
		}
		const auto value = ParseValue(i.value());
		if (!j->second.accepts(value)) {
			error = u"saved variable \"%1\" holds %2, which the schema "
				"refuses"_q.arg(key, value.toString());
			return false;
		}
		_values[key] = value;
	}
	return true;
}

QJsonObject State::save() const {
	auto result = QJsonObject();
	for (const auto &[key, value] : _values) {
		switch (value.type) {
		case Value::Type::Null: result.insert(key, QJsonValue()); break;
		case Value::Type::Boolean: result.insert(key, value.boolean); break;
		case Value::Type::Number: result.insert(key, value.number); break;
		case Value::Type::Text: result.insert(key, value.text); break;
		}
	}
	return result;
}

bool ParseValueType(const QString &name, Value::Type &type) {
	if (name == u"boolean"_q) {
		type = Value::Type::Boolean;
	} else if (name == u"number"_q) {
		type = Value::Type::Number;
	} else if (name == u"string"_q) {
		type = Value::Type::Text;
	} else if (name == u"null"_q) {
		type = Value::Type::Null;
	} else {
		return false;
	}
	return true;
}

Value ParseValue(const QJsonValue &value) {
	if (value.isBool()) {
		return Value::Boolean(value.toBool());
	} else if (value.isDouble()) {
		return Value::Number(value.toDouble());
	} else if (value.isString()) {
		return Value::Text(value.toString());
	}
	return Value::Null();
}

StateSchema ParseStateSchema(const QJsonObject &fields, QString &error) {
	auto result = StateSchema();
	for (auto i = fields.begin(); i != fields.end(); ++i) {
		const auto key = i.key();
		if (!ValidIdent(key)) {
			error = u"state key \"%1\" is not a valid identifier"_q.arg(key);
			return {};
		}
		const auto declaration = i.value().toObject();
		auto field = StateField();
		const auto typeName = declaration.value(u"type"_q).toString();
		if (!ParseValueType(typeName, field.type)) {
			error = u"state key \"%1\" has unknown type \"%2\""_q.arg(
				key,
				typeName);
			return {};
		}
		field.nullable = declaration.value(u"nullable"_q).toBool(false);
		field.description = declaration.value(u"description"_q).toString();
		if (declaration.contains(u"enum"_q)) {
			for (const auto &entry : declaration.value(u"enum"_q).toArray()) {
				field.allowed.push_back(ParseValue(entry));
			}
		}
		if (declaration.contains(u"min"_q)
			|| declaration.contains(u"max"_q)) {
			field.hasRange = true;
			field.min = declaration.value(u"min"_q).toDouble(
				-std::numeric_limits<float64>::max());
			field.max = declaration.value(u"max"_q).toDouble(
				std::numeric_limits<float64>::max());
		}
		for (const auto &entry : declaration.value(u"writers"_q).toArray()) {
			field.writers.push_back(entry.toString());
		}
		for (const auto &entry : declaration.value(u"readers"_q).toArray()) {
			field.readers.push_back(entry.toString());
		}
		field.defaultValue = declaration.contains(u"default"_q)
			? ParseValue(declaration.value(u"default"_q))
			: Value::Null();
		if (!field.accepts(field.defaultValue)) {
			error = u"state key \"%1\" has a default its own schema "
				"refuses"_q.arg(key);
			return {};
		}
		result.emplace(key, std::move(field));
	}
	error = QString();
	return result;
}

std::vector<Assignment> ParseAssignments(
		const QJsonObject &fields,
		QString &error) {
	auto result = std::vector<Assignment>();
	for (auto i = fields.begin(); i != fields.end(); ++i) {
		auto assignment = Assignment{ .key = i.key() };
		const auto value = i.value();
		if (value.isObject()) {
			const auto object = value.toObject();
			if (!object.contains(u"add"_q)) {
				error = u"\"set\" of \"%1\" is an object without \"add\""_q
					.arg(assignment.key);
				return {};
			}
			assignment.relative = true;
			assignment.addend = object.value(u"add"_q).toDouble();
		} else if (value.isString()) {
			const auto text = value.toString();
			const auto sign = text.isEmpty() ? QChar() : text[0];
			if (sign == '+' || sign == '-') {
				auto ok = false;
				const auto number = text.toDouble(&ok);
				if (!ok) {
					error = u"\"set\" of \"%1\" has a bad relative value "
						"\"%2\""_q.arg(assignment.key, text);
					return {};
				}
				assignment.relative = true;
				assignment.addend = number;
			} else {
				assignment.value = Value::Text(text);
			}
		} else {
			assignment.value = ParseValue(value);
		}
		result.push_back(std::move(assignment));
	}
	error = QString();
	return result;
}

} // namespace Story

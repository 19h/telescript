/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/flat_map.h"
#include "story/story_value.h"

class QJsonObject;

namespace Story {

// One declared variable, from the manifest "state" block. This is the
// schema, never a live value: defaults instantiate a new save.
struct StateField {
	Value::Type type = Value::Type::Null;
	Value defaultValue;
	bool nullable = false;
	bool hasRange = false;
	float64 min = 0.;
	float64 max = 0.;
	std::vector<Value> allowed;
	std::vector<QString> writers;
	std::vector<QString> readers;
	QString description;

	[[nodiscard]] bool accepts(const Value &value) const;
};

using StateSchema = base::flat_map<QString, StateField>;

// One entry of a node's or choice's "set" block. Numbers may be adjusted
// relatively, either as "+1" or as { "add": 1 }.
struct Assignment {
	QString key;
	bool relative = false;
	Value value;
	float64 addend = 0.;
};

// Live variables. Always a superset of nothing: every key comes from the
// schema, so a typo is a load error rather than a silently new variable.
class State final {
public:
	void reset(const StateSchema &schema);

	[[nodiscard]] Value get(const QString &key) const;
	[[nodiscard]] const base::flat_map<QString, Value> &values() const {
		return _values;
	}

	// Clamps numbers into the declared range, per STORY_PACK.md section 4.
	// Fails only on an undeclared key or a value the schema refuses.
	bool apply(
		const StateSchema &schema,
		const Assignment &assignment,
		QString &error);

	// Used when loading a save: an unknown key or a value outside the
	// schema is reported instead of being taken on trust.
	bool load(
		const StateSchema &schema,
		const QJsonObject &values,
		QString &error);

	[[nodiscard]] QJsonObject save() const;

private:
	base::flat_map<QString, Value> _values;

};

[[nodiscard]] bool ParseValueType(const QString &name, Value::Type &type);
[[nodiscard]] Value ParseValue(const QJsonValue &value);
[[nodiscard]] StateSchema ParseStateSchema(
	const QJsonObject &fields,
	QString &error);
[[nodiscard]] std::vector<Assignment> ParseAssignments(
	const QJsonObject &fields,
	QString &error);

} // namespace Story

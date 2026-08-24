/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/flat_map.h"

namespace Story {

struct Choice {
	QString text;
	QString goTo;
};

struct Node {
	QString id;
	QString chat;
	QString from;
	QString text;
	crl::time delay = 0;
	QString next;
	std::vector<Choice> choices;

	[[nodiscard]] bool waitsForChoice() const {
		return !choices.empty();
	}
};

struct Character {
	QString id;
	QString name;
};

struct Chat {
	QString id;
	QString title;
	QString with;
	std::vector<QString> members;

	[[nodiscard]] bool group() const {
		return with.isEmpty();
	}
};

struct Script {
	QString start;
	std::vector<Character> characters;
	std::vector<Chat> chats;
	base::flat_map<QString, Node> nodes;

	[[nodiscard]] const Node *node(const QString &id) const;
	[[nodiscard]] const Character *character(const QString &id) const;
	[[nodiscard]] const Chat *chat(const QString &id) const;

	[[nodiscard]] explicit operator bool() const {
		return !start.isEmpty() && !nodes.empty();
	}
};

// Returns an empty script and fills |error| when the document is malformed or
// when it declares a node, chat or character the rest of it cannot resolve.
[[nodiscard]] Script Parse(const QByteArray &json, QString &error);
[[nodiscard]] Script Load(const QString &path, QString &error);

} // namespace Story

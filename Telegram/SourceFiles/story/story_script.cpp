/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "story/story_script.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>

namespace Story {
namespace {

constexpr auto kDefaultDelay = crl::time(900);

[[nodiscard]] std::vector<Choice> ParseChoices(const QJsonArray &list) {
	auto result = std::vector<Choice>();
	result.reserve(list.size());
	for (const auto &entry : list) {
		const auto fields = entry.toObject();
		auto choice = Choice{
			.text = fields.value(u"text"_q).toString(),
			.goTo = fields.value(u"goto"_q).toString(),
		};
		if (!choice.text.isEmpty()) {
			result.push_back(std::move(choice));
		}
	}
	return result;
}

[[nodiscard]] std::vector<QString> ParseMembers(const QJsonArray &list) {
	auto result = std::vector<QString>();
	result.reserve(list.size());
	for (const auto &entry : list) {
		if (const auto id = entry.toString(); !id.isEmpty()) {
			result.push_back(id);
		}
	}
	return result;
}

[[nodiscard]] QString Validate(const Script &script) {
	if (script.start.isEmpty()) {
		return u"no \"start\" node declared"_q;
	} else if (!script.node(script.start)) {
		return u"start node \"%1\" is missing"_q.arg(script.start);
	}
	for (const auto &chat : script.chats) {
		if (!chat.with.isEmpty() && !script.character(chat.with)) {
			return u"chat \"%1\" talks to unknown character \"%2\""_q
				.arg(chat.id, chat.with);
		}
		for (const auto &member : chat.members) {
			if (!script.character(member)) {
				return u"chat \"%1\" has unknown member \"%2\""_q
					.arg(chat.id, member);
			}
		}
	}
	for (const auto &[id, node] : script.nodes) {
		if (!script.chat(node.chat)) {
			return u"node \"%1\" belongs to unknown chat \"%2\""_q
				.arg(id, node.chat);
		} else if (!node.from.isEmpty() && !script.character(node.from)) {
			return u"node \"%1\" is sent by unknown character \"%2\""_q
				.arg(id, node.from);
		} else if (!node.next.isEmpty() && !script.node(node.next)) {
			return u"node \"%1\" continues into missing node \"%2\""_q
				.arg(id, node.next);
		} else if (node.waitsForChoice() && !node.next.isEmpty()) {
			return u"node \"%1\" has both choices and a \"next\""_q.arg(id);
		}
		for (const auto &choice : node.choices) {
			if (choice.goTo.isEmpty()) {
				return u"a choice of node \"%1\" goes nowhere"_q.arg(id);
			} else if (!script.node(choice.goTo)) {
				return u"a choice of node \"%1\" goes to missing node "
					"\"%2\""_q.arg(id, choice.goTo);
			}
		}
		if (node.text.isEmpty() && !node.waitsForChoice()) {
			return u"node \"%1\" has neither text nor choices"_q.arg(id);
		}
	}
	return QString();
}

} // namespace

const Node *Script::node(const QString &id) const {
	const auto i = nodes.find(id);
	return (i != nodes.end()) ? &i->second : nullptr;
}

const Character *Script::character(const QString &id) const {
	const auto i = ranges::find(characters, id, &Character::id);
	return (i != end(characters)) ? &*i : nullptr;
}

const Chat *Script::chat(const QString &id) const {
	const auto i = ranges::find(chats, id, &Chat::id);
	return (i != end(chats)) ? &*i : nullptr;
}

Script Parse(const QByteArray &json, QString &error) {
	auto parsed = QJsonParseError();
	const auto document = QJsonDocument::fromJson(json, &parsed);
	if (parsed.error != QJsonParseError::NoError) {
		error = u"at offset %1: %2"_q
			.arg(parsed.offset)
			.arg(parsed.errorString());
		return {};
	} else if (!document.isObject()) {
		error = u"the document root is not an object"_q;
		return {};
	}
	const auto root = document.object();
	auto result = Script();
	result.start = root.value(u"start"_q).toString();
	for (const auto &entry : root.value(u"characters"_q).toArray()) {
		const auto fields = entry.toObject();
		auto character = Character{
			.id = fields.value(u"id"_q).toString(),
			.name = fields.value(u"name"_q).toString(),
		};
		if (character.id.isEmpty()) {
			error = u"a character has no \"id\""_q;
			return {};
		} else if (character.name.isEmpty()) {
			character.name = character.id;
		}
		result.characters.push_back(std::move(character));
	}
	for (const auto &entry : root.value(u"chats"_q).toArray()) {
		const auto fields = entry.toObject();
		auto chat = Chat{
			.id = fields.value(u"id"_q).toString(),
			.title = fields.value(u"title"_q).toString(),
			.with = fields.value(u"with"_q).toString(),
			.members = ParseMembers(fields.value(u"members"_q).toArray()),
		};
		if (chat.id.isEmpty()) {
			error = u"a chat has no \"id\""_q;
			return {};
		} else if (chat.with.isEmpty() && chat.members.empty()) {
			error = u"chat \"%1\" has neither \"with\" nor \"members\""_q
				.arg(chat.id);
			return {};
		} else if (chat.title.isEmpty()) {
			chat.title = chat.id;
		}
		result.chats.push_back(std::move(chat));
	}
	for (const auto &entry : root.value(u"nodes"_q).toArray()) {
		const auto fields = entry.toObject();
		auto node = Node{
			.id = fields.value(u"id"_q).toString(),
			.chat = fields.value(u"chat"_q).toString(),
			.from = fields.value(u"from"_q).toString(),
			.text = fields.value(u"text"_q).toString(),
			.delay = crl::time(fields.value(u"delay"_q).toInt(
				int(kDefaultDelay))),
			.next = fields.value(u"next"_q).toString(),
			.choices = ParseChoices(fields.value(u"choices"_q).toArray()),
		};
		if (node.id.isEmpty()) {
			error = u"a node has no \"id\""_q;
			return {};
		} else if (result.nodes.contains(node.id)) {
			error = u"node \"%1\" is declared twice"_q.arg(node.id);
			return {};
		}
		const auto id = node.id;
		result.nodes.emplace(id, std::move(node));
	}
	if (const auto problem = Validate(result); !problem.isEmpty()) {
		error = problem;
		return {};
	}
	error = QString();
	return result;
}

Script Load(const QString &path, QString &error) {
	auto file = QFile(path);
	if (!file.exists()) {
		error = u"\"%1\" does not exist"_q.arg(path);
		return {};
	} else if (!file.open(QIODevice::ReadOnly)) {
		error = u"\"%1\" could not be opened"_q.arg(path);
		return {};
	}
	auto result = Parse(file.readAll(), error);
	if (!error.isEmpty()) {
		error = u"\"%1\" %2"_q.arg(path, error);
	}
	return result;
}

} // namespace Story

/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "story/story_pack.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>

namespace Story {
namespace {

constexpr auto kDefaultDelay = crl::time(900);
constexpr auto kSingleChapterId = "main";

struct Loader {
	QString error;

	[[nodiscard]] bool failed() const {
		return !error.isEmpty();
	}
	bool fail(const QString &text) {
		if (error.isEmpty()) {
			error = text;
		}
		return false;
	}
};

[[nodiscard]] Expr ParseCondition(
		const QJsonObject &fields,
		Loader &loader,
		const QString &where) {
	const auto source = fields.value(u"if"_q).toString();
	if (source.isEmpty()) {
		return Expr();
	}
	auto error = QString();
	auto result = Expr::Parse(source, error);
	if (!error.isEmpty()) {
		loader.fail(u"%1: %2"_q.arg(where, error));
	}
	return result;
}

[[nodiscard]] std::vector<Assignment> ParseSet(
		const QJsonObject &fields,
		Loader &loader,
		const QString &where) {
	if (!fields.contains(u"set"_q)) {
		return {};
	}
	auto error = QString();
	auto result = ParseAssignments(fields.value(u"set"_q).toObject(), error);
	if (!error.isEmpty()) {
		loader.fail(u"%1: %2"_q.arg(where, error));
	}
	return result;
}

[[nodiscard]] Target ParseTarget(
		const QJsonValue &value,
		Loader &loader,
		const QString &where) {
	auto result = Target();
	if (value.isNull() || value.isUndefined()) {
		return result;
	} else if (value.isString()) {
		const auto id = value.toString();
		if (!id.isEmpty()) {
			result.kind = Target::Kind::Node;
			result.id = id;
		}
		return result;
	} else if (!value.isObject()) {
		loader.fail(u"%1: target is neither a node id nor an object"_q.arg(
			where));
		return result;
	}
	const auto object = value.toObject();
	if (object.contains(u"exit"_q)) {
		result.kind = Target::Kind::Exit;
		result.id = object.value(u"exit"_q).toString();
		if (result.id.isEmpty()) {
			loader.fail(u"%1: empty exit port"_q.arg(where));
		}
		return result;
	} else if (object.contains(u"node"_q)) {
		result.kind = Target::Kind::Node;
		result.id = object.value(u"node"_q).toString();
		if (result.id.isEmpty()) {
			loader.fail(u"%1: empty node id"_q.arg(where));
		}
		return result;
	} else if (object.contains(u"fork"_q)) {
		result.kind = Target::Kind::Fork;
		for (const auto &entry : object.value(u"fork"_q).toArray()) {
			auto one = ParseTarget(entry, loader, where);
			if (one) {
				result.fork.push_back(std::move(one));
			}
		}
		if (result.fork.empty()) {
			loader.fail(u"%1: empty fork list"_q.arg(where));
		}
		return result;
	} else if (object.contains(u"chapter"_q)) {
		loader.fail(u"%1: jumps into another chapter must use an exit "
			"port, not a chapter and node pair"_q.arg(where));
		return result;
	}
	loader.fail(u"%1: unknown target shape"_q.arg(where));
	return result;
}

[[nodiscard]] Next ParseNext(
		const QJsonObject &fields,
		Loader &loader,
		const QString &where) {
	auto result = Next();
	if (!fields.contains(u"next"_q)) {
		return result;
	}
	const auto value = fields.value(u"next"_q);
	if (value.isArray()) {
		for (const auto &entry : value.toArray()) {
			const auto object = entry.toObject();
			auto branch = Branch();
			branch.condition = ParseCondition(object, loader, where);
			branch.target = ParseTarget(
				object.contains(u"goto"_q)
					? object.value(u"goto"_q)
					: object.value(u"node"_q),
				loader,
				where);
			if (!branch.target) {
				loader.fail(u"%1: a next branch goes nowhere"_q.arg(where));
			}
			result.branches.push_back(std::move(branch));
		}
		if (result.branches.empty()) {
			loader.fail(u"%1: empty next list"_q.arg(where));
		}
		return result;
	}
	auto target = ParseTarget(value, loader, where);
	if (target) {
		result.branches.push_back({ .target = std::move(target) });
	}
	return result;
}

[[nodiscard]] crl::time ParseMs(
		const QJsonObject &fields,
		const QString &key,
		crl::time fallback) {
	if (!fields.contains(key)) {
		return fallback;
	}
	const auto value = fields.value(key);
	if (value.isNull()) {
		return fallback;
	}
	return crl::time(value.toDouble(float64(fallback)));
}

[[nodiscard]] std::vector<QString> ParseIdList(const QJsonArray &list) {
	auto result = std::vector<QString>();
	result.reserve(list.size());
	for (const auto &entry : list) {
		if (const auto id = entry.toString(); !id.isEmpty()) {
			result.push_back(id);
		}
	}
	return result;
}

[[nodiscard]] Node ParseNode(const QJsonObject &fields, Loader &loader) {
	auto result = Node();
	result.id = fields.value(u"id"_q).toString();
	const auto where = result.id.isEmpty()
		? u"a node without an id"_q
		: u"node \"%1\""_q.arg(result.id);
	if (result.id.isEmpty()) {
		loader.fail(u"a node has no \"id\""_q);
		return result;
	}

	const auto kindName = fields.value(u"kind"_q).toString();
	if (kindName.isEmpty()) {
		result.kind = fields.contains(u"choices"_q)
			? NodeKind::Choose
			: NodeKind::Say;
	} else if (!ParseNodeKind(kindName, result.kind)) {
		loader.fail(u"%1: unknown kind \"%2\""_q.arg(where, kindName));
		return result;
	}

	result.chat = fields.value(u"chat"_q).toString();
	result.from = fields.value(u"from"_q).toString();
	result.condition = ParseCondition(fields, loader, where);
	result.set = ParseSet(fields, loader, where);
	result.delay = ParseMs(fields, u"delay"_q, 0);
	result.next = ParseNext(fields, loader, where);
	result.elseTarget = ParseTarget(
		fields.value(u"else"_q),
		loader,
		where);

	result.text = fields.value(u"text"_q).toString();
	result.photo = fields.value(u"photo"_q).toString();
	result.caption = fields.value(u"caption"_q).toString();
	result.replyTo = fields.value(u"reply_to"_q).toString();
	result.typing = ParseMs(fields, u"typing"_q, -1);
	result.silent = fields.value(u"silent"_q).toBool(false);
	result.time = fields.value(u"time"_q).toString();

	result.typingMs = ParseMs(fields, u"ms"_q, 0);

	for (const auto &entry : fields.value(u"choices"_q).toArray()) {
		const auto object = entry.toObject();
		auto choice = Choice();
		choice.id = object.value(u"id"_q).toString();
		choice.text = object.value(u"text"_q).toString();
		choice.condition = ParseCondition(object, loader, where);
		choice.set = ParseSet(object, loader, where);
		choice.goTo = ParseTarget(object.value(u"goto"_q), loader, where);
		choice.once = object.value(u"once"_q).toBool(false);
		choice.send = object.value(u"send"_q).toBool(true);
		if (choice.text.isEmpty()) {
			loader.fail(u"%1: a choice has no text"_q.arg(where));
		}
		result.choices.push_back(std::move(choice));
	}
	if (fields.contains(u"timeout"_q)) {
		result.timeoutDeclared = true;
		result.timeout = ParseMs(fields, u"timeout"_q, 0);
	}
	result.onTimeout = ParseTarget(
		fields.value(u"on_timeout"_q),
		loader,
		where);
	const auto offer = fields.value(u"offer"_q).toString();
	if (offer == u"on_deliver"_q) {
		result.offer = Offer::OnDeliver;
	} else if (offer == u"on_open"_q) {
		result.offer = Offer::OnOpen;
	} else if (!offer.isEmpty()) {
		loader.fail(u"%1: unknown offer \"%2\""_q.arg(where, offer));
	}

	result.waitMs = ParseMs(fields, u"ms"_q, 0);
	result.waitUntil = fields.value(u"until"_q).toString();
	result.waitHook = fields.value(u"hook"_q).toString();

	result.sys = fields.value(u"sys"_q).toString();
	result.who = fields.value(u"who"_q).toString();
	result.by = fields.value(u"by"_q).toString();

	if (fields.contains(u"online"_q)) {
		result.hasOnline = true;
		result.online = fields.value(u"online"_q).toBool(false);
	}
	result.lastSeen = fields.value(u"last_seen"_q).toString();

	result.ringMs = ParseMs(fields, u"ring_ms"_q, 0);
	result.onAccept = ParseTarget(
		fields.value(u"on_accept"_q),
		loader,
		where);
	result.onDecline = ParseTarget(
		fields.value(u"on_decline"_q),
		loader,
		where);
	result.onMiss = ParseTarget(fields.value(u"on_miss"_q), loader, where);

	result.historyNodes = ParseIdList(fields.value(u"nodes"_q).toArray());
	result.unreadFrom = fields.value(u"unread_from"_q).toString();

	if (result.kind == NodeKind::Say && result.delay == 0) {
		result.delay = kDefaultDelay;
	}
	return result;
}

[[nodiscard]] std::shared_ptr<Chapter> ParseChapter(
		const QJsonObject &root,
		const QString &id,
		Loader &loader) {
	auto result = std::make_shared<Chapter>();
	result->id = root.value(u"id"_q).toString();
	if (result->id.isEmpty()) {
		result->id = id;
	} else if (!id.isEmpty() && result->id != id) {
		loader.fail(u"chapter file declares id \"%1\" but the manifest "
			"calls it \"%2\""_q.arg(result->id, id));
		return result;
	}

	const auto enters = root.value(u"enter"_q).toObject();
	for (auto i = enters.begin(); i != enters.end(); ++i) {
		if (i.key().isEmpty()) {
			loader.fail(u"chapter \"%1\" has an empty enter port"_q.arg(
				result->id));
			continue;
		}
		result->enters.emplace(i.key(), i.value().toString());
	}
	const auto exits = root.value(u"exit"_q).toObject();
	for (auto i = exits.begin(); i != exits.end(); ++i) {
		const auto object = i.value().toObject();
		auto target = PortTarget{
			.chapter = object.value(u"chapter"_q).toString(),
			.enter = object.value(u"enter"_q).toString(),
		};
		if (!target) {
			loader.fail(u"chapter \"%1\": exit \"%2\" needs a chapter and "
				"an enter"_q.arg(result->id, i.key()));
			continue;
		}
		result->exits.emplace(i.key(), std::move(target));
	}

	result->usesChats = ParseIdList(root.value(u"uses_chats"_q).toArray());
	result->usesCharacters = ParseIdList(
		root.value(u"uses_characters"_q).toArray());

	for (const auto &entry : root.value(u"nodes"_q).toArray()) {
		auto node = ParseNode(entry.toObject(), loader);
		if (node.id.isEmpty()) {
			continue;
		} else if (result->nodes.contains(node.id)) {
			loader.fail(u"chapter \"%1\": node \"%2\" is declared twice"_q
				.arg(result->id, node.id));
			continue;
		}
		const auto nodeId = node.id;
		result->nodes.emplace(nodeId, std::move(node));
	}
	return result;
}

} // namespace

bool ParseNodeKind(const QString &name, NodeKind &kind) {
	static const auto kNames = base::flat_map<QString, NodeKind>{
		{ u"say"_q, NodeKind::Say },
		{ u"choose"_q, NodeKind::Choose },
		{ u"typing"_q, NodeKind::Typing },
		{ u"wait"_q, NodeKind::Wait },
		{ u"set"_q, NodeKind::Set },
		{ u"goto"_q, NodeKind::Goto },
		{ u"fork"_q, NodeKind::Fork },
		{ u"stop"_q, NodeKind::Stop },
		{ u"sys"_q, NodeKind::Sys },
		{ u"presence"_q, NodeKind::Presence },
		{ u"call"_q, NodeKind::Call },
		{ u"notify"_q, NodeKind::Notify },
		{ u"history"_q, NodeKind::History },
	};
	const auto i = kNames.find(name);
	if (i == kNames.end()) {
		return false;
	}
	kind = i->second;
	return true;
}

QString NodeKindName(NodeKind kind) {
	switch (kind) {
	case NodeKind::Say: return u"say"_q;
	case NodeKind::Choose: return u"choose"_q;
	case NodeKind::Typing: return u"typing"_q;
	case NodeKind::Wait: return u"wait"_q;
	case NodeKind::Set: return u"set"_q;
	case NodeKind::Goto: return u"goto"_q;
	case NodeKind::Fork: return u"fork"_q;
	case NodeKind::Stop: return u"stop"_q;
	case NodeKind::Sys: return u"sys"_q;
	case NodeKind::Presence: return u"presence"_q;
	case NodeKind::Call: return u"call"_q;
	case NodeKind::Notify: return u"notify"_q;
	case NodeKind::History: return u"history"_q;
	}
	return u"?"_q;
}

const Node *Chapter::node(const QString &id) const {
	const auto i = nodes.find(id);
	return (i != nodes.end()) ? &i->second : nullptr;
}

QString Chapter::enterNode(const QString &port) const {
	const auto i = enters.find(port);
	return (i != enters.end()) ? i->second : QString();
}

const PortTarget *Chapter::exit(const QString &port) const {
	const auto i = exits.find(port);
	return (i != exits.end()) ? &i->second : nullptr;
}

const Character *Pack::character(const QString &id) const {
	const auto i = ranges::find(characters, id, &Character::id);
	return (i != end(characters)) ? &*i : nullptr;
}

const Chat *Pack::chat(const QString &id) const {
	const auto i = ranges::find(chats, id, &Chat::id);
	return (i != end(chats)) ? &*i : nullptr;
}

const ChapterRef *Pack::chapterRef(const QString &id) const {
	const auto i = ranges::find(chapters, id, &ChapterRef::id);
	return (i != end(chapters)) ? &*i : nullptr;
}

Pack LoadPack(const QString &path, QString &error) {
	error = QString();

	auto file = QFile(path);
	if (!file.exists()) {
		error = u"\"%1\" does not exist"_q.arg(path);
		return {};
	} else if (!file.open(QIODevice::ReadOnly)) {
		error = u"\"%1\" could not be opened"_q.arg(path);
		return {};
	}
	auto parsed = QJsonParseError();
	const auto document = QJsonDocument::fromJson(file.readAll(), &parsed);
	if (parsed.error != QJsonParseError::NoError) {
		error = u"\"%1\" at offset %2: %3"_q
			.arg(path)
			.arg(parsed.offset)
			.arg(parsed.errorString());
		return {};
	} else if (!document.isObject()) {
		error = u"\"%1\" root is not an object"_q.arg(path);
		return {};
	}
	const auto root = document.object();

	auto loader = Loader();
	auto result = Pack();
	result.root = QFileInfo(path).absolutePath();
	result.schema = root.value(u"schema"_q).toInt(1);
	result.id = root.value(u"id"_q).toString();
	result.title = root.value(u"title"_q).toString();

	const auto clock = root.value(u"clock"_q).toObject();
	if (!clock.isEmpty()) {
		result.clock.mode = clock.value(u"mode"_q).toString(u"realtime"_q);
		result.clock.start = clock.value(u"start"_q).toString();
		result.clock.skip = clock.value(u"skip"_q).toString();
	}

	const auto player = root.value(u"player"_q).toObject();
	if (!player.isEmpty()) {
		result.playerId = player.value(u"id"_q).toString(u"you"_q);
		result.playerName = player.value(u"name"_q).toString();
	}

	for (const auto &entry : root.value(u"characters"_q).toArray()) {
		const auto object = entry.toObject();
		auto character = Character();
		character.id = object.value(u"id"_q).toString();
		character.name = object.value(u"name"_q).toString();
		character.shortName = object.value(u"short"_q).toString();
		character.avatar = object.value(u"avatar"_q).toString();
		character.color = object.value(u"color"_q).toString();
		const auto presence = object.value(u"presence"_q).toObject();
		character.lastSeenMode = presence.value(u"last_seen"_q).toString();
		character.online = presence.value(u"online"_q).toBool(false);
		if (character.id.isEmpty()) {
			loader.fail(u"a character has no \"id\""_q);
			continue;
		} else if (character.name.isEmpty()) {
			character.name = character.id;
		}
		result.characters.push_back(std::move(character));
	}
	if (!result.playerName.isEmpty()
		&& !result.character(result.playerId)) {
		result.characters.push_back({
			.id = result.playerId,
			.name = result.playerName,
		});
	}

	for (const auto &entry : root.value(u"chats"_q).toArray()) {
		const auto object = entry.toObject();
		auto chat = Chat();
		chat.id = object.value(u"id"_q).toString();
		chat.title = object.value(u"title"_q).toString();
		chat.with = object.value(u"with"_q).toString();
		chat.members = ParseIdList(object.value(u"members"_q).toArray());
		chat.pinned = object.value(u"pinned"_q).toBool(false);
		chat.muted = object.value(u"muted"_q).toBool(false);
		chat.archived = object.value(u"archived"_q).toBool(false);
		const auto kind = object.value(u"kind"_q).toString();
		if (kind == u"group"_q) {
			chat.kind = Chat::Kind::Group;
		} else if (kind == u"channel"_q) {
			chat.kind = Chat::Kind::Channel;
		} else if (kind == u"dm"_q || kind.isEmpty()) {
			chat.kind = chat.with.isEmpty()
				? Chat::Kind::Group
				: Chat::Kind::Dm;
		} else {
			loader.fail(u"chat \"%1\" has unknown kind \"%2\""_q.arg(
				chat.id,
				kind));
			continue;
		}
		if (chat.id.isEmpty()) {
			loader.fail(u"a chat has no \"id\""_q);
			continue;
		} else if (chat.title.isEmpty()) {
			chat.title = chat.id;
		}
		result.chats.push_back(std::move(chat));
	}

	if (root.contains(u"state"_q)) {
		auto stateError = QString();
		result.state = ParseStateSchema(
			root.value(u"state"_q).toObject(),
			stateError);
		if (!stateError.isEmpty()) {
			loader.fail(stateError);
		}
	} else if (root.contains(u"vars"_q)) {
		// The single document form declares plain starting values instead
		// of a schema, so derive one from them.
		const auto vars = root.value(u"vars"_q).toObject();
		for (auto i = vars.begin(); i != vars.end(); ++i) {
			const auto value = ParseValue(i.value());
			auto field = StateField();
			field.type = value.type;
			field.nullable = true;
			field.defaultValue = value;
			result.state.emplace(i.key(), std::move(field));
		}
	}

	const auto hooks = root.value(u"hooks"_q).toObject();
	for (auto i = hooks.begin(); i != hooks.end(); ++i) {
		const auto value = i.value();
		auto target = PortTarget();
		if (value.isString()) {
			target.chapter = QString();
			target.enter = value.toString();
		} else {
			const auto object = value.toObject();
			target.chapter = object.value(u"chapter"_q).toString();
			target.enter = object.value(u"enter"_q).toString();
		}
		if (target.enter.isEmpty()) {
			loader.fail(u"hook \"%1\" names no enter port"_q.arg(i.key()));
			continue;
		}
		result.hooks.emplace(i.key(), std::move(target));
	}

	if (root.contains(u"chapters"_q)) {
		for (const auto &entry : root.value(u"chapters"_q).toArray()) {
			const auto object = entry.toObject();
			auto ref = ChapterRef{
				.id = object.value(u"id"_q).toString(),
				.file = object.value(u"file"_q).toString(),
				.title = object.value(u"title"_q).toString(),
			};
			if (ref.id.isEmpty()) {
				loader.fail(u"a chapter has no \"id\""_q);
				continue;
			} else if (result.chapterRef(ref.id)) {
				loader.fail(u"chapter \"%1\" is declared twice"_q.arg(ref.id));
				continue;
			} else if (ref.file.isEmpty()) {
				ref.file = u"chapters/%1.json"_q.arg(ref.id);
			}
			result.chapters.push_back(std::move(ref));
		}
		const auto start = root.value(u"start"_q).toObject();
		result.start = PortTarget{
			.chapter = start.value(u"chapter"_q).toString(),
			.enter = start.value(u"enter"_q).toString(u"main"_q),
		};
		if (result.start.chapter.isEmpty() && !result.chapters.empty()) {
			result.start.chapter = result.chapters.front().id;
		}
	} else {
		// One document, nodes inline: wrap it as a single chapter whose
		// enter ports are generated from "start" and the hook targets.
		result.single = true;
		result.singleChapter = ParseChapter(
			root,
			QString::fromUtf8(kSingleChapterId),
			loader);
		auto &chapter = *result.singleChapter;
		chapter.id = QString::fromUtf8(kSingleChapterId);

		auto startNodes = std::vector<QString>();
		const auto start = root.value(u"start"_q);
		if (start.isArray()) {
			startNodes = ParseIdList(start.toArray());
		} else if (const auto one = start.toString(); !one.isEmpty()) {
			startNodes.push_back(one);
		}
		if (startNodes.empty()) {
			loader.fail(u"no \"start\" node declared"_q);
		}
		for (auto i = 0; i != int(startNodes.size()); ++i) {
			const auto port = i
				? u"main%1"_q.arg(i + 1)
				: u"main"_q;
			chapter.enters.emplace(port, startNodes[i]);
		}
		for (auto &[event, target] : result.hooks) {
			if (target.chapter.isEmpty()) {
				// A single document names a node id directly.
				const auto port = u"hook_%1"_q.arg(
					QString(event).replace(':', '_'));
				chapter.enters.emplace(port, target.enter);
				target.enter = port;
			}
			target.chapter = chapter.id;
		}
		result.chapters.push_back({
			.id = chapter.id,
			.title = result.title,
		});
		result.start = PortTarget{
			.chapter = chapter.id,
			.enter = u"main"_q,
		};
		for (auto i = 0; i != int(startNodes.size()); ++i) {
			result.startFlows.push_back({
				.chapter = chapter.id,
				.enter = (i ? u"main%1"_q.arg(i + 1) : u"main"_q),
			});
		}
	}
	if (result.startFlows.empty() && result.start) {
		result.startFlows.push_back(result.start);
	}

	if (loader.failed()) {
		error = u"\"%1\": %2"_q.arg(path, loader.error);
		return {};
	}
	return result;
}

std::shared_ptr<Chapter> LoadChapter(
		const Pack &pack,
		const QString &chapterId,
		QString &error) {
	error = QString();
	if (pack.single) {
		if (pack.singleChapter && pack.singleChapter->id == chapterId) {
			return pack.singleChapter;
		}
		error = u"unknown chapter \"%1\""_q.arg(chapterId);
		return nullptr;
	}
	const auto ref = pack.chapterRef(chapterId);
	if (!ref) {
		error = u"unknown chapter \"%1\""_q.arg(chapterId);
		return nullptr;
	}
	const auto path = pack.root + '/' + ref->file;
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		error = u"chapter \"%1\": cannot open \"%2\""_q.arg(chapterId, path);
		return nullptr;
	}
	auto parsed = QJsonParseError();
	const auto document = QJsonDocument::fromJson(file.readAll(), &parsed);
	if (parsed.error != QJsonParseError::NoError) {
		error = u"\"%1\" at offset %2: %3"_q
			.arg(path)
			.arg(parsed.offset)
			.arg(parsed.errorString());
		return nullptr;
	}
	auto loader = Loader();
	auto result = ParseChapter(document.object(), chapterId, loader);
	if (loader.failed()) {
		error = u"\"%1\": %2"_q.arg(path, loader.error);
		return nullptr;
	}
	return result;
}

} // namespace Story

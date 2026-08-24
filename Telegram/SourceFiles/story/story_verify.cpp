/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "story/story_verify.h"

#include "base/flat_set.h"

namespace Story {
namespace {

void CollectTargets(const Target &target, std::vector<const Target*> &out) {
	out.push_back(&target);
	for (const auto &one : target.fork) {
		CollectTargets(one, out);
	}
}

[[nodiscard]] std::vector<const Target*> NodeTargets(const Node &node) {
	auto result = std::vector<const Target*>();
	for (const auto &branch : node.next.branches) {
		CollectTargets(branch.target, result);
	}
	CollectTargets(node.elseTarget, result);
	CollectTargets(node.onTimeout, result);
	CollectTargets(node.onAccept, result);
	CollectTargets(node.onDecline, result);
	CollectTargets(node.onMiss, result);
	for (const auto &choice : node.choices) {
		CollectTargets(choice.goTo, result);
	}
	return result;
}

} // namespace

int VerifyResult::errors() const {
	return int(ranges::count(problems, false, &Problem::warning));
}

int VerifyResult::warnings() const {
	return int(ranges::count(problems, true, &Problem::warning));
}

QString VerifyResult::summary() const {
	if (problems.empty()) {
		return u"ok"_q;
	}
	auto lines = QStringList();
	for (const auto &problem : problems) {
		lines.append(u"%1 %2: %3"_q.arg(
			problem.warning ? u"warning"_q : u"error"_q,
			problem.code,
			problem.text));
	}
	return lines.join('\n');
}

void VerifyResult::add(const QString &code, const QString &text) {
	problems.push_back({ .code = code, .text = text });
}

void VerifyResult::warn(const QString &code, const QString &text) {
	problems.push_back({ .code = code, .text = text, .warning = true });
}

void VerifyResult::merge(VerifyResult &&other) {
	problems.insert(
		problems.end(),
		std::make_move_iterator(other.problems.begin()),
		std::make_move_iterator(other.problems.end()));
}

VerifyResult VerifyManifest(const Pack &pack) {
	auto result = VerifyResult();
	if (pack.id.isEmpty()) {
		result.add(u"E_PACK_ID"_q, u"the pack has no id"_q);
	}

	auto characters = base::flat_set<QString>();
	for (const auto &character : pack.characters) {
		if (character.id.isEmpty()) {
			result.add(u"E_CHAR"_q, u"a character has an empty id"_q);
		} else if (!characters.emplace(character.id).second) {
			result.add(
				u"E_CHAR"_q,
				u"character \"%1\" is declared twice"_q.arg(character.id));
		}
	}

	auto chats = base::flat_set<QString>();
	for (const auto &chat : pack.chats) {
		if (!chats.emplace(chat.id).second) {
			result.add(
				u"E_CHAT"_q,
				u"chat \"%1\" is declared twice"_q.arg(chat.id));
		}
		if (!chat.group()) {
			if (chat.with.isEmpty()) {
				result.add(
					u"E_CHAT"_q,
					u"dm \"%1\" names no character"_q.arg(chat.id));
			} else if (!characters.contains(chat.with)) {
				result.add(
					u"E_CHAT"_q,
					u"dm \"%1\" talks to unknown character \"%2\""_q.arg(
						chat.id,
						chat.with));
			}
		} else if (chat.members.empty()) {
			result.add(
				u"E_CHAT"_q,
				u"group \"%1\" has no members"_q.arg(chat.id));
		}
		for (const auto &member : chat.members) {
			if (member != pack.playerId && !characters.contains(member)) {
				result.add(
					u"E_CHAT"_q,
					u"chat \"%1\" has unknown member \"%2\""_q.arg(
						chat.id,
						member));
			}
		}
	}

	for (const auto &[key, field] : pack.state) {
		if (!field.accepts(field.defaultValue)) {
			result.add(
				u"E_STATE_TYPE"_q,
				u"state \"%1\" has a default its schema refuses"_q.arg(key));
		}
	}

	auto chapters = base::flat_set<QString>();
	for (const auto &ref : pack.chapters) {
		if (!chapters.emplace(ref.id).second) {
			result.add(
				u"E_CHAPTER_DUP"_q,
				u"chapter \"%1\" is declared twice"_q.arg(ref.id));
		}
	}

	if (!pack.start) {
		result.add(u"E_START"_q, u"the pack declares no start"_q);
	} else if (!chapters.contains(pack.start.chapter)) {
		result.add(
			u"E_START"_q,
			u"start names unknown chapter \"%1\""_q.arg(pack.start.chapter));
	}
	for (const auto &[event, target] : pack.hooks) {
		if (!chapters.contains(target.chapter)) {
			result.add(
				u"E_HOOK_REF"_q,
				u"hook \"%1\" names unknown chapter \"%2\""_q.arg(
					event,
					target.chapter));
		}
	}
	return result;
}

VerifyResult VerifyChapter(const Pack &pack, const Chapter &chapter) {
	auto result = VerifyResult();
	const auto where = u"chapter \"%1\""_q.arg(chapter.id);

	const auto knownChat = [&](const QString &id) {
		if (!chapter.usesChats.empty()) {
			return ranges::contains(chapter.usesChats, id);
		}
		return (pack.chat(id) != nullptr);
	};
	const auto knownCharacter = [&](const QString &id) {
		if (id == pack.playerId) {
			return true;
		} else if (!chapter.usesCharacters.empty()) {
			return ranges::contains(chapter.usesCharacters, id);
		}
		return (pack.character(id) != nullptr);
	};

	for (const auto &[port, node] : chapter.enters) {
		if (!chapter.node(node)) {
			result.add(
				u"E_ENTER"_q,
				u"%1: enter \"%2\" points at missing node \"%3\""_q.arg(
					where,
					port,
					node));
		}
	}
	for (const auto &[port, target] : chapter.exits) {
		if (!pack.chapterRef(target.chapter)) {
			result.add(
				u"E_EXIT"_q,
				u"%1: exit \"%2\" names unknown chapter \"%3\""_q.arg(
					where,
					port,
					target.chapter));
		}
	}

	for (const auto &[id, node] : chapter.nodes) {
		const auto at = u"%1, node \"%2\""_q.arg(where, id);
		if (!node.chat.isEmpty() && !knownChat(node.chat)) {
			result.add(
				u"E_CHAT"_q,
				u"%1: unknown chat \"%2\""_q.arg(at, node.chat));
		}
		if (!node.from.isEmpty() && !knownCharacter(node.from)) {
			result.add(
				u"E_FROM"_q,
				u"%1: unknown character \"%2\""_q.arg(at, node.from));
		}
		if (!node.who.isEmpty() && !knownCharacter(node.who)) {
			result.add(
				u"E_FROM"_q,
				u"%1: unknown character \"%2\""_q.arg(at, node.who));
		}
		if (node.kind == NodeKind::Say
			&& node.text.isEmpty()
			&& node.photo.isEmpty()) {
			result.add(u"E_KIND"_q, u"%1: a say with no payload"_q.arg(at));
		}
		if (node.kind == NodeKind::Choose) {
			if (node.choices.empty()) {
				result.add(
					u"E_KIND"_q,
					u"%1: a choose with no choices"_q.arg(at));
			}
			if (!node.timeoutDeclared) {
				result.add(
					u"E_TIMEOUT"_q,
					u"%1: a choose needs \"timeout\", or \"timeout\": null "
					"to block forever on purpose"_q.arg(at));
			}
			auto ids = base::flat_set<QString>();
			for (const auto &choice : node.choices) {
				if (choice.text.isEmpty()) {
					result.add(
						u"E_CHOOSE"_q,
						u"%1: a choice has no text"_q.arg(at));
				}
				if (!choice.id.isEmpty() && !ids.emplace(choice.id).second) {
					result.add(
						u"E_CHOOSE"_q,
						u"%1: choice id \"%2\" is used twice"_q.arg(
							at,
							choice.id));
				}
			}
		}

		const auto checkVars = [&](
				const std::vector<Assignment> &set,
				const Expr &condition) {
			for (const auto &ident : condition.idents()) {
				if (!pack.state.contains(ident)) {
					result.add(
						u"E_VAR_UNDECL"_q,
						u"%1: condition reads undeclared \"%2\""_q.arg(
							at,
							ident));
				}
			}
			for (const auto &assignment : set) {
				const auto i = pack.state.find(assignment.key);
				if (i == pack.state.end()) {
					result.add(
						u"E_VAR_UNDECL"_q,
						u"%1: sets undeclared \"%2\""_q.arg(
							at,
							assignment.key));
					continue;
				}
				const auto &field = i->second;
				if (assignment.relative) {
					if (field.type != Value::Type::Number) {
						result.add(
							u"E_VAR_TYPE"_q,
							u"%1: adds to non number \"%2\""_q.arg(
								at,
								assignment.key));
					} else if (field.hasRange) {
						result.warn(
							u"W_CLAMP"_q,
							u"%1: \"%2\" is clamped to its range"_q.arg(
								at,
								assignment.key));
					}
				} else if (!field.accepts(assignment.value)) {
					result.add(
						u"E_VAR_TYPE"_q,
						u"%1: \"%2\" refuses %3"_q.arg(
							at,
							assignment.key,
							assignment.value.toString()));
				}
				if (!field.writers.empty()
					&& !ranges::contains(field.writers, chapter.id)) {
					result.add(
						u"E_VAR_WRITE"_q,
						u"%1: chapter may not write \"%2\""_q.arg(
							at,
							assignment.key));
				}
			}
		};
		checkVars(node.set, node.condition);
		for (const auto &choice : node.choices) {
			checkVars(choice.set, choice.condition);
		}

		for (const auto target : NodeTargets(node)) {
			switch (target->kind) {
			case Target::Kind::Node:
				if (!chapter.node(target->id)) {
					result.add(
						u"E_NODE_REF"_q,
						u"%1: goes to missing node \"%2\""_q.arg(
							at,
							target->id));
				}
				break;
			case Target::Kind::Exit:
				if (!chapter.exit(target->id)) {
					result.add(
						u"E_PORT"_q,
						u"%1: uses undeclared exit \"%2\""_q.arg(
							at,
							target->id));
				}
				break;
			case Target::Kind::Fork:
				if (target->fork.empty()) {
					result.add(u"E_FORK"_q, u"%1: empty fork"_q.arg(at));
				}
				break;
			case Target::Kind::None:
				break;
			}
		}
		if (!node.replyTo.isEmpty() && !chapter.node(node.replyTo)) {
			result.add(
				u"E_NODE_REF"_q,
				u"%1: replies to missing node \"%2\""_q.arg(
					at,
					node.replyTo));
		}
	}

	// Reachability from the enter ports, so a node nobody can arrive at is
	// reported rather than silently dead.
	auto reached = base::flat_set<QString>();
	auto queue = std::vector<QString>();
	for (const auto &[port, node] : chapter.enters) {
		if (chapter.node(node) && reached.emplace(node).second) {
			queue.push_back(node);
		}
	}
	while (!queue.empty()) {
		const auto id = queue.back();
		queue.pop_back();
		const auto node = chapter.node(id);
		if (!node) {
			continue;
		}
		auto visit = [&](const QString &next) {
			if (chapter.node(next) && reached.emplace(next).second) {
				queue.push_back(next);
			}
		};
		for (const auto target : NodeTargets(*node)) {
			if (target->kind == Target::Kind::Node) {
				visit(target->id);
			}
		}
		for (const auto &one : node->historyNodes) {
			visit(one);
		}
	}
	for (const auto &[id, node] : chapter.nodes) {
		if (!reached.contains(id)) {
			result.warn(
				u"W_DEAD"_q,
				u"%1: node \"%2\" is not reachable from any enter"_q.arg(
					where,
					id));
		}
	}

	auto usedExits = base::flat_set<QString>();
	for (const auto &[id, node] : chapter.nodes) {
		for (const auto target : NodeTargets(node)) {
			if (target->kind == Target::Kind::Exit) {
				usedExits.emplace(target->id);
			}
		}
	}
	for (const auto &[port, target] : chapter.exits) {
		if (!usedExits.contains(port)) {
			result.warn(
				u"W_UNUSED_EXIT"_q,
				u"%1: exit \"%2\" is never used"_q.arg(where, port));
		}
	}
	return result;
}

VerifyResult VerifyPack(const Pack &pack) {
	auto result = VerifyManifest(pack);

	auto loaded = base::flat_map<QString, std::shared_ptr<Chapter>>();
	for (const auto &ref : pack.chapters) {
		auto error = QString();
		auto chapter = LoadChapter(pack, ref.id, error);
		if (!chapter) {
			result.add(u"E_CHAPTER_FILE"_q, error);
			continue;
		}
		result.merge(VerifyChapter(pack, *chapter));
		loaded.emplace(ref.id, std::move(chapter));
	}

	const auto enterExists = [&](const PortTarget &target) {
		const auto i = loaded.find(target.chapter);
		if (i == loaded.end()) {
			return true; // Already reported as a missing file.
		}
		return !i->second->enterNode(target.enter).isEmpty();
	};

	if (pack.start && !enterExists(pack.start)) {
		result.add(
			u"E_LINK_ENTER"_q,
			u"start names enter \"%1\", which chapter \"%2\" does not "
			"export"_q.arg(pack.start.enter, pack.start.chapter));
	}
	for (const auto &[event, target] : pack.hooks) {
		if (!enterExists(target)) {
			result.add(
				u"E_HOOK_ENTER"_q,
				u"hook \"%1\" names enter \"%2\", which chapter \"%3\" does "
				"not export"_q.arg(event, target.enter, target.chapter));
		}
	}
	for (const auto &[id, chapter] : loaded) {
		for (const auto &[port, target] : chapter->exits) {
			if (!enterExists(target)) {
				result.add(
					u"E_LINK_ENTER"_q,
					u"chapter \"%1\": exit \"%2\" names enter \"%3\", which "
					"chapter \"%4\" does not export"_q.arg(
						id,
						port,
						target.enter,
						target.chapter));
			}
		}
	}
	return result;
}

} // namespace Story

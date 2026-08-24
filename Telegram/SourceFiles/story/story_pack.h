/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/flat_map.h"
#include "story/story_expr.h"
#include "story/story_state.h"

namespace Story {

enum class NodeKind : uchar {
	Say,
	Choose,
	Typing,
	Wait,
	Set,
	Goto,
	Fork,
	Stop,
	Sys,
	Presence,
	Call,
	Notify,
	History,
};

[[nodiscard]] bool ParseNodeKind(const QString &name, NodeKind &kind);
[[nodiscard]] QString NodeKindName(NodeKind kind);

// Where a playhead goes next. A chapter local node, an exit port of this
// chapter, or a set of new flows.
struct Target {
	enum class Kind : uchar {
		None,
		Node,
		Exit,
		Fork,
	};

	Kind kind = Kind::None;
	QString id;
	std::vector<Target> fork;

	[[nodiscard]] explicit operator bool() const {
		return (kind != Kind::None);
	}
};

// One "next" entry: the first branch whose condition holds wins.
struct Branch {
	Expr condition;
	Target target;
};

struct Next {
	std::vector<Branch> branches;

	[[nodiscard]] bool empty() const {
		return branches.empty();
	}
};

struct Choice {
	QString id;
	QString text;
	Expr condition;
	std::vector<Assignment> set;
	Target goTo;
	bool once = false;
	bool send = true;
};

// When the chips of a choose node are offered to the player.
enum class Offer : uchar {
	Default,
	OnDeliver,
	OnOpen,
};

struct Node {
	QString id;
	NodeKind kind = NodeKind::Say;
	QString chat;
	QString from;
	Expr condition;
	std::vector<Assignment> set;
	crl::time delay = 0;
	Next next;
	Target elseTarget;

	// say / notify
	QString text;
	QString photo;
	QString caption;
	QString replyTo;
	crl::time typing = -1; // Below zero derives the duration from the text.
	bool silent = false;
	QString time;

	// typing
	crl::time typingMs = 0;

	// choose
	std::vector<Choice> choices;
	bool timeoutDeclared = false;
	crl::time timeout = 0; // Zero with timeoutDeclared blocks forever.
	Target onTimeout;
	Offer offer = Offer::Default;

	// wait
	crl::time waitMs = 0;
	QString waitUntil;
	QString waitHook;

	// sys
	QString sys;
	QString who;
	QString by;

	// presence
	bool hasOnline = false;
	bool online = false;
	QString lastSeen;

	// call
	crl::time ringMs = 0;
	Target onAccept;
	Target onDecline;
	Target onMiss;

	// history
	std::vector<QString> historyNodes;
	QString unreadFrom;
};

// A named door into or out of a chapter file. Cross chapter jumps go
// through these, never through raw node ids in another file.
struct PortTarget {
	QString chapter;
	QString enter;

	[[nodiscard]] explicit operator bool() const {
		return !chapter.isEmpty() && !enter.isEmpty();
	}
};

struct Chapter {
	QString id;
	base::flat_map<QString, QString> enters;
	base::flat_map<QString, PortTarget> exits;
	base::flat_map<QString, Node> nodes;
	std::vector<QString> usesChats;
	std::vector<QString> usesCharacters;

	[[nodiscard]] const Node *node(const QString &id) const;
	[[nodiscard]] QString enterNode(const QString &port) const;
	[[nodiscard]] const PortTarget *exit(const QString &port) const;
};

struct Character {
	QString id;
	QString name;
	QString shortName;
	QString avatar;
	QString color;
	QString lastSeenMode;
	bool online = false;
};

struct Chat {
	enum class Kind : uchar {
		Dm,
		Group,
		Channel,
	};

	QString id;
	Kind kind = Kind::Dm;
	QString title;
	QString with;
	std::vector<QString> members;
	bool pinned = false;
	bool muted = false;
	bool archived = false;

	[[nodiscard]] bool group() const {
		return (kind != Kind::Dm);
	}
};

struct ChapterRef {
	QString id;
	QString file;
	QString title;
};

struct Clock {
	QString mode = u"realtime"_q;
	QString start;
	QString skip;
};

// The manifest. Identity and state are global; play graphs live in
// chapters, which load on demand.
struct Pack {
	int schema = 1;
	QString id;
	QString title;
	QString root;
	Clock clock;
	QString playerId = u"you"_q;
	QString playerName;
	std::vector<Character> characters;
	std::vector<Chat> chats;
	StateSchema state;
	std::vector<ChapterRef> chapters;
	PortTarget start;

	// STORY_MARKUP.md section 1: "start" is an array, and each entry is an
	// independent playhead. That is the whole concurrency model.
	std::vector<PortTarget> startFlows;
	base::flat_map<QString, PortTarget> hooks;

	// Set when the whole story lived in one document instead of a
	// manifest plus chapter files.
	bool single = false;
	std::shared_ptr<Chapter> singleChapter;

	[[nodiscard]] const Character *character(const QString &id) const;
	[[nodiscard]] const Chat *chat(const QString &id) const;
	[[nodiscard]] const ChapterRef *chapterRef(const QString &id) const;

	[[nodiscard]] explicit operator bool() const {
		return !chapters.empty() && bool(start);
	}
};

// |path| is a pack.json, or a single document holding "nodes" inline.
[[nodiscard]] Pack LoadPack(const QString &path, QString &error);
[[nodiscard]] std::shared_ptr<Chapter> LoadChapter(
	const Pack &pack,
	const QString &chapterId,
	QString &error);

} // namespace Story

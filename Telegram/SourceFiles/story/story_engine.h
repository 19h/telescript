/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/flat_map.h"
#include "base/timer.h"
#include "data/data_msg_id.h"
#include "story/story_script.h"

class History;

enum class NewMessageType;

namespace Main {
class Session;
} // namespace Main

namespace Story {

// The player's own account. The story frame never logs in, so the session is
// created from this synthesized self user instead of from a server answer.
[[nodiscard]] MTPUser SelfUser();

// Plays one script into the session's own histories. Nothing here talks to a
// server: every message is built locally and handed to History::addNewMessage
// with a sequential id, so the whole chat list, the bubbles, the unread
// counters and the date dividers are the product's own.
class Engine final {
public:
	explicit Engine(not_null<Main::Session*> session);
	~Engine();

	void start();

	[[nodiscard]] bool loaded() const;
	[[nodiscard]] const QString &error() const;

	// The one chat that is waiting for the player right now, and the replies
	// it offers. Null and empty while the story is talking or finished.
	[[nodiscard]] History *waiting() const;
	[[nodiscard]] const std::vector<Choice> &choices() const;
	[[nodiscard]] rpl::producer<> changes() const;

	void choose(int index);
	void restart();

private:
	struct Step {
		QString node;
		int choice = -1;
	};
	struct ChatState {
		not_null<History*> history;
		MsgId nextId = 1;
	};

	void seed();
	void play(const QString &nodeId);
	void replay();
	void wait(const Node &node);
	void finish();
	void continueTo(const QString &nodeId);
	void injectText(const Node &node, NewMessageType type);
	void injectChoice(
		const Node &node,
		const Choice &choice,
		NewMessageType type);
	void injectMessage(
		not_null<ChatState*> state,
		PeerId from,
		bool outgoing,
		const QString &text,
		NewMessageType type);
	void showTyping(const Node &node);

	[[nodiscard]] ChatState *chatState(const QString &id);
	[[nodiscard]] PeerId characterPeerId(const QString &id) const;

	void loadProgress();
	void saveProgress();

	const not_null<Main::Session*> _session;

	Script _script;
	QString _error;

	base::flat_map<QString, ChatState> _chats;
	base::flat_map<QString, PeerId> _characters;

	std::vector<Step> _progress;
	QString _waitingNode;
	History *_waiting = nullptr;
	std::vector<Choice> _choices;

	QString _pending;
	base::Timer _timer;

	rpl::event_stream<> _changes;

};

} // namespace Story

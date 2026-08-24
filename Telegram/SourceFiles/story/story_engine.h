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
#include "story/story_pack.h"
#include "story/story_state.h"

class History;

enum class NewMessageType;

namespace Main {
class Session;
} // namespace Main

namespace Story {

// The player's own account. The story frame never logs in, so the session
// is created from this synthesized self user instead of from a server
// answer.
[[nodiscard]] MTPUser SelfUser();

// One message the story has already put into a chat. History is replayed
// from these payloads, never by running old nodes again.
struct Delivered {
	QString chat;
	QString from;
	QString text;
	MsgId id = 0;
	TimeId date = 0;
	bool out = false;
	bool service = false;
};

// Plays a pack into the session's own histories. Nothing here talks to a
// server: every message is built locally and handed to
// History::addNewMessage with a sequential id, so the chat list, the
// bubbles, the unread counters and the date dividers are the product's own.
class Engine final {
public:
	explicit Engine(not_null<Main::Session*> session);
	~Engine();

	void start();
	void restart();

	[[nodiscard]] bool loaded() const;
	[[nodiscard]] const QString &error() const;

	// The replies a chat offers right now. Empty while the story is
	// talking, has nothing to ask in that chat, or is finished.
	[[nodiscard]] std::vector<Choice> choicesFor(
		not_null<History*> history) const;
	void choose(not_null<History*> history, int index);

	[[nodiscard]] rpl::producer<> changes() const;

	// Engine to pack, from STORY_MARKUP.md section 8. |target| is a chat
	// id for chat events, a node id for timeouts, empty for app events.
	void hook(const QString &event, const QString &target = QString());
	void hookChat(const QString &event, not_null<History*> history);

	[[nodiscard]] QString chatIdFor(not_null<History*> history) const;

private:
	struct ChatState {
		not_null<History*> history;
		MsgId nextId = 1;
	};
	struct Pending {
		int flow = 0;
		QString chapter;
		QString node;
		std::vector<Choice> choices;
		bool offered = false;
		crl::time deadline = 0;
	};
	struct Flow {
		int id = 0;
		QString chapter;
		QString node;
		QString waitHook;
		bool blocked = false;
		std::unique_ptr<base::Timer> timer;
	};

	void seed();
	void setupHooks();
	void restoreDelivered();

	[[nodiscard]] Chapter *chapter(const QString &id);
	[[nodiscard]] ChatState *chatState(const QString &id);
	[[nodiscard]] PeerId characterPeerId(const QString &id) const;

	[[nodiscard]] Flow *flowById(int id);
	int pushFlow(const PortTarget &port);
	void enterPort(const PortTarget &port, int reuseFlow);
	void scheduleFlow(int id, crl::time delay);
	void runFlow(int id);
	void killFlow(int id);
	void follow(int flow, const Target &target);
	[[nodiscard]] Target resolveNext(const Node &node) const;

	void execute(int flow, const Node &node);
	void deliver(
		const Node &node,
		const QString &from,
		const QString &text,
		bool service);
	void injectDelivered(const Delivered &delivered, NewMessageType type);
	void showTyping(const QString &chatId, const QString &from);

	void offer(int flow, const Node &node);
	void offerNow(const QString &chatId);
	void checkTimeouts();
	void applySet(const std::vector<Assignment> &set, const QString &where);

	[[nodiscard]] TimeId storyTime() const;

	void loadSave();
	void saveNow();

	const not_null<Main::Session*> _session;

	Pack _pack;
	QString _error;
	base::flat_map<QString, std::shared_ptr<Chapter>> _chapters;

	State _state;
	base::flat_map<QString, ChatState> _chats;
	base::flat_map<QString, PeerId> _characters;
	base::flat_map<QString, Pending> _pending;
	base::flat_set<QString> _usedChoices;

	std::vector<std::unique_ptr<Flow>> _flows;
	int _flowAutoId = 0;

	std::vector<Delivered> _delivered;
	TimeId _clockStart = 0;
	crl::time _startedAt = 0;

	QString _openChat;
	base::flat_map<QString, MsgId> _readTill;
	base::flat_map<QString, bool> _muted;
	base::flat_map<QString, bool> _archived;

	base::Timer _timeouts;
	rpl::event_stream<> _changes;
	rpl::lifetime _lifetime;
	bool _restoring = false;
	bool _loaded = false;

};

} // namespace Story

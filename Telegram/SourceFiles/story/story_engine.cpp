/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "story/story_engine.h"

#include "base/crc32hash.h"
#include "base/unixtime.h"
#include "core/application.h"
#include "data/data_changes.h"
#include "data/data_chat.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_send_action.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "data/notify/data_notify_settings.h"
#include "dialogs/dialogs_main_list.h"
#include "history/history.h"
#include "history/history_item.h"
#include "logs.h"
#include "main/main_session.h"
#include "story/story_mode.h"
#include "story/story_verify.h"
#include "window/notifications_manager.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

namespace Story {
namespace {

constexpr auto kFakeIdShift = (0xFEULL << 32);
constexpr auto kSelfBareId = kFakeIdShift + 1;
constexpr auto kTimeoutCheck = crl::time(500);
constexpr auto kTypingPerChar = crl::time(35);
constexpr auto kTypingMax = crl::time(4000);

[[nodiscard]] BareId FakeBareId(const QString &key) {
	const auto base = key.isEmpty()
		? 777
		: base::crc32(key.constData(), key.size() * sizeof(QChar));
	return kFakeIdShift + 2 + std::abs(base);
}

} // namespace

MTPUser SelfUser() {
	using Flag = MTPDuser::Flag;
	return MTP_user(
		MTP_flags(Flag::f_self | Flag::f_first_name),
		MTP_long(kSelfBareId),
		MTP_long(0), // access_hash
		MTP_string(u"You"_q),
		MTPstring(), // last_name
		MTPstring(), // username
		MTPstring(), // phone
		MTPUserProfilePhoto(),
		MTPUserStatus(),
		MTP_int(0), // bot_info_version
		MTPVector<MTPRestrictionReason>(),
		MTPstring(), // bot_inline_placeholder
		MTPstring(), // lang_code
		MTPEmojiStatus(),
		MTPVector<MTPUsername>(),
		MTPRecentStory(),
		MTPPeerColor(), // color
		MTPPeerColor(), // profile_color
		MTPint(), // bot_active_users
		MTPlong(), // bot_verification_icon
		MTPlong(), // send_paid_messages_stars
		MTPlong()); // linked_community_id
}

Engine::Engine(not_null<Main::Session*> session)
: _session(session)
, _timeouts([=] { checkTimeouts(); }) {
}

Engine::~Engine() = default;

bool Engine::loaded() const {
	return _loaded;
}

const QString &Engine::error() const {
	return _error;
}

rpl::producer<> Engine::changes() const {
	return _changes.events();
}

void Engine::start() {
	_pack = LoadPack(ScriptPath(), _error);
	if (!_error.isEmpty() || !_pack) {
		if (_error.isEmpty()) {
			_error = u"the pack declares no chapters"_q;
		}
		LOG(("Story Error: %1").arg(_error));
		return;
	}

	auto verified = VerifyPack(_pack);
	for (const auto &problem : verified.problems) {
		LOG(("Story %1 %2: %3").arg(
			problem.warning ? u"Warning"_q : u"Error"_q,
			problem.code,
			problem.text));
	}
	if (verified.failed()) {
		_error = u"the pack has %1 error(s), see the log"_q.arg(
			verified.errors());
		return;
	}

	_loaded = true;
	_state.reset(_pack.state);
	_startedAt = crl::now();
	_clockStart = _pack.clock.start.isEmpty()
		? base::unixtime::now()
		: TimeId(QDateTime::fromString(
			_pack.clock.start,
			Qt::ISODate).toSecsSinceEpoch());
	if (!_clockStart) {
		_clockStart = base::unixtime::now();
	}

	seed();
	loadSave();

	if (_delivered.empty() && _flows.empty()) {
		for (const auto &port : _pack.startFlows) {
			enterPort(port, 0);
		}
	} else {
		restoreDelivered();
		for (auto &flow : _flows) {
			if (!flow->blocked) {
				scheduleFlow(flow->id, 1);
			}
		}
	}
	_timeouts.callEach(kTimeoutCheck);
	saveNow();
}

void Engine::restart() {
	_timeouts.cancel();
	_flows.clear();
	_pending.clear();
	_usedChoices.clear();
	_delivered.clear();
	_state.reset(_pack.state);
	for (auto &[id, state] : _chats) {
		state.history->clear(History::ClearType::ClearHistory);
		state.nextId = 1;
	}
	_changes.fire({});
	for (const auto &port : _pack.startFlows) {
		enterPort(port, 0);
	}
	_timeouts.callEach(kTimeoutCheck);
	saveNow();
}

void Engine::seed() {
	const auto owner = &_session->data();

	// Default notify settings normally arrive from the server, and
	// NotifySettings::isMuted() answers "muted" until they do. This has to
	// happen before the histories exist, because each one takes its muted
	// flag when it is created: otherwise every chat draws a grey unread
	// badge, notifies nothing, and starts the mute hook already muted.
	auto &notify = owner->notifySettings();
	for (const auto type : {
		Data::DefaultNotify::User,
		Data::DefaultNotify::Group,
		Data::DefaultNotify::Broadcast,
	}) {
		if (notify.isMuted(type)) {
			notify.defaultUpdate(type, Data::MuteValue{ .unmute = true });
		}
	}

	for (const auto &character : _pack.characters) {
		if (character.id == _pack.playerId) {
			continue;
		}
		const auto peerId = peerFromUser(UserId(FakeBareId(character.id)));
		owner->processUser(MTP_user(
			MTP_flags(MTPDuser::Flag::f_first_name),
			peerToBareMTPInt(peerId),
			MTP_long(0), // access_hash
			MTP_string(character.name),
			MTPstring(), // last_name
			MTPstring(), // username
			MTPstring(), // phone
			MTPUserProfilePhoto(),
			MTPUserStatus(),
			MTP_int(0), // bot_info_version
			MTPVector<MTPRestrictionReason>(),
			MTPstring(), // bot_inline_placeholder
			MTPstring(), // lang_code
			MTPEmojiStatus(),
			MTPVector<MTPUsername>(),
			MTPRecentStory(),
			MTPPeerColor(), // color
			MTPPeerColor(), // profile_color
			MTPint(), // bot_active_users
			MTPlong(), // bot_verification_icon
			MTPlong(), // send_paid_messages_stars
			MTPlong())); // linked_community_id
		_characters.emplace(character.id, peerId);
	}
	for (const auto &chat : _pack.chats) {
		const auto peerId = chat.group()
			? peerFromChat(ChatId(FakeBareId(chat.id)))
			: characterPeerId(chat.with);
		if (!peerId) {
			continue;
		} else if (chat.group()) {
			owner->processChat(MTP_chat(
				MTP_flags(MTPDchat::Flags()),
				peerToBareMTPInt(peerId),
				MTP_string(chat.title),
				MTP_chatPhotoEmpty(),
				MTP_int(int(chat.members.size()) + 1),
				MTP_int(storyTime()),
				MTP_int(1), // version
				MTPInputChannel(), // migrated_to
				MTPChatAdminRights(),
				MTPChatBannedRights()));
		}
		const auto history = owner->history(peerId);

		// Without a known folder History::newItemAdded would ask the server
		// for a dialog entry on the first injected message.
		history->clearFolder();

		// A story history is complete by construction, so the message list
		// must never ask a server for anything older than the first node.
		history->markLoadedAtTop();

		// History::newItemAdded only counts an unread message when the
		// count is already known; otherwise it asks the server for a dialog
		// entry that will never arrive, and no badge ever appears.
		history->setUnreadCount(0);

		// Per peer settings win over the defaults, which keep reverting to
		// "unknown" here because the request that would confirm them has no
		// server to answer it, and unknown reads as muted.
		notify.update(history->peer, Data::MuteValue{ .unmute = true });

		_chats.emplace(chat.id, ChatState{ .history = history });
	}

	// Otherwise the chat list sits on "Loading..." forever, waiting for a
	// dialogs slice that no one is going to send.
	owner->chatsList()->setLoaded();

	setupHooks();
}

void Engine::setupHooks() {
	// The engine reports; the pack decides whether it matters. Muting and
	// archiving are ordinary messenger verbs here, so they are watched
	// rather than wired into the menus that trigger them.
	for (const auto &[chatId, state] : _chats) {
		_muted[chatId] = _session->data().notifySettings().isMuted(
			state.history->peer);
		_archived[chatId] = (state.history->folder() != nullptr);
	}

	_session->changes().peerUpdates(
		Data::PeerUpdate::Flag::Notifications
	) | rpl::on_next([=](const Data::PeerUpdate &update) {
		for (const auto &[chatId, state] : _chats) {
			if (state.history->peer != update.peer) {
				continue;
			}
			const auto muted = _session->data().notifySettings().isMuted(
				update.peer);
			const auto i = _muted.find(chatId);
			if (i != _muted.end() && i->second == muted) {
				return;
			}
			_muted[chatId] = muted;
			hook(muted ? u"mute"_q : u"unmute"_q, chatId);
			return;
		}
	}, _lifetime);

	_session->changes().historyUpdates(
		Data::HistoryUpdate::Flag::Folder
	) | rpl::on_next([=](const Data::HistoryUpdate &update) {
		const auto chatId = chatIdFor(update.history);
		if (chatId.isEmpty()) {
			return;
		}
		const auto archived = (update.history->folder() != nullptr);
		const auto i = _archived.find(chatId);
		if (i != _archived.end() && i->second == archived) {
			return;
		}
		_archived[chatId] = archived;
		hook(archived ? u"archive"_q : u"unarchive"_q, chatId);
	}, _lifetime);
}

Chapter *Engine::chapter(const QString &id) {
	const auto i = _chapters.find(id);
	if (i != _chapters.end()) {
		return i->second.get();
	}
	auto error = QString();
	auto loaded = LoadChapter(_pack, id, error);
	if (!loaded) {
		LOG(("Story Error: %1").arg(error));
		return nullptr;
	}
	const auto raw = loaded.get();
	_chapters.emplace(id, std::move(loaded));
	return raw;
}

Engine::ChatState *Engine::chatState(const QString &id) {
	const auto i = _chats.find(id);
	return (i != _chats.end()) ? &i->second : nullptr;
}

PeerId Engine::characterPeerId(const QString &id) const {
	const auto i = _characters.find(id);
	return (i != _characters.end()) ? i->second : PeerId();
}

QString Engine::chatIdFor(not_null<History*> history) const {
	for (const auto &[id, state] : _chats) {
		if (state.history == history) {
			return id;
		}
	}
	return QString();
}

Engine::Flow *Engine::flowById(int id) {
	const auto i = ranges::find(_flows, id, [](const auto &flow) {
		return flow->id;
	});
	return (i != end(_flows)) ? i->get() : nullptr;
}

int Engine::pushFlow(const PortTarget &port) {
	const auto loaded = chapter(port.chapter);
	if (!loaded) {
		return 0;
	}
	const auto node = loaded->enterNode(port.enter);
	if (node.isEmpty()) {
		LOG(("Story Error: chapter \"%1\" has no enter port \"%2\".").arg(
			port.chapter,
			port.enter));
		return 0;
	}
	auto flow = std::make_unique<Flow>();
	flow->id = ++_flowAutoId;
	flow->chapter = port.chapter;
	flow->node = node;
	const auto id = flow->id;
	flow->timer = std::make_unique<base::Timer>([=] { runFlow(id); });
	_flows.push_back(std::move(flow));
	return id;
}

void Engine::enterPort(const PortTarget &port, int reuseFlow) {
	if (reuseFlow) {
		killFlow(reuseFlow);
	}
	if (const auto id = pushFlow(port)) {
		scheduleFlow(id, 1);
	}
}

void Engine::scheduleFlow(int id, crl::time delay) {
	if (const auto flow = flowById(id)) {
		flow->blocked = false;
		flow->timer->callOnce(std::max(delay, crl::time(1)));
	}
}

void Engine::killFlow(int id) {
	const auto i = ranges::find(_flows, id, [](const auto &flow) {
		return flow->id;
	});
	if (i != end(_flows)) {
		_flows.erase(i);
	}
	for (auto j = _pending.begin(); j != _pending.end();) {
		if (j->second.flow == id) {
			j = _pending.erase(j);
		} else {
			++j;
		}
	}
}

void Engine::runFlow(int id) {
	const auto flow = flowById(id);
	if (!flow) {
		return;
	}
	const auto loaded = chapter(flow->chapter);
	if (!loaded) {
		killFlow(id);
		return;
	}
	const auto node = loaded->node(flow->node);
	if (!node) {
		LOG(("Story Error: chapter \"%1\" has no node \"%2\".").arg(
			flow->chapter,
			flow->node));
		killFlow(id);
		return;
	}
	execute(id, *node);
}

Target Engine::resolveNext(const Node &node) const {
	for (const auto &branch : node.next.branches) {
		if (branch.condition.empty() || branch.condition.evaluate(_state)) {
			return branch.target;
		}
	}
	return Target();
}

void Engine::follow(int id, const Target &target) {
	const auto flow = flowById(id);
	if (!flow) {
		return;
	}
	switch (target.kind) {
	case Target::Kind::None:
		killFlow(id);
		break;
	case Target::Kind::Node: {
		flow->node = target.id;
		const auto loaded = chapter(flow->chapter);
		const auto node = loaded ? loaded->node(target.id) : nullptr;
		scheduleFlow(id, node ? node->delay : 1);
		if (node && node->kind == NodeKind::Say && !node->from.isEmpty()) {
			const auto typing = (node->typing >= 0)
				? node->typing
				: std::min(
					crl::time(node->text.size()) * kTypingPerChar,
					kTypingMax);
			if (typing > 0) {
				showTyping(node->chat, node->from);
			}
		}
	} break;
	case Target::Kind::Exit: {
		const auto loaded = chapter(flow->chapter);
		const auto port = loaded ? loaded->exit(target.id) : nullptr;
		if (!port) {
			LOG(("Story Error: chapter \"%1\" has no exit \"%2\".").arg(
				flow->chapter,
				target.id));
			killFlow(id);
			break;
		}
		const auto destination = *port;
		enterPort(destination, id);
	} break;
	case Target::Kind::Fork: {
		auto ports = std::vector<PortTarget>();
		auto nodes = std::vector<QString>();
		for (const auto &one : target.fork) {
			if (one.kind == Target::Kind::Exit) {
				const auto loaded = chapter(flow->chapter);
				if (const auto port = loaded ? loaded->exit(one.id) : nullptr) {
					ports.push_back(*port);
				}
			} else if (one.kind == Target::Kind::Node) {
				nodes.push_back(one.id);
			}
		}
		const auto chapterId = flow->chapter;
		killFlow(id);
		for (const auto &node : nodes) {
			auto flow = std::make_unique<Flow>();
			flow->id = ++_flowAutoId;
			flow->chapter = chapterId;
			flow->node = node;
			const auto forked = flow->id;
			flow->timer = std::make_unique<base::Timer>([=] {
				runFlow(forked);
			});
			_flows.push_back(std::move(flow));
			const auto loaded = chapter(chapterId);
			const auto resolved = loaded ? loaded->node(node) : nullptr;
			scheduleFlow(forked, resolved ? resolved->delay : 1);
		}
		for (const auto &port : ports) {
			enterPort(port, 0);
		}
	} break;
	}
	saveNow();
}

void Engine::applySet(
		const std::vector<Assignment> &set,
		const QString &where) {
	for (const auto &assignment : set) {
		auto error = QString();
		if (!_state.apply(_pack.state, assignment, error)) {
			LOG(("Story Error: %1: %2").arg(where, error));
		}
	}
}

void Engine::execute(int id, const Node &node) {
	if (!node.condition.empty() && !node.condition.evaluate(_state)) {
		follow(id, node.elseTarget ? node.elseTarget : resolveNext(node));
		return;
	}
	applySet(node.set, u"node \"%1\""_q.arg(node.id));

	switch (node.kind) {
	case NodeKind::Say:
	case NodeKind::Notify: {
		const auto outgoing = node.from.isEmpty()
			|| (node.from == _pack.playerId);
		if (!node.text.isEmpty()) {
			deliver(node, node.from, node.text, false);
		}
		follow(id, resolveNext(node));
	} break;

	case NodeKind::Choose:
		offer(id, node);
		break;

	case NodeKind::Typing: {
		showTyping(node.chat, node.from);
		const auto flow = flowById(id);
		const auto target = resolveNext(node);
		if (target.kind == Target::Kind::Node && flow) {
			flow->node = target.id;
			scheduleFlow(id, std::max(node.typingMs, crl::time(1)));
		} else {
			follow(id, target);
		}
	} break;

	case NodeKind::Wait: {
		const auto flow = flowById(id);
		if (!flow) {
			return;
		} else if (!node.waitHook.isEmpty()) {
			flow->blocked = true;
			flow->waitHook = node.waitHook;
			flow->node = node.id;
			saveNow();
			return;
		}
		const auto target = resolveNext(node);
		if (target.kind == Target::Kind::Node) {
			flow->node = target.id;
			scheduleFlow(id, std::max(node.waitMs, crl::time(1)));
		} else {
			follow(id, target);
		}
	} break;

	case NodeKind::Set:
	case NodeKind::Goto:
		follow(id, resolveNext(node));
		break;

	case NodeKind::Fork: {
		const auto target = resolveNext(node);
		follow(id, target);
	} break;

	case NodeKind::Stop:
		killFlow(id);
		saveNow();
		break;

	case NodeKind::Sys: {
		const auto who = _pack.character(node.who);
		const auto name = who ? who->name : node.who;
		auto text = node.text;
		if (text.isEmpty()) {
			if (node.sys == u"add"_q) {
				text = u"%1 joined the chat"_q.arg(name);
			} else if (node.sys == u"remove"_q) {
				text = u"%1 was removed"_q.arg(name);
			} else if (node.sys == u"leave"_q) {
				text = u"%1 left the chat"_q.arg(name);
			} else if (node.sys == u"title"_q) {
				text = u"Chat renamed"_q;
			}
		}
		if (!text.isEmpty()) {
			deliver(node, QString(), text, true);
		}
		follow(id, resolveNext(node));
	} break;

	case NodeKind::Presence: {
		// Presence is theatre: the frame has no server to contradict it.
		follow(id, resolveNext(node));
	} break;

	case NodeKind::Call: {
		// A call the player cannot pick up yet counts as missed.
		follow(id, node.onMiss ? node.onMiss : resolveNext(node));
	} break;

	case NodeKind::History: {
		const auto loaded = chapter(flowById(id) ? flowById(id)->chapter : QString());
		if (loaded) {
			for (const auto &one : node.historyNodes) {
				if (const auto old = loaded->node(one)) {
					if (!old->text.isEmpty()) {
						deliver(*old, old->from, old->text, false);
					}
				}
			}
		}
		follow(id, resolveNext(node));
	} break;
	}
}

TimeId Engine::storyTime() const {
	if (_pack.clock.mode == u"instant"_q || !_startedAt) {
		return _clockStart ? _clockStart : base::unixtime::now();
	}
	const auto elapsed = TimeId((crl::now() - _startedAt) / 1000);
	return _clockStart + elapsed;
}

void Engine::deliver(
		const Node &node,
		const QString &from,
		const QString &text,
		bool service) {
	const auto state = chatState(node.chat);
	if (!state) {
		LOG(("Story Error: node \"%1\" belongs to unknown chat \"%2\".").arg(
			node.id,
			node.chat));
		return;
	}
	const auto outgoing = !service
		&& (from.isEmpty() || from == _pack.playerId);
	auto delivered = Delivered{
		.chat = node.chat,
		.from = outgoing ? QString() : from,
		.text = text,
		.id = state->nextId++,
		.date = storyTime(),
		.out = outgoing,
		.service = service,
	};
	injectDelivered(delivered, NewMessageType::Unread);
	_delivered.push_back(std::move(delivered));
	saveNow();
}

void Engine::injectDelivered(
		const Delivered &delivered,
		NewMessageType type) {
	const auto state = chatState(delivered.chat);
	if (!state) {
		return;
	}
	const auto history = state->history;
	const auto from = delivered.out
		? _session->userPeerId()
		: characterPeerId(delivered.from);
	if (!from) {
		return;
	}
	using Flag = MTPDmessage::Flag;
	auto flags = MTPDmessage::Flags(Flag::f_from_id);
	if (delivered.out) {
		flags |= Flag::f_out;
	}
	history->addNewMessage(
		delivered.id,
		MTP_message(
			MTP_flags(flags),
			MTP_int(0), // id, replaced by the MsgId argument
			peerToMTP(from),
			MTPint(), // from_boosts_applied
			MTPstring(), // from_rank
			peerToMTP(history->peer->id),
			MTPPeer(), // saved_peer_id
			MTPMessageFwdHeader(),
			MTPlong(), // via_bot_id
			MTPlong(), // via_business_bot_id
			MTPPeer(), // guestchat_via_from
			MTPMessageReplyHeader(),
			MTP_int(delivered.date),
			MTP_string(delivered.text),
			MTPMessageMedia(),
			MTPReplyMarkup(),
			MTPVector<MTPMessageEntity>(),
			MTPint(), // views
			MTPint(), // forwards
			MTPMessageReplies(),
			MTPint(), // edit_date
			MTPstring(), // post_author
			MTPlong(), // grouped_id
			MTPMessageReactions(),
			MTPVector<MTPRestrictionReason>(),
			MTPint(), // ttl_period
			MTPint(), // quick_reply_shortcut_id
			MTPlong(), // effect
			MTPFactCheck(),
			MTPint(), // report_delivery_until_date
			MTPlong(), // paid_message_stars
			MTPSuggestedPost(),
			MTPint(), // schedule_repeat_period
			MTPstring(), // summary_from_language
			MTPRichMessage()),
		MessageFlags(),
		type);
}

void Engine::restoreDelivered() {
	// STORY_PACK.md section 6: history is stored as delivered payloads, so
	// a resumed run never runs an old node again. The histories are marked
	// read up to the last restored id first, so nothing notifies and no
	// unread counter inflates.
	_restoring = true;
	auto last = base::flat_map<QString, MsgId>();
	for (const auto &delivered : _delivered) {
		auto &value = last[delivered.chat];
		value = std::max(value, delivered.id);
	}
	for (const auto &[chatId, id] : last) {
		if (const auto state = chatState(chatId)) {
			state->nextId = MsgId(id.bare + 1);

			// Read till what the player had actually read, so a message
			// that arrived while they were elsewhere is still unread after
			// a restart. History::setInboxReadTill only ever moves forward.
			const auto i = _readTill.find(chatId);
			if (i != _readTill.end() && i->second) {
				state->history->setInboxReadTill(i->second);
			}
		}
	}
	for (const auto &delivered : _delivered) {
		injectDelivered(delivered, NewMessageType::Unread);
	}

	// The unread counters are right by now, because each restored message
	// went through newItemAdded. The notifications it scheduled are not
	// wanted: none of this just happened.
	for (const auto &[chatId, id] : last) {
		if (const auto state = chatState(chatId)) {
			Core::App().notifications().clearFromHistory(state->history);
		}
	}
	_restoring = false;
}

void Engine::showTyping(const QString &chatId, const QString &from) {
	if (from.isEmpty() || from == _pack.playerId) {
		return;
	}
	const auto state = chatState(chatId);
	if (!state) {
		return;
	}
	const auto peerId = characterPeerId(from);
	const auto peer = peerId ? _session->data().peer(peerId).get() : nullptr;
	const auto user = peer ? peer->asUser() : nullptr;
	if (!user) {
		return;
	}
	_session->data().sendActionManager().registerFor(
		state->history,
		MsgId(0),
		user,
		MTP_sendMessageTypingAction(),
		base::unixtime::now());
}

void Engine::offer(int id, const Node &node) {
	const auto flow = flowById(id);
	if (!flow) {
		return;
	}
	auto choices = std::vector<Choice>();
	for (const auto &choice : node.choices) {
		if (choice.once
			&& !choice.id.isEmpty()
			&& _usedChoices.contains(choice.id)) {
			continue;
		} else if (!choice.condition.empty()
			&& !choice.condition.evaluate(_state)) {
			continue;
		}
		choices.push_back(choice);
	}
	if (choices.empty()) {
		follow(id, resolveNext(node));
		return;
	}
	flow->blocked = true;
	flow->node = node.id;

	// "on_open" means the player has to come to the chat to see the chips.
	// A chat they are already looking at counts as opened, otherwise a
	// second choose in the same conversation would never be offered.
	const auto onOpen = ((node.offer == Offer::OnOpen)
		|| (node.offer == Offer::Default))
		&& (_openChat != node.chat);
	auto pending = Pending{
		.flow = id,
		.chapter = flow->chapter,
		.node = node.id,
		.choices = std::move(choices),
		.offered = !onOpen,
	};
	if (node.timeoutDeclared && node.timeout > 0) {
		pending.deadline = crl::now() + node.timeout;
	}
	_pending[node.chat] = std::move(pending);
	_changes.fire({});
	saveNow();
}

void Engine::offerNow(const QString &chatId) {
	const auto i = _pending.find(chatId);
	if (i == _pending.end() || i->second.offered) {
		return;
	}
	i->second.offered = true;
	_changes.fire({});
}

std::vector<Choice> Engine::choicesFor(not_null<History*> history) const {
	for (const auto &[chatId, state] : _chats) {
		if (state.history != history) {
			continue;
		}
		const auto i = _pending.find(chatId);
		if (i == _pending.end() || !i->second.offered) {
			return {};
		}
		return i->second.choices;
	}
	return {};
}

void Engine::choose(not_null<History*> history, int index) {
	const auto chatId = chatIdFor(history);
	if (chatId.isEmpty()) {
		return;
	}
	const auto i = _pending.find(chatId);
	if (i == _pending.end()) {
		return;
	}
	const auto pending = i->second;
	if (index < 0 || index >= int(pending.choices.size())) {
		return;
	}
	const auto choice = pending.choices[index];
	_pending.erase(i);

	if (!choice.id.isEmpty()) {
		_usedChoices.emplace(choice.id);
	}
	applySet(choice.set, u"choice in node \"%1\""_q.arg(pending.node));

	if (choice.send) {
		const auto loaded = chapter(pending.chapter);
		const auto node = loaded ? loaded->node(pending.node) : nullptr;
		if (node) {
			deliver(*node, QString(), choice.text, false);
		}
	}
	_changes.fire({});
	follow(pending.flow, choice.goTo);
}

void Engine::checkTimeouts() {
	if (_pending.empty()) {
		return;
	}
	const auto now = crl::now();
	auto fired = std::vector<QString>();
	for (const auto &[chatId, pending] : _pending) {
		if (pending.deadline && now >= pending.deadline) {
			fired.push_back(chatId);
		}
	}
	for (const auto &chatId : fired) {
		const auto i = _pending.find(chatId);
		if (i == _pending.end()) {
			continue;
		}
		const auto pending = i->second;
		_pending.erase(i);
		_changes.fire({});

		const auto loaded = chapter(pending.chapter);
		const auto node = loaded ? loaded->node(pending.node) : nullptr;
		hook(u"timeout"_q, pending.node);
		if (node && node->onTimeout) {
			follow(pending.flow, node->onTimeout);
		} else {
			killFlow(pending.flow);
		}
	}
}

void Engine::hookChat(const QString &event, not_null<History*> history) {
	const auto chatId = chatIdFor(history);
	if (!chatId.isEmpty()) {
		hook(event, chatId);
	}
}

void Engine::hook(const QString &event, const QString &target) {
	if (!_loaded) {
		return;
	}
	if (event == u"open"_q && !target.isEmpty()) {
		_openChat = target;
		offerNow(target);
	}
	for (auto &flow : _flows) {
		if (flow->blocked
			&& !flow->waitHook.isEmpty()
			&& (flow->waitHook == event
				|| flow->waitHook == event + ':' + target)) {
			const auto id = flow->id;
			flow->waitHook = QString();
			const auto loaded = chapter(flow->chapter);
			const auto node = loaded ? loaded->node(flow->node) : nullptr;
			const auto next = node ? resolveNext(*node) : Target();
			follow(id, next);
			break;
		}
	}
	const auto key = target.isEmpty() ? event : (event + ':' + target);
	const auto i = _pack.hooks.find(key);
	if (i == _pack.hooks.end()) {
		return;
	}
	enterPort(i->second, 0);
}

void Engine::loadSave() {
	auto file = QFile(ProgressPath());
	if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto root = QJsonDocument::fromJson(file.readAll()).object();
	if (root.value(u"pack"_q).toString() != _pack.id) {
		return;
	}
	auto error = QString();
	if (!_state.load(_pack.state, root.value(u"vars"_q).toObject(), error)) {
		LOG(("Story Error: %1").arg(error));
		_state.reset(_pack.state);
		return;
	}
	for (const auto &entry : root.value(u"history"_q).toArray()) {
		const auto object = entry.toObject();
		_delivered.push_back({
			.chat = object.value(u"chat"_q).toString(),
			.from = object.value(u"from"_q).toString(),
			.text = object.value(u"text"_q).toString(),
			.id = MsgId(int64(object.value(u"id"_q).toDouble())),
			.date = TimeId(object.value(u"date"_q).toDouble()),
			.out = object.value(u"out"_q).toBool(false),
			.service = object.value(u"service"_q).toBool(false),
		});
	}
	for (const auto &entry : root.value(u"used"_q).toArray()) {
		_usedChoices.emplace(entry.toString());
	}
	const auto chats = root.value(u"chats"_q).toObject();
	for (auto i = chats.begin(); i != chats.end(); ++i) {
		const auto till = i.value().toObject().value(u"read_till"_q);
		_readTill[i.key()] = MsgId(int64(till.toDouble()));
	}
	for (const auto &entry : root.value(u"flows"_q).toArray()) {
		const auto object = entry.toObject();
		const auto chapterId = object.value(u"chapter"_q).toString();
		const auto nodeId = object.value(u"node"_q).toString();
		const auto loaded = chapter(chapterId);
		if (!loaded || !loaded->node(nodeId)) {
			continue;
		}
		auto flow = std::make_unique<Flow>();
		flow->id = ++_flowAutoId;
		flow->chapter = chapterId;
		flow->node = nodeId;
		flow->waitHook = object.value(u"hook"_q).toString();
		flow->blocked = object.value(u"blocked"_q).toBool(false);
		const auto id = flow->id;
		flow->timer = std::make_unique<base::Timer>([=] { runFlow(id); });
		_flows.push_back(std::move(flow));
	}
}

void Engine::saveNow() {
	if (_restoring || !_loaded) {
		return;
	}
	const auto path = ProgressPath();
	QDir().mkpath(QFileInfo(path).absolutePath());

	auto history = QJsonArray();
	for (const auto &delivered : _delivered) {
		auto object = QJsonObject();
		object.insert(u"chat"_q, delivered.chat);
		if (!delivered.from.isEmpty()) {
			object.insert(u"from"_q, delivered.from);
		}
		object.insert(u"text"_q, delivered.text);
		object.insert(u"id"_q, double(delivered.id.bare));
		object.insert(u"date"_q, double(delivered.date));
		if (delivered.out) {
			object.insert(u"out"_q, true);
		}
		if (delivered.service) {
			object.insert(u"service"_q, true);
		}
		history.append(object);
	}
	auto flows = QJsonArray();
	for (const auto &flow : _flows) {
		auto object = QJsonObject();
		object.insert(u"chapter"_q, flow->chapter);
		object.insert(u"node"_q, flow->node);
		if (flow->blocked) {
			object.insert(u"blocked"_q, true);
		}
		if (!flow->waitHook.isEmpty()) {
			object.insert(u"hook"_q, flow->waitHook);
		}
		flows.append(object);
	}
	auto used = QJsonArray();
	for (const auto &id : _usedChoices) {
		used.append(id);
	}

	auto chats = QJsonObject();
	for (const auto &[chatId, state] : _chats) {
		const auto till = state.history->inboxReadTillId();
		if (!till) {
			continue;
		}
		auto object = QJsonObject();
		object.insert(u"read_till"_q, double(till.bare));
		chats.insert(chatId, object);
	}

	auto root = QJsonObject();
	root.insert(u"chats"_q, chats);
	root.insert(u"pack"_q, _pack.id);
	root.insert(u"schema"_q, _pack.schema);
	root.insert(u"vars"_q, _state.save());
	root.insert(u"history"_q, history);
	root.insert(u"flows"_q, flows);
	root.insert(u"used"_q, used);

	auto file = QFile(path);
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
	} else {
		LOG(("Story Error: Could not write %1.").arg(path));
	}
}

} // namespace Story

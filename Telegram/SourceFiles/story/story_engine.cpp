/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "story/story_engine.h"

#include "base/crc32hash.h"
#include "base/unixtime.h"
#include "data/data_chat.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_send_action.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_main_list.h"
#include "history/history.h"
#include "history/history_item.h"
#include "logs.h"
#include "main/main_session.h"
#include "story/story_mode.h"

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
, _timer([=] { play(base::take(_pending)); }) {
}

Engine::~Engine() = default;

bool Engine::loaded() const {
	return _script ? true : false;
}

const QString &Engine::error() const {
	return _error;
}

History *Engine::waiting() const {
	return _waiting;
}

const std::vector<Choice> &Engine::choices() const {
	return _choices;
}

rpl::producer<> Engine::changes() const {
	return _changes.events();
}

void Engine::start() {
	_script = Load(ScriptPath(), _error);
	if (!_script) {
		LOG(("Story Error: %1").arg(_error));
		return;
	}
	seed();
	loadProgress();
	if (_progress.empty()) {
		play(_script.start);
	} else {
		replay();
	}
}

void Engine::restart() {
	_timer.cancel();
	_pending = QString();
	_progress.clear();
	_waitingNode = QString();
	_waiting = nullptr;
	_choices.clear();
	for (auto &[id, state] : _chats) {
		state.history->clear(History::ClearType::ClearHistory);
		state.nextId = 1;
	}
	saveProgress();
	_changes.fire({});
	if (_script) {
		play(_script.start);
	}
}

void Engine::seed() {
	const auto owner = &_session->data();
	for (const auto &character : _script.characters) {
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
	for (const auto &chat : _script.chats) {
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
				MTP_int(base::unixtime::now()),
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

		_chats.emplace(chat.id, ChatState{ .history = history });
	}

	// Otherwise the chat list sits on "Loading..." forever, waiting for a
	// dialogs slice that no one is going to send.
	owner->chatsList()->setLoaded();
}

Engine::ChatState *Engine::chatState(const QString &id) {
	const auto i = _chats.find(id);
	return (i != _chats.end()) ? &i->second : nullptr;
}

PeerId Engine::characterPeerId(const QString &id) const {
	const auto i = _characters.find(id);
	return (i != _characters.end()) ? i->second : PeerId();
}

void Engine::play(const QString &nodeId) {
	const auto node = _script.node(nodeId);
	if (!node) {
		finish();
		return;
	}
	_progress.push_back({ .node = nodeId });
	if (!node->text.isEmpty()) {
		injectText(*node, NewMessageType::Unread);
	}
	if (node->waitsForChoice()) {
		wait(*node);
	} else if (!node->next.isEmpty()) {
		continueTo(node->next);
	} else {
		finish();
	}
	saveProgress();
}

void Engine::replay() {
	// A resumed run must add its messages through the same path a live one
	// uses, because only NewMessageType::Unread reaches newItemAdded, and
	// only that indexes the item for the chat section's message list.
	// NewMessageType::Last would instead mark the history as not loaded at
	// the bottom and leave every message after the first out of the view.
	// So the histories are marked read up to the last id the replay is about
	// to produce: an item at or below that id shows no notification and
	// bumps no unread counter.
	auto counts = base::flat_map<QString, int>();
	for (const auto &step : _progress) {
		const auto node = _script.node(step.node);
		if (!node) {
			continue;
		}
		if (!node->text.isEmpty()) {
			++counts[node->chat];
		}
		if (step.choice >= 0 && step.choice < int(node->choices.size())) {
			++counts[node->chat];
		}
	}
	for (const auto &[chatId, count] : counts) {
		if (const auto state = chatState(chatId)) {
			state->history->setInboxReadTill(MsgId(count));
		}
	}

	for (const auto &step : _progress) {
		const auto node = _script.node(step.node);
		if (!node) {
			continue;
		} else if (!node->text.isEmpty()) {
			injectText(*node, NewMessageType::Unread);
		}
		const auto index = step.choice;
		if (index >= 0 && index < int(node->choices.size())) {
			injectChoice(*node, node->choices[index], NewMessageType::Unread);
		}
	}

	for (const auto &[chatId, count] : counts) {
		if (const auto state = chatState(chatId)) {
			state->history->inboxRead(MsgId(count), 0);
		}
	}
	const auto &last = _progress.back();
	const auto node = _script.node(last.node);
	if (!node) {
		finish();
	} else if (last.choice >= 0
		&& last.choice < int(node->choices.size())) {
		continueTo(node->choices[last.choice].goTo);
	} else if (node->waitsForChoice()) {
		wait(*node);
	} else if (!node->next.isEmpty()) {
		continueTo(node->next);
	} else {
		finish();
	}
}

void Engine::wait(const Node &node) {
	const auto state = chatState(node.chat);
	_waitingNode = node.id;
	_waiting = state ? state->history.get() : nullptr;
	_choices = node.choices;
	_changes.fire({});
}

void Engine::finish() {
	_waitingNode = QString();
	_waiting = nullptr;
	_choices.clear();
	_changes.fire({});
}

void Engine::continueTo(const QString &nodeId) {
	const auto node = _script.node(nodeId);
	const auto delay = node ? node->delay : crl::time(0);
	if (node) {
		showTyping(*node);
	}

	// Always through the timer: a script that chains zero delays would
	// otherwise recurse through play() once per node.
	_pending = nodeId;
	_timer.callOnce(std::max(delay, crl::time(1)));
}

void Engine::showTyping(const Node &node) {
	if (node.from.isEmpty() || node.text.isEmpty()) {
		return;
	}
	const auto state = chatState(node.chat);
	if (!state) {
		return;
	}
	const auto peerId = characterPeerId(node.from);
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

void Engine::injectText(const Node &node, NewMessageType type) {
	const auto state = chatState(node.chat);
	if (!state) {
		return;
	}
	const auto outgoing = node.from.isEmpty();
	const auto from = outgoing
		? _session->userPeerId()
		: characterPeerId(node.from);
	if (!from) {
		return;
	}
	injectMessage(state, from, outgoing, node.text, type);
}

void Engine::injectChoice(
		const Node &node,
		const Choice &choice,
		NewMessageType type) {
	const auto state = chatState(node.chat);
	if (!state) {
		return;
	}
	injectMessage(state, _session->userPeerId(), true, choice.text, type);
}

void Engine::injectMessage(
		not_null<ChatState*> state,
		PeerId from,
		bool outgoing,
		const QString &text,
		NewMessageType type) {
	using Flag = MTPDmessage::Flag;
	const auto history = state->history;
	auto flags = MTPDmessage::Flags(Flag::f_from_id);
	if (outgoing) {
		flags |= Flag::f_out;
	}
	history->addNewMessage(
		state->nextId++,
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
			MTP_int(base::unixtime::now()), // date
			MTP_string(text),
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

void Engine::choose(int index) {
	const auto node = _script.node(_waitingNode);
	if (!node
		|| !node->waitsForChoice()
		|| index < 0
		|| index >= int(node->choices.size())) {
		return;
	}
	if (!_progress.empty() && _progress.back().node == _waitingNode) {
		_progress.back().choice = index;
	}
	const auto choice = node->choices[index];
	injectChoice(*node, choice, NewMessageType::Unread);
	finish();
	saveProgress();
	continueTo(choice.goTo);
}

void Engine::loadProgress() {
	auto file = QFile(ProgressPath());
	if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto document = QJsonDocument::fromJson(file.readAll());
	for (const auto &entry : document.object().value(u"steps"_q).toArray()) {
		const auto fields = entry.toObject();
		auto step = Step{
			.node = fields.value(u"node"_q).toString(),
			.choice = fields.value(u"choice"_q).toInt(-1),
		};
		if (_script.node(step.node)) {
			_progress.push_back(std::move(step));
		} else {
			// A rewritten script invalidates the tail of a saved run.
			_progress.clear();
			return;
		}
	}
}

void Engine::saveProgress() {
	const auto path = ProgressPath();
	QDir().mkpath(QFileInfo(path).absolutePath());

	auto steps = QJsonArray();
	for (const auto &step : _progress) {
		auto fields = QJsonObject();
		fields.insert(u"node"_q, step.node);
		if (step.choice >= 0) {
			fields.insert(u"choice"_q, step.choice);
		}
		steps.append(fields);
	}
	auto root = QJsonObject();
	root.insert(u"steps"_q, steps);

	auto file = QFile(path);
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
	} else {
		LOG(("Story Error: Could not write %1.").arg(path));
	}
}

} // namespace Story

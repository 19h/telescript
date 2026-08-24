# Story frame

This checkout is being reduced from a Telegram client to the frame of a
phone-story game: the chat list, the message bubbles and the window chrome
stay, and everything that lets a player *act as a messenger user* goes away.
The player never types — they pick one of the replies the script offers.

Progress is written to `<working dir>/story/progress.json` after every beat.

## Pack format

The runtime implements `STORY_MARKUP.md` and `STORY_PACK.md`. A story is a
manifest plus chapter files:

```
story/
  pack.json            # identity, cast, chats, state schema, chapters, hooks
  chapters/open.json   # enter ports, exit ports, nodes
  chapters/audit.json
```

`Story::ScriptPath()` prefers `<working dir>/story/pack.json` and falls back
to the bundled `:/gui/story/pack.json`, so a story can be swapped without
rebuilding. A single document with `nodes` inline still loads: it becomes one
implicit chapter named `main`, with an enter port per entry of `start`.

- **Identity and state are global**, play graphs are local. Node ids are
  unique per chapter, and a jump into another chapter goes through a named
  exit port, never a raw node id.
- **`start` is a list.** Each entry is an independent flow, and that is the
  whole concurrency model: a `choose` blocks only its own flow, so two chats
  can be mid-conversation at once. `{ "fork": [...] }` starts more flows,
  `stop` ends one.
- **Node kinds**: `say`, `choose`, `typing`, `wait`, `set`, `goto`, `fork`,
  `stop`, `sys`, `presence`, `call`, `notify`, `history`.
- **Variables** are declared in the manifest `state` block with a type,
  default, optional `enum` and `min`/`max`. Nodes and choices carry `if` and
  `set`; `"+1"` and `{ "add": 1 }` adjust numbers and clamp to the range.
- **Silence is a feature**: `timeout` plus `on_timeout` on a `choose`, and
  `offer: "on_open"` to hold the chips back until the player opens that chat.
- **Hooks** map an engine event to a chapter and enter port, and fork a new
  flow when it fires: `open`, `mute`, `unmute`, `archive`, `unarchive`,
  `timeout`.

Every pack is verified when it loads. Errors refuse to play and are shown in
place of the reply picker; warnings go to the log. The codes follow
`STORY_PACK.md` section 8 — `E_NODE_REF`, `E_VAR_UNDECL`, `E_TIMEOUT`,
`E_LINK_ENTER`, `W_DEAD`, `W_CLAMP` and the rest.

## How it plays

`Story::Engine` (a `Main::Session` member, reachable as `session().story()`)
owns the script. Nothing in it talks to a server:

- `seed()` creates the peers through `Data::Session::processUser` /
  `processChat`, takes each chat's `History` and calls `clearFolder()` on it,
  so `History::newItemAdded` never asks for a dialog entry.
- Messages are built as plain `MTP_message` values and handed to
  `History::addNewMessage` with sequential ids starting at 1. They are real
  server-shaped messages, which is why the chat list previews, the unread
  counters, the date dividers and the read marks all behave normally — an
  id above `ServerMaxMsgId` would instead trip the asserts in
  `SparseIdsList::addNew` and `Histories::readInboxTill`.
- The save holds **delivered payloads**, not a trail of visited nodes, so a
  resumed run never executes an old node again. Only
  `NewMessageType::Unread` reaches `History::newItemAdded`, and only that
  indexes an item for the chat section's message list; the histories are
  marked read up to the last restored id first, so restoring notifies
  nothing and inflates no counter.

`Story::ChoiceBar` replaces the composer in `HistoryView::ChatWidget`: it owns
the bottom strip, and `ComposeControls` is constructed but permanently hidden.

## Building and running it

The `centos_env` Docker image is not needed on a distro that packages Qt 6:
`DESKTOP_APP_USE_PACKAGED` turns itself on when `../Libraries` is absent. Four
dependencies are unpackaged on Ubuntu 26.04 and are built into one prefix —
`ada`, `rnnoise`, `tde2e` (`-DTD_E2E_ONLY=ON`) and `tg_owt`
(`-DTG_OWT_USE_PIPEWIRE=OFF`, because system pipewire has moved the SPA pod
API since that commit). `qt6-image-formats-plugins` is not optional: without
the WebP plugin the emoji sprite sheets fail to load and the app aborts on
`Expects(index < _sprites.size())` before the first window.

Configure with the compilers named explicitly — a clang on `PATH` newer than
the project will reject tg_owt — and point `QSB_EXECUTABLE` at the shader
baker, whose Debian multiarch location the hints in
`Telegram/cmake/qrhi_shaders.cmake` do not cover.

The app runs headless under `Xvfb` with `QT_QPA_PLATFORM=xcb` and a
`TelegramForcePortable` folder beside the binary, which is also where the
story script and the saved progress land.

The project targets Qt 6.11; on an older Qt the 6.11-only APIs used by
`lib_ui` need version guards.

## Strip status

Stage 1 — the frame (done, and verified running):

- reply picker instead of the message field, in the new chat section;
- a local session with no login: `Account::startMtp` creates one from
  `Story::SelfUser()` when no stored account exists;
- `UseNewChatView()` forces every chat through `HistoryView::ChatWidget`, so
  the legacy `HistoryWidget` composer is never reachable;
- reactions off (`HistoryItem::canReact`);
- no editable group info, permissions or member adding (`ChatData` and
  `ChannelData` `canEditInformation` / `canEditPermissions` / `canAddMembers`);
- no files sent by dropping them on a chat (`ChatWidget::setupDragArea`).

Stage 2 — the rest of the gating, not done yet: the message context menu, the
top bar's call/search/menu actions, the peer menu, forwarding, sharing,
stickers and inline bots, settings sections that only describe an account.

Stage 3 — remove chat folders. **Not** mute, archive, pin or leave:
`MESSENGER_FRAME.md` wants those always available, because they are the verbs
a pack hooks. The engine already emits `mute` / `unmute` / `archive` /
`unarchive` / `open` and forks the flow a pack binds to them.

Stage 4 — delete what stage 1-3 made unreachable, module by module, and with
it every call to `Story::Enabled()`: `calls/`, `payments/`, `passport/`,
`export/`, `statistics/`, `iv/`, `editor/`, `inline_bots/`, `webauthn/`,
`intro/`, the `mtproto/` transport, `apiwrap` and `api/`. The generated TL
structs in `mtproto/scheme` stay: they are the data model every `PeerData` and
`HistoryItem` is built from, not networking.

`Story::Enabled()` returns a constant. It stays a function until stage 4 so
that each stage leaves a tree that still builds.

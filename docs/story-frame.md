# Story frame

This checkout is being reduced from a Telegram client to the frame of a
phone-story game: the chat list, the message bubbles and the window chrome
stay, and everything that lets a player *act as a messenger user* goes away.
The player never types — they pick one of the replies the script offers.

## Where the story lives

`Story::ScriptPath()` reads `<working dir>/story/story.json` when it exists
and falls back to the bundled `:/gui/story/story.json`
(`Telegram/Resources/story/story.json`). Progress is written to
`<working dir>/story/progress.json` after every node.

## Script format

```json
{
    "start": "open",
    "characters": [
        { "id": "mira", "name": "Mira" }
    ],
    "chats": [
        { "id": "mira", "with": "mira" },
        { "id": "nightshift", "title": "night shift", "members": ["dev"] }
    ],
    "nodes": [
        {
            "id": "open",
            "chat": "mira",
            "from": "mira",
            "text": "you still up?",
            "delay": 600,
            "next": "ask"
        },
        {
            "id": "ask",
            "chat": "mira",
            "choices": [
                { "text": "barely", "goto": "n3" },
                { "text": "who is this", "goto": "n7" }
            ]
        }
    ]
}
```

- `characters` become local `UserData` peers; `name` is what the bubbles show.
- A chat is a private one when it names a character in `with`, and a group
  when it lists `members`. Group `title` is the chat name.
- A node with `from` is an incoming message from that character; a node
  without `from` is sent by the player themselves.
- `delay` is how long the chat shows that character typing before the message
  lands, in milliseconds. It defaults to 900.
- `next` continues the story; `choices` stops and waits for the player. A node
  cannot have both. A node may carry `text` *and* `choices` — the text lands
  first, then the picker opens.
- Every `id`, `chat`, `from`, `next` and `goto` is resolved when the script
  loads. A dangling reference is a load error, and the error text is shown in
  place of the reply picker instead of failing silently.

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
- Progress is a list of visited node ids plus the choice taken at each. On
  start the engine replays that list with `NewMessageType::Existing` (so a
  restart neither re-notifies nor re-counts as unread) and then resumes.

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

Stage 3 — remove the folders, the archive and chat filters.

Stage 4 — delete what stage 1-3 made unreachable, module by module, and with
it every call to `Story::Enabled()`: `calls/`, `payments/`, `passport/`,
`export/`, `statistics/`, `iv/`, `editor/`, `inline_bots/`, `webauthn/`,
`intro/`, the `mtproto/` transport, `apiwrap` and `api/`. The generated TL
structs in `mtproto/scheme` stay: they are the data model every `PeerData` and
`HistoryItem` is built from, not networking.

`Story::Enabled()` returns a constant. It stays a function until stage 4 so
that each stage leaves a tree that still builds.

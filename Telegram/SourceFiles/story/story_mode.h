/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Story {

// The single predicate every stripped messenger affordance is tested
// against. It stays a function while the strip is in progress: each stage
// turns more of the messenger off behind it, and the last stage deletes the
// disabled code together with the calls to this.
[[nodiscard]] bool Enabled();

[[nodiscard]] QString ScriptPath();
[[nodiscard]] QString ProgressPath();

// The story frame is not the messenger and must not claim its application
// id: a desktop session keys window grouping, the task bar entry and the
// D-Bus activation name off this, so sharing it with an installed Telegram
// makes the two look like one application.
[[nodiscard]] QString AppId();

} // namespace Story

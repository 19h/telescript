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

} // namespace Story

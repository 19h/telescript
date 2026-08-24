/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "story/story_pack.h"

namespace Story {

struct Problem {
	QString code;
	QString text;
	bool warning = false;
};

struct VerifyResult {
	std::vector<Problem> problems;

	[[nodiscard]] int errors() const;
	[[nodiscard]] int warnings() const;
	[[nodiscard]] bool failed() const {
		return errors() > 0;
	}
	[[nodiscard]] QString summary() const;

	void add(const QString &code, const QString &text);
	void warn(const QString &code, const QString &text);
	void merge(VerifyResult &&other);
};

// Manifest and state schema only, per STORY_PACK.md section 8.1.
[[nodiscard]] VerifyResult VerifyManifest(const Pack &pack);

// One chapter against the schema, section 8.2. Node references are checked
// inside this file only: an exit port is how a jump leaves it.
[[nodiscard]] VerifyResult VerifyChapter(
	const Pack &pack,
	const Chapter &chapter);

// Everything, including the link checks of section 8.3 that need every
// chapter file on disk.
[[nodiscard]] VerifyResult VerifyPack(const Pack &pack);

} // namespace Story

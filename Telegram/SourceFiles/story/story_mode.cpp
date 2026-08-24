/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "story/story_mode.h"

#include "settings.h"

#include <QtCore/QFile>

namespace Story {

bool Enabled() {
	return true;
}

QString ScriptPath() {
	// A pack next to the data folder wins, so a story can be swapped
	// without rebuilding. Otherwise the bundled one plays.
	const auto custom = cWorkingDir() + u"story/pack.json"_q;
	return QFile::exists(custom)
		? custom
		: u":/gui/story/pack.json"_q;
}

QString ProgressPath() {
	return cWorkingDir() + u"story/progress.json"_q;
}

QString AppId() {
	return u"org.telescript.story"_q;
}

} // namespace Story

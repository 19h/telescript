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
	const auto custom = cWorkingDir() + u"story/story.json"_q;
	return QFile::exists(custom)
		? custom
		: u":/gui/story/story.json"_q;
}

QString ProgressPath() {
	return cWorkingDir() + u"story/progress.json"_q;
}

QString AppId() {
	return u"org.telescript.story"_q;
}

} // namespace Story

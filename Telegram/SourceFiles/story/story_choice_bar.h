/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "story/story_script.h"
#include "ui/rp_widget.h"

namespace Ui {
class FlatLabel;
} // namespace Ui

namespace Story {

class ChoiceButton;

// Replaces the message composer: the player answers by picking one of the
// replies the current script node offers, and never by typing.
class ChoiceBar final : public Ui::RpWidget {
public:
	explicit ChoiceBar(QWidget *parent);
	~ChoiceBar();

	void showChoices(const std::vector<Choice> &choices);
	void showWaiting(const QString &text);

	[[nodiscard]] rpl::producer<int> chosen() const;

	int resizeGetHeight(int newWidth) override;

private:
	std::vector<std::unique_ptr<ChoiceButton>> _buttons;
	std::unique_ptr<Ui::FlatLabel> _waiting;
	rpl::event_stream<int> _chosen;

};

} // namespace Story

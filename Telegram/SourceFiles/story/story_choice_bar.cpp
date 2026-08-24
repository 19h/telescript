/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "story/story_choice_bar.h"

#include "ui/effects/ripple_animation.h"
#include "ui/painter.h"
#include "ui/text/text.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "styles/style_story.h"

namespace Story {

class ChoiceButton final : public Ui::RippleButton {
public:
	ChoiceButton(not_null<QWidget*> parent, const QString &text);

	int resizeGetHeight(int newWidth) override;

private:
	void paintEvent(QPaintEvent *e) override;
	QImage prepareRippleMask() const override;

	Ui::Text::String _text;

};

ChoiceButton::ChoiceButton(not_null<QWidget*> parent, const QString &text)
: RippleButton(parent, st::storyChoiceRipple)
, _text(st::storyChoiceTextStyle, text) {
}

int ChoiceButton::resizeGetHeight(int newWidth) {
	const auto padding = st::storyChoicePadding;
	const auto available = newWidth - padding.left() - padding.right();
	const auto height = (available > 0)
		? _text.countHeight(available)
		: _text.minHeight();
	return padding.top() + height + padding.bottom();
}

void ChoiceButton::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);

	const auto radius = st::storyChoiceRadius;
	p.setPen(Qt::NoPen);
	p.setBrush(st::storyChoiceBg);
	p.drawRoundedRect(rect(), radius, radius);

	paintRipple(p, 0, 0);

	const auto padding = st::storyChoicePadding;
	p.setPen(st::storyChoiceFg);
	_text.draw(p, {
		.position = { padding.left(), padding.top() },
		.availableWidth = width() - padding.left() - padding.right(),
	});
}

QImage ChoiceButton::prepareRippleMask() const {
	return Ui::RippleAnimation::RoundRectMask(
		size(),
		st::storyChoiceRadius);
}

ChoiceBar::ChoiceBar(QWidget *parent)
: RpWidget(parent) {
}

ChoiceBar::~ChoiceBar() = default;

void ChoiceBar::showChoices(const std::vector<Choice> &choices) {
	_waiting = nullptr;
	_buttons.clear();
	auto index = 0;
	for (const auto &choice : choices) {
		auto button = std::make_unique<ChoiceButton>(this, choice.text);
		button->setClickedCallback([=] { _chosen.fire_copy(index); });
		button->show();
		_buttons.push_back(std::move(button));
		++index;
	}
	resizeToWidth(width());
	update();
}

void ChoiceBar::showWaiting(const QString &text) {
	_buttons.clear();
	if (text.isEmpty()) {
		_waiting = nullptr;
	} else {
		_waiting = std::make_unique<Ui::FlatLabel>(
			this,
			text,
			st::storyWaitingLabel);
		_waiting->show();
	}
	resizeToWidth(width());
	update();
}

rpl::producer<int> ChoiceBar::chosen() const {
	return _chosen.events();
}

int ChoiceBar::resizeGetHeight(int newWidth) {
	if (_waiting) {
		const auto padding = st::storyWaitingPadding;
		const auto available = newWidth - padding.left() - padding.right();
		_waiting->resizeToWidth(std::max(available, 0));
		_waiting->moveToLeft(padding.left(), padding.top(), newWidth);
		return padding.top() + _waiting->height() + padding.bottom();
	} else if (_buttons.empty()) {
		return 0;
	}
	const auto padding = st::storyChoiceBarPadding;
	const auto outer = std::min(
		newWidth - padding.left() - padding.right(),
		st::storyChoiceBarMaxWidth);
	const auto width = std::max(outer, 0);
	const auto left = (newWidth - width) / 2;
	auto top = padding.top();
	for (const auto &button : _buttons) {
		button->resizeToWidth(width);
		button->moveToLeft(left, top, newWidth);
		top += button->height() + st::storyChoiceSkip;
	}
	return top - st::storyChoiceSkip + padding.bottom();
}

} // namespace Story

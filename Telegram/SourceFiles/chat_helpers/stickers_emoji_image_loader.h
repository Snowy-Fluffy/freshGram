/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <crl/crl_object_on_queue.h>
#include "base/timer.h"
#include "base/weak_ptr.h"
#include "ui/emoji_config.h"

namespace Stickers {

class EmojiImageLoader {
public:
	explicit EmojiImageLoader(crl::weak_on_queue<EmojiImageLoader> weak);

	[[nodiscard]] QImage prepare(EmojiPtr emoji) const;
	[[nodiscard]] QImage prepareWithoutOutline(EmojiPtr emoji) const;
	void switchTo(int setId);
	void releaseSprites();
	void finish();

private:
	[[nodiscard]] QImage sprite(EmojiPtr emoji) const;

	crl::weak_on_queue<EmojiImageLoader> _weak;
	std::optional<int> _setId;
	mutable base::flat_map<int, QImage> _sprites;

};

class EmojiImages final : public base::has_weak_ptr {
public:
	void start();
	[[nodiscard]] auto loader()
		-> crl::weak_on_queue<const EmojiImageLoader>;
	[[nodiscard]] bool preventExit(Fn<void()> retry);

private:
	enum class State {
		Active,
		Closing,
		Closed,
	};

	State _state = State::Active;
	crl::object_on_queue<EmojiImageLoader> _loader;
	base::Timer _clearTimer;
	rpl::lifetime _lifetime;

};

} // namespace Stickers

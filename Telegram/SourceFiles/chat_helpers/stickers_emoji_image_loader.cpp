/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "chat_helpers/stickers_emoji_image_loader.h"

#include "styles/style_chat.h"

#include <QtCore/QtMath>

namespace Stickers {
namespace {

constexpr auto kClearTimeout = 10 * crl::time(1000);

} // namespace

EmojiImageLoader::EmojiImageLoader(crl::weak_on_queue<EmojiImageLoader> weak)
: _weak(std::move(weak)) {
}

QImage EmojiImageLoader::sprite(EmojiPtr emoji) const {
	if (!_setId) {
		return QImage();
	}
	const auto index = emoji->sprite();
	const auto i = _sprites.find(index);
	if (i != end(_sprites)) {
		return i->second;
	}
	auto result = Ui::Emoji::LoadSourceSprite(*_setId, index);
	if (!result.isNull()) {
		_sprites.emplace(index, result);
	}
	return result;
}

QImage EmojiImageLoader::prepare(EmojiPtr emoji) const {
	if (!_setId) {
		return {};
	}
	const auto sprite = this->sprite(emoji);
	const auto loaded = !sprite.isNull();
	const auto factor = style::DevicePixelRatio();
	const auto side = st::largeEmojiSize + 2 * st::largeEmojiOutline;
	auto tinted = QImage(
		QSize(st::largeEmojiSize, st::largeEmojiSize) * factor,
		QImage::Format_ARGB32_Premultiplied);
	tinted.fill(Qt::white);
	if (loaded) {
		QPainter p(&tinted);
		p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
		Ui::Emoji::DrawFromSourceSprite(
			p,
			sprite,
			emoji,
			st::largeEmojiSize * factor,
			0,
			0);
	}
	auto result = QImage(
		QSize(side, side) * factor,
		QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
	if (loaded) {
		QPainter p(&result);
		const auto delta = st::largeEmojiOutline * factor;
		const auto planar = std::array<QPoint, 4>{ {
			{ 0, -1 },
			{ -1, 0 },
			{ 1, 0 },
			{ 0, 1 },
		} };
		for (const auto &shift : planar) {
			for (auto i = 0; i != delta; ++i) {
				p.drawImage(QPoint(delta, delta) + shift * (i + 1), tinted);
			}
		}
		const auto diagonal = std::array<QPoint, 4>{ {
			{ -1, -1 },
			{ 1, -1 },
			{ -1, 1 },
			{ 1, 1 },
		} };
		const auto corrected = int(base::SafeRound(delta / M_SQRT2));
		for (const auto &shift : diagonal) {
			for (auto i = 0; i != corrected; ++i) {
				p.drawImage(QPoint(delta, delta) + shift * (i + 1), tinted);
			}
		}
		Ui::Emoji::DrawFromSourceSprite(
			p,
			sprite,
			emoji,
			st::largeEmojiSize * factor,
			delta,
			delta);
	}
	return result;
}

QImage EmojiImageLoader::prepareWithoutOutline(EmojiPtr emoji) const {
	const auto sprite = this->sprite(emoji);
	if (sprite.isNull()) {
		return QImage();
	}
	const auto factor = style::DevicePixelRatio();
	auto result = QImage(
		QSize(st::largeEmojiSize, st::largeEmojiSize) * factor,
		QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
	{
		QPainter p(&result);
		Ui::Emoji::DrawFromSourceSprite(
			p,
			sprite,
			emoji,
			st::largeEmojiSize * factor,
			0,
			0);
	}
	return result;
}

void EmojiImageLoader::switchTo(int setId) {
	_setId = setId;
	_sprites.clear();
}

void EmojiImageLoader::releaseSprites() {
	_sprites.clear();
}

void EmojiImageLoader::finish() {
	_setId = std::nullopt;
	_sprites.clear();
}

void EmojiImages::start() {
	if (_state != State::Active) {
		return;
	}
	_clearTimer.setCallback([=] {
		_loader.with([](EmojiImageLoader &loader) {
			loader.releaseSprites();
		});
	});

	rpl::single(rpl::empty) | rpl::then(
		Ui::Emoji::Updated()
	) | rpl::on_next([=] {
		Ui::Emoji::ClearSourceImages(Ui::Emoji::SourceImages());
		_loader.with([id = Ui::Emoji::CurrentSetId()](
				EmojiImageLoader &loader) {
			loader.switchTo(id);
		});
	}, _lifetime);
}

auto EmojiImages::loader() -> crl::weak_on_queue<const EmojiImageLoader> {
	if (_state != State::Active) {
		return crl::weak_on_queue<const EmojiImageLoader>();
	}
	_clearTimer.callOnce(kClearTimeout);
	return std::as_const(_loader).weak();
}

bool EmojiImages::preventExit(Fn<void()> retry) {
	if (_state == State::Active) {
		_state = State::Closing;
		_lifetime.destroy();
		_clearTimer.cancel();
		const auto done = crl::guard(this, [=] {
			_state = State::Closed;
			retry();
		});
		_loader.with([=](EmojiImageLoader &loader) {
			loader.finish();
			crl::on_main(done);
		});
	}
	return _state != State::Closed;
}

} // namespace Stickers

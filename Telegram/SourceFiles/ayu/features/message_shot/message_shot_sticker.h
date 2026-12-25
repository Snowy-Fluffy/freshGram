#pragma once

namespace Ui {
class GenericBox;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace AyuFeatures::MessageShot {

// Asks for an emoji and a chat, |sent| is called when the sticker is sent.
void SendStickerBox(
	not_null<Ui::GenericBox*> box,
	not_null<Window::SessionController*> controller,
	QImage image,
	Fn<void()> sent);

} // namespace AyuFeatures::MessageShot

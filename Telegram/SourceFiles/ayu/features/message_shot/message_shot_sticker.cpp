#include "ayu/features/message_shot/message_shot_sticker.h"

#include "lang_auto.h"
#include "api/api_common.h"
#include "apiwrap.h"
#include "chat_helpers/compose/compose_show.h"
#include "chat_helpers/emoji_picker_overlay.h"
#include "data/data_chat_participant_status.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item_helpers.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "storage/localimageloader.h"
#include "ui/emoji_config.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rect.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QBuffer>

namespace AyuFeatures::MessageShot {
namespace {

constexpr auto kSide = 512;
constexpr auto kMaxBytes = 512 * 1024;
constexpr auto kFirstQuality = 95;
constexpr auto kLastQuality = 35;
constexpr auto kQualityStep = 10;
constexpr auto kPreviewSide = 256;
constexpr auto kPreviewOverlap = 24;

[[nodiscard]] QByteArray Encode(const QImage &shot) {
	const auto image = shot.convertToFormat(QImage::Format_ARGB32).scaled(
		kSide,
		kSide,
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation);
	for (auto quality = kFirstQuality;
		quality >= kLastQuality;
		quality -= kQualityStep) {
		auto bytes = QByteArray();
		auto buffer = QBuffer(&bytes);
		if (!image.save(&buffer, "WEBP", quality)) {
			return {};
		} else if (bytes.size() < kMaxBytes) {
			return bytes;
		}
	}
	return {};
}

} // namespace

void SendStickerBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		QImage image,
		Fn<void()> sent) {
	struct State {
		SendPaymentHelper payment;
		Fn<void(not_null<Data::Thread*>, int)> send;
		bool sent = false;
	};
	const auto state = box->lifetime().make_state<State>();
	const auto session = &controller->session();
	image.setDevicePixelRatio(1.);

	box->setTitle(tr::fresh_MessageShotSticker());
	box->setWidth(st::boxWideWidth);
	const auto inner = box->verticalLayout();

	auto descriptor = ChatHelpers::EmojiPickerOverlayDescriptor{
		.aboutText = tr::lng_stickers_create_emoji_about(tr::now),
		.maxSelected = 1,
	};
	if (const auto emoji = Ui::Emoji::Find(QString::fromUtf8("\xF0\x9F\x99\x82"))) {
		descriptor.initialSelected.push_back(emoji);
	}
	const auto metrics = ChatHelpers::EmojiPickerOverlay::EstimateMetrics(
		descriptor.aboutText);
	const auto side = style::ConvertScale(kPreviewSide);
	const auto previewTop = metrics.shadowExtent.top()
		+ metrics.collapsedHeight
		- style::ConvertScale(kPreviewOverlap);
	const auto holder = inner->add(object_ptr<Ui::RpWidget>(inner));
	holder->resize(
		st::boxWideWidth,
		std::max(previewTop + side, metrics.totalExpandedHeight));

	holder->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(holder);
		auto hq = PainterHighQualityEnabler(p);
		const auto fitted = image.size().scaled(
			QSize(side, side),
			Qt::KeepAspectRatio);
		p.drawImage(
			style::centerrect(
				QRect((holder->width() - side) / 2, previewTop, side, side),
				Rect(fitted)),
			image);
	}, holder->lifetime());

	const auto picker = Ui::CreateChild<ChatHelpers::EmojiPickerOverlay>(
		holder,
		std::move(descriptor));
	holder->widthValue() | rpl::on_next([=](int width) {
		const auto full = std::min(
			width - 2 * st::boxRowPadding.left(),
			int(side * 1.1) + rect::m::sum::h(metrics.shadowExtent));
		picker->setGeometry(
			(width - full) / 2,
			0,
			full,
			metrics.totalExpandedHeight);
	}, picker->lifetime());

	state->send = [=](not_null<Data::Thread*> thread, int starsApproved) {
		if (state->sent) {
			return;
		}
		const auto show = controller->uiShow();
		const auto peer = thread->peer();
		auto error = GetErrorForSending(thread, { .messagesCount = 1 });
		if (!error) {
			error = Data::RestrictionError(peer, ChatRestriction::SendStickers);
		}
		if (error) {
			Data::ShowSendErrorToast(show, peer, error);
			return;
		}
		auto action = Api::SendAction(thread);
		action.clearDraft = false;
		action.options.starsApproved = starsApproved;
		const auto weak = base::make_weak(thread);
		const auto resend = crl::guard(box, [=](int approved) {
			if (const auto strong = weak.get()) {
				state->send(strong, approved);
			}
		});
		if (!state->payment.check(show, peer, action.options, 1, resend)) {
			return;
		}
		const auto bytes = Encode(image);
		if (bytes.isEmpty()) {
			show->showToast(tr::fresh_MessageShotStickerFailed(tr::now));
			return;
		}
		const auto &selected = picker->selected();
		state->sent = true;
		session->api().sendFile(
			bytes,
			SendMediaType::File,
			action,
			selected.empty() ? QString() : selected.front()->text());
		show->showToast(tr::fresh_MessageShotStickerSent(tr::now));
		const auto done = sent;
		box->closeBox();
		if (done) {
			done();
		}
	};

	Ui::AddSkip(inner);

	const auto self = session->data().history(session->user());
	const auto current = controller->activeChatCurrent().thread();
	if (current && current != self) {
		const auto weak = base::make_weak(current);
		Settings::AddButtonWithLabel(
			inner,
			tr::fresh_MessageShotStickerCurrent(),
			rpl::single(current->chatListName()),
			st::settingsButton,
			{ &st::menuIconChatBubble }
		)->addClickHandler([=] {
			if (const auto strong = weak.get()) {
				state->send(strong, 0);
			}
		});
	}
	Settings::AddButtonWithIcon(
		inner,
		tr::lng_saved_messages(),
		st::settingsButton,
		{ &st::menuIconSavedMessages }
	)->addClickHandler([=] {
		state->send(self, 0);
	});
	Settings::AddButtonWithIcon(
		inner,
		tr::fresh_MessageShotStickerOther(),
		st::settingsButton,
		{ &st::menuIconForward }
	)->addClickHandler([=] {
		auto chosen = [=](not_null<Data::Thread*> thread) {
			const auto weak = base::make_weak(thread);
			crl::on_main(box, [=] {
				if (const auto strong = weak.get()) {
					state->send(strong, 0);
				}
			});
			return true;
		};
		controller->show(
			Window::PrepareChooseRecipientBox(
				session,
				std::move(chosen),
				tr::fresh_MessageShotSend()),
			Ui::LayerOption::KeepOther);
	});

	picker->raise();
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

} // namespace AyuFeatures::MessageShot

#include "ayu/ui/boxes/save_exclusions_box.h"

#include "ayu/secret/secret_peer.h"
#include "boxes/peer_list_box.h"
#include "boxes/peer_list_controllers.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "history/history.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/boxes/confirm_box.h"
#include "window/window_session_controller.h"

namespace AyuUi {
namespace {

using FreshExclusions::Kind;

class ExclusionsController final : public ChatsListBoxController {
public:
	ExclusionsController(not_null<Main::Session*> session, Kind kind)
	: ChatsListBoxController(session)
	, _session(session)
	, _kind(kind) {
	}

	Main::Session &session() const override {
		return *_session;
	}

	void rowClicked(not_null<PeerListRow*> row) override {
		delegate()->peerListSetRowChecked(row, !row->checked());
	}

protected:
	void prepareViewHook() override {
		delegate()->peerListSetTitle((_kind == Kind::Chats)
			? tr::fresh_SaveExcludedChats()
			: tr::fresh_SaveExcludedPeople());
		auto peers = std::vector<not_null<PeerData*>>();
		for (const auto id : FreshExclusions::List(_kind)) {
			if (const auto peer = _session->data().peerLoaded(
					PeerId(PeerIdHelper(uint64(id))))) {
				peers.push_back(peer);
			}
		}
		delegate()->peerListAddSelectedPeers(peers);
	}

	std::unique_ptr<Row> createRow(not_null<History*> history) override {
		const auto peer = history->peer;
		if (FreshSecret::IsSecretPeer(peer)
			|| (_kind == Kind::People && (!peer->isUser() || peer->isSelf()))) {
			return nullptr;
		}
		return std::make_unique<Row>(history);
	}

private:
	const not_null<Main::Session*> _session;
	const Kind _kind;

};

} // namespace

void ShowSaveExclusionsBox(
		not_null<Window::SessionController*> controller,
		Kind kind) {
	const auto session = &controller->session();
	auto initBox = [=](not_null<PeerListBox*> box) {
		box->addButton(tr::lng_box_done(), [=] {
			// WHY: peers of other accounts are not in this list, so keep them.
			auto list = FreshExclusions::List(kind);
			list.erase(ranges::remove_if(list, [&](int64 id) {
				return session->data().peerLoaded(
					PeerId(PeerIdHelper(uint64(id)))) != nullptr;
			}), end(list));
			for (const auto &peer : box->collectSelectedRows()) {
				list.push_back(FreshExclusions::StoredId(peer));
			}
			box->closeBox();
			FreshExclusions::SetList(kind, std::move(list));
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		if (!FreshExclusions::List(kind).empty()) {
			box->addLeftButton(tr::lng_background_reset_default(), [=] {
				box->uiShow()->showBox(Ui::MakeConfirmBox({
					.text = tr::fresh_SaveExcludedClear(),
					.confirmed = [=](Fn<void()> close) {
						FreshExclusions::SetList(kind, {});
						close();
						box->closeBox();
					},
					.confirmText = tr::lng_background_reset_default(),
				}));
			});
		}
	};
	controller->show(Box<PeerListBox>(
		std::make_unique<ExclusionsController>(session, kind),
		std::move(initBox)));
}

} // namespace AyuUi

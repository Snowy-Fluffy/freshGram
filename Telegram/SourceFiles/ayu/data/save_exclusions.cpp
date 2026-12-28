#include "ayu/data/save_exclusions.h"

#include "ayu/ayu_settings.h"
#include "ayu/secret/secret_bridge.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"

namespace FreshExclusions {
namespace {

[[nodiscard]] bool Has(Kind kind, int64 id) {
	const auto &settings = AyuSettings::getInstance();
	return ranges::contains(
		(kind == Kind::Chats)
			? settings.saveExcludedChats()
			: settings.saveExcludedPeople(),
		id);
}

} // namespace

int64 StoredId(not_null<PeerData*> peer) {
	const auto real = FreshSecret::RealUser(peer);
	return int64((real ? real->id : peer->id).value);
}

std::vector<int64> List(Kind kind) {
	const auto &settings = AyuSettings::getInstance();
	return (kind == Kind::Chats)
		? settings.saveExcludedChats()
		: settings.saveExcludedPeople();
}

void SetList(Kind kind, std::vector<int64> list) {
	auto &settings = AyuSettings::getInstance();
	if (kind == Kind::Chats) {
		settings.setSaveExcludedChats(std::move(list));
	} else {
		settings.setSaveExcludedPeople(std::move(list));
	}
}

rpl::producer<int> CountValue(Kind kind) {
	const auto &settings = AyuSettings::getInstance();
	return ((kind == Kind::Chats)
		? settings.saveExcludedChatsValue()
		: settings.saveExcludedPeopleValue()
	) | rpl::map([](const std::vector<int64> &list) {
		return int(list.size());
	});
}

bool Contains(Kind kind, not_null<PeerData*> peer) {
	return Has(kind, StoredId(peer));
}

void Set(Kind kind, not_null<PeerData*> peer, bool excluded) {
	const auto id = StoredId(peer);
	auto list = List(kind);
	list.erase(ranges::remove(list, id), end(list));
	if (excluded) {
		list.push_back(id);
	} else if (kind == Kind::Chats) {
		if (const auto from = peer->migrateFrom()) {
			list.erase(ranges::remove(list, StoredId(from)), end(list));
		}
	}
	SetList(kind, std::move(list));
}

bool Excluded(not_null<PeerData*> chat) {
	if (AyuSettings::getInstance().saveExcludedChats().empty()) {
		return false;
	} else if (Contains(Kind::Chats, chat)) {
		return true;
	}
	const auto from = chat->migrateFrom();
	const auto to = chat->migrateTo();
	return (from && Contains(Kind::Chats, from))
		|| (to && Contains(Kind::Chats, to));
}

bool Excluded(not_null<const HistoryItem*> item) {
	return Excluded(item->history()->peer)
		|| (!AyuSettings::getInstance().saveExcludedPeople().empty()
			&& Contains(Kind::People, item->from()));
}

bool SecretExcluded(uint64 userId, bool outgoing) {
	const auto id = int64(peerFromUser(UserId(userId)).value);
	return Has(Kind::Chats, id) || (!outgoing && Has(Kind::People, id));
}

bool SavesDeleted(not_null<const HistoryItem*> item) {
	return AyuSettings::getInstance().saveDeletedMessages()
		&& !Excluded(item);
}

} // namespace FreshExclusions

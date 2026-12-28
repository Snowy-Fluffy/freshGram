#pragma once

#include "base/basic_types.h"

class HistoryItem;
class PeerData;

namespace FreshExclusions {

enum class Kind {
	Chats,
	People,
};

[[nodiscard]] int64 StoredId(not_null<PeerData*> peer);
[[nodiscard]] std::vector<int64> List(Kind kind);
void SetList(Kind kind, std::vector<int64> list);
[[nodiscard]] rpl::producer<int> CountValue(Kind kind);

[[nodiscard]] bool Contains(Kind kind, not_null<PeerData*> peer);
void Set(Kind kind, not_null<PeerData*> peer, bool excluded);

[[nodiscard]] bool Excluded(not_null<PeerData*> chat);
[[nodiscard]] bool Excluded(not_null<const HistoryItem*> item);
[[nodiscard]] bool SecretExcluded(uint64 userId, bool outgoing);

[[nodiscard]] bool SavesDeleted(not_null<const HistoryItem*> item);

} // namespace FreshExclusions

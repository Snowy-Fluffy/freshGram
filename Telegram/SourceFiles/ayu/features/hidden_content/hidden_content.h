// This is the source code of freshGram.
#pragma once

#include "rpl/producer.h"

class DocumentData;
class HistoryItem;

namespace Data {
class Media;
struct FileOrigin;
} // namespace Data

namespace FreshHidden {

[[nodiscard]] int State();
[[nodiscard]] rpl::producer<> Changes();

[[nodiscard]] bool Hides(not_null<const Data::Media*> media);
[[nodiscard]] QString Notice(not_null<const Data::Media*> media);

[[nodiscard]] bool MediaHidden();
[[nodiscard]] bool StickersHidden();
[[nodiscard]] bool WidgetsHidden();
[[nodiscard]] bool LoadBlocked(const Data::FileOrigin &origin);
[[nodiscard]] bool LoadBlocked(
	const Data::FileOrigin &origin,
	not_null<const DocumentData*> document);
[[nodiscard]] bool RichHidden();
[[nodiscard]] bool CustomEmojiHidden();
[[nodiscard]] TextWithEntities FilterEmoji(TextWithEntities text);

} // namespace FreshHidden

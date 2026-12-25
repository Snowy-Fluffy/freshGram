// This is the source code of freshGram.
#pragma once

#include "rpl/producer.h"

class HistoryItem;

namespace Data {
class Media;
} // namespace Data

namespace FreshHidden {

[[nodiscard]] int State();
[[nodiscard]] rpl::producer<> Changes();

[[nodiscard]] bool Hides(not_null<const Data::Media*> media);
[[nodiscard]] QString Notice(not_null<const Data::Media*> media);

[[nodiscard]] bool MediaHidden();
[[nodiscard]] bool RichHidden();
[[nodiscard]] bool CustomEmojiHidden();
[[nodiscard]] TextWithEntities FilterEmoji(TextWithEntities text);

} // namespace FreshHidden

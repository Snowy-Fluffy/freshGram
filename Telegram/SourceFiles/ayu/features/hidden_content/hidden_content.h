// This is the source code of freshGram.
#pragma once

#include "rpl/producer.h"

class DocumentData;
class HistoryItem;
class PhotoData;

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
[[nodiscard]] bool AvatarsHidden();
[[nodiscard]] bool WallpapersHidden();
[[nodiscard]] bool AudioHidden();
[[nodiscard]] bool AdMediaHidden();
[[nodiscard]] bool FilesOutside();
[[nodiscard]] bool MiniAppsHidden();
[[nodiscard]] bool InstantViewHidden();
[[nodiscard]] bool LoadBlocked(const Data::FileOrigin &origin);
[[nodiscard]] bool LoadBlocked(
	const Data::FileOrigin &origin,
	not_null<const PhotoData*> photo);
[[nodiscard]] bool LoadBlocked(
	const Data::FileOrigin &origin,
	not_null<const DocumentData*> document);
[[nodiscard]] bool PlayBlocked(
	const Data::FileOrigin &origin,
	not_null<const DocumentData*> document);
[[nodiscard]] bool RichHidden();
[[nodiscard]] bool RichContentHidden();
[[nodiscard]] bool CustomEmojiHidden();
[[nodiscard]] TextWithEntities FilterEmoji(TextWithEntities text);

} // namespace FreshHidden

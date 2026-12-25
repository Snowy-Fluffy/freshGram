// This is the source code of freshGram.
#include "ayu/features/hidden_content/hidden_content.h"

#include "ayu/ayu_settings.h"
#include "data/data_document.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_photo.h"
#include "data/data_web_page.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "rpl/merge.h"
#include "tgw/tgw_media.h"

namespace FreshHidden {
namespace {

enum class Kind {
	None,
	Photo,
	Video,
	Gif,
	VideoMessage,
	Story,
	Paid,
	Preview,
	Sticker,
	Widget,
};

[[nodiscard]] Kind KindOf(not_null<const Data::Media*> media) {
	const auto &settings = AyuSettings::getInstance();
	const auto hideMedia = settings.hideMedia();
	const auto hideStickers = settings.hideStickers();
	const auto hideWidgets = settings.hideHtmlWidgets();
	if ((!hideMedia && !hideStickers && !hideWidgets)
		|| media->parent()->isService()) {
		return Kind::None;
	} else if (dynamic_cast<const Tgw::WidgetMedia*>(media.get())) {
		return hideWidgets ? Kind::Widget : Kind::None;
	} else if (media->game()) {
		return Kind::None;
	} else if (const auto page = media->webpage()) {
		const auto document = media->document();
		const auto sticker = page->stickerSet
			|| (document && document->sticker());
		return ((hideStickers && sticker)
			|| (hideMedia
				&& (media->photo()
					|| document
					|| !page->collage.items.empty())))
			? Kind::Preview
			: Kind::None;
	} else if (const auto invoice = media->invoice()) {
		return (hideMedia
			&& Data::HasExtendedMedia(*invoice)
			&& !Data::HasUnpaidMedia(*invoice))
			? Kind::Paid
			: Kind::None;
	} else if (media->storyId()) {
		return (hideMedia
			&& !media->storyMention()
			&& !media->storyUnsupported())
			? Kind::Story
			: Kind::None;
	} else if (const auto document = media->document()) {
		if (document->sticker()) {
			return hideStickers ? Kind::Sticker : Kind::None;
		} else if (!hideMedia) {
			return Kind::None;
		}
		return document->isVideoMessage()
			? Kind::VideoMessage
			: document->isAnimation()
			? Kind::Gif
			: document->isVideoFile()
			? Kind::Video
			: Kind::None;
	}
	return (hideMedia && media->photo()) ? Kind::Photo : Kind::None;
}

} // namespace

int State() {
	const auto &settings = AyuSettings::getInstance();
	return (settings.hideMedia() ? 0x01 : 0)
		| (settings.hideStickers() ? 0x02 : 0)
		| (settings.hideHtmlWidgets() ? 0x04 : 0)
		| (settings.hideMarkdownMessages() ? 0x08 : 0)
		| (settings.hideCustomEmoji() ? 0x10 : 0)
		| (settings.hideMarkdownContent() ? 0x20 : 0);
}

rpl::producer<> Changes() {
	const auto &settings = AyuSettings::getInstance();
	return rpl::merge(
		settings.hideMediaChanges(),
		settings.hideStickersChanges(),
		settings.hideHtmlWidgetsChanges(),
		settings.hideMarkdownMessagesChanges(),
		settings.hideCustomEmojiChanges(),
		settings.hideMarkdownContentChanges()
	) | rpl::to_empty;
}

bool Hides(not_null<const Data::Media*> media) {
	return KindOf(media) != Kind::None;
}

QString Notice(not_null<const Data::Media*> media) {
	switch (KindOf(media)) {
	case Kind::Photo: return tr::fresh_HiddenPhoto(tr::now);
	case Kind::Video: return tr::fresh_HiddenVideo(tr::now);
	case Kind::Gif: return tr::fresh_HiddenGif(tr::now);
	case Kind::VideoMessage: return tr::fresh_HiddenVideoMessage(tr::now);
	case Kind::Story: return tr::fresh_HiddenStory(tr::now);
	case Kind::Paid: return tr::fresh_HiddenAlbum(tr::now);
	case Kind::Widget: return tr::fresh_HiddenWidget(tr::now);
	case Kind::Sticker: {
		const auto emoji = media->document()->sticker()->alt;
		const auto text = tr::fresh_HiddenSticker(tr::now);
		return emoji.isEmpty() ? text : (emoji + ' ' + text);
	}
	case Kind::Preview:
	case Kind::None: return QString();
	}
	Unexpected("Kind in FreshHidden::Notice.");
}

bool MediaHidden() {
	return AyuSettings::getInstance().hideMedia();
}

bool StickersHidden() {
	return AyuSettings::getInstance().hideStickers();
}

bool WidgetsHidden() {
	return AyuSettings::getInstance().hideHtmlWidgets();
}

[[nodiscard]] static bool IsSound(not_null<const DocumentData*> document) {
	return document->isVoiceMessage() || document->isAudioFile();
}

bool AvatarsHidden() {
	return AyuSettings::getInstance().hideAvatars();
}

bool WallpapersHidden() {
	return AyuSettings::getInstance().hideChatWallpapers();
}

bool AudioHidden() {
	return AyuSettings::getInstance().hideAudio();
}

bool AdMediaHidden() {
	return AyuSettings::getInstance().hideAdMedia();
}

bool FilesOutside() {
	return AyuSettings::getInstance().openFilesOutside();
}

bool MiniAppsHidden() {
	return AyuSettings::getInstance().hideMiniApps();
}

bool InstantViewHidden() {
	return AyuSettings::getInstance().hideInstantView();
}

bool LoadBlocked(const Data::FileOrigin &origin) {
	if (v::is<Data::FileOriginPeerPhoto>(origin.data)
		|| v::is<Data::FileOriginUserPhoto>(origin.data)
		|| v::is<Data::FileOriginFullUser>(origin.data)) {
		return AvatarsHidden();
	}
	return MediaHidden()
		&& (v::is<Data::FileOriginMessage>(origin.data)
			|| v::is<Data::FileOriginStory>(origin.data)
			|| v::is<Data::FileOriginWebPage>(origin.data));
}

bool LoadBlocked(
		const Data::FileOrigin &origin,
		not_null<const DocumentData*> document) {
	if (document->sticker()) {
		return false;
	}
	return (IsSound(document) && AudioHidden())
		|| ((document->isWallPaper() || document->isTheme())
			&& WallpapersHidden()
			&& v::is<Data::FileOriginMessage>(origin.data))
		|| LoadBlocked(origin);
}

bool LoadBlocked(
		const Data::FileOrigin &origin,
		not_null<const PhotoData*> photo) {
	return (photo->peer && AvatarsHidden()) || LoadBlocked(origin);
}

bool PlayBlocked(
		const Data::FileOrigin &origin,
		not_null<const DocumentData*> document) {
	return IsSound(document)
		? AudioHidden()
		: LoadBlocked(origin, document);
}

bool RichHidden() {
	return AyuSettings::getInstance().hideMarkdownMessages()
		|| RichContentHidden();
}

bool RichContentHidden() {
	return AyuSettings::getInstance().hideMarkdownContent();
}

bool CustomEmojiHidden() {
	return AyuSettings::getInstance().hideCustomEmoji();
}

TextWithEntities FilterEmoji(TextWithEntities text) {
	if (!CustomEmojiHidden()) {
		return text;
	}
	// WHY: icons of the app are custom emoji too, with a non-numeric id or "@" for a text.
	text.entities.erase(ranges::remove_if(text.entities, [&](
			const EntityInText &entity) {
		return (entity.type() == EntityType::CustomEmoji)
			&& entity.data().toULongLong()
			&& QStringView(text.text).mid(
				entity.offset(),
				entity.length()) != u"@"_q;
	}), text.entities.end());
	return text;
}

} // namespace FreshHidden

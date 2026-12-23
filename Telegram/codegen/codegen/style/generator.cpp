// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "codegen/style/generator.h"

#include "base/crc32hash.h"

#include <algorithm>
#include <map>
#include <vector>
#include <set>
#include <memory>
#include <functional>
#include <QtCore/QDir>
#include <QtCore/QSet>
#include <QtCore/QBuffer>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtSvg/QSvgRenderer>
#include "codegen/style/parsed_file.h"

using Module = codegen::style::structure::Module;
using Struct = codegen::style::structure::Struct;
using Variable = codegen::style::structure::Variable;
using Tag = codegen::style::structure::TypeTag;

namespace codegen {
namespace style {
namespace {

constexpr int kErrorBadIconSize     = 861;

const auto kMustBeContrast = std::map<QString, QString>{
	{ "dialogsMenuIconFg", "dialogsBg" },
	{ "windowBoldFg", "windowBg" },
};

const auto kWideMultiplicable = std::map<QString, QString>{
	{"msgMaxWidth", "1.0"},
	{"historyGroupWidthMax", "1.0"},
	{"msgServicePhotoWidth", "1.0"},
	// tied to `msgMaxWidth` (should have the same mult, or previews would look bad)
	{"maxMediaSize", "1.0"},
	{"maxGifSize", "0.6"},
	{"maxStickerSize", "0.6"},
	{"maxVideoMessageSize", "0.75"},
	{"maxAnimatedEmojiSize", "0.6"},
	{"maxWallPaperWidth", "1.0"},
	{"maxWallPaperHeight", "1.0"},
};

// Sizes that differ between the Materialgram design (the values in the
// .style files) and the Telegram design. The key is a variable name or
// a "variable.field[.field]" path, the value holds the Telegram numbers
// in pixels: one for pixels, two for point and size, four for margins.
const auto kDesignVariants = std::map<QString, std::vector<int>>{
	{ "backgroundScroll.width", { 10 } },
	{ "calendarScroll.width", { 8 } },
	{ "calendarScroll.round", { 1 } },
	{ "shortInfoScroll.width", { 8 } },
	{ "shortInfoScroll.round", { 1 } },
	{ "historyScroll.width", { 12 } },
	{ "historyScroll.round", { 3 } },
	{ "membersInnerDropdown.scroll.width", { 8 } },
	{ "membersInnerDropdown.scroll.round", { 1 } },
	{ "groupCallNiceTooltip.radius", { 4 } },
	{ "groupCallStickedTooltip.radius", { 4 } },
	{ "introNextButton.radius", { 6 } },
	{ "introFragmentButton.radius", { 6 } },
	{ "passcodeSubmit.radius", { 6 } },
	{ "introQrLabelsWidth", { 292 } },
	{ "dialogsOnlineBadgeStroke", { 2 } },
	{ "dialogsOnlineBadgeSize", { 10 } },
	{ "dialogsOnlineBadgeSkip", { 0, 2 } },
	{ "mediaPlayerPlayback.fullWidth", { 6 } },
	{ "mediaPlayerPlayback.lineWidth", { 2 } },
	{ "msgPadding", { 11, 8, 11, 8 } },
	{ "historyReplyPreview", { 32 } },
	{ "historyUnreadBarMargin", { 8 } },
	{ "chatSimilarLockedIconPosition", { 0, 1 } },
	{ "stickersTrendingAdd.textTop", { 4 } },
	{ "stickersTrendingInstalled.textTop", { 4 } },
	{ "historyReplyCancel.rippleAreaPosition", { 4, 4 } },
	{ "historyPinnedShowAll.rippleAreaPosition", { 4, 4 } },
	{ "historyToDown.rippleAreaPosition", { 5, 15 } },
	{ "historyToDown.rippleAreaSize", { 42 } },
	{ "dialogsToUp.rippleAreaPosition", { 5, 15 } },
	{ "dialogsToUp.rippleAreaSize", { 42 } },
	{ "historyUnreadMentions.rippleAreaPosition", { 5, 15 } },
	{ "historyUnreadMentions.rippleAreaSize", { 42 } },
	{ "historyUnreadReactions.rippleAreaPosition", { 5, 15 } },
	{ "historyUnreadReactions.rippleAreaSize", { 42 } },
	{ "historyUnreadPollVotes.rippleAreaPosition", { 5, 15 } },
	{ "historyUnreadPollVotes.rippleAreaSize", { 42 } },
	{ "infoMembersButton.rippleAreaPosition", { 0, 0 } },
	{ "infoMembersButton.rippleAreaSize", { 38 } },
	{ "infoMembersAddMember.rippleAreaPosition", { 0, 0 } },
	{ "infoMembersAddMember.rippleAreaSize", { 38 } },
	{ "infoMembersSearch.rippleAreaPosition", { 0, 0 } },
	{ "infoMembersSearch.rippleAreaSize", { 38 } },
	{ "infoMembersAdmins.rippleAreaPosition", { 0, 0 } },
	{ "infoMembersAdmins.rippleAreaSize", { 38 } },
	{ "infoMembersLog.rippleAreaPosition", { 0, 0 } },
	{ "infoMembersLog.rippleAreaSize", { 38 } },
	{ "settingsButton.padding", { 60, 10, 22, 10 } },
	{ "settingsButtonLight.padding", { 60, 10, 22, 10 } },
	{ "settingsButtonRightLabelSpoiler.padding", { 60, 10, 22, 10 } },
	{ "settingsChatbotsAdd.padding", { 60, 10, 22, 10 } },
	{ "settingsAttentionButtonWithIcon.padding", { 60, 10, 22, 10 } },
	{ "settingsButtonDisabledWithIcon.padding", { 60, 10, 22, 10 } },
	{ "creditsTopupButton.padding", { 60, 10, 22, 10 } },
	{ "windowMinWidth", { 380 } },
	{ "windowMinHeight", { 480 } },
	{ "windowDefaultWidth", { 800 } },
	{ "windowDefaultHeight", { 600 } },
};

// Telegram design values: "<n>px", a number or a style variable ("...Tg" ones live next to the Materialgram value).
const auto kTelegramValues = std::map<QString, QString>{
	// lib_ui/ui/basic.style
	{ "roundRadiusLarge", "6px" },
	{ "roundRadiusSmall", "3px" },
	{ "activeFadeInDuration", "500" },
	{ "activeFadeOutDuration", "3000" },
	// lib_ui/ui/layers/layers.style
	{ "boxDuration", "200" },
	// lib_ui/ui/widgets/widgets.style
	{ "defaultActiveButton.radius", "0px" },
	{ "defaultCheckboxIcon", "defaultCheckboxIconTg" },
	{ "defaultInnerDropdown.showDuration", "200" },
	{ "defaultMenu.itemPadding", "defaultMenuItemPaddingTg" },
	{ "defaultMultiSelect.scroll.width", "8px" },
	{ "defaultMultiSelect.scroll.round", "1px" },
	{ "defaultPopupMenu.showDuration", "200" },
	{ "defaultPopupMenu.radius", "8px" },
	{ "defaultPanelAnimation.startHeight", "defaultPanelAnimationStartHeightTg" },
	{ "defaultScrollArea.width", "10px" },
	{ "defaultScrollArea.round", "2px" },
	// boxes/peers/edit_peer_members.style
	{ "rightsToggle.xsize", "8px" },
	{ "rightsToggle.vsize", "5px" },
	// calls/calls.style
	{ "callPanelSignalBars.radius", "1px" },
	{ "callTitleCloseIcon", "callTitleCloseIconTg" },
	{ "callTitleCloseIconOver", "callTitleCloseIconOverTg" },
	{ "callTitleMaximizeIcon", "callTitleMaximizeIconTg" },
	{ "callTitleMaximizeIconOver", "callTitleMaximizeIconOverTg" },
	{ "callTitleMinimizeIcon", "callTitleMinimizeIconTg" },
	{ "callTitleMinimizeIconOver", "callTitleMinimizeIconOverTg" },
	{ "callTitleRestoreIcon", "callTitleRestoreIconTg" },
	{ "callTitleRestoreIconOver", "callTitleRestoreIconOverTg" },
	{ "groupCallMenuCover.radius", "roundRadiusSmall" },
	// chat_helpers/chat_helpers.style
	{ "defaultComposeIcons.stripExpandDropdown", "stripExpandDropdownTg" },
	{ "defaultComposeIcons.stripExpandPanel", "stripExpandPanelTg" },
	{ "defaultRecordBarLock.fg", "historyToDownFg" },
	{ "dialogsToUpAbove", "dialogsToUpAboveTg" },
	{ "dialogsToUpAboveOver", "dialogsToUpAboveOverTg" },
	{ "emojiScroll.round", "-1px" },
	{ "historyRecordLockArrow", "historyRecordLockArrowTg" },
	{ "historyRecordLockBody", "historyRecordLockBodyTg" },
	{ "historyRecordLockBottom", "historyRecordLockBottomTg" },
	{ "historyRecordLockTop", "historyRecordLockTopTg" },
	{ "historyToDown.ripple.color", "historyToDownBgRipple" },
	{ "historyToDownAbove", "historyToDownAboveTg" },
	{ "historyToDownAboveOver", "historyToDownAboveOverTg" },
	{ "historyToDownBelow", "historyToDownBelowTg" },
	{ "historyToDownBelowOver", "historyToDownBelowOverTg" },
	{ "historyUnreadMentions.iconAbove", "historyUnreadMentionsIconAboveTg" },
	{ "historyUnreadMentions.iconAboveOver", "historyUnreadMentionsIconAboveOverTg" },
	{ "historyUnreadReactions.iconAbove", "historyUnreadReactionsIconAboveTg" },
	{ "historyUnreadReactions.iconAboveOver", "historyUnreadReactionsIconAboveOverTg" },
	{ "stickersTrendingAdd.radius", "0px" },
	{ "ttlMediaButton.textFg", "activeButtonFg" },
	{ "ttlMediaButton.textFgOver", "activeButtonFgOver" },
	// dialogs/dialogs.style
	{ "dialogsArchiveUserpic", "dialogsArchiveUserpicTg" },
	// history/view/controls/history_view_voice_record_bar.style
	{ "historyRecordLockInput", "historyRecordLockInputTg" },
	{ "historyRecordLockRound", "historyRecordLockRoundTg" },
	// info/info.style
	{ "infoMembersSearch.icon", "infoMembersSearchIconTg" },
	// intro/intro.style
	{ "introCoverIcon", "introCoverIconTg" },
	// media/view/media_view.style
	{ "mediaviewLeft", "mediaviewLeftTg" },
	{ "mediaviewRight", "mediaviewRightTg" },
	{ "mediaviewTitleButtonMac", "mediaviewTitleButtonMacTg" },
	{ "mediaviewTitleClose", "mediaviewTitleCloseTg" },
	{ "mediaviewTitleMaximize", "mediaviewTitleMaximizeTg" },
	{ "mediaviewTitleMinimize", "mediaviewTitleMinimizeTg" },
	{ "mediaviewTitleRestore", "mediaviewTitleRestoreTg" },
	{ "storiesEmojiPan.icons.stripExpandDropdown", "storiesStripExpandDropdownTg" },
	{ "storiesEmojiPan.icons.stripExpandPanel", "storiesStripExpandPanelTg" },
	// settings/sections/settings_premium.style
	{ "settingsIconChat", "settingsIconChatTg" },
	{ "settingsIconEmoji", "settingsIconEmojiTg" },
	{ "settingsIconStickers", "settingsIconStickersTg" },
	{ "settingsPremiumIconBusiness", "settingsPremiumIconBusinessTg" },
	{ "settingsPremiumIconChannelsOff", "settingsPremiumIconChannelsOffTg" },
	{ "settingsPremiumIconChecklist", "settingsPremiumIconChecklistTg" },
	{ "settingsPremiumIconEffects", "settingsPremiumIconEffectsTg" },
	{ "settingsPremiumIconFiles", "settingsPremiumIconFilesTg" },
	{ "settingsPremiumIconLastSeen", "settingsPremiumIconLastSeenTg" },
	{ "settingsPremiumIconLike", "settingsPremiumIconLikeTg" },
	{ "settingsPremiumIconNoForwards", "settingsPremiumIconNoForwardsTg" },
	{ "settingsPremiumIconPeerColors", "settingsPremiumIconPeerColorsTg" },
	{ "settingsPremiumIconPlay", "settingsPremiumIconPlayTg" },
	{ "settingsPremiumIconPrivacy", "settingsPremiumIconPrivacyTg" },
	{ "settingsPremiumIconSpeed", "settingsPremiumIconSpeedTg" },
	{ "settingsPremiumIconStar", "settingsPremiumIconStarTg" },
	{ "settingsPremiumIconStatus", "settingsPremiumIconStatusTg" },
	{ "settingsPremiumIconStories", "settingsPremiumIconStoriesTg" },
	{ "settingsPremiumIconTranslations", "settingsPremiumIconTranslationsTg" },
	{ "settingsPremiumIconVoice", "settingsPremiumIconVoiceTg" },
	{ "settingsPremiumIconWallpapers", "settingsPremiumIconWallpapersTg" },
	// settings/settings.style
	{ "settingsBusinessIconAway", "settingsBusinessIconAwayTg" },
	{ "settingsBusinessIconChatIntro", "settingsBusinessIconChatIntroTg" },
	{ "settingsBusinessIconChatLinks", "settingsBusinessIconChatLinksTg" },
	{ "settingsBusinessIconChatbots", "settingsBusinessIconChatbotsTg" },
	{ "settingsBusinessIconGreeting", "settingsBusinessIconGreetingTg" },
	{ "settingsBusinessIconHours", "settingsBusinessIconHoursTg" },
	{ "settingsBusinessIconLocation", "settingsBusinessIconLocationTg" },
	{ "settingsBusinessIconReplies", "settingsBusinessIconRepliesTg" },
	{ "settingsIconAdd", "settingsIconAddTg" },
	{ "settingsIconRemove", "settingsIconRemoveTg" },
	{ "settingsPremiumIconDouble", "settingsPremiumIconDoubleTg" },
	{ "settingsPremiumIconTags", "settingsPremiumIconTagsTg" },
	// ui/chat/chat.style
	{ "largeEmojiOutline", "1px" },
	// ui/chat/chat_style.style
	{ "chatSimilarLockedIcon", "chatSimilarLockedIconTg" },
	{ "historyCallCameraInIcon", "historyCallCameraInIconTg" },
	{ "historyCallCameraInIconSelected", "historyCallCameraInIconSelectedTg" },
	{ "historyCallCameraOutIcon", "historyCallCameraOutIconTg" },
	{ "historyCallCameraOutIconSelected", "historyCallCameraOutIconSelectedTg" },
	{ "historyCallGroupInIcon", "historyCallGroupInIconTg" },
	{ "historyCallGroupInIconSelected", "historyCallGroupInIconSelectedTg" },
	{ "historyCallGroupOutIcon", "historyCallGroupOutIconTg" },
	{ "historyCallGroupOutIconSelected", "historyCallGroupOutIconSelectedTg" },
	{ "historyCallInIcon", "historyCallInIconTg" },
	{ "historyCallInIconSelected", "historyCallInIconSelectedTg" },
	{ "historyCallOutIcon", "historyCallOutIconTg" },
	{ "historyCallOutIconSelected", "historyCallOutIconSelectedTg" },
};

// Fagram design values from FAgram Desktop, in the same format as the Telegram ones.
const auto kFagramValues = std::map<QString, QString>{
	// info/info.style
	{ "infoProfileButton.padding", "79px 12px 16px 12px" },
	{ "infoMainButton.padding", "23px 12px 16px 12px" },
	{ "infoSharedMediaButtonIconPosition", "20px 7px" },
	{ "infoGroupMembersIconPosition", "20px 12px" },
	// info/profile/info_profile_actions.style
	{ "infoProfileLabeledPadding", "16px 14px 16px 12px" },
	{ "infoProfileLabeledUsernamePadding", "16px 14px 16px 12px" },
	{ "infoProfilePersonalChannelPadding", "64px 14px 16px 12px" },
	{ "infoChannelMembersIconPosition", "20px 7px" },
	{ "infoEarnCurrencyIconPosition", "20px 5px" },
	{ "infoPersonalChannelIconPosition", "16px 12px" },
	{ "infoPersonalChannelDateSkip", "16px" },
	{ "infoSharedMediaCountButton.iconPosition", "20px 7px" },
	{ "infoSharedMediaCountButton.labelPosition", "24px 12px" },
	// settings/settings.style
	{ "settingsButton.padding", "60px 12px 22px 12px" },
	{ "settingsButtonLight.padding", "60px 12px 22px 12px" },
	{ "settingsButtonRightLabelSpoiler.padding", "60px 12px 22px 12px" },
	{ "settingsChatbotsAdd.padding", "60px 12px 22px 12px" },
	{ "settingsAttentionButtonWithIcon.padding", "60px 12px 22px 12px" },
	{ "settingsButtonDisabledWithIcon.padding", "60px 12px 22px 12px" },
	{ "creditsTopupButton.padding", "60px 12px 22px 12px" },
	// window/window.style
	{ "mainMenuAddAccountButton.padding", "60px 12px 22px 12px" },
	{ "mainMenuAddAccountButton.iconLeft", "22px" },
};

[[nodiscard]] bool UsesDesignVariants(const QString &name) {
	const auto prefix = name + '.';
	for (const auto &entry : kDesignVariants) {
		if (entry.first == name || entry.first.startsWith(prefix)) {
			return true;
		}
	}
	for (const auto &entry : kTelegramValues) {
		if (entry.first == name || entry.first.startsWith(prefix)) {
			return true;
		}
	}
	for (const auto &entry : kFagramValues) {
		if (entry.first == name || entry.first.startsWith(prefix)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] QString OverrideValueCode(
		const QString &condition,
		const QString &value,
		const QString &type,
		const QString &material) {
	const auto pixels = [](const QString &part, QString *code) {
		auto number = false;
		if (part.endsWith("px")) {
			part.chopped(2).toInt(&number);
		}
		if (number) {
			*code = QString("ConvertScale(%1, scale)").arg(part.chopped(2));
		}
		return number;
	};
	auto code = QString();
	auto number = false;
	if (const auto parts = value.split(' '); parts.size() > 1) {
		auto codes = QStringList();
		for (const auto &part : parts) {
			auto partCode = QString();
			if (!pixels(part, &partCode)) {
				return QString();
			}
			codes.push_back(partCode);
		}
		code = codes.join(", ");
		number = true;
	} else if (!pixels(value, &code)) {
		value.toInt(&number);
		if (number) {
			code = value;
		}
	} else {
		number = true;
	}
	if (!number) {
		code = "st::" + value;
	}
	const auto wrapped = material.startsWith('{')
		? (type + material)
		: QString("%1(%2)").arg(type, material);
	return QString("(%1 ? %2(%3) : %4)").arg(condition, type, code, wrapped);
}

[[nodiscard]] QString DesignValueCode(const QString &material, int telegram) {
	return QString("AyuUiSettings::getDesignValue(%1, ConvertScale(%2, scale))").arg(material).arg(telegram);
}

char hexChar(uchar ch) {
	if (ch < 10) {
		return '0' + ch;
	} else if (ch < 16) {
		return 'a' + (ch - 10);
	}
	return '0';
}

char hexSecondChar(char ch) {
	return hexChar((*reinterpret_cast<uchar*>(&ch)) & 0x0F);
}

char hexFirstChar(char ch) {
	return hexChar((*reinterpret_cast<uchar*>(&ch)) >> 4);
}

QString stringToEncodedString(const QString &str) {
	QString result, lineBreak = "\\\n";
	result.reserve(str.size() * 8);
	bool writingHexEscapedCharacters = false, startOnNewLine = false;
	int lastCutSize = 0;
	auto utf = str.toUtf8();
	for (auto ch : utf) {
		if (result.size() - lastCutSize > 80) {
			startOnNewLine = true;
			result.append(lineBreak);
			lastCutSize = result.size();
		}
		if (ch == '\n') {
			writingHexEscapedCharacters = false;
			result.append("\\n");
		} else if (ch == '\t') {
			writingHexEscapedCharacters = false;
			result.append("\\t");
		} else if (ch == '"' || ch == '\\') {
			writingHexEscapedCharacters = false;
			result.append('\\').append(ch);
		} else if (ch < 32 || static_cast<uchar>(ch) > 127) {
			writingHexEscapedCharacters = true;
			result.append("\\x").append(hexFirstChar(ch)).append(hexSecondChar(ch));
		} else {
			if (writingHexEscapedCharacters) {
				writingHexEscapedCharacters = false;
				result.append("\"\"");
			}
			result.append(ch);
		}
	}
	return '"' + (startOnNewLine ? lineBreak : QString()) + result + '"';
}

QString stringToEncodedString(const std::string &str) {
	return stringToEncodedString(QString::fromStdString(str));
}

QString stringToBinaryArray(const std::string &str) {
	QStringList rows, chars;
	chars.reserve(13);
	rows.reserve(1 + (str.size() / 13));
	for (uchar ch : str) {
		if (chars.size() > 12) {
			rows.push_back(chars.join(", "));
			chars.clear();
		}
		chars.push_back(QString("0x") + hexFirstChar(ch) + hexSecondChar(ch));
	}
	if (!chars.isEmpty()) {
		rows.push_back(chars.join(", "));
	}
	return QString("{") + ((rows.size() > 1) ? '\n' : ' ') + rows.join(",\n") + " }";
}

QString pxValueName(int value) {
	QString result = "px";
	if (value < 0) {
		value = -value;
		result += 'm';
	}
	return result + QString::number(value);
}

QString moduleBaseName(const structure::Module &module) {
	auto moduleInfo = QFileInfo(module.filepath());
	auto moduleIsPalette = (moduleInfo.suffix() == "palette");
	return moduleIsPalette ? "palette" : "style_" + moduleInfo.baseName();
}

QString colorFallbackName(structure::Value value) {
	auto copy = value.copyOf();
	if (!copy.isEmpty()) {
		return copy.back();
	}
	return value.Color().fallback;
}

QChar paletteColorPart(uchar part) {
	part = (part & 0x0F);
	if (part >= 10) {
		return QChar('a' + (part - 10));
	}
	return QChar('0' + part);
}

QString paletteColorComponent(uchar value) {
	return QString() + paletteColorPart(value >> 4) + paletteColorPart(value);
}

QString paletteColorValue(const structure::data::color &value) {
	auto result = paletteColorComponent(value.red) + paletteColorComponent(value.green) + paletteColorComponent(value.blue);
	if (value.alpha != 255) result += paletteColorComponent(value.alpha);
	return result;
}

[[nodiscard]] bool IsValueInHeader(structure::Type type) {
	switch (type.tag) {
	case Tag::Int:
	case Tag::Double: return true;
	default: return false;
	}
}

[[nodiscard]] bool IsVariableInHeader(const Variable &variable) {
	return IsValueInHeader(variable.value.type())
		&& !kTelegramValues.contains(variable.name.back())
		&& !kFagramValues.contains(variable.name.back());
}

} // namespace

Generator::Generator(const structure::Module &module, const QString &destBasePath, const common::ProjectInfo &project, bool isPalette)
: module_(module)
, basePath_(destBasePath)
, baseName_(QFileInfo(basePath_).baseName())
, project_(project)
, isPalette_(isPalette) {
}

bool Generator::writeHeader() {
	header_ = std::make_unique<common::CppFile>(basePath_ + ".h", project_);

	header_->include("ui/style/style_core.h").newline();

	if (!writeHeaderRequiredIncludes()) {
		return false;
	}
	if (!writeHeaderStyleNamespace()) {
		return false;
	}
	if (!writeRefsDeclarations()) {
		return false;
	}

	return header_->finalize();
}

bool Generator::writeSource() {
	source_ = std::make_unique<common::CppFile>(basePath_ + ".cpp", project_);

	writeIncludesInSource();

	if (module_.hasVariables()) {
		source_->pushNamespace().newline();
		source_->stream() << "\
bool inited = false;\n\
\n\
class Module_" << baseName_ << " : public style::internal::ModuleBase {\n\
public:\n\
	Module_" << baseName_ << "() { style::internal::registerModule(this); }\n\
\n\
	void start(int scale) override {\n\
		style::internal::init_" << baseName_ << "(scale);\n\
	}\n\
};\n\
Module_" << baseName_ << " registrator;\n";
		if (isPalette_) {
			source_->newline();
			source_->stream() << "style::palette _palette;\n";
		} else {
			if (!writeVariableDefinitions()) {
				return false;
			}
		}
		source_->newline().popNamespace();

		source_->newline().pushNamespace("st");
		if (!writeRefsDefinition()) {
			return false;
		}

		source_->popNamespace().newline().pushNamespace("style");
		if (isPalette_) {
			writeSetPaletteColor();
		}
		source_->pushNamespace("internal").newline();
		if (!writeVariableInit()) {
			return false;
		}
	}

	return source_->finalize();
}

// Empty result means an error.
QString Generator::typeToString(structure::Type type) const {
	switch (type.tag) {
	case Tag::Invalid: return QString();
	case Tag::Int: return "int";
	case Tag::Bool: return "bool";
	case Tag::Double: return "double";
	case Tag::Pixels: return "int";
	case Tag::String: return "QString";
	case Tag::Color: return "style::color";
	case Tag::Point: return "style::point";
	case Tag::Size: return "style::size";
	case Tag::Align: return "style::align";
	case Tag::Margins: return "style::margins";
	case Tag::Font: return "style::font";
	case Tag::Icon: return "style::icon";
	case Tag::Struct: return "style::" + type.name.back();
	}
	return QString();
}

// Empty result means an error.
QString Generator::typeToDefaultValue(structure::Type type) const {
	switch (type.tag) {
	case Tag::Invalid: return QString();
	case Tag::Int: return "0";
	case Tag::Bool: return "false";
	case Tag::Double: return "0.";
	case Tag::Pixels: return "0";
	case Tag::String: return "QString()";
	case Tag::Color: return "{ Qt::Uninitialized }";
	case Tag::Point: return "{ 0, 0 }";
	case Tag::Size: return "{ 0, 0 }";
	case Tag::Align: return "style::al_topleft";
	case Tag::Margins: return "{ 0, 0, 0, 0 }";
	case Tag::Font: return "{ Qt::Uninitialized }";
	case Tag::Icon: return "{ Qt::Uninitialized }";
	case Tag::Struct: {
		if (auto realType = module_.findStruct(type.name)) {
			QStringList fields;
			for (const auto &field : realType->fields) {
				fields.push_back(typeToDefaultValue(field.type));
			}
			return "{ " + fields.join(", ") + " }";
		}
		return QString();
	} break;
	}
	return QString();
}

// Empty result means an error.
QString Generator::valueAssignmentCode(
		structure::Value value,
		bool ignoreCopy,
		const QString& name) const {
	auto result = valueAssignmentCodeMaterial(value, ignoreCopy, name);
	if (result.isEmpty() || name.isEmpty()) {
		return result;
	}
	const auto type = typeToString(value.type());
	if (const auto i = kFagramValues.find(name); i != kFagramValues.end()) {
		auto inner = result;
		if (const auto j = kTelegramValues.find(name); j != kTelegramValues.end()) {
			inner = OverrideValueCode(
				"AyuUiSettings::isTelegramDesign()",
				j->second,
				type,
				result);
		}
		return OverrideValueCode(
			"(AyuUiSettings::designStyle() == AyuUiSettings::DesignStyle::Fagram)",
			i->second,
			type,
			inner);
	} else if (const auto i = kTelegramValues.find(name); i != kTelegramValues.end()) {
		return OverrideValueCode(
			"AyuUiSettings::isTelegramDesign()",
			i->second,
			type,
			result);
	} else if (!kDesignVariants.contains(name)
		&& !ignoreCopy
		&& value.copyOf().isEmpty()
		&& isOverriddenPath(value.inheritedFrom())) {
		// WHY: an inherited field must follow the design value of its parent.
		return "st::" + value.inheritedFrom().join('.');
	}
	return result;
}

bool Generator::isOverriddenPath(const structure::FullName &path) const {
	if (path.isEmpty()) {
		return false;
	} else if (UsesDesignVariants(path.join('.'))) {
		return true;
	}
	const auto variable = module_.findVariable({ path.front() });
	if (!variable) {
		return false;
	}
	const auto *value = &variable->value;
	for (auto i = 1; i < path.size(); ++i) {
		const auto fields = value->Fields();
		if (!fields) {
			return false;
		}
		const auto j = std::find_if(fields->begin(), fields->end(), [&](
				const structure::data::field &field) {
			return !field.variable.name.isEmpty()
				&& (field.variable.name.back() == path[i]);
		});
		if (j == fields->end()) {
			return false;
		}
		value = &j->variable.value;
	}
	return value->copyOf().isEmpty()
		&& isOverriddenPath(value->inheritedFrom());
}

QString Generator::valueAssignmentCodeMaterial(
		structure::Value value,
		bool ignoreCopy,
		const QString& name) const {
	auto copy = value.copyOf();
	if (!ignoreCopy && !copy.isEmpty()) {
		return "st::" + copy.join('.');
	}

	switch (value.type().tag) {
	case Tag::Invalid: return QString();
	case Tag::Int: return QString("%1").arg(value.Int());
	case Tag::Bool: return QString(value.Bool() ? "true" : "false");
	case Tag::Double: return QString("%1").arg(value.Double());
	case Tag::Pixels: {
		if (const auto i = kDesignVariants.find(name); i != kDesignVariants.end() && i->second.size() == 1) {
			return DesignValueCode(pxValueName(value.Int()), i->second[0]);
		}
		if (kWideMultiplicable.contains(name)) {
			return QString("AyuUiSettings::getWideMultiplied(%1, %2)").arg(pxValueName(value.Int())).arg(kWideMultiplicable.at(name));
		}
		return pxValueName(value.Int());
	} break;
	case Tag::String: return QString("QString::fromUtf8(%1)").arg(stringToEncodedString(value.String()));
	case Tag::Color: {
		auto v(value.Color());
		if (v.red == v.green && v.red == v.blue && v.red == 0 && v.alpha == 255) {
			return QString("st::windowFg");
		} else if (v.red == v.green && v.red == v.blue && v.red == 255 && v.alpha == 0) {
			return QString("st::transparent");
		} else {
			common::logError(common::kErrorInternal, "") << "bad color value";
			return QString();
		}
	} break;
	case Tag::Point: {
		auto v(value.Point());
		if (const auto i = kDesignVariants.find(name); i != kDesignVariants.end() && i->second.size() == 2) {
			return QString("{ %1, %2 }").arg(DesignValueCode(pxValueName(v.x), i->second[0]), DesignValueCode(pxValueName(v.y), i->second[1]));
		}
		return QString("{ %1, %2 }").arg(pxValueName(v.x), pxValueName(v.y));
	} break;
	case Tag::Size: {
		auto v(value.Size());
		if (kWideMultiplicable.contains(name)) {
			return QString("{ AyuUiSettings::getWideMultiplied(%1, %3), AyuUiSettings::getWideMultiplied(%2, %3) }").arg(pxValueName(v.width), pxValueName(v.height)).arg(kWideMultiplicable.at(name));
		}
		return QString("{ %1, %2 }").arg(pxValueName(v.width), pxValueName(v.height));
	} break;
	case Tag::Align: return QString("style::al_%1").arg(value.String().c_str());
	case Tag::Margins: {
		auto v(value.Margins());
		if (const auto i = kDesignVariants.find(name); i != kDesignVariants.end() && i->second.size() == 4) {
			return QString("{ %1, %2, %3, %4 }").arg(
				DesignValueCode(pxValueName(v.left), i->second[0]),
				DesignValueCode(pxValueName(v.top), i->second[1]),
				DesignValueCode(pxValueName(v.right), i->second[2]),
				DesignValueCode(pxValueName(v.bottom), i->second[3]));
		}
		return QString("{ %1, %2, %3, %4 }").arg(pxValueName(v.left), pxValueName(v.top), pxValueName(v.right), pxValueName(v.bottom));
	} break;
	case Tag::Font: {
		auto v(value.Font());
		QString family = "0";
		if (!v.family.empty()) {
			auto familyIndex = fontFamilies_.value(v.family, -1);
			if (familyIndex < 0) {
				return QString();
			}
			family = QString("font%1index").arg(familyIndex);
		}
		return QString("{ %1, FontFlags::from_raw(%2), %3 }").arg(pxValueName(v.size)).arg(v.flags).arg(family);
	} break;
	case Tag::Icon: {
		auto v(value.Icon());
		QStringList parts = { "std::in_place" };
		for (const auto &part : v.parts) {
			auto maskIndex = iconMasks_.value(part.filename, -1);
			if (maskIndex < 0) {
				return QString();
			}
			auto color = valueAssignmentCode(part.color);
			auto padding = valueAssignmentCode(part.padding);
			parts.push_back(QString("MonoIcon{ &iconMask%1, %2, %3 }").arg(
				QString::number(maskIndex),
				color,
				padding));
		}
		return QString("{ %1 }").arg(parts.join(", "));
	} break;
	case Tag::Struct: {
		if (!value.Fields()) return QString();

		QStringList fields;
		for (const auto &field : *value.Fields()) {
			const auto fieldName = field.variable.name.isEmpty() ? QString() : field.variable.name.back();
			fields.push_back(valueAssignmentCode(
				field.variable.value,
				false,
				(name.isEmpty() || fieldName.isEmpty()) ? QString() : (name + '.' + fieldName)));
		}
		return "{ " + fields.join(", ") + " }";
	} break;
	}
	return QString();
}

bool Generator::writeHeaderRequiredIncludes() {
	std::function<QString(const Module&, structure::FullName)> findInIncludes = [&](const Module &module, const structure::FullName &name) {
		auto result = QString();
		module.enumIncludes([&](const Module &included) {
			if (Module::findStructInModule(name, included)) {
				result = moduleBaseName(included);
				return false;
			}
			result = findInIncludes(included, name);
			return true;
		});
		return result;
	};

	auto includes = QStringList();
	const auto written = module_.enumStructs([&](const Struct &value) -> bool {
		for (const auto &field : value.fields) {
			if (field.type.tag == structure::TypeTag::Struct) {
				const auto name = field.type.name;
				if (!module_.findStructInModule(name, module_)) {
					const auto base = findInIncludes(module_, name);
					if (base.isEmpty()) {
						return false;
					}
					if (!includes.contains(base)) {
						includes.push_back(base);
					}
				}
			}
		}
		return true;
	});
	if (!written) {
		return false;
	} else if (includes.isEmpty()) {
		return true;
	}
	for (const auto &base : includes) {
		header_->include("styles/" + base + ".h");
	}
	header_->newline();
	return true;
}

bool Generator::writeHeaderStyleNamespace() {
	if (!module_.hasStructs() && !module_.hasVariables()) {
		return true;
	}
	header_->pushNamespace("style");

	if (module_.hasVariables()) {
		header_->pushNamespace("internal").newline();
		header_->stream() << "void init_" << baseName_ << "(int scale);\n\n";
		header_->popNamespace();
	}
	bool wroteForwardDeclarations = writeStructsForwardDeclarations();
	if (module_.hasStructs()) {
		if (!wroteForwardDeclarations) {
			header_->newline();
		}
		if (!writeStructsDefinitions()) {
			return false;
		}
	} else if (isPalette_) {
		if (!wroteForwardDeclarations) {
			header_->newline();
		}
		if (!writePaletteDefinition()) {
			return false;
		}
	}

	header_->popNamespace().newline();
	return true;
}

bool Generator::writePaletteDefinition() {
	header_->stream() << "\
class palette;\n\
class palette_data {\n\
public:\n\
	static constexpr auto kCount = " << (2 + module_.variablesCount()) << ";\n\
	static int32 Checksum();\n\
\n\
	inline constexpr const color &transparent() const { return _colors[0]; }; // special color\n\
	inline constexpr const color &white() const { return _colors[1]; }; // special color\n";

	auto indexInPalette = 2;
	if (!module_.enumVariables([&](const Variable &variable) -> bool {
		auto name = variable.name.back();
		if (variable.value.type().tag != structure::TypeTag::Color) {
			return false;
		}

		auto index = (indexInPalette++);
		header_->stream() << "\tinline constexpr const color &" << name << "() const { return _colors[" << index << "]; };\n";
		return true;
	})) return false;
	const auto count = indexInPalette;

	header_->stream() << "\
\n\
protected:\n\
	void finalize(palette &that);\n\
\n\
	internal::ColorData *data(int index) {\n\
		return reinterpret_cast<internal::ColorData*>(_data) + index;\n\
	}\n\
\n\
	const internal::ColorData *data(int index) const {\n\
		return reinterpret_cast<const internal::ColorData*>(_data) + index;\n\
	}\n\
\n\
	enum class Status {\n\
		Initial,\n\
		Created,\n\
		Loaded,\n\
	};\n\
\n\
	alignas(alignof(internal::ColorData)) char _data[sizeof(internal::ColorData) * kCount];\n\
\n\
	color _colors[kCount] = {\n";
	for (int i = 0; i != count; ++i) {
		header_->stream() << "\t\tdata(" << i << "),\n";
	}
	header_->stream() << "\
	};\n\
	Status _status[kCount] = { Status::Initial };\n\
	bool _ready = false;\n\
\n\
};\n\
\n\
namespace main_palette {\n\
\n\
not_null<const palette*> get();\n\
\n\
struct row {\n\
	QLatin1String name;\n\
	QLatin1String value;\n\
	QLatin1String fallback;\n\
	QLatin1String description;\n\
};\n\
QList<row> data();\n\
\n\
} // namespace main_palette\n\
\n\
namespace internal {\n\
\n\
int GetPaletteIndex(QLatin1String name);\n\
\n\
} // namespace internal\n";

	return true;
}

bool Generator::writeStructsForwardDeclarations() {
	bool hasNoExternalStructs = module_.enumVariables([&](const Variable &value) -> bool {
		if (value.value.type().tag == structure::TypeTag::Struct) {
			if (!module_.findStructInModule(value.value.type().name, module_)) {
				return false;
			}
		}
		return true;
	});
	if (hasNoExternalStructs) {
		return false;
	}

	header_->newline();
	std::set<QString> alreadyDeclaredTypes;
	bool result = module_.enumVariables([&](const Variable &value) -> bool {
		if (value.value.type().tag == structure::TypeTag::Struct) {
			if (!module_.findStructInModule(value.value.type().name, module_)) {
				if (alreadyDeclaredTypes.find(value.value.type().name.back()) == alreadyDeclaredTypes.end()) {
					header_->stream() << "struct " << value.value.type().name.back() << ";\n";
					alreadyDeclaredTypes.emplace(value.value.type().name.back());
				}
			}
		}
		return true;
	});
	header_->newline();
	return result;
}

bool Generator::writeStructsDefinitions() {
	if (!module_.hasStructs()) {
		return true;
	}

	bool result = module_.enumStructs([&](const Struct &value) -> bool {
		header_->stream() << "\
struct " << value.name.back() << " {\n";
		for (auto &field : value.fields) {
			auto type = typeToString(field.type);
			if (type.isEmpty()) {
				return false;
			}
			header_->stream() << "\t" << type << " " << field.name.back() << ";\n";
		}
		header_->stream() << "\
};\n\n";
		return true;
	});

	return result;
}

bool Generator::writeRefsDeclarations() {
	if (!module_.hasVariables()) {
		return true;
	}

	header_->pushNamespace("st");

	if (isPalette_) {
		header_->stream() << "extern const style::color &transparent; // special color\n";
		header_->stream() << "extern const style::color &white; // special color\n";
	}
	bool result = module_.enumVariables([&](const Variable &value) -> bool {
		auto name = value.name.back();
		auto type = typeToString(value.value.type());
		if (type.isEmpty()) {
			return false;
		}

		if (IsVariableInHeader(value)) {
			header_->stream()
				<< "constexpr "
				<< type
				<< " "
				<< name
				<< " = "
				<< valueAssignmentCode(
					value.value,
					IsValueInHeader(value.value.type()))
				<< ";\n";
		} else {
			header_->stream()
				<< "extern const "
				<< type
				<< " &"
				<< name
				<< ";\n";
		}
		return true;
	});

	header_->popNamespace();

	return result;
}

bool Generator::writeIncludesInSource() {
	if (isPalette_) {
		source_->include("ui/style/style_core_palette.h");
		source_->newline();
	}
	if (!module_.hasIncludes()) {
		return true;
	}

	auto includes = QStringList();
	std::function<bool(const Module&)> collector = [&](const Module &module) {
		module.enumIncludes(collector);
		auto base = moduleBaseName(module);
		if (!includes.contains(base)) {
			includes.push_back(base);
		}
		return true;
	};
	auto result = module_.enumIncludes(collector);
	for (const auto &base : includes) {
		source_->include("styles/" + base + ".h");
	}
	const auto ayuIncluded = !module_.enumVariables([=](const Variable &value) -> bool
	{
		for (const auto &name : value.name) {
			if (kWideMultiplicable.contains(name) || UsesDesignVariants(name)) {
				return false;
			}
		}
		return true;
	});
	if (ayuIncluded) {
		source_->include("ayu/ayu_ui_settings.h");
	}
	source_->newline();
	return result;
}

bool Generator::writeVariableDefinitions() {
	if (!module_.hasVariables()) {
		return true;
	}

	source_->newline();
	bool result = module_.enumVariables([&](const Variable &variable) -> bool {
		auto name = variable.name.back();
		auto type = typeToString(variable.value.type());
		if (type.isEmpty()) {
			return false;
		}
		if (!IsVariableInHeader(variable)) {
			source_->stream()
				<< type
				<< " _"
				<< name
				<< " = "
				<< typeToDefaultValue(variable.value.type())
				<< ";\n";
		}
		return true;
	});
	return result;
}

bool Generator::writeRefsDefinition() {
	if (!module_.hasVariables()) {
		return true;
	}

	if (isPalette_) {
		source_->stream() << "const style::color &transparent(_palette.transparent()); // special color\n";
		source_->stream() << "const style::color &white(_palette.white()); // special color\n";
	}
	bool result = module_.enumVariables([&](const Variable &variable) -> bool {
		auto name = variable.name.back();
		auto type = typeToString(variable.value.type());
		if (type.isEmpty()) {
			return false;
		}
		if (IsVariableInHeader(variable)) {
			return true;
		}
		source_->stream() << "const " << type << " &" << name << "(";
		if (isPalette_) {
			source_->stream() << "_palette." << name << "()";
		} else {
			source_->stream() << "_" << name;
		}
		source_->stream() << ");\n";
		return true;
	});
	return result;
}

bool Generator::writeSetPaletteColor() {
	source_->stream() << "\n\
void palette_data::finalize(palette &that) {\n\
	that.compute(0, -1, { 255, 255, 255, 0}); // special color transparent\n\
	that.compute(1, -1, { 255, 255, 255, 255}); // special color white\n";

	QList<structure::FullName> names;
	module_.enumVariables([&](const Variable &variable) -> bool {
		names.push_back(variable.name);
		return true;
	});

	QString dataRows;
	int indexInPalette = 2;
	QByteArray checksumString;
	checksumString.append("&transparent:{ 255, 255, 255, 0 }");
	checksumString.append("&white:{ 255, 255, 255, 255 }");
	auto result = module_.enumVariables([&](const Variable &variable) -> bool {
		auto name = variable.name.back();
		auto index = indexInPalette++;
		paletteIndices_.emplace(name, index);
		if (variable.value.type().tag != structure::TypeTag::Color) {
			return false;
		}
		auto color = variable.value.Color();
		auto fallbackIterator = paletteIndices_.find(colorFallbackName(variable.value));
		auto fallbackIndex = (fallbackIterator == paletteIndices_.end()) ? -1 : fallbackIterator->second;
		auto assignment = QString("{ %1, %2, %3, %4 }").arg(color.red).arg(color.green).arg(color.blue).arg(color.alpha);
		source_->stream() << "\tthat.compute(" << index << ", " << fallbackIndex << ", " << assignment << ");\n";
		checksumString.append(('&' + name + ':' + assignment).toUtf8());

		auto isCopy = !variable.value.copyOf().isEmpty();
		auto colorString = paletteColorValue(color);
		auto fallbackName = QString();
		if (fallbackIndex > 1) {
			auto fallbackVariable = module_.findVariableInModule(names[fallbackIndex - 2], module_);
			if (fallbackVariable && fallbackVariable->value.type().tag == structure::TypeTag::Color) {
				fallbackName = fallbackVariable->name.back();
			}
		}
		auto value = isCopy ? fallbackName : '#' + colorString;
		if (value.isEmpty()) {
			return false;
		}

		dataRows.append("\tresult.push_back({ qstr(\"" + name + "\"), qstr(\"" + value + "\"), qstr(\"" + (isCopy ? QString() : fallbackName) + "\"), qstr(" + stringToEncodedString(variable.description) + ") });\n");
		return true;
	});
	if (!result) {
		return false;
	}
	auto count = indexInPalette;
	auto checksum = base::crc32(checksumString.constData(), checksumString.size());

	source_->stream() << "\n\n";
	for (const auto &[over, under] : kMustBeContrast) {
		const auto overIndex = paletteIndices_.find(over);
		const auto underIndex = paletteIndices_.find(under);
		if (overIndex == paletteIndices_.end() || underIndex == paletteIndices_.end()) {
			return false;
		}
		source_->stream() << "\tinternal::EnsureContrast(*data(" << overIndex->second << "), *data(" << underIndex->second << "));\n";
	}
	source_->stream() << "\
}\n\
\n\
int32 palette_data::Checksum() {\n\
	return " << checksum << ";\n\
}\n";

	source_->newline().pushNamespace("internal").newline();
	source_->stream() << "\
int GetPaletteIndex(QLatin1String name) {\n\
	auto size = name.size();\n\
	auto data = name.data();\n";

	auto tabs = [](int size) {
		return QString(size, '\t');
	};

	enum class UsedCheckType {
		Switch,
		If,
		UpcomingIf,
	};
	auto checkTypes = QVector<UsedCheckType>();
	auto checkLengthHistory = QVector<int>(1, 0);
	auto chars = QString();
	auto tabsUsed = 1;

	// Returns true if at least one check was finished.
	auto finishChecksTillKey = [&](const QString &key) {
		auto result = false;
		while (!chars.isEmpty() && !key.startsWith(chars)) {
			result = true;

			auto wasType = checkTypes.back();
			chars.resize(chars.size() - 1);
			checkTypes.pop_back();
			checkLengthHistory.pop_back();
			if (wasType == UsedCheckType::Switch || wasType == UsedCheckType::If) {
				--tabsUsed;
				if (wasType == UsedCheckType::Switch) {
					source_->stream() << tabs(tabsUsed) << "break;\n";
				}
				if ((!chars.isEmpty() && !key.startsWith(chars)) || key == chars) {
					source_->stream() << tabs(tabsUsed) << "}\n";
				}
			}
		}
		return result;
	};

	// Check if we can use "if" for a check on "charIndex" in "it" (otherwise only "switch")
	auto canUseIfForCheck = [](auto it, auto end, int charIndex) {
		auto key = it->first;
		auto i = it;
		auto keyStart = key.mid(0, charIndex);
		for (++i; i != end; ++i) {
			auto nextKey = i->first;
			if (nextKey.mid(0, charIndex) != keyStart) {
				return true;
			} else if (nextKey.size() > charIndex && nextKey[charIndex] != key[charIndex]) {
				return false;
			}
		}
		return true;
	};

	auto countMinimalLength = [](auto it, auto end, int charIndex) {
		auto key = it->first;
		auto i = it;
		auto keyStart = key.mid(0, charIndex);
		auto result = key.size();
		for (++i; i != end; ++i) {
			auto nextKey = i->first;
			if (nextKey.mid(0, charIndex) != keyStart) {
				break;
			} else if (nextKey.size() > charIndex && result > nextKey.size()) {
				result = nextKey.size();
			}
		}
		return result;
	};

	for (auto i = paletteIndices_.begin(), e = paletteIndices_.end(); i != e; ++i) {
		auto name = i->first;
		auto index = i->second;

		auto weContinueOldSwitch = finishChecksTillKey(name);
		while (chars.size() != name.size()) {
			auto checking = chars.size();

			auto keyChar = name[checking];
			auto usedIfForCheckCount = 0;
			auto minimalLengthCheck = int(countMinimalLength(i, e, checking));
			for (; checking + usedIfForCheckCount != name.size(); ++usedIfForCheckCount) {
				if (!canUseIfForCheck(i, e, checking + usedIfForCheckCount)
					|| countMinimalLength(i, e, checking + usedIfForCheckCount) != minimalLengthCheck) {
					break;
				}
			}
			auto usedIfForCheck = !weContinueOldSwitch && (usedIfForCheckCount > 0);
			auto checkLengthCondition = QString();
			if (weContinueOldSwitch) {
				weContinueOldSwitch = false;
			} else {
				checkLengthCondition = (minimalLengthCheck > checkLengthHistory.back()) ? ("size >= " + QString::number(minimalLengthCheck)) : QString();
				if (!usedIfForCheck) {
					source_->stream() << tabs(tabsUsed) << (checkLengthCondition.isEmpty() ? QString() : ("if (" + checkLengthCondition + ") ")) << "switch (data[" << checking << "]) {\n";
				}
			}
			if (usedIfForCheck) {
				auto conditions = QStringList();
				if (usedIfForCheckCount > 1) {
					conditions.push_back("!memcmp(data + " + QString::number(checking) + ", \"" + name.mid(checking, usedIfForCheckCount) + "\", " + QString::number(usedIfForCheckCount) + ")");
				} else {
					conditions.push_back("data[" + QString::number(checking) + "] == '" + keyChar + "'");
				}
				if (!checkLengthCondition.isEmpty()) {
					conditions.push_front(checkLengthCondition);
				}
				source_->stream() << tabs(tabsUsed) << "if (" << conditions.join(" && ") << ") {\n";
				checkTypes.push_back(UsedCheckType::If);
				for (auto i = 1; i != usedIfForCheckCount; ++i) {
					checkTypes.push_back(UsedCheckType::UpcomingIf);
					chars.push_back(keyChar);
					checkLengthHistory.push_back(std::max(
						minimalLengthCheck,
						checkLengthHistory.back()));
					keyChar = name[checking + i];
				}
			} else {
				source_->stream() << tabs(tabsUsed) << "case '" << keyChar << "':\n";
				checkTypes.push_back(UsedCheckType::Switch);
			}
			++tabsUsed;
			chars.push_back(keyChar);
			checkLengthHistory.push_back(std::max(
				minimalLengthCheck,
				checkLengthHistory.back()));
		}
		source_->stream() << tabs(tabsUsed) << "return (size == " << chars.size() << ") ? " << index << " : -1;\n";
	}
	finishChecksTillKey(QString());

	source_->stream() << "\
\n\
	return -1;\n\
}\n";

	source_->newline().popNamespace().newline();
	source_->stream() << "\
namespace main_palette {\n\
\n\
not_null<const palette*> get() {\n\
	return &_palette;\n\
}\n\
\n\
QList<row> data() {\n\
	auto result = QList<row>();\n\
	result.reserve(" << count << ");\n\
\n\
" << dataRows << "\n\
	return result;\n\
}\n\
\n\
} // namespace main_palette\n\
\n";

	return result;
}

bool Generator::writeVariableInit() {
	if (!module_.hasVariables()) {
		return true;
	}

	if (!collectUniqueValues()) {
		return false;
	}
	bool hasUniqueValues = (!fontFamilies_.isEmpty() || !iconMasks_.isEmpty());
	if (hasUniqueValues) {
		source_->pushNamespace();
		if (!writeFontFamiliesInit()) {
			return false;
		}
		if (!writeIconValues()) {
			return false;
		}
		source_->popNamespace().newline();
	}

	source_->stream() << "\
void init_" << baseName_ << "(int scale) {\n\
	if (inited) return;\n\
	inited = true;\n\n";

	if (module_.hasIncludes()) {
		bool writtenAtLeastOne = false;
		bool result = module_.enumIncludes([&](const Module &module) -> bool {
			if (module.hasVariables()) {
				source_->stream() << "\tinit_" + moduleBaseName(module) + "(scale);\n";
				writtenAtLeastOne = true;
			}
			return true;
		});
		if (!result) {
			return false;
		}
		if (writtenAtLeastOne) {
			source_->newline();
		}
	}

	if (!pxValues_.isEmpty() || !fontFamilies_.isEmpty()) {
		for (auto i = pxValues_.cbegin(), e = pxValues_.cend(); i != e; ++i) {
			const auto value = i.key();
			if (!value) {
				source_->stream() << "\tconstexpr int " << pxValueName(value) << " = 0;\n";
			} else {
				source_->stream() << "\tconst int " << pxValueName(value) << " = ConvertScale(" << value << ", scale);\n";
			}
		}
		if (!fontFamilies_.isEmpty()) {
			source_->stream() << "\tinitFontFamilies();\n";
		}
		source_->newline();
	}

	if (isPalette_) {
		source_->stream() << "\t_palette.finalize();\n";
	} else if (!module_.enumVariables([&](const Variable &variable) -> bool {
		auto name = variable.name.back();
		auto value = valueAssignmentCode(variable.value, false, variable.name.first());
		if (value.isEmpty()) {
			return false;
		}
		if (!IsVariableInHeader(variable)) {
			source_->stream() << "\t_" << name << " = " << value << ";\n";
		}
		return true;
	})) {
		return false;
	}
	source_->stream() << "\
}\n\n";
	return true;
}

bool Generator::writeFontFamiliesInit() {
	if (fontFamilies_.isEmpty()) {
		return true;
	}

	for (auto familyIndex : std::as_const(fontFamilies_)) {
		source_->stream() << "int font" << familyIndex << "index;\n";
	}
	source_->stream() << "void initFontFamilies() {\n";
	for (auto i = fontFamilies_.cbegin(), e = fontFamilies_.cend(); i != e; ++i) {
		auto family = stringToEncodedString(i.key());
		source_->stream() << "\tfont" << i.value() << "index = style::internal::RegisterFontFamily(" << family << ");\n";
	}
	source_->stream() << "}\n\n";
	return true;
}

namespace {

QByteArray iconMaskValueSize(int width, int height) {
	QByteArray result;
	QLatin1String generateTag("GENERATE:");
	result.append(generateTag.data(), generateTag.size());
	QLatin1String sizeTag("SIZE:");
	result.append(sizeTag.data(), sizeTag.size());
	{
		QDataStream stream(&result, QIODevice::Append);
		stream.setVersion(QDataStream::Qt_5_1);
		stream << qint32(width) << qint32(height);
	}
	return result;
}

[[nodiscard]] QString iconMaskSvgPath(const QString &filepath) {
	if (filepath.startsWith("size://")) {
		return QString();
	}
	const auto fileInfo = QFileInfo(filepath);
	const auto path = fileInfo.dir().absoluteFilePath(
		fileInfo.fileName().split('-')[0] + ".svg");
	return QFileInfo(path).exists() ? path : QString();
}

[[nodiscard]] QSize iconMaskSizeModifier(const QString &filepath) {
	auto result = QSize();
	const auto modifiers = QFileInfo(filepath).fileName().split('-').mid(1);
	for (const auto &modifierName : modifiers) {
		if (const auto size = GetSizeModifier(modifierName)) {
			result = *size;
		}
	}
	return result;
}

[[nodiscard]] QString iconVariantPath(
		const QString &filepath,
		const QString &directory) {
	if (filepath.startsWith("size://")) {
		return QString();
	}
	const auto marker = QString("/icons/");
	const auto index = filepath.lastIndexOf(marker);
	if (index < 0) {
		return QString();
	}
	return filepath.left(index)
		+ directory
		+ filepath.mid(index + marker.size());
}

[[nodiscard]] QString iconClassicPath(const QString &filepath) {
	return iconVariantPath(filepath, "/icons_classic/");
}

[[nodiscard]] QString iconFagramPath(const QString &filepath) {
	return iconVariantPath(filepath, "/fa/micons/");
}

[[nodiscard]] bool iconVariantExists(const QString &classicPath) {
	if (classicPath.isEmpty()) {
		return false;
	}
	if (!iconMaskSvgPath(classicPath).isEmpty()) {
		return true;
	}
	const auto fileInfo = QFileInfo(classicPath);
	const auto base = fileInfo.dir().absoluteFilePath(
		fileInfo.fileName().split('-')[0]);
	return QFileInfo(base + ".png").exists()
		&& QFileInfo(base + "@2x.png").exists()
		&& QFileInfo(base + "@3x.png").exists();
}

QByteArray iconMaskValueSvg(QString filepath) {
	QFileInfo fileInfo(filepath);
	auto directory = fileInfo.dir();
	auto nameAndModifiers = fileInfo.fileName().split('-');
	filepath = directory.filePath(nameAndModifiers[0]);
	auto modifiers = nameAndModifiers.mid(1);

	const auto path = filepath + ".svg";
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		common::logError(common::kErrorFileNotOpened, path) << "could not open icon file";
		return {};
	}
	const auto bytes = file.readAll();
	file.close();
	if (!QSvgRenderer(bytes).isValid()) {
		common::logError(common::kErrorFileNotOpened, path) << "invalid svg data";
		return {};
	}
	for (const auto &modifierName : modifiers) {
		if (const auto modifier = GetModifier(modifierName)) {
			common::logError(common::kErrorInternal, filepath) << "modifiers not supported for svg yet";
			return {};
		} else if (!GetSizeModifier(modifierName)) {
			common::logError(common::kErrorInternal, filepath) << "modifier should be valid here, name: " << modifierName.toStdString();
			return {};
		}
	}

	QByteArray result;
	QLatin1String svgTag("SVG:");
	result.reserve(svgTag.size() + bytes.size());
	result.append(svgTag.data(), svgTag.size());
	result.append(bytes);
	return result;
}

QByteArray iconMaskValuePng(QString filepath) {
	QByteArray result;

	QFileInfo fileInfo(filepath);
	auto directory = fileInfo.dir();
	auto nameAndModifiers = fileInfo.fileName().split('-');
	filepath = directory.filePath(nameAndModifiers[0]);
	auto modifiers = nameAndModifiers.mid(1);

	const auto readImage = [&](const QString &postfix) {
		const auto path = filepath + postfix + ".png";
		auto result = QImage(path);
		if (result.isNull()) {
			common::logError(common::kErrorFileNotOpened, path) << "could not open icon file";
			return QImage();
		} else if (result.format() != QImage::Format_RGB32) {
			result = std::move(result).convertToFormat(QImage::Format_RGB32);
		}
		result.setDevicePixelRatio(1.);
		return result;
	};
	auto png1x = readImage("");
	auto png2x = readImage("@2x");
	auto png3x = readImage("@3x");
	if (png1x.isNull() || png2x.isNull() || png3x.isNull()) {
		return result;
	}
	if (png1x.width() * 2 != png2x.width()
		|| png1x.height() * 2 != png2x.height()
		|| png1x.width() * 3 != png3x.width()
		|| png1x.height() * 3 != png3x.height()) {
		common::logError(kErrorBadIconSize, filepath + ".png")
			<< "bad icons size, 1x: "
			<< png1x.width() << "x" << png1x.height()
			<< ", 2x: "
			<< png2x.width() << "x" << png2x.height()
			<< ", 3x: "
			<< png3x.width() << "x" << png3x.height();
		return result;
	}
	for (const auto &modifierName : modifiers) {
		if (const auto modifier = GetModifier(modifierName)) {
			modifier(png1x);
			modifier(png2x);
			modifier(png3x);
		} else if (const auto size = GetSizeModifier(modifierName)) {
			const auto scale = [](QImage &image, QSize size) {
				image = image.scaled(
					size,
					Qt::IgnoreAspectRatio,
					Qt::SmoothTransformation);
			};
			scale(png1x, *size);
			scale(png2x, *size * 2);
			scale(png3x, *size * 3);
		} else {
			common::logError(common::kErrorInternal, filepath) << "modifier should be valid here, name: " << modifierName.toStdString();
			return result;
		}
	}
	QImage composed(png3x.width(), png3x.height() + png2x.height(), QImage::Format_RGB32);
	composed.fill(Qt::black);
	{
		QPainter p(&composed);
		p.drawImage(0, 0, png1x);
		p.drawImage(png1x.width(), 0, png2x);
		p.drawImage(0, png2x.height(), png3x);
	}
	{
		QBuffer buffer(&result);
		composed.save(&buffer, "PNG");
	}
	return result;
}

} // namespace

bool Generator::writeIconValues() {
	if (iconMasks_.isEmpty()) {
		return true;
	}

	// Size variants of one svg share a single embedded copy.
	auto svgDataOwners = QMap<QString, int>();
	auto classicOwners = QSet<int>();
	auto fagramOwners = QSet<int>();
	for (auto i = iconMasks_.cbegin(), e = iconMasks_.cend(); i != e; ++i) {
		const auto filePath = i.key();
		auto maskData = QByteArray();
		if (filePath.startsWith("size://")) {
			const auto dimensions = filePath.mid(7).split(',');
			if (dimensions.size() < 2 || dimensions.at(0).toInt() <= 0 || dimensions.at(1).toInt() <= 0) {
				common::logError(common::kErrorFileNotOpened, filePath) << "bad dimensions";
				return false;
			}
			maskData = iconMaskValueSize(dimensions.at(0).toInt(), dimensions.at(1).toInt());
		} else if (const auto svgPath = iconMaskSvgPath(filePath); !svgPath.isEmpty()) {
			if (svgDataOwners.contains(svgPath)) {
				continue;
			}
			svgDataOwners.insert(svgPath, i.value());
			maskData = iconMaskValueSvg(filePath);
		} else {
			maskData = iconMaskValuePng(filePath);
		}
		if (maskData.isEmpty()) {
			return false;
		}
		source_->stream() << "const uchar iconMask" << i.value() << "Data[] = " << stringToBinaryArray(std::string(maskData.constData(), maskData.size())) << ";\n\n";

		const auto classicPath = iconClassicPath(filePath);
		if (iconVariantExists(classicPath)) {
			auto classicData = iconMaskSvgPath(classicPath).isEmpty()
				? iconMaskValuePng(classicPath)
				: iconMaskValueSvg(classicPath);
			if (classicData.isEmpty()) {
				return false;
			}
			classicOwners.insert(i.value());
			source_->stream() << "const uchar iconMask" << i.value() << "ClassicData[] = " << stringToBinaryArray(std::string(classicData.constData(), classicData.size())) << ";\n\n";
		}

		const auto fagramPath = iconFagramPath(filePath);
		if (iconVariantExists(fagramPath)) {
			auto fagramData = iconMaskSvgPath(fagramPath).isEmpty()
				? iconMaskValuePng(fagramPath)
				: iconMaskValueSvg(fagramPath);
			if (fagramData.isEmpty()) {
				return false;
			}
			fagramOwners.insert(i.value());
			source_->stream() << "const uchar iconMask" << i.value() << "FagramData[] = " << stringToBinaryArray(std::string(fagramData.constData(), fagramData.size())) << ";\n\n";
		}
	}
	for (auto i = iconMasks_.cbegin(), e = iconMasks_.cend(); i != e; ++i) {
		const auto filePath = i.key();
		auto dataIndex = i.value();
		auto sizeArgument = QString();
		if (const auto svgPath = iconMaskSvgPath(filePath); !svgPath.isEmpty()) {
			dataIndex = svgDataOwners.value(svgPath, dataIndex);
			if (const auto size = iconMaskSizeModifier(filePath); !size.isEmpty()) {
				sizeArgument = QString(", { %1, %2 }").arg(size.width()).arg(size.height());
			}
		}
		const auto hasClassic = classicOwners.contains(dataIndex);
		const auto hasFagram = fagramOwners.contains(dataIndex);
		const auto classicName = QString("iconMask%1ClassicData").arg(dataIndex);
		const auto fagramName = QString("iconMask%1FagramData").arg(dataIndex);
		const auto classicArgument = hasFagram
			? QString(", IconMask::Variants{ %1, %2 }").arg(
				hasClassic ? classicName : QString("IconMask::ClassicData()"),
				fagramName)
			: hasClassic
			? (QString(", ") + classicName)
			: QString();
		source_->stream() << "IconMask iconMask" << i.value() << "(iconMask" << dataIndex << "Data" << classicArgument << sizeArgument << ");\n";
	}
	source_->stream() << "\n";
	return true;
}

bool Generator::collectUniqueValues() {
	int fontFamilyIndex = 0;
	int iconMaskIndex = 0;
	std::function<bool(const Variable&)> collector = [this, &collector, &fontFamilyIndex, &iconMaskIndex](const Variable &variable) {
		auto value = variable.value;
		if (!value.copyOf().isEmpty()) {
			return true;
		}

		switch (value.type().tag) {
		case Tag::Invalid:
		case Tag::Int:
		case Tag::Bool:
		case Tag::Double:
		case Tag::String:
		case Tag::Color:
		case Tag::Align: break;
		case Tag::Pixels: pxValues_.insert(value.Int(), true); break;
		case Tag::Point: {
			auto v(value.Point());
			pxValues_.insert(v.x, true);
			pxValues_.insert(v.y, true);
		} break;
		case Tag::Size: {
			auto v(value.Size());
			pxValues_.insert(v.width, true);
			pxValues_.insert(v.height, true);
		} break;
		case Tag::Margins: {
			auto v(value.Margins());
			pxValues_.insert(v.left, true);
			pxValues_.insert(v.top, true);
			pxValues_.insert(v.right, true);
			pxValues_.insert(v.bottom, true);
		} break;
		case Tag::Font: {
			auto v(value.Font());
			pxValues_.insert(v.size, true);
			if (!v.family.empty() && !fontFamilies_.contains(v.family)) {
				fontFamilies_.insert(v.family, ++fontFamilyIndex);
			}
		} break;
		case Tag::Icon: {
			auto v(value.Icon());
			for (auto &part : v.parts) {
				auto p(part.padding.Margins());
				pxValues_.insert(p.left, true);
				pxValues_.insert(p.top, true);
				pxValues_.insert(p.right, true);
				pxValues_.insert(p.bottom, true);
				if (!iconMasks_.contains(part.filename)) {
					iconMasks_.insert(part.filename, ++iconMaskIndex);
				}
			}
		} break;
		case Tag::Struct: {
			auto fields = variable.value.Fields();
			if (!fields) {
				return false;
			}

			for (const auto &field : *fields) {
				if (!collector(field.variable)) {
					return false;
				}
			}
		} break;
		}
		return true;
	};
	return module_.enumVariables(collector);
}

} // namespace style
} // namespace codegen

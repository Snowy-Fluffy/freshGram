// This is the source code of freshGram.
#include "ayu/features/plugins/plugins_ui.h"

#include "lang/lang_keys.h"
#include "ayu/ayu_settings.h"
#include "ayu/features/streamer_mode/streamer_mode.h"
#include "ayu/features/plugins/plugins_action_log.h"
#include "ayu/features/plugins/plugins_data.h"
#include "ayu/features/plugins/plugins_log_view.h"
#include "ayu/features/plugins/plugins_runtime.h"
#include "ayu/features/plugins/plugins_service.h"
#include "data/stickers/data_custom_emoji.h"
#include "ui/dynamic_image.h"
#include "ui/dynamic_thumbnails.h"
#include "ui/emoji_config.h"
#include "ui/power_saving.h"
#include "ui/text/text_custom_emoji.h"
#include "ayu/features/plugins/plugins_transport.h"
#include "ayu/secret/secret_peer.h"
#include "core/application.h"
#include "core/click_handler_types.h"
#include "crl/crl_on_main.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "ui/text/format_values.h"
#include "window/window_controller.h"
#include "ayu/ui/boxes/plugin_install_box.h"
#include "boxes/filters/edit_filter_chats_list.h"
#include "boxes/peer_list_box.h"
#include "ayu/ui/fagram/fagram_nav_drawer.h"
#include "base/flat_map.h"
#include "base/timer.h"
#include "lottie/lottie_icon.h"
#include "base/weak_ptr.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_peer_bot_command.h"
#include "data/data_peer_bot_commands.h"
#include "data/data_user.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "main/main_session.h"
#include "settings/detailed_settings_button.h"
#include "settings/settings_common.h"
#include "styles/style_ayu_icons.h"
#include "styles/style_ayu_styles.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "styles/style_window.h"
#include "core/file_utilities.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/toast/toast.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/text/text_utilities.h"
#include "ui/ui_utility.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/continuous_sliders.h"
#include "ui/widgets/discrete_sliders.h"
#include "ui/widgets/scroll_area.h"
#include "ui/widgets/separate_panel.h"
#include "ui/text/text_entity.h"
#include "ui/basic_click_handlers.h"
#include "window/window_peer_menu.h"
#include "data/data_thread.h"
#include "styles/style_chat_helpers.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/shadow.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/menu/menu_action.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/menu/menu_add_action_callback_factory.h"
#include "ui/widgets/tooltip.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#ifdef FRESHGRAM_PLUGINS
#include "fgpl/folder.h"
#include "fgpl/manager.h"
#include "fgpl/permissions.h"
#include "fgpl/ui_tree.h"
#endif

#include <QtCore/QBuffer>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtGui/QImageReader>
#include <QtSvg/QSvgRenderer>

#include <functional>
#include <map>
#include <set>
#include <tuple>

namespace FreshPlugins {

#ifdef FRESHGRAM_PLUGINS

namespace {

namespace cbor = fgpl::cbor;

constexpr auto kMaxPluginChats = 100;
constexpr auto kLinkEachMs = crl::time(500);
constexpr auto kMaxLinkFields = size_t(16);
constexpr auto kMaxLinkKey = 64;
constexpr auto kMaxLinkValue = 1024;
constexpr auto kSettingsWaitMs = crl::time(5000);
constexpr auto kUncloseableDialogMs = crl::time(15000);

[[nodiscard]] bool HiddenPeer(not_null<const PeerData*> peer) {
	return FreshSecret::IsSecretPeerId(peer->id) || peer->isSelf();
}

constexpr auto kMaxComposerButtons = 3;

struct Entry {
	std::string plugin;
	std::string menuId;
	QString text;
	std::string icon;
	int priority = 0;
};

struct Pages {
	std::map<std::pair<std::string, std::string>, cbor::Value> pages;
	rpl::event_stream<std::pair<std::string, std::string>> changes;
};

[[nodiscard]] Pages &GetPages() {
	static auto result = Pages();
	return result;
}

[[nodiscard]] std::string Language() {
	return Lang::Id().toStdString();
}

[[nodiscard]] cbor::Value Text(const QString &text) {
	return cbor::Value::FromText(text.toStdString());
}

[[nodiscard]] QString Utf8(const std::string &text) {
	return QString::fromStdString(text);
}

[[nodiscard]] std::string AccountOf(not_null<Main::Session*> session) {
	return AccountId(session).toStdString();
}

[[nodiscard]] cbor::Value Number(int64_t value) {
	return cbor::Value::FromInt(value);
}

[[nodiscard]] cbor::Value Flag(bool value) {
	return cbor::Value::FromBool(value);
}

[[nodiscard]] const style::icon *BuiltinIcon(const std::string &name) {
	static const auto icons = std::map<std::string, const style::icon*>{
		{ "add", &st::menuIconAdd },
		{ "archive", &st::menuIconArchive },
		{ "block", &st::menuIconBlock },
		{ "bot", &st::menuIconBot },
		{ "cancel", &st::menuIconCancel },
		{ "chat", &st::menuIconChatBubble },
		{ "chats", &st::menuIconChats },
		{ "clear", &st::menuIconClear },
		{ "collapse", &st::menuIconCollapse },
		{ "commands", &st::menuIconBotCommands },
		{ "copy", &st::menuIconCopy },
		{ "customize", &st::menuIconCustomize },
		{ "delete", &st::menuIconDelete },
		{ "devices", &st::menuIconDevices },
		{ "download", &st::menuIconDownload },
		{ "edit", &st::menuIconEdit },
		{ "emoji", &st::menuIconEmoji },
		{ "expand", &st::menuIconExpand },
		{ "export", &st::menuIconExport },
		{ "file", &st::menuIconFile },
		{ "folder", &st::menuIconShowInFolder },
		{ "font", &st::menuIconFont },
		{ "forward", &st::menuIconForward },
		{ "gif", &st::menuIconGif },
		{ "hide", &st::menuIconUserHide },
		{ "hourglass", &st::menuIconHourglass },
		{ "info", &st::menuIconInfo },
		{ "like", &st::menuIconLike },
		{ "link", &st::menuIconLink },
		{ "lock", &st::menuIconLock },
		{ "mark_read", &st::menuIconMarkRead },
		{ "mute", &st::menuIconMute },
		{ "network", &st::menuIconNetwork },
		{ "night", &st::menuIconNightMode },
		{ "notifications", &st::menuIconNotifications },
		{ "palette", &st::menuIconPalette },
		{ "permissions", &st::menuIconPermissions },
		{ "phone", &st::menuIconPhone },
		{ "photo", &st::menuIconPhoto },
		{ "pin", &st::menuIconPin },
		{ "premium", &st::menuIconPremium },
		{ "profile", &st::menuIconProfile },
		{ "qr", &st::menuIconQrCode },
		{ "reactions", &st::menuIconReactions },
		{ "remove", &st::menuIconRemove },
		{ "reply", &st::menuIconReply },
		{ "report", &st::menuIconReport },
		{ "restore", &st::menuIconRestore },
		{ "schedule", &st::menuIconSchedule },
		{ "search", &st::menuIconSearch },
		{ "select", &st::menuIconSelect },
		{ "send", &st::menuIconSend },
		{ "settings", &st::menuIconSettings },
		{ "share", &st::menuIconShare },
		{ "show", &st::menuIconUserShow },
		{ "silent", &st::menuIconSilent },
		{ "sound_off", &st::menuIconSoundOff },
		{ "sound_on", &st::menuIconSoundOn },
		{ "spoiler", &st::menuIconSpoiler },
		{ "star", &st::menuIconStar },
		{ "stats", &st::menuIconStats },
		{ "stickers", &st::menuIconStickers },
		{ "storage", &st::menuIconStorage },
		{ "timer", &st::menuIconTimer },
		{ "translate", &st::menuIconTranslate },
		{ "unmute", &st::menuIconUnmute },
		{ "unpin", &st::menuIconUnpin },
		{ "users", &st::menuIconGroups },
		{ "zoom_in", &st::menuIconZoomIn },
		{ "zoom_out", &st::menuIconZoomOut },
	};
	const auto i = icons.find(name);
	return (i != icons.end()) ? i->second : nullptr;
}

[[nodiscard]] QImage DecodeRaster(const QByteArray &bytes) {
	constexpr auto kMaxPixels = qint64(4) * 1024 * 1024;
	auto buffer = QBuffer();
	buffer.setData(bytes);
	buffer.open(QIODevice::ReadOnly);
	auto reader = QImageReader(&buffer);
	const auto format = reader.format();
	const auto size = reader.size();
	if ((format != "png" && format != "jpeg")
		|| size.isEmpty()
		|| qint64(size.width()) * size.height() > kMaxPixels) {
		return QImage();
	}
	return reader.read();
}

[[nodiscard]] QImage IconMask(
		const std::string &plugin,
		const std::string &name,
		QSize size) {
	const auto snapshot = Snapshot();
	const auto bytes = (snapshot && !name.empty())
		? snapshot->customIcon(plugin, name)
		: nullptr;
	if (!bytes) {
		return QImage();
	}
	struct Cached {
		std::shared_ptr<const fgpl::cbor::Bytes> bytes;
		QImage mask;
	};
	using Key = std::tuple<std::string, std::string, int, int, int>;
	static auto cache = std::map<Key, Cached>();
	const auto ratio = style::DevicePixelRatio();
	const auto key = Key{ plugin, name, size.width(), size.height(), ratio };
	if (const auto i = cache.find(key); i != cache.end() && i->second.bytes == bytes) {
		return i->second.mask;
	}
	auto image = QImage(size * ratio, QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::transparent);
	const auto data = QByteArray(
		reinterpret_cast<const char*>(bytes->data()),
		qsizetype(bytes->size()));
	auto valid = true;
	{
		auto p = QPainter(&image);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		auto svg = QSvgRenderer(data);
		if (svg.isValid()) {
			const auto box = svg.viewBoxF().isEmpty()
				? QSizeF(svg.defaultSize())
				: svg.viewBoxF().size();
			const auto fitted = box.isEmpty()
				? QSizeF(image.size())
				: box.scaled(QSizeF(image.size()), Qt::KeepAspectRatio);
			svg.render(&p, QRectF(
				QPointF(
					(image.width() - fitted.width()) / 2.,
					(image.height() - fitted.height()) / 2.),
				fitted));
		} else {
			const auto source = DecodeRaster(data).scaled(
				image.size(),
				Qt::KeepAspectRatio,
				Qt::SmoothTransformation);
			valid = !source.isNull();
			if (valid) {
				p.drawImage(
					(image.width() - source.width()) / 2,
					(image.height() - source.height()) / 2,
					source);
			}
		}
	}
	if (!valid) {
		image = QImage();
	} else {
		image.setDevicePixelRatio(ratio);
	}
	if (cache.size() > 256) {
		cache.clear();
	}
	cache[key] = Cached{ bytes, image };
	return image;
}

[[nodiscard]] bool HasCustomIcon(const std::string &plugin, const std::string &name) {
	return !IconMask(plugin, name, st::menuIconBot.size()).isNull();
}

void PaintPluginIcon(
		QPainter &p,
		QPoint position,
		int outerWidth,
		const std::string &plugin,
		const std::string &name,
		const style::icon &fallback,
		QColor color) {
	if (const auto builtin = BuiltinIcon(name)) {
		builtin->paint(p, position, outerWidth, color);
		return;
	}
	const auto mask = IconMask(plugin, name, fallback.size());
	if (mask.isNull()) {
		fallback.paint(p, position, outerWidth, color);
		return;
	}
	auto tinted = QImage(mask.size(), QImage::Format_ARGB32_Premultiplied);
	tinted.setDevicePixelRatio(mask.devicePixelRatio());
	tinted.fill(color);
	{
		auto q = QPainter(&tinted);
		q.setCompositionMode(QPainter::CompositionMode_DestinationIn);
		q.drawImage(0, 0, mask);
	}
	p.drawImage(style::rtlrect(QRect(position, fallback.size()), outerWidth).topLeft(), tinted);
}

class PluginMenuAction final : public Ui::Menu::Action {
public:
	PluginMenuAction(
		not_null<Ui::Menu::Menu*> menu,
		const style::Menu &st,
		const QString &text,
		Fn<void()> callback,
		std::string plugin,
		std::string icon)
	: Action(menu, st, text, std::move(callback), nullptr, nullptr)
	, _st(st)
	, _plugin(std::move(plugin))
	, _icon(std::move(icon)) {
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		Action::paintEvent(e);
		auto p = QPainter(this);
		PaintPluginIcon(
			p,
			_st.itemIconPosition,
			width(),
			_plugin,
			_icon,
			st::menuIconBot,
			st::menuIconColor->c);
	}

private:
	const style::Menu &_st;
	const std::string _plugin;
	const std::string _icon;

};

void AddPluginAction(
		const Ui::Menu::MenuCallback &add,
		const Entry &entry,
		Fn<void()> handler) {
	if (const auto builtin = BuiltinIcon(entry.icon)) {
		add(entry.text, std::move(handler), builtin);
	} else if (HasCustomIcon(entry.plugin, entry.icon)) {
		add({
			.text = entry.text,
			.handler = handler,
			.icon = &st::menuIconBot,
			.make = [=](not_null<Ui::PopupMenu*> menu) {
				return base::unique_qptr<Ui::Menu::ItemBase>(
					base::make_unique_q<PluginMenuAction>(
						menu->menu(),
						menu->st().menu,
						entry.text,
						handler,
						entry.plugin,
						entry.icon));
			},
		});
	} else {
		add(entry.text, std::move(handler), &st::menuIconBot);
	}
}

// peer:<id> and emoji:<id>, or nothing when this plugin may not show it.
[[nodiscard]] std::shared_ptr<Ui::DynamicImage> RichIconImage(
		const std::string &plugin,
		const std::string &name) {
	const auto colon = name.find(':');
	const auto session = Core::App().maybePrimarySession();
	if (colon == std::string::npos || !session) {
		return nullptr;
	}
	const auto kind = name.substr(0, colon);
	const auto id = uint64(std::strtoull(name.c_str() + colon + 1, nullptr, 10));
	if (kind == "emoji") {
		return Ui::MakeEmojiThumbnail(
			&session->data(),
			Data::SerializeCustomEmojiId(DocumentId(id)));
	} else if (kind != "peer") {
		return nullptr;
	}
	const auto snapshot = Snapshot();
	const auto grant = snapshot
		? snapshot->grantsOf(plugin, AccountOf(session))
		: std::nullopt;
	if (!grant
		|| !(grant->granted.contains("chat.info") || grant->granted.contains("chats.list"))
		|| (grant->chats && !grant->chats->contains(int64_t(id)))
		|| int64_t(id) == fgpl::api::kServiceChat
		|| AyuSettings::getInstance().streamerMode()) {
		return nullptr;
	}
	const auto peer = session->data().peerLoaded(PeerId(id));
	if (!peer || HiddenPeer(peer)) {
		return nullptr;
	}
	return Ui::MakeUserpicThumbnail(peer);
}

void AddButtonIcon(
		not_null<Ui::RpWidget*> button,
		const style::SettingsButton &st,
		const std::string &plugin,
		const std::string &name,
		std::optional<int> left = std::nullopt) {
	const auto icon = Ui::CreateChild<Ui::RpWidget>(button.get());
	icon->setAttribute(Qt::WA_TransparentForMouseEvents);
	icon->resize(st::menuIconBot.size());
	button->sizeValue() | rpl::on_next([=](QSize size) {
		icon->moveToLeft(left.value_or(st.iconLeft), (size.height() - icon->height()) / 2);
	}, icon->lifetime());
	if (const auto image = RichIconImage(plugin, name)) {
		const auto held = icon->lifetime().make_state<std::shared_ptr<Ui::DynamicImage>>(image);
		image->subscribeToUpdates([=] { icon->update(); });
		icon->paintOn([=](QPainter &p) {
			const auto side = icon->width();
			p.drawImage(QRect(0, 0, side, side), (*held)->image(side));
		});
		icon->show();
		return;
	}
	icon->paintOn([=](QPainter &p) {
		PaintPluginIcon(p, QPoint(), icon->width(), plugin, name, st::menuIconBot, st::menuIconColor->c);
	});
	icon->show();
}

[[nodiscard]] fgpl::MenuContext ContextOf(
		PeerData *peer,
		HistoryItem *item = nullptr) {
	auto result = fgpl::MenuContext();
	if (peer) {
		result.chatType = PeerKind(peer);
	}
	if (item) {
		result.out = item->out();
		result.media = MessageMediaKind(item);
		result.hasText = !item->originalText().text.isEmpty();
		result.forwarded = item->Has<HistoryMessageForwarded>();
	}
	return result;
}

[[nodiscard]] std::string MenuKey(
		const std::string &plugin,
		const std::string &surface,
		const std::string &menuId) {
	return plugin + '|' + surface + '|' + menuId;
}

// Items of the surface that fit the chat and every one of the messages.
[[nodiscard]] std::vector<Entry> EntriesFor(
		not_null<Main::Session*> session,
		const char *surface,
		PeerData *peer = nullptr,
		const std::vector<fgpl::MenuContext> &contexts = {}) {
	auto result = std::vector<Entry>();
	const auto snapshot = Snapshot();
	if (!snapshot) {
		return result;
	} else if (peer
		&& (HiddenPeer(peer)
			|| int64_t(peer->id.value) == fgpl::api::kServiceChat)) {
		return result;
	}
	const auto &settings = AyuSettings::getInstance();
	const auto &hidden = settings.pluginMenuHidden();
	for (const auto &plugin : snapshot->contributions(AccountOf(session), Language())) {
		if (peer) {
			const auto grant = snapshot->grantsOf(plugin.id, AccountOf(session));
			if (grant
				&& grant->chats
				&& !grant->chats->contains(int64_t(peer->id.value))) {
				continue;
			}
		}
		for (const auto &menu : plugin.menus) {
			if (menu.surface != surface) {
				continue;
			} else if (ranges::contains(hidden, MenuKey(plugin.id, menu.surface, menu.id))) {
				continue;
			} else if (!menu.when.empty()) {
				const auto fits = contexts.empty()
					? fgpl::Matches(menu.when, ContextOf(peer))
					: ranges::all_of(contexts, [&](const fgpl::MenuContext &context) {
						return fgpl::Matches(menu.when, context);
					});
				if (!fits) {
					continue;
				}
			}
			result.push_back({
				plugin.id,
				menu.id,
				tr::fresh_PluginBadge(
					tr::now,
					lt_title,
					Utf8(menu.title),
					lt_plugin,
					Utf8(plugin.name)),
				menu.icon,
				menu.priority,
			});
		}
	}
	std::stable_sort(result.begin(), result.end(), [](const Entry &a, const Entry &b) {
		return a.priority > b.priority;
	});
	if (const auto &order = settings.pluginMenuOrder(); !order.empty()) {
		const auto rank = [&](const Entry &entry) {
			return std::find(
				order.begin(),
				order.end(),
				MenuKey(entry.plugin, surface, entry.menuId)) - order.begin();
		};
		std::stable_sort(result.begin(), result.end(), [&](const Entry &a, const Entry &b) {
			return rank(a) < rank(b);
		});
	}
	return result;
}

void Send(
		not_null<Main::Session*> session,
		const std::string &plugin,
		cbor::Value event) {
	if (!Running()) {
		::Ui::Toast::Show(tr::fresh_PluginNotRunning(tr::now));
		return;
	}
	const auto account = AccountOf(session);
	Post([=, event = std::move(event)](not_null<fgpl::PluginManager*> manager) {
		if (!manager->send(plugin, account, event)) {
			crl::on_main([] {
				::Ui::Toast::Show(tr::fresh_PluginNotRunning(tr::now));
			});
		}
	}, false);
}

[[nodiscard]] cbor::Value ClickEvent(
		const char *surface,
		const std::string &menuId,
		PeerData *peer,
		HistoryItem *item,
		MsgId topicRootId = MsgId(),
		MsgId replyToId = MsgId(),
		bool rightClick = false) {
	auto map = cbor::Map();
	map.push_back({ "type", cbor::Value::FromText("menu.click") });
	map.push_back({ "surface", cbor::Value::FromText(surface) });
	map.push_back({ "id", cbor::Value::FromText(menuId) });
	if (rightClick) {
		map.push_back({ "button", cbor::Value::FromText("right") });
	}
	if (peer) {
		map.push_back({ "chat", Number(int64_t(peer->id.value)) });
		map.push_back({ "secret", Flag(FreshSecret::IsSecretPeerId(peer->id)) });
		map.push_back({ "self", Flag(peer->isSelf()) });
	}
	if (topicRootId) {
		map.push_back({ "topic", Number(topicRootId.bare) });
	}
	if (replyToId) {
		map.push_back({ "reply_to", Number(replyToId.bare) });
	}
	if (item) {
		if (const auto topic = item->topicRootId()) {
			map.push_back({ "topic", Number(topic.bare) });
		}
		map.push_back({ "message", Number(item->id.bare) });
		map.push_back({ "from", Number(int64_t(item->from()->id.value)) });
		map.push_back({ "text", Text(item->originalText().text) });
	}
	return cbor::Value::FromMap(std::move(map));
}

[[nodiscard]] const cbor::Value *PageOf(
		const std::string &id,
		const std::string &account) {
	const auto &pages = GetPages().pages;
	const auto i = pages.find({ id, account });
	return (i != pages.end()) ? &i->second : nullptr;
}

[[nodiscard]] QString TextOf(const cbor::Value &item, const char *name) {
	const auto field = item.find(name);
	return (field && field->asText()) ? Utf8(*field->asText()) : QString();
}

void SendSetting(
		not_null<Main::Session*> session,
		const std::string &plugin,
		const char *type,
		const std::string &itemId,
		std::optional<cbor::Value> value,
		const std::string &window = std::string()) {
	auto map = cbor::Map();
	map.push_back({ "type", cbor::Value::FromText(type) });
	map.push_back({ "id", cbor::Value::FromText(itemId) });
	if (!window.empty()) {
		map.push_back({ "window", cbor::Value::FromText(window) });
	}
	if (value) {
		map.push_back({ "value", std::move(*value) });
	}
	Send(session, plugin, cbor::Value::FromMap(std::move(map)));
}

[[nodiscard]] const cbor::Array &ArrayOf(const cbor::Value &item, const char *name) {
	static const auto empty = cbor::Array();
	const auto field = item.find(name);
	return (field && field->asArray()) ? *field->asArray() : empty;
}

void Flatten(const cbor::Value &item, std::vector<const cbor::Value*> &out) {
	out.push_back(&item);
	const auto type = TextOf(item, "type");
	if (type == u"row"_q || type == u"column"_q || type == u"card"_q) {
		for (const auto &child : ArrayOf(item, "items")) {
			Flatten(child, out);
		}
	} else if (type == u"tabs"_q) {
		for (const auto &tab : ArrayOf(item, "tabs")) {
			for (const auto &child : ArrayOf(tab, "items")) {
				Flatten(child, out);
			}
		}
	}
}

[[nodiscard]] std::vector<const cbor::Value*> Flattened(const cbor::Value &page) {
	auto result = std::vector<const cbor::Value*>();
	for (const auto &item : ArrayOf(page, "items")) {
		Flatten(item, result);
	}
	return result;
}

struct Page {
	QString structure;
	std::vector<Fn<void(const cbor::Value &item)>> update;
	std::vector<Fn<void()>> flush;
	std::map<std::string, QPointer<QWidget>> aliases;
	rpl::lifetime lifetime;

	void apply(const cbor::Value &page) {
		const auto list = Flattened(page);
		for (auto i = size_t(0); i != list.size() && i != update.size(); ++i) {
			if (update[i]) {
				update[i](*list[i]);
			}
		}
	}
	void flushAll() {
		for (const auto &callback : flush) {
			callback();
		}
	}
};

[[nodiscard]] bool FlagOf(const cbor::Value &item, const char *name) {
	const auto field = item.find(name);
	return field && field->asBool().value_or(false);
}

[[nodiscard]] int64_t IntOf(const cbor::Value &item, const char *name) {
	const auto field = item.find(name);
	return (field && field->asInt()) ? *field->asInt() : 0;
}

[[nodiscard]] QString StructureOf(const cbor::Value &page, bool withButtons = true) {
	auto result = QStringList();
	for (const auto item : Flattened(page)) {
		const auto type = TextOf(*item, "type");
		auto shape = QString();
		if (type == u"slider"_q) {
			shape = u"/%1/%2/%3"_q
				.arg(IntOf(*item, "min"))
				.arg(IntOf(*item, "max"))
				.arg(IntOf(*item, "step"));
		} else if (type == u"row"_q || type == u"column"_q || type == u"card"_q) {
			shape = u"/n%1/"_q.arg(int(ArrayOf(*item, "items").size())) + TextOf(*item, "title");
		} else if (type == u"tabs"_q) {
			for (const auto &tab : ArrayOf(*item, "tabs")) {
				shape += u"/%1:%2:%3"_q
					.arg(TextOf(tab, "id"))
					.arg(TextOf(tab, "label"))
					.arg(int(ArrayOf(tab, "items").size()));
			}
		} else if (type == u"list"_q) {
			for (const auto &entry : ArrayOf(*item, "items")) {
				shape += '/' + TextOf(entry, "id") + ':' + TextOf(entry, "icon");
			}
		} else if (type == u"table"_q) {
			shape = u"/%1x%2"_q
				.arg(int(ArrayOf(*item, "columns").size()))
				.arg(int(ArrayOf(*item, "rows").size()));
		}
		result.push_back(type
			+ '/' + TextOf(*item, "id")
			+ (FlagOf(*item, "multiline") ? u"/m"_q : QString())
			+ (FlagOf(*item, "password") ? u"/p"_q : QString())
			+ (TextOf(*item, "placeholder").isEmpty() ? QString() : u"/ph"_q)
			+ '/' + TextOf(*item, "icon")
			+ '/' + TextOf(*item, "style")
			+ shape);
	}
	const auto buttons = withButtons ? page.find("buttons") : nullptr;
	for (const auto &button : (buttons && buttons->asArray()) ? *buttons->asArray() : cbor::Array()) {
		result.push_back(u"buttons/"_q + TextOf(button, "id") + '/' + TextOf(button, "label")
			+ '/' + TextOf(button, "style"));
	}
	return result.join('\n');
}

[[nodiscard]] QString ChatName(base::weak_ptr<Main::Session> weak, int64_t id) {
	const auto session = weak.get();
	const auto peer = (session && id)
		? session->data().peerLoaded(PeerId(uint64(id)))
		: nullptr;
	return peer
		? peer->name()
		: id
		? (u"#"_q + QString::number(id))
		: tr::fresh_PluginChatNone(tr::now);
}

void AddProgress(
		not_null<Ui::VerticalLayout*> content,
		rpl::producer<int> value) {
	const auto bar = content->add(
		object_ptr<Ui::RpWidget>(content),
		st::boxRowPadding);
	bar->resize(bar->width(), st::lineWidth * 4);
	const auto current = bar->lifetime().make_state<rpl::variable<int>>(std::move(value));
	current->changes() | rpl::on_next([=] {
		bar->update();
	}, bar->lifetime());
	bar->paintOn([=](QPainter &p) {
		auto hq = PainterHighQualityEnabler(p);
		const auto radius = bar->height() / 2.;
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(bar->rect(), radius, radius);
		const auto percent = current->current();
		if (percent > 0) {
			p.setBrush(st::windowBgActive);
			p.drawRoundedRect(
				QRect(0, 0, bar->width() * std::min(percent, 100) / 100, bar->height()),
				radius,
				radius);
		}
	});
	Ui::AddSkip(content);
}

[[nodiscard]] const style::SettingsButton &RowStyle(
		const QString &icon,
		const QString &style) {
	const auto withIcon = !icon.isEmpty();
	return (style == u"danger"_q)
		? (withIcon ? st::settingsAttentionButtonWithIcon : st::settingsAttentionButton)
		: (style == u"primary"_q)
		? (withIcon ? st::settingsButtonLight : st::settingsButtonLightNoIcon)
		: (withIcon ? st::settingsButton : st::settingsButtonNoIcon);
}

[[nodiscard]] style::margins TextPadding(const style::SettingsButton &st) {
	return style::margins(st.padding.left(), 0, st.padding.right(), 0);
}

enum class Target {
	Settings,
	Dialog,
	Layer,
	Panel,
};

[[nodiscard]] bool ButtonsInline(Target target) {
	return (target == Target::Settings) || (target == Target::Panel);
}

[[nodiscard]] const char *ChangeType(Target target) {
	return (target == Target::Settings)
		? "settings.change"
		: (target == Target::Dialog)
		? "dialog.change"
		: "window.change";
}

[[nodiscard]] const char *ClickType(Target target) {
	return (target == Target::Settings)
		? "settings.click"
		: (target == Target::Dialog)
		? "dialog.click"
		: "window.click";
}

[[nodiscard]] const char *LongClickType(Target target) {
	return (target == Target::Settings)
		? "settings.long_click"
		: (target == Target::Dialog)
		? "dialog.long_click"
		: "window.long_click";
}

// Keeps what fits the mask (# a digit, A a letter, * anything) and writes its fixed characters.
[[nodiscard]] QString ApplyMask(const QString &mask, const QString &input) {
	auto result = QString();
	auto at = 0;
	for (auto i = 0; i != mask.size(); ++i) {
		const auto rule = mask[i];
		if (rule != '#' && rule != 'A' && rule != '*') {
			if (at >= input.size()) {
				break;
			} else if (input[at] == rule) {
				++at;
			}
			result += rule;
			continue;
		}
		auto found = false;
		while (at < input.size()) {
			const auto ch = input[at++];
			const auto fits = (rule == '#')
				? (ch >= '0' && ch <= '9')
				: (rule == 'A')
				? ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'))
				: !ch.isNull();
			if (fits) {
				result += ch;
				found = true;
				break;
			}
		}
		if (!found) {
			break;
		}
	}
	return result;
}

[[nodiscard]] const style::FlatLabel &TextLabelStyle(const QString &style) {
	return (style == u"title"_q)
		? st::boxTitle
		: (style == u"subtitle"_q)
		? st::defaultSubsectionTitle
		: (style == u"muted"_q)
		? st::boxDividerLabel
		: st::boxLabel;
}

void ApplyTextColor(not_null<Ui::FlatLabel*> label, const QString &style) {
	if (style == u"accent"_q) {
		label->setTextColorOverride(st::windowActiveTextFg->c);
	} else if (style == u"danger"_q) {
		label->setTextColorOverride(st::boxTextFgError->c);
	}
}

[[nodiscard]] QImage DecodeImage(
		const QByteArray &bytes,
		const QString &kind,
		QSize want) {
	if (kind == u"svg"_q || kind == u"lottie"_q) {
		if (want.isEmpty() || want.width() > 512 || want.height() > 512) {
			return QImage();
		}
		const auto ratio = style::DevicePixelRatio();
		auto result = QImage(want * ratio, QImage::Format_ARGB32_Premultiplied);
		result.setDevicePixelRatio(ratio);
		result.fill(Qt::transparent);
		if (kind == u"svg"_q) {
			auto renderer = QSvgRenderer(bytes);
			if (!renderer.isValid()) {
				return QImage();
			}
			auto p = QPainter(&result);
			renderer.render(&p, QRectF(QPointF(), QSizeF(want)));
			return result;
		}
		const auto icon = Lottie::MakeIcon({ .json = bytes, .sizeOverride = want });
		if (!icon || !icon->valid()) {
			return QImage();
		}
		return icon->frame().convertToFormat(QImage::Format_ARGB32_Premultiplied);
	}
	return DecodeRaster(bytes);
}

[[nodiscard]] QByteArray BytesOf(const cbor::Value &item, const char *name) {
	const auto field = item.find(name);
	const auto bytes = field ? field->asBytes() : nullptr;
	return bytes
		? QByteArray(reinterpret_cast<const char*>(bytes->data()), int(bytes->size()))
		: QByteArray();
}

struct SubPage {
	cbor::Value item;
	rpl::event_stream<> changed;
	QString reveal;
};

[[nodiscard]] const cbor::Value *SubPageWithAlias(
		const cbor::Value &page,
		const QString &alias) {
	const auto has = [&](const cbor::Value &item, const auto &self) -> bool {
		for (const auto flat : Flattened(item)) {
			if (TextOf(*flat, "alias") == alias) {
				return true;
			} else if (TextOf(*flat, "type") == u"page"_q && self(*flat, self)) {
				return true;
			}
		}
		return false;
	};
	for (const auto flat : Flattened(page)) {
		if (TextOf(*flat, "type") == u"page"_q && has(*flat, has)) {
			return flat;
		}
	}
	return nullptr;
}

void FillSubPageBox(
	not_null<Ui::GenericBox*> box,
	not_null<Window::SessionController*> controller,
	base::weak_ptr<Main::Session> weak,
	std::string plugin,
	std::shared_ptr<SubPage> sub,
	Target target,
	std::string window);

[[nodiscard]] std::shared_ptr<Page> BuildSettingsContent(
		not_null<Ui::VerticalLayout*> root,
		not_null<Window::SessionController*> controller,
		base::weak_ptr<Main::Session> weak,
		const std::string &plugin,
		const cbor::Value &page,
		Target target,
		const std::string &window) {
	enum class Last {
		None,
		Row,
		Block,
		Section,
	};
	auto content = root;
	auto result = std::make_shared<Page>();
	result->structure = StructureOf(page, ButtonsInline(target));
	const auto raw = result.get();
	const auto change = ChangeType(target);
	const auto click = ClickType(target);
	auto last = Last::None;
	const auto space = [&](Last next) {
		if (last == Last::None) {
			Ui::AddSkip(content, st::defaultVerticalListSkip);
		} else if (last != next || next == Last::Block) {
			Ui::AddSkip(content);
		}
		last = next;
	};
	const auto addRow = [&](
			rpl::producer<QString> text,
			const QString &icon,
			const QString &style,
			std::optional<rpl::producer<QString>> right = std::nullopt) {
		space(Last::Row);
		const auto &st = RowStyle(icon, style);
		const auto name = icon.toStdString();
		const auto builtin = BuiltinIcon(name);
		auto descriptor = Settings::IconDescriptor{ builtin };
		const auto button = right
			? Settings::AddButtonWithLabel(
				content,
				std::move(text),
				std::move(*right),
				st,
				std::move(descriptor))
			: Settings::AddButtonWithIcon(
				content,
				std::move(text),
				st,
				std::move(descriptor));
		if (!icon.isEmpty() && !builtin) {
			AddButtonIcon(button, st, plugin, name);
		}
		return button;
	};
	// A right click sends long_click for an item that asked for it, and offers its link.
	const auto attachMenu = [&](not_null<Ui::RpWidget*> widget, const cbor::Value &item) {
		const auto entryId = TextOf(item, "id").toStdString();
		const auto longClick = FlagOf(item, "long_click");
		const auto alias = TextOf(item, "alias");
		const auto linked = !alias.isEmpty() && (target == Target::Settings);
		if (!longClick && !linked) {
			return;
		} else if (linked) {
			raw->aliases[alias.toStdString()] = QPointer<QWidget>(widget.get());
		}
		const auto link = u"tg://ayuplugin?id="_q + Utf8(plugin) + u"&alias="_q + alias;
		const auto menu = raw->lifetime.make_state<base::unique_qptr<Ui::PopupMenu>>();
		widget->events(
		) | rpl::filter([](not_null<QEvent*> event) {
			return event->type() == QEvent::ContextMenu;
		}) | rpl::on_next([=](not_null<QEvent*> event) {
			event->accept();
			if (longClick) {
				if (const auto strong = weak.get()) {
					SendSetting(strong, plugin, LongClickType(target), entryId, std::nullopt, window);
				}
			}
			if (linked) {
				*menu = base::make_unique_q<Ui::PopupMenu>(widget, st::popupMenuWithIcons);
				(*menu)->addAction(tr::lng_context_copy_link(tr::now), [=] {
					QGuiApplication::clipboard()->setText(link);
				}, &st::menuIconCopy);
				(*menu)->popup(QCursor::pos());
			}
		}, widget->lifetime());
	};
	const auto addHint = [&](
			const cbor::Value &item,
			const style::SettingsButton &st) -> Fn<void(const cbor::Value &)> {
		static const auto interactive = std::set<QString>{
			u"toggle"_q, u"button"_q, u"input"_q, u"slider"_q, u"chat"_q, u"select"_q,
			u"page"_q,
		};
		if (!interactive.contains(TextOf(item, "type"))) {
			return nullptr;
		}
		const auto wrap = content->add(
			object_ptr<Ui::SlideWrap<Ui::FlatLabel>>(
				content,
				object_ptr<Ui::FlatLabel>(content, TextOf(item, "hint"), st::boxDividerLabel),
				TextPadding(st) + style::margins(0, 0, 0, st::defaultVerticalListSkip)));
		wrap->toggle(!TextOf(item, "hint").isEmpty(), anim::type::instant);
		return crl::guard(wrap, [=](const cbor::Value &now) {
			const auto text = TextOf(now, "hint");
			wrap->entity()->setText(text);
			wrap->toggle(!text.isEmpty(), anim::type::instant);
		});
	};
	const auto withHint = [](
			Fn<void(const cbor::Value &)> main,
			Fn<void(const cbor::Value &)> hint) -> Fn<void(const cbor::Value &)> {
		if (!hint) {
			return main;
		}
		return [=](const cbor::Value &now) {
			if (main) {
				main(now);
			}
			hint(now);
		};
	};
	auto buildItems = std::function<void(
		not_null<Ui::VerticalLayout*>,
		const cbor::Array &)>();
	const auto nest = [&](not_null<Ui::VerticalLayout*> layout, const cbor::Array &list) {
		const auto outerLast = last;
		last = Last::None;
		buildItems(layout, list);
		last = outerLast;
	};
	buildItems = [&](not_null<Ui::VerticalLayout*> layout, const cbor::Array &list) {
		const auto outerContent = content;
		content = layout;
		for (const auto &item : list) {
			const auto type = TextOf(item, "type");
			const auto itemId = TextOf(item, "id").toStdString();
			const auto icon = TextOf(item, "icon").isEmpty()
				? ((type == u"link"_q)
					? u"link"_q
					: (type == u"chat"_q)
					? u"chats"_q
					: QString())
				: TextOf(item, "icon");
			const auto &rowSt = RowStyle(icon, TextOf(item, "style"));
			const auto label = raw->lifetime.make_state<rpl::variable<QString>>(
				TextOf(item, "label"));
			const auto send = [=](const char *kind, std::optional<cbor::Value> value) {
				if (const auto strong = weak.get()) {
					SendSetting(strong, plugin, kind, itemId, std::move(value), window);
				}
			};
			auto update = Fn<void(const cbor::Value &)>();
			if (type == u"text"_q) {
				space(Last::Block);
				const auto textStyle = TextOf(item, "style");
				const auto text = content->add(
					object_ptr<Ui::FlatLabel>(content, TextOf(item, "text"), TextLabelStyle(textStyle)),
					TextPadding(st::settingsButtonNoIcon));
				text->setSelectable(true);
				ApplyTextColor(text, textStyle);
				update = crl::guard(text, [=](const cbor::Value &now) {
					text->setText(TextOf(now, "text"));
				});
			} else if (type == u"code"_q) {
				space(Last::Block);
				const auto text = content->add(
					object_ptr<Ui::FlatLabel>(content, st::boxLabel),
					TextPadding(st::settingsButtonNoIcon));
				text->setSelectable(true);
				const auto show = [=](const QString &value) {
					text->setMarkedText({
						.text = value,
						.entities = { EntityInText(EntityType::Pre, 0, int(value.size())) },
					});
				};
				show(TextOf(item, "text"));
				update = crl::guard(text, [=](const cbor::Value &now) {
					show(TextOf(now, "text"));
				});
			} else if (type == u"header"_q) {
				if (last != Last::None) {
					Ui::AddSkip(content);
				}
				last = Last::Section;
				*label = TextOf(item, "text");
				Ui::AddSubsectionTitle(content, label->value());
				update = [=](const cbor::Value &now) {
					*label = TextOf(now, "text");
				};
			} else if (type == u"divider"_q) {
				if (last != Last::None) {
					Ui::AddSkip(content);
					Ui::AddDivider(content);
				}
				last = Last::Section;
			} else if (type == u"link"_q) {
				const auto url = raw->lifetime.make_state<QString>(TextOf(item, "url"));
				const auto host = raw->lifetime.make_state<rpl::variable<QString>>(
					QUrl(*url).host());
				const auto button = addRow(
					label->value(),
					icon,
					QString(),
					host->value());
				button->addClickHandler([=] {
					HiddenUrlClickHandler::Open(
						*url,
						QVariant::fromValue(ClickHandlerContext{
							.sessionWindow = base::make_weak(controller),
						}));
				});
				update = crl::guard(button, [=](const cbor::Value &now) {
					*label = TextOf(now, "label");
					*url = TextOf(now, "url");
					*host = QUrl(*url).host();
				});
			} else if (type == u"progress"_q) {
				space(Last::Block);
				const auto percent = raw->lifetime.make_state<rpl::variable<int>>(
					int(IntOf(item, "value")));
				const auto title = Settings::AddButtonWithLabel(
					content,
					label->value(),
					percent->value() | rpl::map([](int value) {
						return (value < 0) ? QString() : (QString::number(value) + '%');
					}),
					st::settingsButtonNoIcon);
				title->setAttribute(Qt::WA_TransparentForMouseEvents);
				AddProgress(content, percent->value());
				update = [=](const cbor::Value &now) {
					*label = TextOf(now, "label");
					*percent = int(IntOf(now, "value"));
				};
			} else if (type == u"toggle"_q) {
				const auto button = addRow(label->value(), icon, QString());
				attachMenu(button, item);
				const auto on = button->lifetime().make_state<rpl::variable<bool>>(
					FlagOf(item, "value"));
				button->toggleOn(on->value(), true);
				button->setDisabled(FlagOf(item, "disabled"));
				button->addClickHandler([=] {
					*on = !on->current();
					send(change, Flag(on->current()));
				});
				update = crl::guard(button, [=](const cbor::Value &now) {
					*label = TextOf(now, "label");
					*on = FlagOf(now, "value");
					button->setDisabled(FlagOf(now, "disabled"));
				});
			} else if (type == u"button"_q) {
				const auto button = addRow(label->value(), icon, TextOf(item, "style"));
				attachMenu(button, item);
				button->setDisabled(FlagOf(item, "disabled"));
				button->addClickHandler([=] {
					send(click, std::nullopt);
				});
				update = crl::guard(button, [=](const cbor::Value &now) {
					*label = TextOf(now, "label");
					button->setDisabled(FlagOf(now, "disabled"));
				});
			} else if (type == u"chat"_q) {
				const auto chosen = raw->lifetime.make_state<int64_t>(IntOf(item, "value"));
				const auto name = raw->lifetime.make_state<rpl::variable<QString>>(
					ChatName(weak, *chosen));
				const auto button = addRow(
					label->value(),
					icon,
					QString(),
					name->value());
				attachMenu(button, item);
				button->setDisabled(FlagOf(item, "disabled"));
				button->addClickHandler([=] {
					Window::ShowChooseRecipientBox(
						controller,
						crl::guard(button, [=](not_null<Data::Thread*> thread) {
							const auto peer = thread->peer();
							if (HiddenPeer(peer)) {
								return false;
							}
							*chosen = int64_t(peer->id.value);
							*name = peer->name();
							send(change, Number(*chosen));
							return true;
						}),
						label->value());
				});
				update = crl::guard(button, [=](const cbor::Value &now) {
					*label = TextOf(now, "label");
					*chosen = IntOf(now, "value");
					*name = ChatName(weak, *chosen);
					button->setDisabled(FlagOf(now, "disabled"));
				});
			} else if (type == u"slider"_q) {
				space(Last::Block);
				const auto min = IntOf(item, "min");
				const auto step = std::max<int64_t>(IntOf(item, "step"), 1);
				const auto count = std::max(int((IntOf(item, "max") - min) / step) + 1, 2);
				const auto title = Settings::AddButtonWithIcon(
					content,
					label->value(),
					st::settingsButtonNoIcon);
				title->setAttribute(Qt::WA_TransparentForMouseEvents);
				auto made = Settings::MakeSliderWithLabel(
					content,
					st::autoDownloadLimitSlider,
					st::settingsScaleLabel,
					st::normalFont->spacew * 2,
					st::settingsScaleLabel.style.font->width(QString::number(IntOf(item, "max"))),
					true);
				const auto slider = made.slider;
				const auto value = made.label;
				content->add(std::move(made.widget), st::recentStickersLimitPadding);
				attachMenu(slider, item);
				const auto show = [=](int64_t number) {
					value->setText(QString::number(number));
				};
				show(IntOf(item, "value"));
				slider->setPseudoDiscrete(
					count,
					[=](int index) { return int(min + index * step); },
					int(IntOf(item, "value")),
					show,
					[=](int number) {
						show(number);
						send(change, Number(number));
					});
				slider->setDisabled(FlagOf(item, "disabled"));
				update = crl::guard(slider, [=](const cbor::Value &now) {
					*label = TextOf(now, "label");
					if (!slider->isChanging()) {
						const auto number = IntOf(now, "value");
						slider->setValue(count > 1 ? double(number - min) / (step * (count - 1)) : 0.);
						show(number);
					}
					slider->setDisabled(FlagOf(now, "disabled"));
				});
			} else if (type == u"input"_q) {
				space(Last::Block);
				const auto max = int(std::max<int64_t>(IntOf(item, "max"), 1));
				const auto mask = TextOf(item, "mask");
				const auto getText = std::make_shared<Fn<QString()>>();
				auto setText = Fn<void(const QString &)>();
				auto focused = Fn<bool()>();
				auto setEnabled = Fn<void(bool)>();
				const auto pending = raw->lifetime.make_state<bool>(false);
				const auto suppress = raw->lifetime.make_state<bool>(false);
				const auto placeholder = raw->lifetime.make_state<rpl::variable<QString>>(
					TextOf(item, "placeholder"));
				if (!placeholder->current().isEmpty()) {
					content->add(
						object_ptr<Ui::FlatLabel>(content, label->value(), st::boxDividerLabel),
						st::boxRowPadding);
				}
				auto fieldPlaceholder = rpl::combine(
					label->value(),
					placeholder->value()
				) | rpl::map([](const QString &label, const QString &placeholder) {
					return placeholder.isEmpty() ? label : placeholder;
				});
				const auto sendNow = crl::guard(content, [=] {
					if (*pending) {
						*pending = false;
						send(change, Text((*getText)()));
					}
				});
				const auto timer = raw->lifetime.make_state<base::Timer>(sendNow);
				const auto edited = [=] {
					if (*suppress) {
						return;
					}
					*pending = true;
					timer->callOnce(600);
				};
				if (FlagOf(item, "password")) {
					const auto wrap = content->add(
						object_ptr<Ui::RpWidget>(content),
						st::boxRowPadding);
					attachMenu(wrap, item);
					const auto field = Ui::CreateChild<Ui::PasswordInput>(
						wrap,
						st::defaultInputField,
						std::move(fieldPlaceholder),
						TextOf(item, "value"));
					field->show();
					field->heightValue() | rpl::on_next([=](int height) {
						wrap->resize(wrap->width(), height);
					}, field->lifetime());
					wrap->widthValue() | rpl::on_next([=](int width) {
						field->resizeToWidth(width);
						field->moveToLeft(0, 0);
					}, field->lifetime());
					field->setMaxLength(max);
					QObject::connect(field, &Ui::MaskedInputField::changed, edited);
					QObject::connect(field, &Ui::MaskedInputField::blurred, sendNow);
					*getText = [=] { return field->getLastText(); };
					setText = [=](const QString &text) { field->setText(text); };
					focused = [=] { return field->hasFocus(); };
					setEnabled = [=](bool enabled) { field->setEnabled(enabled); };
				} else {
					const auto multiline = FlagOf(item, "multiline");
					const auto field = content->add(
						object_ptr<Ui::InputField>(
							content,
							multiline ? st::newGroupDescription : st::defaultInputField,
							multiline
								? Ui::InputField::Mode::MultiLine
								: Ui::InputField::Mode::SingleLine,
							std::move(fieldPlaceholder),
							TextOf(item, "value")),
						st::boxRowPadding);
					attachMenu(field, item);
					field->setMaxLength(max);
					field->changes() | rpl::on_next([=] {
						if (!mask.isEmpty() && !*suppress) {
							const auto text = field->getLastText();
							const auto fixed = ApplyMask(mask, text);
							if (fixed != text) {
								*suppress = true;
								field->setText(fixed);
								*suppress = false;
							}
						}
						edited();
					}, field->lifetime());
					field->focusedChanges(
					) | rpl::filter(!rpl::mappers::_1) | rpl::on_next([=] {
						sendNow();
					}, field->lifetime());
					*getText = [=] { return field->getLastText(); };
					setText = [=](const QString &text) {
						*suppress = true;
						field->setText(text);
						*suppress = false;
					};
					focused = [=] { return field->hasFocus(); };
					setEnabled = [=](bool enabled) { field->setEnabled(enabled); };
				}
				setEnabled(!FlagOf(item, "disabled"));
				raw->flush.push_back(sendNow);
				Ui::AddSkip(content, st::defaultVerticalListSkip);
				update = crl::guard(content, [=](const cbor::Value &now) {
					*label = TextOf(now, "label");
					*placeholder = TextOf(now, "placeholder");
					const auto value = TextOf(now, "value");
					if (!focused() && !*pending && (*getText)() != value) {
						setText(value);
					}
					setEnabled(!FlagOf(now, "disabled"));
				});
			} else if (type == u"select"_q) {
				struct Choice {
					std::vector<std::string> values;
					std::vector<QString> labels;
					int selected = 0;
				};
				const auto choice = std::make_shared<Choice>();
				const auto current = raw->lifetime.make_state<rpl::variable<QString>>();
				const auto read = [=](const cbor::Value &now) {
					choice->values.clear();
					choice->labels.clear();
					choice->selected = 0;
					const auto chosen = TextOf(now, "value").toStdString();
					const auto options = now.find("options");
					for (const auto &option : (options && options->asArray()) ? *options->asArray() : cbor::Array()) {
						const auto value = option.find("value");
						if (!value || !value->asText()) {
							continue;
						}
						if (*value->asText() == chosen) {
							choice->selected = int(choice->values.size());
						}
						choice->values.push_back(*value->asText());
						choice->labels.push_back(TextOf(option, "label"));
					}
					*current = choice->labels.empty()
						? QString()
						: choice->labels[choice->selected];
				};
				read(item);
				if (choice->labels.empty()) {
					result->update.push_back(nullptr);
					continue;
				}
				const auto button = addRow(label->value(), icon, QString(), current->value());
				attachMenu(button, item);
				button->setDisabled(FlagOf(item, "disabled"));
				button->addClickHandler([=] {
					const auto values = choice->values;
					const auto labels = choice->labels;
					controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
						.title = label->value(),
						.options = labels,
						.initialSelection = choice->selected,
						.callback = crl::guard(button, [=](int index) {
							if (index < 0 || index >= int(values.size())) {
								return;
							}
							const auto now = ranges::find(choice->values, values[index]);
							choice->selected = int(now - begin(choice->values));
							*current = labels[index];
							send(change, cbor::Value::FromText(values[index]));
						}),
					}));
				});
				update = crl::guard(button, [=](const cbor::Value &now) {
					*label = TextOf(now, "label");
					read(now);
					button->setDisabled(FlagOf(now, "disabled"));
				});
			} else if (type == u"page"_q) {
				const auto sub = raw->lifetime.make_state<std::shared_ptr<SubPage>>(
					std::make_shared<SubPage>(SubPage{ item }));
				const auto button = addRow(label->value(), icon, QString());
				attachMenu(button, item);
				button->setDisabled(FlagOf(item, "disabled"));
				button->addClickHandler([=] {
					controller->show(Box(
						FillSubPageBox,
						controller,
						weak,
						plugin,
						*sub,
						target,
						window));
				});
				update = crl::guard(button, [=](const cbor::Value &now) {
					*label = TextOf(now, "label");
					button->setDisabled(FlagOf(now, "disabled"));
					(*sub)->item = now;
					(*sub)->changed.fire({});
				});
			} else if (type == u"column"_q) {
				space(Last::Block);
				result->update.push_back(nullptr);
				nest(
					content->add(object_ptr<Ui::VerticalLayout>(content)),
					ArrayOf(item, "items"));
				continue;
			} else if (type == u"row"_q) {
				space(Last::Block);
				result->update.push_back(nullptr);
				const auto &children = ArrayOf(item, "items");
				const auto wrap = content->add(object_ptr<Ui::RpWidget>(content));
				auto cells = std::vector<not_null<Ui::VerticalLayout*>>();
				for (auto i = size_t(0); i != children.size(); ++i) {
					cells.push_back(Ui::CreateChild<Ui::VerticalLayout>(wrap));
					cells.back()->show();
				}
				const auto relayout = [=] {
					const auto count = int(cells.size());
					const auto width = wrap->width();
					if (!count || width <= 0) {
						return;
					}
					const auto skip = st::defaultVerticalListSkip;
					const auto each = std::max((width - skip * (count - 1)) / count, 1);
					auto height = 0;
					for (auto i = 0; i != count; ++i) {
						cells[i]->resizeToWidth(each);
						cells[i]->moveToLeft(i * (each + skip), 0);
						height = std::max(height, cells[i]->height());
					}
					wrap->resize(width, height);
				};
				wrap->widthValue() | rpl::on_next(relayout, wrap->lifetime());
				for (const auto cell : cells) {
					cell->heightValue() | rpl::on_next(relayout, wrap->lifetime());
				}
				for (auto i = size_t(0); i != children.size(); ++i) {
					nest(cells[i], cbor::Array{ children[i] });
				}
				continue;
			} else if (type == u"card"_q) {
				if (last != Last::None) {
					Ui::AddSkip(content);
				}
				Ui::AddDivider(content);
				if (const auto title = TextOf(item, "title"); !title.isEmpty()) {
					Ui::AddSubsectionTitle(content, rpl::single(title));
				}
				result->update.push_back(nullptr);
				last = Last::None;
				buildItems(content, ArrayOf(item, "items"));
				Ui::AddSkip(content);
				Ui::AddDivider(content);
				last = Last::Section;
				continue;
			} else if (type == u"tabs"_q) {
				space(Last::Block);
				const auto &tabs = ArrayOf(item, "tabs");
				auto sections = std::vector<QString>();
				auto ids = std::vector<std::string>();
				for (const auto &tab : tabs) {
					sections.push_back(TextOf(tab, "label"));
					ids.push_back(TextOf(tab, "id").toStdString());
				}
				const auto chosen = raw->lifetime.make_state<std::string>(
					TextOf(item, "value").toStdString());
				const auto indexOf = [ids](const std::string &id) {
					const auto i = ranges::find(ids, id);
					return (i == ids.end()) ? 0 : int(i - ids.begin());
				};
				const auto slider = content->add(
					object_ptr<Ui::SettingsSlider>(content, st::defaultTabsSlider));
				slider->setSections(sections);
				slider->setActiveSectionFast(indexOf(*chosen));
				const auto wraps = std::make_shared<std::vector<not_null<Ui::SlideWrap<Ui::VerticalLayout>*>>>();
				for (auto i = size_t(0); i != tabs.size(); ++i) {
					wraps->push_back(content->add(object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
						content,
						object_ptr<Ui::VerticalLayout>(content))));
				}
				const auto show = [=](int index) {
					for (auto i = 0; i != int(wraps->size()); ++i) {
						(*wraps)[i]->toggle(i == index, anim::type::instant);
					}
				};
				show(indexOf(*chosen));
				slider->sectionActivated() | rpl::on_next([=](int index) {
					if (index >= 0 && index < int(ids.size())) {
						show(index);
						*chosen = ids[index];
						send(change, cbor::Value::FromText(ids[index]));
					}
				}, slider->lifetime());
				result->update.push_back(crl::guard(slider, [=](const cbor::Value &now) {
					const auto value = TextOf(now, "value").toStdString();
					if (value != *chosen) {
						*chosen = value;
						slider->setActiveSectionFast(indexOf(value));
						show(indexOf(value));
					}
				}));
				for (auto i = size_t(0); i != tabs.size(); ++i) {
					nest((*wraps)[i]->entity(), ArrayOf(tabs[i], "items"));
				}
				continue;
			} else if (type == u"image"_q) {
				space(Last::Block);
				const auto bytes = raw->lifetime.make_state<QByteArray>(BytesOf(item, "data"));
				const auto kind = raw->lifetime.make_state<QString>(TextOf(item, "kind"));
				const auto want = raw->lifetime.make_state<QSize>(
					int(IntOf(item, "width")),
					int(IntOf(item, "height")));
				const auto image = raw->lifetime.make_state<QImage>(
					DecodeImage(*bytes, *kind, *want));
				const auto wrap = content->add(
					object_ptr<Ui::RpWidget>(content),
					TextPadding(st::settingsButtonNoIcon));
				wrap->setToolTip(TextOf(item, "alt"));
				const auto fitted = [=](int available) {
					if (image->isNull()) {
						return QSize();
					}
					auto width = want->width() ? want->width() : image->width();
					auto height = want->height()
						? want->height()
						: want->width()
						? std::max(image->height() * width / image->width(), 1)
						: image->height();
					if (width > available && available > 0) {
						height = std::max(height * available / width, 1);
						width = available;
					}
					return QSize(width, height);
				};
				const auto relayout = [=] {
					wrap->resize(wrap->width(), fitted(wrap->width()).height());
					wrap->update();
				};
				wrap->widthValue() | rpl::on_next(relayout, wrap->lifetime());
				wrap->paintOn([=](QPainter &p) {
					auto hq = PainterHighQualityEnabler(p);
					const auto size = fitted(wrap->width());
					if (!size.isEmpty()) {
						p.drawImage(QRect(QPoint(), size), *image);
					}
				});
				update = crl::guard(wrap, [=](const cbor::Value &now) {
					const auto size = QSize(int(IntOf(now, "width")), int(IntOf(now, "height")));
					const auto data = BytesOf(now, "data");
					const auto format = TextOf(now, "kind");
					if (data != *bytes || format != *kind || size != *want) {
						*bytes = data;
						*kind = format;
						*want = size;
						*image = DecodeImage(data, format, size);
					}
					relayout();
				});
			} else if (type == u"list"_q) {
				struct Entry {
					rpl::variable<QString> title;
					rpl::variable<QString> subtitle;
				};
				const auto entries = raw->lifetime.make_state<std::vector<std::unique_ptr<Entry>>>();
				for (const auto &entry : ArrayOf(item, "items")) {
					const auto state = entries->emplace_back(std::make_unique<Entry>()).get();
					state->title = TextOf(entry, "title");
					state->subtitle = TextOf(entry, "subtitle");
					const auto entryId = TextOf(entry, "id").toStdString();
					const auto row = addRow(
						state->title.value(),
						TextOf(entry, "icon"),
						QString(),
						state->subtitle.value());
					attachMenu(row, entry);
					row->addClickHandler([=] {
						if (const auto strong = weak.get()) {
							SendSetting(strong, plugin, click, entryId, std::nullopt, window);
						}
					});
				}
				update = [=](const cbor::Value &now) {
					const auto &list = ArrayOf(now, "items");
					for (auto i = size_t(0); i != list.size() && i != entries->size(); ++i) {
						(*entries)[i]->title = TextOf(list[i], "title");
						(*entries)[i]->subtitle = TextOf(list[i], "subtitle");
					}
				};
			} else if (type == u"table"_q) {
				space(Last::Block);
				const auto &head = ArrayOf(item, "columns");
				const auto &body = ArrayOf(item, "rows");
				const auto columns = int(head.size());
				const auto rows = int(body.size());
				const auto wrap = content->add(
					object_ptr<Ui::RpWidget>(content),
					st::boxRowPadding);
				const auto cells = raw->lifetime.make_state<std::vector<not_null<Ui::FlatLabel*>>>();
				const auto cellText = [](const cbor::Value &cell) {
					return cell.asText() ? Utf8(*cell.asText()) : QString();
				};
				const auto addCell = [&](const QString &text, const style::FlatLabel &st) {
					const auto cell = Ui::CreateChild<Ui::FlatLabel>(wrap, text, st);
					cell->show();
					cells->push_back(cell);
				};
				for (const auto &name : head) {
					addCell(cellText(name), st::defaultSubsectionTitle);
				}
				for (const auto &row : body) {
					for (const auto &cell : *row.asArray()) {
						addCell(cellText(cell), st::boxLabel);
					}
				}
				const auto relayout = [=] {
					const auto width = wrap->width();
					if (width <= 0 || columns <= 0) {
						return;
					}
					const auto skip = st::defaultVerticalListSkip;
					const auto each = std::max((width - skip * (columns - 1)) / columns, 1);
					auto top = 0;
					for (auto row = 0; row <= rows; ++row) {
						auto height = 0;
						for (auto column = 0; column != columns; ++column) {
							const auto cell = (*cells)[row * columns + column];
							cell->resizeToWidth(each);
							cell->moveToLeft(column * (each + skip), top);
							height = std::max(height, cell->height());
						}
						top += height + skip;
					}
					wrap->resize(width, std::max(top - skip, 0));
				};
				wrap->widthValue() | rpl::on_next(relayout, wrap->lifetime());
				update = crl::guard(wrap, [=](const cbor::Value &now) {
					const auto &list = ArrayOf(now, "rows");
					for (auto row = 0; row != rows && row != int(list.size()); ++row) {
						const auto &line = *list[row].asArray();
						for (auto column = 0; column != columns && column != int(line.size()); ++column) {
							(*cells)[(row + 1) * columns + column]->setText(cellText(line[column]));
						}
					}
					relayout();
				});
			}
			result->update.push_back(withHint(std::move(update), addHint(item, rowSt)));
		}
		content = outerContent;
	};
	buildItems(root, ArrayOf(page, "items"));
	const auto buttons = page.find("buttons");
	if (ButtonsInline(target) && buttons && buttons->asArray() && !buttons->asArray()->empty()) {
		if (last != Last::None) {
			Ui::AddSkip(content);
			Ui::AddDivider(content);
		}
		last = Last::None;
		for (const auto &button : *buttons->asArray()) {
			const auto buttonId = TextOf(button, "id").toStdString();
			addRow(rpl::single(TextOf(button, "label")), QString(), TextOf(button, "style"))->addClickHandler([=] {
				if (const auto strong = weak.get()) {
					SendSetting(strong, plugin, click, buttonId, std::nullopt, window);
				}
			});
		}
	}
	Ui::AddSkip(content);
	return result;
}

void ShowPage(
		not_null<Ui::VerticalLayout*> content,
		not_null<Window::SessionController*> controller,
		base::weak_ptr<Main::Session> weak,
		const std::string &plugin,
		const cbor::Value *page,
		Target target,
		const std::string &window,
		std::shared_ptr<Page> &shown) {
	if (!page) {
		if (shown) {
			shown->flushAll();
		}
		shown = nullptr;
		content->clear();
		return;
	} else if (shown && shown->structure == StructureOf(*page, ButtonsInline(target))) {
		shown->apply(*page);
		return;
	}
	if (shown) {
		shown->flushAll();
	}
	content->clear();
	shown = BuildSettingsContent(content, controller, weak, plugin, *page, target, window);
}

void FillSubPageBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		base::weak_ptr<Main::Session> weak,
		std::string plugin,
		std::shared_ptr<SubPage> sub,
		Target target,
		std::string window) {
	box->setWidth(st::boxWideWidth);
	const auto title = box->lifetime().make_state<rpl::variable<QString>>(
		TextOf(sub->item, "label"));
	box->setTitle(title->value());
	const auto content = box->addRow(
		object_ptr<Ui::VerticalLayout>(box),
		style::margins());
	const auto shown = box->lifetime().make_state<std::shared_ptr<Page>>();
	const auto rebuild = [=] {
		*title = TextOf(sub->item, "label");
		const auto page = cbor::Value::FromMap({
			{ "title", cbor::Value::FromText(TextOf(sub->item, "label").toStdString()) },
			{ "items", cbor::Value::FromArray(cbor::Array(ArrayOf(sub->item, "items"))) },
		});
		ShowPage(content, controller, weak, plugin, &page, target, window, *shown);
		if (!sub->reveal.isEmpty() && *shown) {
			const auto found = (*shown)->aliases.find(sub->reveal.toStdString());
			if (found != (*shown)->aliases.end() && found->second) {
				sub->reveal = QString();
				const auto widget = found->second;
				Ui::PostponeCall(box, [=] {
					if (widget) {
						box->scrollToWidget(widget.data());
					}
				});
			} else if (const auto deeper = SubPageWithAlias(page, sub->reveal)) {
				const auto next = std::make_shared<SubPage>(SubPage{
					.item = *deeper,
					.reveal = std::exchange(sub->reveal, QString()),
				});
				Ui::PostponeCall(box, [=] {
					controller->show(Box(
						FillSubPageBox,
						controller,
						weak,
						plugin,
						next,
						target,
						window));
				});
			}
		}
	};
	rebuild();
	sub->changed.events(
	) | rpl::on_next([=] {
		Ui::PostponeCall(content, rebuild);
	}, content->lifetime());
	box->boxClosing() | rpl::on_next([=] {
		if (*shown) {
			(*shown)->flushAll();
		}
	}, box->lifetime());
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

[[nodiscard]] style::margins SourcePadding() {
	return TextPadding(st::settingsButtonNoIcon)
		+ style::margins(0, st::defaultVerticalListSkip, 0, 0);
}

[[nodiscard]] QString SourceText(const QString &pluginName, const QString &suffix) {
	return tr::fresh_PluginSource(tr::now, lt_plugin, pluginName) + suffix;
}

void AddSourceRow(
		not_null<Ui::GenericBox*> box,
		const QString &pluginName,
		const QString &suffix) {
	box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			SourceText(pluginName, suffix),
			st::boxDividerLabel),
		SourcePadding());
}

void ExportPluginSettings(
	not_null<Window::SessionController*> controller,
	const std::string &plugin);
void ImportPluginSettings(
	not_null<Window::SessionController*> controller,
	const std::string &plugin,
	const QString &name);

void FillSettingsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		std::string plugin,
		std::string account,
		QString pluginName,
		QString alias) {
	box->setWidth(st::boxWideWidth);
	const auto title = box->lifetime().make_state<rpl::variable<QString>>();
	box->setTitle(title->value() | rpl::map([=](const QString &text) {
		return text.isEmpty() ? pluginName : text;
	}));
	AddSourceRow(box, pluginName, QString());
	const auto content = box->addRow(
		object_ptr<Ui::VerticalLayout>(box),
		style::margins());
	const auto shown = box->lifetime().make_state<std::shared_ptr<Page>>();
	const auto weak = base::make_weak(&controller->session());
	const auto waited = box->lifetime().make_state<bool>(false);
	const auto revealed = box->lifetime().make_state<bool>(alias.isEmpty());
	const auto rebuild = [=] {
		const auto page = PageOf(plugin, account);
		*title = page ? TextOf(*page, "title") : QString();
		ShowPage(content, controller, weak, plugin, page, Target::Settings, std::string(), *shown);
		if (!*revealed && *shown) {
			const auto found = (*shown)->aliases.find(alias.toStdString());
			if (found != (*shown)->aliases.end() && found->second) {
				*revealed = true;
				const auto target = found->second;
				Ui::PostponeCall(box, [=] {
					if (target) {
						box->scrollToWidget(target.data());
					}
				});
			} else if (page) {
				if (const auto inside = SubPageWithAlias(*page, alias)) {
					*revealed = true;
					const auto next = std::make_shared<SubPage>(SubPage{
						.item = *inside,
						.reveal = alias,
					});
					Ui::PostponeCall(box, [=] {
						controller->show(Box(
							FillSubPageBox,
							controller,
							weak,
							plugin,
							next,
							Target::Settings,
							std::string()));
					});
				}
			}
		}
		if (!page) {
			content->add(
				object_ptr<Ui::FlatLabel>(
					content,
					(*waited
						? tr::fresh_PluginSettingsUnavailable
						: tr::fresh_PluginSettingsLoading)(tr::now),
					st::boxDividerLabel),
				st::boxRowPadding);
		}
	};
	rebuild();
	if (!PageOf(plugin, account)) {
		const auto timer = box->lifetime().make_state<base::Timer>([=] {
			*waited = true;
			rebuild();
		});
		timer->callOnce(kSettingsWaitMs);
	}
	GetPages().changes.events(
	) | rpl::filter([=](const std::pair<std::string, std::string> &key) {
		return key.first == plugin && key.second == account;
	}) | rpl::on_next([=] {
		Ui::PostponeCall(content, rebuild);
	}, content->lifetime());
	box->boxClosing() | rpl::on_next([=] {
		if (*shown) {
			(*shown)->flushAll();
		}
	}, box->lifetime());
	const auto snapshot = Snapshot();
	const auto parsed = snapshot ? snapshot->manifest(plugin) : nullptr;
	if (parsed && parsed->storageExport.declared) {
		Settings::AddButtonWithIcon(
			box->verticalLayout(),
			tr::fresh_PluginSettingsExport(),
			st::settingsButton,
			{ &st::menuIconExport }
		)->addClickHandler([=] {
			ExportPluginSettings(controller, plugin);
		});
		Settings::AddButtonWithIcon(
			box->verticalLayout(),
			tr::fresh_PluginSettingsImport(),
			st::settingsButton,
			{ &st::menuIconDownload }
		)->addClickHandler([=] {
			ImportPluginSettings(controller, plugin, pluginName);
		});
	}
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

[[nodiscard]] bool IsProblemLine(const fgpl::LogLine &line) {
	static const auto error = QRegularExpression(
		u"^\\s*(Traceback \\(most recent call last\\)|[\\w.]*(Error|Exception)\\b)"_q);
	const auto text = Utf8(line.text);
	return (line.fromApp
			&& (text.startsWith(u"failure:"_q) || text.startsWith(u"rolled back"_q)))
		|| error.match(text).hasMatch();
}

[[nodiscard]] ConsoleLine LogLineOf(const fgpl::LogLine &line) {
	const auto problem = IsProblemLine(line);
	const auto time = QDateTime::fromMSecsSinceEpoch(
		line.unixMs).toString(u"HH:mm:ss.zzz"_q) + u"  "_q;
	auto text = Utf8(line.text);
	text.remove('\r');
	while (text.endsWith('\n')) {
		text.chop(1);
	}
	text.replace('\n', u"\n"_q + QString(time.size(), ' '));
	return {
		.parts = {
			{ time, ConsoleColor::Dim },
			{
				text,
				problem
					? ConsoleColor::Bad
					: line.fromApp
					? ConsoleColor::Dim
					: ConsoleColor::Normal,
			},
		},
		.problem = problem,
	};
}

void FillLogBox(
		not_null<Ui::GenericBox*> box,
		std::string plugin,
		QString name) {
	FillConsoleBox(box, {
		.title = rpl::single(tr::fresh_PluginBadge(
			tr::now,
			lt_title,
			tr::fresh_PluginLog(tr::now),
			lt_plugin,
			name)),
		.problemsTab = tr::fresh_PluginLogTabProblems(tr::now),
		.empty = tr::fresh_PluginLogEmpty(tr::now),
		.lines = [=] {
			const auto snapshot = Snapshot();
			auto result = std::vector<ConsoleLine>();
			for (const auto &line : snapshot
					? snapshot->logLines(plugin)
					: std::vector<fgpl::LogLine>()) {
				result.push_back(LogLineOf(line));
			}
			return result;
		},
		.clear = [=] {
			Post([=](not_null<fgpl::PluginManager*> manager) {
				manager->clearLog(plugin);
			}, false);
		},
	});
}

[[nodiscard]] QString PluginName(const std::string &id);

[[nodiscard]] QString LogTime(crl::time when) {
	const auto date = QDateTime::fromMSecsSinceEpoch(when);
	return date.toString((date.date() == QDate::currentDate())
		? u"HH:mm:ss"_q
		: u"dd.MM.yyyy HH:mm:ss"_q);
}

[[nodiscard]] ConsoleLine ActionLineOf(
		const ActionEvent &event,
		const QString &name) {
	const auto gap = u"  "_q;
	const auto failed = event.failed();
	auto parts = std::vector<ConsolePart>{
		{ LogTime(event.when) + gap, ConsoleColor::Dim },
	};
	if (!name.isEmpty()) {
		parts.push_back({ PadRight(name, 12) + gap });
	}
	parts.push_back({ event.action.leftJustified(22, ' ') + gap });
	parts.push_back({
		(failed ? event.outcome : u"OK"_q).leftJustified(6, ' '),
		failed ? ConsoleColor::Bad : ConsoleColor::Good,
	});
	if (!event.details.isEmpty()) {
		parts.push_back({ gap + event.details });
	}
	if (event.count > 1) {
		parts.push_back({
			gap + QChar(0xD7) + QString::number(event.count),
			ConsoleColor::Dim,
		});
	}
	return { .parts = std::move(parts), .problem = failed };
}

void FillActionLogBox(
		not_null<Ui::GenericBox*> box,
		QString plugin,
		QString name) {
	FillConsoleBox(box, {
		.title = plugin.isEmpty()
			? tr::fresh_PluginsActionLog()
			: rpl::single(tr::fresh_PluginBadge(
				tr::now,
				lt_title,
				tr::fresh_PluginsActionLog(tr::now),
				lt_plugin,
				name)),
		.problemsTab = tr::fresh_PluginsNetworkLogTabErrors(tr::now),
		.empty = tr::fresh_PluginsActionLogEmpty(tr::now),
		.lines = [=] {
			auto names = base::flat_map<QString, QString>();
			auto result = std::vector<ConsoleLine>();
			for (const auto &event : ActionLog(plugin)) {
				auto shown = QString();
				if (plugin.isEmpty()) {
					auto i = names.find(event.plugin);
					if (i == end(names)) {
						i = names.emplace(
							event.plugin,
							PluginName(event.plugin.toStdString())).first;
					}
					shown = i->second;
				}
				result.push_back(ActionLineOf(event, shown));
			}
			return result;
		},
		.clear = [=] {
			ClearActionLog(plugin);
		},
	});
}

[[nodiscard]] QString ContributionSummary(const fgpl::Contribution &entry) {
	auto parts = QStringList();
	if (!entry.menus.empty()) {
		parts.push_back(tr::fresh_PluginContribMenus(tr::now));
	}
	if (!entry.commands.empty()) {
		parts.push_back(tr::fresh_PluginContribCommands(tr::now));
	}
	if (entry.settingsPage) {
		parts.push_back(tr::fresh_PluginContribSettings(tr::now));
	}
	return parts.isEmpty()
		? QString()
		: tr::fresh_PluginContributes(tr::now, lt_list, parts.join(u", "_q));
}

[[nodiscard]] bool UsesNetwork(const fgpl::PluginInfo &info) {
	const auto snapshot = Snapshot();
	const auto grant = snapshot
		? snapshot->grantsOf(info.id, std::string())
		: std::nullopt;
	if (!grant) {
		return false;
	}
	for (const auto permission : { "net.https", "net.tcp", "net.udp", "net.ws", "net.local" }) {
		if (grant->granted.contains(permission)) {
			return true;
		}
	}
	return false;
}

void FillPermissionsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		std::string plugin) {
	const auto snapshot = Snapshot();
	const auto parsed = snapshot ? snapshot->manifest(plugin) : nullptr;
	if (!parsed) {
		crl::on_main(box, [=] { box->closeBox(); });
		return;
	}
	const auto account = AccountOf(&controller->session());
	box->setTitle(rpl::single(tr::fresh_PluginBadge(
		tr::now,
		lt_title,
		tr::fresh_PluginPermissions(tr::now),
		lt_plugin,
		Utf8(parsed->name.get(Language())))));
	box->setWidth(st::boxWideWidth);
	const auto decision = AddPermissionsEditor(
		box,
		controller,
		*parsed,
		snapshot->grantsOf(plugin, account),
		{});
	box->addButton(tr::fresh_PluginApply(), [=] {
		const auto chosen = decision();
		if (!chosen) {
			return;
		}
		Post([=, chosen = *chosen](not_null<fgpl::PluginManager*> manager) {
			manager->grant(plugin, account, chosen);
			manager->startEnabled(account);
		});
		controller->showToast(tr::fresh_PluginPermissionsSaved(tr::now));
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

[[nodiscard]] QString MenuSurfaceTitle(const std::string &surface) {
	return (surface == "message")
		? tr::fresh_PluginMenuSurfaceMessage(tr::now)
		: (surface == "chat")
		? tr::fresh_PluginMenuSurfaceChat(tr::now)
		: (surface == "profile")
		? tr::fresh_PluginMenuSurfaceProfile(tr::now)
		: (surface == "composer")
		? tr::fresh_PluginMenuSurfaceComposer(tr::now)
		: (surface == "main_menu")
		? tr::fresh_PluginMenuSurfaceMainMenu(tr::now)
		: (surface == "tray")
		? tr::fresh_PluginMenuSurfaceTray(tr::now)
		: (surface == "selection")
		? tr::fresh_PluginMenuSurfaceSelection(tr::now)
		: tr::fresh_PluginMenuSurfaceSharedMedia(tr::now);
}

[[nodiscard]] std::vector<fgpl::ContributedMenu> MenusOf(
		const std::string &plugin,
		const std::string &account) {
	const auto snapshot = Snapshot();
	if (snapshot) {
		for (const auto &entry : snapshot->contributions(account, Language())) {
			if (entry.id == plugin) {
				return entry.menus;
			}
		}
	}
	return {};
}

[[nodiscard]] QString SettingsErrorText(const QString &code) {
	const auto reason = (code == u"newer"_q)
		? tr::fresh_PluginSettingsErrorNewer(tr::now)
		: (code == u"quota"_q)
		? tr::fresh_PluginSettingsErrorQuota(tr::now)
		: (code == u"unavailable"_q)
		? tr::fresh_PluginSettingsErrorUnavailable(tr::now)
		: tr::fresh_PluginSettingsErrorInvalid(tr::now);
	return tr::fresh_PluginSettingsError(tr::now, lt_reason, reason);
}

void ExportPluginSettings(
		not_null<Window::SessionController*> controller,
		const std::string &plugin) {
	const auto weak = base::make_weak(controller);
	Post([=](not_null<fgpl::PluginManager*> manager) {
		auto result = manager->exportSettings(plugin);
		auto data = QByteArray();
		auto error = QString();
		if (result.ok()) {
			data = QByteArray(
				reinterpret_cast<const char*>(result.value().data()),
				qsizetype(result.value().size()));
		} else {
			error = Utf8(result.error());
		}
		crl::on_main([=] {
			const auto strong = weak.get();
			if (!strong) {
				return;
			} else if (!error.isEmpty()) {
				strong->showToast(SettingsErrorText(error));
				return;
			}
			FileDialog::GetWritePath(
				strong->widget().get(),
				tr::fresh_PluginSettingsExport(tr::now),
				u"Plugin settings (*.fgpls)"_q,
				Utf8(plugin) + u".fgpls"_q,
				[=](QString &&path) {
					auto file = QFile(path);
					const auto good = file.open(QIODevice::WriteOnly)
						&& (file.write(data) == data.size());
					if (const auto again = weak.get()) {
						again->showToast(good
							? tr::fresh_PluginSettingsExported(tr::now)
							: SettingsErrorText(file.errorString()));
					}
				});
		});
	}, false);
}

void ImportPluginSettings(
		not_null<Window::SessionController*> controller,
		const std::string &plugin,
		const QString &name) {
	constexpr auto kMaxSettingsFile = qint64(16) << 20;
	const auto weak = base::make_weak(controller);
	FileDialog::GetOpenPath(
		controller->widget().get(),
		tr::fresh_PluginSettingsImport(tr::now),
		u"Plugin settings (*.fgpls)"_q,
		[=](FileDialog::OpenResult &&result) {
			const auto strong = weak.get();
			if (!strong || result.paths.isEmpty()) {
				return;
			}
			auto file = QFile(result.paths.front());
			if (!file.open(QIODevice::ReadOnly)) {
				strong->showToast(SettingsErrorText(file.errorString()));
				return;
			} else if (file.size() > kMaxSettingsFile) {
				strong->showToast(SettingsErrorText(u"quota"_q));
				return;
			}
			const auto data = file.readAll();
			const auto account = AccountOf(&strong->session());
			strong->show(Ui::MakeConfirmBox({
				.text = tr::fresh_PluginSettingsImportAsk(
					tr::now,
					lt_name,
					name),
				.confirmed = [=](Fn<void()> &&close) {
					close();
					Post([=](not_null<fgpl::PluginManager*> manager) {
						const auto outcome = manager->importSettings(
							plugin,
							std::span<const uint8_t>(
								reinterpret_cast<const uint8_t*>(data.constData()),
								size_t(data.size())));
						const auto error = outcome.ok()
							? QString()
							: Utf8(outcome.error());
						if (outcome.ok()) {
							manager->startEnabled(account);
						}
						crl::on_main([=] {
							if (const auto again = weak.get()) {
								again->showToast(error.isEmpty()
									? tr::fresh_PluginSettingsImported(tr::now)
									: SettingsErrorText(error));
							}
						});
					}, false);
				},
				.confirmText = tr::fresh_PluginSettingsImportReplace(),
			}));
		});
}

void FillMenuItemsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		std::string plugin) {
	const auto account = AccountOf(&controller->session());
	box->setTitle(tr::fresh_PluginMenuItems());
	box->setWidth(st::boxWideWidth);
	Ui::AddDividerText(
		box->verticalLayout(),
		tr::fresh_PluginMenuItemsAbout());
	for (const auto &menu : MenusOf(plugin, account)) {
		const auto key = MenuKey(plugin, menu.surface, menu.id);
		const auto shown = !ranges::contains(
			AyuSettings::getInstance().pluginMenuHidden(),
			key);
		const auto button = Settings::AddButtonWithIcon(
			box->verticalLayout(),
			rpl::single(tr::fresh_PluginBadge(
				tr::now,
				lt_title,
				Utf8(menu.title),
				lt_plugin,
				MenuSurfaceTitle(menu.surface))),
			st::settingsButton,
			{ &st::menuIconCustomize });
		const auto on = button->lifetime().make_state<rpl::variable<bool>>(shown);
		button->toggleOn(on->value(), true);
		button->addClickHandler([=] {
			*on = !on->current();
			auto &settings = AyuSettings::getInstance();
			auto hidden = settings.pluginMenuHidden();
			const auto i = ranges::find(hidden, key);
			if (on->current() && i != hidden.end()) {
				hidden.erase(i);
			} else if (!on->current() && i == hidden.end()) {
				hidden.push_back(key);
			}
			settings.setPluginMenuState(std::move(hidden), settings.pluginMenuOrder());
			NotifyListChanged();
		});
	}
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

void AddInfoBlock(
		not_null<Ui::VerticalLayout*> container,
		rpl::producer<QStringList> rows) {
	const auto block = container->add(
		object_ptr<Ui::RpWidget>(container),
		st::boxRowPadding);
	const auto inner = Ui::CreateChild<Ui::VerticalLayout>(block);
	inner->show();
	Ui::ResizeFitChild(block, inner);
	block->paintRequest(
	) | rpl::on_next([=] {
		auto p = QPainter(block);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBgOver);
		p.drawRoundedRect(block->rect(), st::boxRadius, st::boxRadius);
	}, block->lifetime());
	std::move(rows) | rpl::on_next([=](const QStringList &list) {
		inner->clear();
		for (auto i = 0, count = int(list.size()); i != count; ++i) {
			if (i) {
				inner->add(
					object_ptr<Ui::PlainShadow>(inner),
					st::pluginInfoRowDividerMargins);
			}
			inner->add(
				object_ptr<Ui::FlatLabel>(
					inner,
					list[i],
					st::boxDividerLabel),
				st::pluginInfoBlockPadding);
		}
	}, block->lifetime());
}

[[nodiscard]] QStringList AboutLines(
		const fgpl::ManagerSnapshot &snapshot,
		const fgpl::PluginInfo &info,
		const fgpl::Manifest *parsed,
		const std::string &account) {
	auto lines = QStringList();
	if (parsed) {
		for (const auto &entry : snapshot.contributions(account, Language())) {
			if (entry.id == info.id) {
				if (const auto text = ContributionSummary(entry); !text.isEmpty()) {
					lines.push_back(text);
				}
			}
		}
		if (!parsed->messagesFrom.empty()) {
			lines.push_back(AcceptsFrom(parsed->messagesFrom));
		}
		lines.push_back(LimitsText(*parsed));
	}
	lines.push_back(tr::fresh_PluginStats(
		tr::now,
		lt_cpu,
		QString::number(info.stats.cpuMs / 1000., 'f', 1),
		lt_memory,
		Ui::FormatSizeText(qint64(info.stats.memoryBytes)),
		lt_received,
		Ui::FormatSizeText(qint64(info.stats.netReceived)),
		lt_sent,
		Ui::FormatSizeText(qint64(info.stats.netSent))));
	if (info.stats.unloads) {
		lines.push_back(tr::fresh_PluginUnloads(
			tr::now,
			lt_times,
			QString::number(info.stats.unloads)));
	}
	lines.push_back(tr::fresh_PluginId(tr::now, lt_id, Utf8(info.id)));
	return lines;
}

void BuildDetails(
		not_null<Ui::GenericBox*> box,
		not_null<Ui::VerticalLayout*> content,
		not_null<Window::SessionController*> controller,
		const std::string &plugin) {
	const auto snapshot = Snapshot();
	const auto info = snapshot ? snapshot->plugin(plugin) : nullptr;
	if (!info) {
		crl::on_main(box, [=] { box->closeBox(); });
		return;
	}
	const auto parsed = snapshot->manifest(plugin);
	const auto account = AccountOf(&controller->session());
	const auto broken = !info->problem.empty();
	const auto name = parsed
		? Utf8(parsed->name.get(Language()))
		: info->name.empty()
		? Utf8(info->id)
		: Utf8(info->name);
	box->setTitle(tr::fresh_PluginDetails());

	const auto label = [&](const QString &text, const style::FlatLabel &st) {
		if (!text.isEmpty()) {
			content->add(
				object_ptr<Ui::FlatLabel>(content, text, st),
				st::boxRowPadding);
		}
	};
	const auto icon = snapshot->icon(plugin);
	AddPluginHeader(
		content,
		parsed
			? HeaderFor(
				*parsed,
				info->publisher,
				icon
					? QByteArray(
						reinterpret_cast<const char*>(icon->data()),
						qsizetype(icon->size()))
					: QByteArray())
			: PluginHeader{
				.name = name,
				.version = Utf8(info->version),
				.trust = TrustOf(info->publisher),
				.key = PublisherShort(info->publisher),
				.trusted = RememberedPublisher(info->publisher),
			});
	Ui::AddSkip(content);
	if (broken) {
		label(tr::fresh_PluginBroken(tr::now, lt_reason, Utf8(info->problem)), st::pluginDangerHigh);
	} else if (!info->disabledReason.empty()) {
		label(tr::fresh_PluginStatusDisabled(tr::now, lt_reason, Utf8(info->disabledReason)), st::pluginDangerHigh);
	}
	if (info->pendingUpdate) {
		label(tr::fresh_PluginPending(tr::now, lt_version, Utf8(info->version)), st::pluginDangerMedium);
	}
	if (info->outdated) {
		label(tr::fresh_PluginOutdated(tr::now, lt_version, Utf8(info->testedWith)), st::pluginDangerMedium);
	}
	Ui::AddSkip(content);
	Ui::AddDivider(content);
	Ui::AddSkip(content);

	if (!broken) {
		const auto enabled = Settings::AddButtonWithIcon(
			content,
			tr::fresh_PluginEnabled(),
			st::settingsButton,
			{ &st::menuIconCustomize });
		enabled->toggleOn(rpl::single(info->enabled), true);
		enabled->addClickHandler([=, on = info->enabled] {
			Post([=](not_null<fgpl::PluginManager*> manager) {
				manager->setEnabled(plugin, !on);
			});
		});
		if (info->enabled && info->status != fgpl::PluginStatus::Running) {
			const auto weakBox = base::make_weak(box);
			Settings::AddButtonWithIcon(
				content,
				tr::fresh_PluginStart(),
				st::settingsButton,
				{ &st::menuIconRestore }
			)->addClickHandler([=] {
				Post([=](not_null<fgpl::PluginManager*> manager) {
					const auto started = manager->start(plugin);
					crl::on_main([=] {
						if (const auto strong = weakBox.get()) {
							strong->showToast(started
								? tr::fresh_PluginStarted(tr::now)
								: tr::fresh_PluginStartFailed(tr::now));
						}
					});
				});
			});
		}
	}
	if (parsed && parsed->settingsPage) {
		Settings::AddButtonWithIcon(
			content,
			tr::fresh_PluginSettingsButton(),
			st::settingsButton,
			{ &st::menuIconSettings }
		)->addClickHandler([=] {
			ShowPluginSettings(controller, Utf8(plugin));
		});
	}
	if (!broken || (parsed && parsed->settingsPage)) {
		Ui::AddSkip(content);
		Ui::AddDivider(content);
		Ui::AddSkip(content);
	}
	if (parsed) {
		const auto granted = snapshot->grantsOf(
			plugin,
			AccountOf(&controller->session()));
		const auto total = int(parsed->permissions.size());
		const auto allowed = int(ranges::count_if(parsed->permissions, [&](const auto &request) {
			return request.required
				|| (granted && granted->granted.contains(request.id));
		}));
		Settings::AddButtonWithLabel(
			content,
			tr::fresh_PluginPermissions(),
			rpl::single(tr::fresh_PluginPermissionsCount(
				tr::now,
				lt_allowed,
				QString::number(allowed),
				lt_total,
				QString::number(total))),
			st::settingsButton,
			{ &st::menuIconPermissions }
		)->addClickHandler([=] {
			controller->show(Box(FillPermissionsBox, controller, plugin));
		});
	}
	if (!MenusOf(plugin, account).empty()) {
		Settings::AddButtonWithIcon(
			content,
			tr::fresh_PluginMenuItems(),
			st::settingsButton,
			{ &st::menuIconCustomize }
		)->addClickHandler([=] {
			controller->show(Box(FillMenuItemsBox, controller, plugin));
		});
	}
	if (TrustOf(info->publisher) == PluginTrust::Signed) {
		const auto publisher = info->publisher;
		const auto remembered = RememberedPublisher(publisher);
		const auto id = Utf8(plugin);
		const auto reopen = [=] {
			box->closeBox();
			ShowPluginDetails(controller, id);
		};
		Settings::AddButtonWithIcon(
			content,
			remembered.isEmpty()
				? tr::fresh_PluginRememberPublisher()
				: tr::fresh_PluginForgetPublisher(),
			st::settingsButton,
			{ remembered.isEmpty() ? &st::menuIconInfo : &st::menuIconDelete }
		)->addClickHandler([=] {
			if (remembered.isEmpty()) {
				ShowRememberPublisher(
					controller,
					publisher,
					name,
					reopen);
			} else {
				AyuSettings::getInstance().setPluginPublisher(publisher, std::string());
				reopen();
			}
		});
	}
	Settings::AddButtonWithIcon(
		content,
		tr::fresh_PluginLog(),
		st::settingsButton,
		{ &st::menuIconInfo }
	)->addClickHandler([=] {
		controller->show(Box(FillLogBox, plugin, name));
	});
	Settings::AddButtonWithIcon(
		content,
		tr::fresh_PluginsActionLog(),
		st::settingsButton,
		{ &st::menuIconInfo }
	)->addClickHandler([=] {
		controller->show(Box(FillActionLogBox, Utf8(plugin), name));
	});
	if (UsesNetwork(*info)) {
		Settings::AddButtonWithIcon(
			content,
			tr::fresh_PluginsNetwork(),
			st::settingsButton,
			{ &st::menuIconNetwork }
		)->addClickHandler([=] {
			ShowNetworkPanel(controller);
		});
	}
	Settings::AddButtonWithIcon(
		content,
		tr::fresh_PluginUpdateFromFile(),
		st::settingsButton,
		{ &st::menuIconDownload }
	)->addClickHandler([=] {
		AyuUi::ChoosePluginFile(controller);
	});
	if (parsed && parsed->storageExport.declared) {
		Settings::AddButtonWithIcon(
			content,
			tr::fresh_PluginSettingsExport(),
			st::settingsButton,
			{ &st::menuIconExport }
		)->addClickHandler([=] {
			ExportPluginSettings(controller, plugin);
		});
		Settings::AddButtonWithIcon(
			content,
			tr::fresh_PluginSettingsImport(),
			st::settingsButton,
			{ &st::menuIconDownload }
		)->addClickHandler([=] {
			ImportPluginSettings(controller, plugin, name);
		});
	}
	Ui::AddSkip(content);

	const auto weak = base::make_weak(box);
	Settings::AddButtonWithIcon(
		content,
		tr::fresh_PluginRemove(),
		st::settingsAttentionButtonWithIcon,
		{ &st::menuIconDeleteAttention }
	)->addClickHandler([=] {
		controller->show(Ui::MakeConfirmBox({
			.text = tr::fresh_PluginsRemoveConfirmation(
				tr::now,
				lt_name,
				::Ui::Text::Bold(name),
				tr::marked),
			.confirmed = [=](Fn<void()> &&close) {
				Post([=](not_null<fgpl::PluginManager*> manager) {
					manager->uninstall(plugin, true);
				});
				ForgetSettingsPages(plugin);
				ForgetBadges(plugin);
				close();
				if (const auto strong = weak.get()) {
					strong->closeBox();
				}
			},
			.confirmText = tr::fresh_PluginsRemove(),
			.confirmStyle = &st::attentionBoxButton,
		}));
	});
	Ui::AddSkip(content);
	AddInfoBlock(
		content,
		rpl::single(AboutLines(*snapshot, *info, parsed.get(), account)));
}

[[nodiscard]] std::optional<QString> StateKey(const std::string &plugin) {
	const auto snapshot = Snapshot();
	const auto info = snapshot ? snapshot->plugin(plugin) : nullptr;
	if (!info) {
		return std::nullopt;
	}
	const auto session = Core::App().activeAccount().maybeSession();
	const auto granted = snapshot->grantsOf(
		plugin,
		session ? AccountOf(session) : std::string());
	auto permissions = QStringList();
	if (granted) {
		for (const auto &id : granted->granted) {
			permissions.push_back(Utf8(id));
		}
		permissions.push_back(granted->chats
			? QString::number(granted->chats->size())
			: u"all"_q);
	}
	return QStringList{
		Utf8(info->version),
		Utf8(info->problem),
		Utf8(info->disabledReason),
		QString::number(int(info->status)),
		QString::number(int(info->enabled)),
		QString::number(int(info->pendingUpdate)),
		QString::number(int(info->outdated)),
		Utf8(info->publisher),
		permissions.join(','),
	}.join('\n');
}

void FillDetailsBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		std::string plugin) {
	box->setWidth(st::boxWideWidth);
	const auto content = box->addRow(
		object_ptr<Ui::VerticalLayout>(box),
		style::margins());
	const auto shown = content->lifetime().make_state<QString>();
	const auto rebuild = [=] {
		const auto key = StateKey(plugin);
		if (key.has_value() && *key == *shown) {
			return;
		}
		*shown = key.value_or(QString());
		content->clear();
		BuildDetails(box, content, controller, plugin);
	};
	rebuild();
	ListChanges(
	) | rpl::on_next([=] {
		Ui::PostponeCall(content, rebuild);
	}, content->lifetime());
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

using DialogKey = std::tuple<std::string, std::string, std::string>;

struct Dialogs {
	std::map<DialogKey, cbor::Value> pages;
	std::map<DialogKey, QPointer<Ui::GenericBox>> boxes;
	std::map<DialogKey, base::unique_qptr<Ui::SeparatePanel>> panels;
	rpl::event_stream<DialogKey> changes;
};

[[nodiscard]] Dialogs &GetDialogs() {
	static auto result = Dialogs();
	return result;
}

void SendClosed(const std::string &plugin, const std::string &account, const std::string &window) {
	auto map = cbor::Map();
	map.push_back({ "type", cbor::Value::FromText(window.empty() ? "dialog.close" : "window.close") });
	if (!window.empty()) {
		map.push_back({ "window", cbor::Value::FromText(window) });
	}
	Post([=, event = cbor::Value::FromMap(std::move(map))](not_null<fgpl::PluginManager*> manager) {
		manager->send(plugin, account, event);
	}, false);
}

[[nodiscard]] Main::Session *SessionFor(const std::string &account) {
	for (const auto &entry : Core::App().domain().accounts()) {
		if (const auto session = entry.account->maybeSession()) {
			if (AccountOf(session) == account) {
				return session;
			}
		}
	}
	return nullptr;
}

[[nodiscard]] QString PluginName(const std::string &id) {
	const auto snapshot = Snapshot();
	const auto parsed = snapshot ? snapshot->manifest(id) : nullptr;
	return parsed ? Utf8(parsed->name.get(Language())) : Utf8(id);
}

[[nodiscard]] QString AccountSuffix(not_null<Main::Session*> session) {
	return (Core::App().domain().accounts().size() > 1)
		? (u" · "_q + session->user()->name())
		: QString();
}

void FillDialogBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		std::string plugin,
		std::string account,
		std::string window) {
	const auto key = DialogKey(plugin, account, window);
	const auto target = window.empty() ? Target::Dialog : Target::Layer;
	const auto session = SessionFor(account);
	const auto weak = session ? base::make_weak(session) : base::weak_ptr<Main::Session>();
	const auto suffix = session ? AccountSuffix(session) : QString();
	box->setWidth(st::boxWideWidth);
	AddSourceRow(box, PluginName(plugin), suffix);
	const auto content = box->addRow(
		object_ptr<Ui::VerticalLayout>(box),
		style::margins());
	const auto closedByPlugin = box->lifetime().make_state<bool>(false);
	const auto shown = box->lifetime().make_state<std::shared_ptr<Page>>();
	const auto buttonsShown = box->lifetime().make_state<std::optional<QString>>();
	const auto closable = box->lifetime().make_state<bool>(true);
	const auto rebuild = [=] {
		const auto &pages = GetDialogs().pages;
		const auto i = pages.find(key);
		if (i == pages.end() || !weak) {
			return;
		}
		const auto title = TextOf(i->second, "title");
		box->setTitle(rpl::single(title.isEmpty() ? PluginName(plugin) : title));
		const auto flag = i->second.find("closable");
		*closable = !(flag && flag->asBool() == false);
		box->setCloseByEscape(*closable);
		box->setCloseByOutsideClick(*closable);
		ShowPage(content, controller, weak, plugin, &i->second, target, window, *shown);
		const auto signature = StructureOf(cbor::Value::FromMap({
			{ "buttons", i->second.find("buttons") ? *i->second.find("buttons") : cbor::Value() },
		}));
		if (*buttonsShown == signature) {
			return;
		}
		*buttonsShown = signature;
		box->clearButtons();
		const auto buttons = i->second.find("buttons");
		for (const auto &button : (buttons && buttons->asArray()) ? *buttons->asArray() : cbor::Array()) {
			const auto buttonId = TextOf(button, "id").toStdString();
			const auto style = TextOf(button, "style");
			box->addButton(
				rpl::single(TextOf(button, "label")),
				[=] {
					if (const auto strong = weak.get()) {
						SendSetting(strong, plugin, ClickType(target), buttonId, std::nullopt, window);
					}
				},
				(style == u"danger"_q) ? st::attentionBoxButton : st::defaultBoxButton);
		}
		if (*closable) {
			box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		}
	};
	rebuild();
	// WHY: a dialog that cannot be closed must not outlive a plugin that forgot to close it.
	const auto limit = box->lifetime().make_state<base::Timer>([=] {
		if (!*closable) {
			box->closeBox();
		}
	});
	limit->callEach(kUncloseableDialogMs);
	const auto closeByPlugin = [=] {
		*closedByPlugin = true;
		box->closeBox();
	};
	GetDialogs().changes.events(
	) | rpl::filter([=](const auto &changed) {
		return changed == key;
	}) | rpl::on_next([=] {
		if (!GetDialogs().pages.contains(key)) {
			closeByPlugin();
		} else {
			Ui::PostponeCall(content, rebuild);
		}
	}, content->lifetime());
	ListChanges(
	) | rpl::on_next([=] {
		const auto snapshot = Snapshot();
		const auto info = snapshot ? snapshot->plugin(plugin) : nullptr;
		if (!info || !info->enabled || info->status != fgpl::PluginStatus::Running) {
			GetDialogs().pages.erase(key);
			closeByPlugin();
		}
	}, content->lifetime());
	box->boxClosing() | rpl::on_next([=] {
		if (*shown) {
			(*shown)->flushAll();
		}
		auto &dialogs = GetDialogs();
		if (const auto i = dialogs.boxes.find(key);
			i != dialogs.boxes.end() && i->second.data() == box.get()) {
			dialogs.boxes.erase(i);
		}
		if (!*closedByPlugin) {
			dialogs.pages.erase(key);
			if (weak) {
				SendClosed(plugin, account, window);
			}
		}
	}, box->lifetime());
	if (!buttonsShown->has_value()) {
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}
}

void ShowPluginPanel(
		not_null<Window::SessionController*> controller,
		const DialogKey &key) {
	const auto plugin = std::get<0>(key);
	const auto account = std::get<1>(key);
	const auto window = std::get<2>(key);
	const auto session = SessionFor(account);
	const auto weak = session ? base::make_weak(session) : base::weak_ptr<Main::Session>();
	const auto name = PluginName(plugin);
	auto panel = base::make_unique_q<Ui::SeparatePanel>(Ui::SeparatePanelArgs());
	const auto raw = panel.get();
	const auto title = raw->lifetime().make_state<rpl::variable<QString>>(name);
	raw->setTitle(title->value());
	raw->setInnerSize(QSize(st::boxWideWidth, st::boxWideWidth * 3 / 2));

	auto inner = base::make_unique_q<Ui::RpWidget>(raw);
	const auto scroll = Ui::CreateChild<Ui::ScrollArea>(inner.get(), st::boxScroll);
	const auto holder = scroll->setOwnedWidget(object_ptr<Ui::VerticalLayout>(scroll)).data();
	holder->add(
		object_ptr<Ui::FlatLabel>(
			holder,
			SourceText(name, session ? AccountSuffix(session) : QString()),
			st::boxDividerLabel),
		SourcePadding());
	const auto content = holder->add(object_ptr<Ui::VerticalLayout>(holder));
	inner->sizeValue() | rpl::on_next([=](QSize size) {
		scroll->setGeometry(QRect(QPoint(), size));
		holder->resizeToWidth(size.width());
	}, scroll->lifetime());

	const auto shown = raw->lifetime().make_state<std::shared_ptr<Page>>();
	const auto closedByPlugin = raw->lifetime().make_state<bool>(false);
	const auto rebuild = [=] {
		const auto &pages = GetDialogs().pages;
		const auto i = pages.find(key);
		if (i == pages.end() || !weak) {
			return;
		}
		const auto pageTitle = TextOf(i->second, "title");
		*title = pageTitle.isEmpty() ? name : pageTitle;
		ShowPage(content, controller, weak, plugin, &i->second, Target::Panel, window, *shown);
	};
	rebuild();
	const auto closeByPlugin = [=] {
		*closedByPlugin = true;
		raw->hideGetDuration();
	};
	GetDialogs().changes.events(
	) | rpl::filter([=](const DialogKey &changed) {
		return changed == key;
	}) | rpl::on_next([=] {
		if (!GetDialogs().pages.contains(key)) {
			closeByPlugin();
		} else {
			Ui::PostponeCall(content, rebuild);
		}
	}, raw->lifetime());
	ListChanges(
	) | rpl::on_next([=] {
		const auto snapshot = Snapshot();
		const auto info = snapshot ? snapshot->plugin(plugin) : nullptr;
		if (!info || !info->enabled || info->status != fgpl::PluginStatus::Running) {
			GetDialogs().pages.erase(key);
			closeByPlugin();
		}
	}, raw->lifetime());
	raw->closeRequests() | rpl::on_next([=] {
		raw->hideGetDuration();
	}, raw->lifetime());
	raw->closeEvents() | rpl::on_next([=] {
		if (*shown) {
			(*shown)->flushAll();
		}
		if (!*closedByPlugin) {
			GetDialogs().pages.erase(key);
			if (weak) {
				SendClosed(plugin, account, window);
			}
		}
		crl::on_main([=] {
			auto &panels = GetDialogs().panels;
			if (const auto i = panels.find(key); i != panels.end() && i->second.get() == raw) {
				panels.erase(i);
			}
		});
	}, raw->lifetime());

	raw->showInner(std::move(inner));
	raw->showAndActivate();
	GetDialogs().panels[key] = std::move(panel);
}

[[nodiscard]] QString Age(crl::time opened) {
	const auto seconds = std::max<crl::time>(0, (crl::now() - opened) / 1000);
	return (seconds < 60)
		? tr::fresh_PluginsNetworkSeconds(tr::now, lt_seconds, QString::number(seconds))
		: tr::fresh_PluginsNetworkMinutes(tr::now, lt_minutes, QString::number(seconds / 60));
}


[[nodiscard]] QString DurationText(crl::time duration) {
	return (duration < 10000)
		? (QString::number(duration) + u" ms"_q)
		: (QString::number(duration / 1000., 'f', 1) + u" s"_q);
}

[[nodiscard]] ConsoleLine NetworkLineOf(const NetworkEvent &event) {
	const auto https = (event.kind == u"HTTPS"_q);
	const auto open = (event.action == u"open"_q);
	const auto code = https ? event.result.toInt() : 0;
	const auto numeric = (code > 0);
	const auto status = numeric
		? event.result
		: event.failed
		? u"ERR"_q
		: open
		? u"OK"_q
		: QString();
	const auto statusColor = (event.failed || code >= 400)
		? ConsoleColor::Bad
		: (code >= 300)
		? ConsoleColor::Normal
		: ConsoleColor::Good;
	const auto details = numeric ? QString() : event.result;
	const auto gap = u"  "_q;
	auto parts = std::vector<ConsolePart>{
		{ LogTime(event.when) + gap, ConsoleColor::Dim },
		{ PadRight(PluginName(event.plugin.toStdString()), 12) + gap },
		{ PadRight(https ? event.action : (event.kind + ' ' + event.action), 9)
			+ gap },
		{ PadRight(status, 3), statusColor },
		{ gap + (open
			? QString(19, ' ')
			: (PadLeft(Ui::FormatSizeText(qint64(event.received)), 8)
				+ u"↓ "_q
				+ PadLeft(Ui::FormatSizeText(qint64(event.sent)), 8)
				+ u"↑"_q))
			+ gap
			+ PadLeft(open ? QString() : DurationText(event.duration), 7)
			+ gap, ConsoleColor::Dim },
		{ event.target },
	};
	if (!details.isEmpty()) {
		parts.push_back({
			(open && !event.failed ? u" → "_q : u"  "_q) + details,
			event.failed ? ConsoleColor::Bad : ConsoleColor::Dim,
		});
	}
	return { .parts = std::move(parts), .problem = event.failed };
}

void FillNetworkLogBox(not_null<Ui::GenericBox*> box) {
	FillConsoleBox(box, {
		.title = tr::fresh_PluginsNetworkLog(),
		.problemsTab = tr::fresh_PluginsNetworkLogTabErrors(tr::now),
		.empty = tr::fresh_PluginsNetworkLogEmpty(tr::now),
		.lines = [] {
			auto result = std::vector<ConsoleLine>();
			for (const auto &event : NetworkLog()) {
				result.push_back(NetworkLineOf(event));
			}
			return result;
		},
		.clear = [] {
			ClearNetworkLog();
		},
	});
}

[[nodiscard]] QString NetworkTotalText(const fgpl::PluginInfo &info) {
	return tr::fresh_PluginsNetworkTotal(
		tr::now,
		lt_received,
		Ui::FormatSizeText(qint64(info.stats.netReceived)),
		lt_sent,
		Ui::FormatSizeText(qint64(info.stats.netSent)));
}

[[nodiscard]] QString ConnectionText(const ConnectionView &view) {
	const auto endpoint = view.host + ':' + QString::number(view.port)
		+ (!view.via.isEmpty()
			? u" ("_q + view.via + ')'
			: (view.address.isEmpty() || view.address == view.host)
			? QString()
			: u" ("_q + view.address + ')');
	return tr::fresh_PluginsNetworkRow(
		tr::now,
		lt_kind,
		view.kind,
		lt_endpoint,
		endpoint,
		lt_received,
		Ui::FormatSizeText(qint64(view.received)),
		lt_sent,
		Ui::FormatSizeText(qint64(view.sent)),
		lt_age,
		Age(view.opened));
}

void FillNetworkBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	struct State {
		QString layout;
		bool built = false;
		std::map<QString, std::unique_ptr<rpl::variable<QString>>> totals;
		std::map<int64, std::unique_ptr<rpl::variable<QString>>> rows;
	};
	box->setTitle(tr::fresh_PluginsNetwork());
	box->setWidth(st::boxWideWidth);
	const auto content = box->addRow(
		object_ptr<Ui::VerticalLayout>(box),
		style::margins());
	const auto state = box->lifetime().make_state<State>();
	const auto refresh = [=] {
		const auto snapshot = Snapshot();
		const auto plugins = snapshot ? snapshot->plugins : std::vector<fgpl::PluginInfo>();
		const auto connections = Connections();
		auto shownPlugins = std::vector<const fgpl::PluginInfo*>();
		auto layout = QStringList();
		for (const auto &info : plugins) {
			const auto id = Utf8(info.id);
			const auto own = ranges::any_of(connections, [&](const ConnectionView &view) {
				return view.plugin == id;
			});
			if (!UsesNetwork(info) && !own) {
				continue;
			}
			shownPlugins.push_back(&info);
			layout.push_back(id);
			for (const auto &view : connections) {
				if (view.plugin == id) {
					layout.push_back(QString::number(view.id));
				}
			}
		}
		if (state->built && state->layout == layout.join('\n')) {
			for (const auto info : shownPlugins) {
				if (const auto i = state->totals.find(Utf8(info->id)); i != state->totals.end()) {
					*i->second = NetworkTotalText(*info);
				}
			}
			for (const auto &view : connections) {
				if (const auto i = state->rows.find(view.id); i != state->rows.end()) {
					*i->second = ConnectionText(view);
				}
			}
			return;
		}
		state->layout = layout.join('\n');
		state->built = true;
		content->clear();
		state->totals.clear();
		state->rows.clear();
		for (const auto info : shownPlugins) {
			const auto id = Utf8(info->id);
			if (info != shownPlugins.front()) {
				Ui::AddDivider(content);
			}
			Ui::AddSubsectionTitle(content, rpl::single(PluginName(info->id)));
			auto &total = state->totals[id];
			total = std::make_unique<rpl::variable<QString>>(NetworkTotalText(*info));
			content->add(object_ptr<Ui::FlatLabel>(
				content,
				total->value(),
				st::boxDividerLabel), st::boxRowPadding);
			auto own = 0;
			for (const auto &view : connections) {
				if (view.plugin != id) {
					continue;
				}
				++own;
				auto &text = state->rows[view.id];
				text = std::make_unique<rpl::variable<QString>>(ConnectionText(view));
				const auto connection = view.id;
				Settings::AddButtonWithLabel(
					content,
					text->value(),
					rpl::single(tr::fresh_PluginsNetworkClose(tr::now)),
					st::settingsButtonNoIcon
				)->addClickHandler([=] {
					CloseConnection(connection);
				});
			}
			if (!own) {
				content->add(object_ptr<Ui::FlatLabel>(
					content,
					tr::fresh_PluginsNetworkIdle(tr::now),
					st::boxDividerLabel), st::boxRowPadding);
			}
			Ui::AddSkip(content);
		}
		if (shownPlugins.empty()) {
			content->add(object_ptr<Ui::FlatLabel>(
				content,
				tr::fresh_PluginsNetworkEmpty(tr::now),
				st::boxLabel), st::boxRowPadding);
		}
	};
	refresh();
	const auto timer = box->lifetime().make_state<base::Timer>(refresh);
	timer->callEach(1000);
	box->addLeftButton(tr::fresh_PluginsNetworkLog(), [=] {
		controller->show(Box(FillNetworkLogBox));
	});
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

} // namespace

namespace {

[[nodiscard]] QString RiskText(fgpl::Risk risk) {
	switch (risk) {
	case fgpl::Risk::ExfiltrationPossible: return tr::fresh_RiskExfiltration(tr::now);
	case fgpl::Risk::AnyServer: return tr::fresh_RiskAnyServer(tr::now);
	case fgpl::Risk::RawSockets: return tr::fresh_RiskSockets(tr::now);
	case fgpl::Risk::DeletedMessages: return tr::fresh_RiskDeleted(tr::now);
	case fgpl::Risk::SendsInYourName: return tr::fresh_RiskSends(tr::now);
	case fgpl::Risk::ChangesOutgoing: return tr::fresh_RiskOutgoing(tr::now);
	case fgpl::Risk::ChangesIncoming: return tr::fresh_RiskIncoming(tr::now);
	case fgpl::Risk::Moderates: return tr::fresh_RiskModerate(tr::now);
	case fgpl::Risk::LocalNetwork: return tr::fresh_RiskLocal(tr::now);
	case fgpl::Risk::ChangesMessages: return tr::fresh_RiskChangesMessages(tr::now);
	case fgpl::Risk::Background: return tr::fresh_RiskBackground(tr::now);
	case fgpl::Risk::Clipboard: return tr::fresh_RiskClipboard(tr::now);
	case fgpl::Risk::Files: return tr::fresh_RiskFiles(tr::now);
	case fgpl::Risk::Folder: return tr::fresh_RiskFolder(tr::now);
	case fgpl::Risk::AiProvider: return tr::fresh_RiskAiProvider(tr::now);
	case fgpl::Risk::TranscribeProvider: return tr::fresh_RiskTranscribeProvider(tr::now);
	case fgpl::Risk::FolderExfiltration: return tr::fresh_RiskFolderExfiltration(tr::now);
	case fgpl::Risk::PluginMessages: return tr::fresh_RiskPlugins(tr::now);
	}
	return QString();
}

[[nodiscard]] const style::icon *PermissionIcon(const std::string &id) {
	static const auto icons = std::map<std::string, const style::icon*>{
		{ "messages.read", &st::menuIconChatBubble },
		{ "messages.read_deleted", &st::menuIconChatBubble },
		{ "messages.send", &st::menuIconChatBubble },
		{ "messages.transform_outgoing", &st::menuIconEdit },
		{ "messages.transform_incoming", &st::menuIconEdit },
		{ "messages.history", &st::menuIconChatBubble },
		{ "media.read", &st::menuIconFile },
		{ "media.download", &st::menuIconDownload },
		{ "media.read_outgoing", &st::menuIconFile },
		{ "chats.list", &st::menuIconChats },
		{ "chat.info", &st::menuIconInfo },
		{ "account.info", &st::menuIconProfile },
		{ "stars.balance", &st::menuIconEarn },
		{ "composer.draft", &st::menuIconEdit },
		{ "contacts.list", &st::menuIconProfile },
		{ "settings.read", &st::menuIconSettings },
		{ "folders.list", &st::menuIconShowInFolder },
		{ "folders.manage", &st::menuIconShowInFolder },
		{ "settings.write", &st::menuIconSettings },
		{ "ui.menu", &st::menuIconCustomize },
		{ "ui.command", &st::menuIconBotCommands },
		{ "ui.link", &st::menuIconLink },
		{ "ui.settings_page", &st::menuIconSettings },
		{ "ui.composer_button", &st::menuIconCustomize },
		{ "ui.dialog", &st::menuIconCustomize },
		{ "ui.toast", &st::menuIconInfo },
		{ "ui.badges", &st::menuIconInfo },
		{ "notifications", &st::menuIconNotifications },
		{ "notifications.suppress", &st::menuIconMute },
		{ "net.https", &st::menuIconNetwork },
		{ "net.tcp", &st::menuIconNetwork },
		{ "net.udp", &st::menuIconNetwork },
		{ "net.ws", &st::menuIconNetwork },
		{ "net.local", &st::menuIconNetwork },
		{ "storage.private", &st::menuIconDownload },
		{ "storage.sql", &st::menuIconDownload },
		{ "plugins.message", &st::menuIconBot },
		{ "fs.user_selected", &st::menuIconFile },
		{ "fs.folder", &st::menuIconFile },
		{ "clipboard", &st::menuIconCopy },
		{ "background", &st::menuIconPowerUsage },
		{ "messages.edit", &st::menuIconEdit },
		{ "messages.delete", &st::menuIconDelete },
		{ "messages.react", &st::menuIconReactions },
		{ "users.info", &st::menuIconProfile },
		{ "chats.active", &st::menuIconShowInChat },
		{ "messages.ids", &st::menuIconChatBubble },
		{ "chats.activity", &st::menuIconShowInChat },
		{ "users.presence", &st::menuIconProfile },
		{ "stories.read", &st::menuIconStoriesSave },
		{ "calls.activity", &st::menuIconPhone },
		{ "image.process", &st::menuIconPhoto },
		{ "app.activity", &st::menuIconInfo },
		{ "translate.provide", &st::menuIconTranslate },
		{ "bots.inline", &st::menuIconBot },
		{ "chats.manage", &st::menuIconPin },
		{ "chats.moderate", &st::menuIconBlock },
		{ "contacts.manage", &st::menuIconProfile },
		{ "ghost.control", &st::ayuGhostIcon },
	};
	const auto i = icons.find(id);
	return (i != icons.end()) ? i->second : &st::menuIconLock;
}

[[nodiscard]] bool SeesChats(const fgpl::Manifest &manifest) {
	static const auto scoped = std::set<std::string>{
		"messages.read", "messages.read_deleted", "messages.history",
		"messages.send", "messages.transform_outgoing", "messages.transform_incoming", "chats.list",
		"chat.info", "media.read", "media.read_outgoing", "media.download", "composer.draft", "folders.list",
		"messages.edit", "messages.delete", "messages.react", "chats.active",
		"messages.ids", "chats.activity", "stories.read", "calls.activity",
		"chats.manage", "chats.moderate", "folders.manage", "transcribe.provide", "notifications.suppress",
	};
	return ranges::any_of(manifest.permissions, [](const auto &request) {
		return scoped.contains(request.id);
	});
}

void ChooseChats(
		not_null<Window::SessionController*> controller,
		std::set<int64_t> current,
		Fn<void(std::set<int64_t>)> done) {
	const auto session = &controller->session();
	auto peers = base::flat_set<not_null<History*>>();
	auto hidden = std::set<int64_t>();
	for (const auto id : current) {
		if (const auto history = session->data().historyLoaded(PeerId(uint64(id)))) {
			peers.emplace(history);
		} else {
			hidden.insert(id);
		}
	}
	auto list = std::make_unique<EditFilterChatsListController>(
		session,
		tr::fresh_PluginChatsChoose(),
		Data::ChatFilter::Flag::Chatlist,
		Data::ChatFilter::Flags(),
		peers,
		kMaxPluginChats,
		nullptr);
	auto initBox = [=](not_null<PeerListBox*> box) {
		box->addButton(tr::lng_settings_save(), crl::guard(box, [=] {
			auto chosen = hidden;
			for (const auto &peer : box->collectSelectedRows()) {
				chosen.insert(int64_t(peer->id.value));
			}
			done(std::move(chosen));
			box->closeBox();
		}));
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	};
	controller->show(Box<PeerListBox>(std::move(list), std::move(initBox)));
}

} // namespace

Fn<std::optional<fgpl::GrantDecision>()> AddPermissionsEditor(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		const fgpl::Manifest &manifest,
		const std::optional<fgpl::GrantDecision> &current,
		const std::vector<std::string> &added) {
	const auto container = box->verticalLayout();
	const auto granted = box->lifetime().make_state<
		rpl::variable<std::set<std::string>>>();
	auto initial = std::set<std::string>();
	auto checks = std::make_shared<std::vector<std::pair<std::string, DetailedSettingsButton*>>>();

	if (manifest.permissions.empty()) {
		Ui::AddSkip(container);
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::fresh_PluginNoPermissions(tr::now),
			st::boxLabel));
	}
	const auto refresh = [=] {
		auto now = std::set<std::string>();
		for (const auto &[id, button] : *checks) {
			if (button->toggled()) {
				now.insert(id);
			}
		}
		*granted = std::move(now);
	};
	const auto backgroundFor = [](fgpl::Danger danger) {
		return (danger == fgpl::Danger::High)
			? &st::settingsIconBg1
			: (danger == fgpl::Danger::Medium)
			? &st::settingsIconBg3
			: &st::settingsIconBg2;
	};
	const auto addRow = [&](const fgpl::PermissionRequest *request) {
		const auto fresh = ranges::any_of(added, [&](const std::string &id) {
			return (id == request->id)
				|| id.starts_with(request->id + ':');
		});
		const auto checked = request->required
			|| !current
			|| fresh
			|| current->granted.contains(request->id);
		if (checked) {
			initial.insert(request->id);
		}
		auto about = QStringList();
		if (fresh) {
			about.push_back(tr::fresh_PluginPermissionNewShort(tr::now));
		}
		const auto reason = Utf8(request->reason.get(Language()));
		about.push_back(reason.isEmpty() ? Utf8(request->id) : reason);
		if (!request->ports.empty()) {
			auto ports = QStringList();
			for (const auto &[low, high] : request->ports) {
				ports.push_back((low == high)
					? QString::number(low)
					: QString::number(low) + QChar(0x2013) + QString::number(high));
			}
			about.push_back(tr::fresh_PermLocalPorts(
				tr::now,
				lt_ports,
				ports.join(u", "_q)));
		}
		const auto title = PermissionTitle(
			request->id,
			(request->id == "fs.folder") ? request->mode : request->scope);
		const auto danger = fgpl::PermissionDanger(request->id, request->scope);
		const auto button = AddDetailedSettingsButton(
			container,
			rpl::single(title),
			rpl::single(about.join(u" · "_q)),
			{
				.icon = PermissionIcon(request->id),
				.background = backgroundFor(danger),
			},
			rpl::single(checked),
			(danger == fgpl::Danger::High)
				? st::pluginPermissionButtonStyleHigh
				: (danger == fgpl::Danger::Medium)
				? st::pluginPermissionButtonStyleMedium
				: st::pluginPermissionButtonStyleLow);
		button->setIconColor(&st::settingsIconFg);
		if (request->required) {
			button->setToggleHidden(true);
		}
		button->finishAnimating();
		button->toggledChanges() | rpl::on_next(refresh, button->lifetime());
		checks->emplace_back(request->id, button.get());
	};
	auto required = std::vector<const fgpl::PermissionRequest*>();
	auto optional = std::vector<const fgpl::PermissionRequest*>();
	for (const auto &request : manifest.permissions) {
		(request.required ? required : optional).push_back(&request);
	}
	const auto byDanger = [](
			const fgpl::PermissionRequest *a,
			const fgpl::PermissionRequest *b) {
		return int(fgpl::PermissionDanger(a->id, a->scope))
			> int(fgpl::PermissionDanger(b->id, b->scope));
	};
	ranges::stable_sort(required, byDanger);
	ranges::stable_sort(optional, byDanger);
	if (!required.empty()) {
		Ui::AddSkip(container);
		Ui::AddSubsectionTitle(
			container,
			tr::fresh_PluginPermissionRequiredShort());
		for (const auto request : required) {
			addRow(request);
		}
	}
	if (!optional.empty()) {
		if (!required.empty()) {
			Ui::AddSkip(container);
			Ui::AddDivider(container);
		}
		Ui::AddSkip(container);
		Ui::AddSubsectionTitle(
			container,
			tr::fresh_PluginPermissionOptionalShort());
		for (const auto request : optional) {
			addRow(request);
		}
	}
	*granted = std::move(initial);

	const auto chatsMode = std::make_shared<Ui::RadiobuttonGroup>(
		(current && current->chats)
			? 1
			: ranges::any_of(manifest.permissions, [](const auto &request) {
				return request.scope == "selected";
			})
			? 1
			: 0);
	const auto chats = std::make_shared<std::set<int64_t>>(
		(current && current->chats) ? *current->chats : std::set<int64_t>());
	const auto chatsShown = SeesChats(manifest);
	if (chatsShown) {
		if (!manifest.permissions.empty()) {
			Ui::AddSkip(container);
			Ui::AddDivider(container);
		}
		Ui::AddSkip(container);
		Ui::AddSubsectionTitle(container, tr::fresh_PluginChats());
		const auto all = box->addRow(object_ptr<Ui::Radiobutton>(
			box,
			chatsMode,
			0,
			tr::fresh_PluginChatsAll(tr::now),
			st::defaultBoxCheckbox));
		const auto onlySelected = ranges::any_of(manifest.permissions, [](const auto &request) {
			return request.scope == "selected";
		});
		all->setDisabled(onlySelected);
		Ui::AddSkip(container, st::defaultVerticalListSkip / 2);
		box->addRow(object_ptr<Ui::Radiobutton>(
			box,
			chatsMode,
			1,
			tr::fresh_PluginChatsSelected(tr::now),
			st::defaultBoxCheckbox));
		const auto picker = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));
		const auto count = box->lifetime().make_state<rpl::variable<int>>(
			int(chats->size()));
		Ui::AddSkip(picker->entity(), st::defaultVerticalListSkip / 2);
		Settings::AddButtonWithLabel(
			picker->entity(),
			tr::fresh_PluginChatsChoose(),
			count->value() | rpl::map([](int value) {
				return tr::fresh_PluginChatsCount(
					tr::now,
					lt_amount,
					QString::number(value));
			}),
			st::settingsButton,
			{ &st::menuIconChats }
		)->addClickHandler([=] {
			ChooseChats(controller, *chats, crl::guard(box, [=](std::set<int64_t> chosen) {
				*chats = std::move(chosen);
				*count = int(chats->size());
			}));
		});
		picker->toggleOn(chatsMode->value() | rpl::map([](int value) {
			return value == 1;
		}));
		picker->finishAnimating();
		Ui::AddSkip(container);
		Ui::AddDividerText(container, tr::fresh_PluginChatsAbout());
	}

	const auto folderRequest = ranges::find(
		manifest.permissions,
		std::string("fs.folder"),
		&fgpl::PermissionRequest::id);
	const auto folderShown = (folderRequest != end(manifest.permissions));
	const auto folder = std::make_shared<QString>(
		(current && !current->folder.empty()) ? Utf8(current->folder) : QString());
	if (folderShown) {
		const auto wrap = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));
		const auto inner = wrap->entity();
		Ui::AddSkip(inner);
		Ui::AddSubsectionTitle(inner, tr::fresh_PluginFolder());
		const auto shown = box->lifetime().make_state<rpl::variable<QString>>(*folder);
		Settings::AddButtonWithLabel(
			inner,
			tr::fresh_PluginFolderChoose(),
			shown->value() | rpl::map([](const QString &path) {
				return path.isEmpty()
					? tr::fresh_PluginFolderNone(tr::now)
					: QDir::toNativeSeparators(path);
			}),
			st::settingsButton,
			{ &st::menuIconFile }
		)->addClickHandler([=] {
			FileDialog::GetFolder(
				box.get(),
				tr::fresh_PluginFolderChoose(tr::now),
				*folder,
				crl::guard(box, [=](QString &&result) {
					const auto checked = fgpl::folder::CheckRoot(
						result.toUtf8().toStdString());
					if (!checked.ok()) {
						controller->showToast(tr::fresh_PluginFolderRefused(tr::now));
						return;
					}
					*folder = Utf8(checked.value());
					*shown = *folder;
				}));
		});
		Ui::AddSkip(inner);
		Ui::AddDividerText(
			inner,
			(folderRequest->mode == "write")
				? tr::fresh_PluginFolderAboutWrite()
				: tr::fresh_PluginFolderAboutRead());
		wrap->toggleOn(granted->value() | rpl::map([](const std::set<std::string> &now) {
			return now.contains("fs.folder");
		}));
		wrap->finishAnimating();
	}

	Ui::AddSkip(container);
	AddInfoBlock(
		container,
		granted->value() | rpl::map([](const std::set<std::string> &now) {
			auto lines = QStringList();
			for (const auto &note : fgpl::RiskNotes(now)) {
				lines.push_back(u"• "_q + RiskText(note.risk));
			}
			if (lines.isEmpty()) {
				return QStringList{ tr::fresh_PluginRisksNone(tr::now) };
			}
			lines.push_front(tr::fresh_PluginRisks(tr::now));
			return lines;
		}));
	Ui::AddSkip(container);

	return [=]() -> std::optional<fgpl::GrantDecision> {
		auto result = fgpl::GrantDecision();
		for (const auto &[id, button] : *checks) {
			if (button->toggled()) {
				result.granted.insert(id);
			}
		}
		if (folderShown && result.granted.contains("fs.folder")) {
			if (folder->isEmpty()) {
				controller->showToast(tr::fresh_PluginFolderChoose(tr::now));
				return std::nullopt;
			}
			result.folder = folder->toUtf8().toStdString();
		}
		if (chatsShown && chatsMode->current() == 1) {
			if (chats->empty()) {
				controller->showToast(tr::fresh_PluginChatsNone(tr::now));
				return std::nullopt;
			}
			result.chats = *chats;
		}
		return result;
	};
}

PluginTrust TrustOf(const std::string &publisher) {
	return IsOfficialPublisher(publisher)
		? PluginTrust::Official
		: publisher.empty()
		? PluginTrust::Unsigned
		: PluginTrust::Signed;
}

QString PublisherShort(const std::string &publisher) {
	auto digits = QString();
	for (const auto ch : publisher) {
		if (ch != ' ') {
			digits.push_back(QChar(uchar(ch)).toUpper());
		}
	}
	return (digits.size() < 8)
		? digits
		: digits.mid(0, 4) + QChar(0x00B7) + digits.mid(4, 4);
}

QString RememberedPublisher(const std::string &publisher) {
	const auto &known = AyuSettings::getInstance().pluginPublishers();
	const auto found = known.find(publisher);
	return (found != known.end() && TrustOf(publisher) == PluginTrust::Signed)
		? Utf8(found->second)
		: QString();
}

namespace {

void FillRememberBox(
		not_null<Ui::GenericBox*> box,
		std::string publisher,
		QString suggested,
		Fn<void()> done) {
	box->setTitle(tr::fresh_PluginRememberTitle());
	const auto field = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		tr::fresh_PluginRememberName(),
		suggested));
	field->setMaxLength(40);
	box->setFocusCallback([=] { field->setFocusFast(); });
	const auto save = [=] {
		const auto name = field->getLastText().trimmed();
		if (name.isEmpty()) {
			field->showError();
			return;
		}
		AyuSettings::getInstance().setPluginPublisher(
			publisher,
			name.toUtf8().toStdString());
		box->closeBox();
		if (done) {
			done();
		}
	};
	field->submits() | rpl::on_next(save, field->lifetime());
	box->addButton(tr::lng_settings_save(), save);
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

} // namespace

void ShowRememberPublisher(
		not_null<Window::SessionController*> controller,
		const std::string &publisher,
		const QString &suggested,
		Fn<void()> done) {
	controller->show(Box(FillRememberBox, publisher, suggested, std::move(done)));
}

PluginHeader HeaderFor(
		const fgpl::Manifest &manifest,
		const std::string &publisher,
		QByteArray icon) {
	return {
		.name = Utf8(manifest.name.get(Language())),
		.version = Utf8(manifest.version.text()),
		.author = Utf8(manifest.authorName),
		.description = Utf8(manifest.description.get(Language())),
		.license = Utf8(manifest.license),
		.homepage = Utf8(manifest.homepage.empty() ? manifest.authorUrl : manifest.homepage),
		.repository = Utf8(manifest.repository),
		.support = Utf8(manifest.support),
		.trust = TrustOf(publisher),
		.key = PublisherShort(publisher),
		.trusted = RememberedPublisher(publisher),
		.icon = std::move(icon),
	};
}

namespace {

// Formatting and https links only: no mentions, commands, emoji or numbers.
[[nodiscard]] TextWithEntities DescriptionText(const QString &description) {
	auto result = TextWithEntities{ description };
	TextUtilities::ParseEntities(
		result,
		TextParseMarkdown | TextParseLinks | TextParseMultiline);
	auto kept = EntitiesInText();
	for (const auto &entity : result.entities) {
		switch (entity.type()) {
		case EntityType::Bold:
		case EntityType::Italic:
		case EntityType::Underline:
		case EntityType::StrikeOut:
		case EntityType::Code:
		case EntityType::Pre:
		case EntityType::Blockquote:
		case EntityType::Spoiler:
			kept.push_back(entity);
			break;
		case EntityType::Url:
			if (result.text.mid(entity.offset(), entity.length()).startsWith(
					u"https://"_q,
					Qt::CaseInsensitive)) {
				kept.push_back(entity);
			}
			break;
		case EntityType::CustomUrl:
			if (entity.data().startsWith(u"https://"_q, Qt::CaseInsensitive)) {
				kept.push_back(entity);
			}
			break;
		default:
			break;
		}
	}
	result.entities = std::move(kept);
	return result;
}

} // namespace

QImage DecodePluginIcon(const QByteArray &bytes) {
	return DecodeRaster(bytes);
}

void AddPluginHeader(
		not_null<Ui::VerticalLayout*> container,
		const PluginHeader &data) {
	const auto row = container->add(
		object_ptr<Ui::RpWidget>(container),
		st::boxRowPadding);
	const auto size = st::pluginHeaderIconSize;
	auto image = data.icon.isEmpty() ? QImage() : DecodeRaster(data.icon);
	if (!image.isNull()) {
		const auto ratio = style::DevicePixelRatio();
		image = image.scaled(
			size * ratio,
			size * ratio,
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
		image.setDevicePixelRatio(ratio);
	}
	const auto letter = data.name.isEmpty() ? QString() : data.name.left(1).toUpper();
	row->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(row);
		PainterHighQualityEnabler hq(p);
		const auto rect = QRect(0, 0, size, size);
		auto path = QPainterPath();
		path.addRoundedRect(rect, st::pluginHeaderIconRadius, st::pluginHeaderIconRadius);
		if (!image.isNull()) {
			p.setClipPath(path);
			const auto shown = image.size() / image.devicePixelRatio();
			p.drawImage(
				QRect(
					(size - shown.width()) / 2,
					(size - shown.height()) / 2,
					shown.width(),
					shown.height()),
				image);
			return;
		}
		p.fillPath(path, st::settingsIconBg5);
		p.setPen(st::settingsIconFg);
		p.setFont(st::pluginHeaderLetterFont);
		p.drawText(rect, letter, style::al_center);
	}, row->lifetime());

	const auto title = Ui::CreateChild<Ui::FlatLabel>(
		row,
		data.name,
		st::pluginHeaderTitle);
	auto details = QStringList{ tr::fresh_PluginVersionShort(tr::now, lt_version, data.version) };
	if (!data.author.isEmpty()) {
		details.push_back(tr::fresh_PluginBy(tr::now, lt_author, data.author));
	}
	const auto subtitle = Ui::CreateChild<Ui::FlatLabel>(
		row,
		details.join(u" · "_q),
		st::pluginHeaderSubtitle);
	const auto keyed = (data.trust == PluginTrust::Signed);
	const auto badge = Ui::CreateChild<Ui::FlatLabel>(
		row,
		(data.trust == PluginTrust::Official)
			? (u"✓ "_q + tr::fresh_PluginOfficial(tr::now))
			: keyed
			? tr::fresh_PluginSignedKey(tr::now, lt_key, data.key)
			: (u"⚠ "_q + tr::fresh_PluginUnofficial(tr::now)),
		(data.trust == PluginTrust::Official)
			? st::pluginHeaderOfficial
			: keyed
			? st::pluginHeaderSubtitle
			: st::pluginHeaderUnofficial);
	auto labels = std::vector<Ui::FlatLabel*>{ title, subtitle, badge };
	const auto keyIcon = keyed ? Ui::CreateChild<Ui::RpWidget>(row) : nullptr;
	if (keyed) {
		labels.push_back(Ui::CreateChild<Ui::FlatLabel>(
			row,
			tr::fresh_PluginNotOfficial(tr::now),
			st::pluginHeaderSubtitle));
		keyIcon->resize(st::pluginHeaderKeySize, st::pluginHeaderKeySize);
		keyIcon->setAttribute(Qt::WA_TransparentForMouseEvents);
		keyIcon->show();
		keyIcon->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(keyIcon);
			PainterHighQualityEnabler hq(p);
			const auto side = qreal(st::pluginHeaderKeySize);
			const auto ring = side * 0.2;
			auto pen = QPen(st::pluginHeaderSubtitle.textFg->c);
			pen.setWidthF(side / 10.);
			pen.setCapStyle(Qt::RoundCap);
			p.setPen(pen);
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(QPointF(side * 0.25, side * 0.5), ring, ring);
			p.drawLine(QPointF(side * 0.45, side * 0.5), QPointF(side * 0.95, side * 0.5));
			p.drawLine(QPointF(side * 0.95, side * 0.5), QPointF(side * 0.95, side * 0.72));
			p.drawLine(QPointF(side * 0.75, side * 0.5), QPointF(side * 0.75, side * 0.68));
		}, keyIcon->lifetime());
	}
	if (keyed && !data.trusted.isEmpty()) {
		labels.push_back(Ui::CreateChild<Ui::FlatLabel>(
			row,
			tr::fresh_PluginTrustedPublisher(tr::now, lt_name, data.trusted),
			st::pluginHeaderSubtitle));
	}
	for (const auto label : labels) {
		label->show();
	}
	const auto indent = keyed
		? (st::pluginHeaderKeySize + st::pluginHeaderKeySkip)
		: 0;
	row->widthValue() | rpl::on_next([=](int width) {
		const auto left = size + st::pluginHeaderSkip;
		const auto available = std::max(width - left, 1);
		auto top = 0;
		for (const auto label : labels) {
			const auto shift = (label == badge) ? indent : 0;
			label->resizeToWidth(std::max(available - shift, 1));
			label->moveToLeft(left + shift, top, width);
			if (keyIcon && label == badge) {
				keyIcon->moveToLeft(
					left,
					top + (st::pluginHeaderSubtitle.style.font->height - st::pluginHeaderKeySize) / 2,
					width);
			}
			top += label->height() + st::pluginHeaderLineSkip;
		}
		const auto height = std::max(size, top);
		if (row->height() != height) {
			row->resize(width, height);
		}
	}, row->lifetime());

	if (!data.description.isEmpty()) {
		Ui::AddSkip(container);
		container->add(
			object_ptr<Ui::FlatLabel>(
				container,
				rpl::single(DescriptionText(data.description)),
				st::boxLabel),
			st::boxRowPadding);
	}
	auto links = TextWithEntities();
	const auto link = [&](const QString &url, const QString &text) {
		if (url.isEmpty()) {
			return;
		} else if (!links.text.isEmpty()) {
			links.append(u" · "_q);
		}
		links.append(::Ui::Text::Link(text, url));
	};
	link(data.homepage, tr::fresh_PluginHomepage(tr::now));
	link(data.repository, tr::fresh_PluginRepository(tr::now));
	link(data.support, tr::fresh_PluginSupport(tr::now));
	if (!data.license.isEmpty()) {
		if (!links.text.isEmpty()) {
			links.append(u" · "_q);
		}
		links.append(tr::fresh_PluginLicense(tr::now, lt_license, data.license));
	}
	if (!links.text.isEmpty()) {
		Ui::AddSkip(container, st::defaultVerticalListSkip / 2);
		container->add(
			object_ptr<Ui::FlatLabel>(
				container,
				rpl::single(links),
				st::boxDividerLabel),
			st::boxRowPadding);
	}
}

QString AcceptsFrom(const std::vector<std::string> &senders) {
	auto names = QStringList();
	for (const auto &sender : senders) {
		names.push_back((sender == "*")
			? tr::fresh_PluginAcceptsAny(tr::now)
			: QString::fromStdString(sender));
	}
	return tr::fresh_PluginAcceptsFrom(tr::now, lt_list, names.join(u", "_q));
}

QString LimitsText(const fgpl::Manifest &manifest) {
	const auto size = [](int megabytes) {
		return Ui::FormatSizeText(qint64(megabytes) << 20).replace(
			QChar(' '),
			QChar(QChar::Nbsp));
	};
	const auto timeout = manifest.eventTimeoutMs;
	return tr::fresh_PluginLimits(
		tr::now,
		lt_memory,
		size(manifest.memoryMb),
		lt_time,
		(timeout % 1000)
			? (QString::number(timeout) + u" ms"_q)
			: (QString::number(timeout / 1000) + u" s"_q),
		lt_storage,
		manifest.storageMb
			? size(manifest.storageMb)
			: tr::fresh_PluginNoStorage(tr::now));
}

QString PermissionTitle(const std::string &id, const std::string &scope) {
	if (id == "messages.read" && scope == "all") {
		return tr::fresh_PermMessagesReadAll(tr::now);
	} else if (id == "messages.read" && scope == "selected") {
		return tr::fresh_PermMessagesReadSelected(tr::now);
	} else if (id == "fs.folder") {
		return (scope == "write")
			? tr::fresh_PermFolderWrite(tr::now)
			: tr::fresh_PermFolderRead(tr::now);
	}
	static const auto titles = std::map<std::string, tr::phrase<>>{
		{ "messages.read", tr::fresh_PermMessagesRead },
		{ "messages.read_deleted", tr::fresh_PermMessagesReadDeleted },
		{ "messages.send", tr::fresh_PermMessagesSend },
		{ "messages.transform_outgoing", tr::fresh_PermMessagesTransform },
		{ "messages.transform_incoming", tr::fresh_PermMessagesTransformIncoming },
		{ "media.read", tr::fresh_PermMediaRead },
		{ "media.download", tr::fresh_PermMediaDownload },
		{ "media.read_outgoing", tr::fresh_PermMediaReadOutgoing },
		{ "chats.list", tr::fresh_PermChatsList },
		{ "chat.info", tr::fresh_PermChatInfo },
		{ "messages.history", tr::fresh_PermMessagesHistory },
		{ "account.info", tr::fresh_PermAccountInfo },
		{ "stars.balance", tr::fresh_PermStarsBalance },
		{ "composer.draft", tr::fresh_PermComposerDraft },
		{ "contacts.list", tr::fresh_PermContactsList },
		{ "settings.read", tr::fresh_PermSettingsRead },
		{ "folders.list", tr::fresh_PermFoldersList },
		{ "folders.manage", tr::fresh_PermFoldersManage },
		{ "settings.write", tr::fresh_PermSettingsWrite },
		{ "ui.menu", tr::fresh_PermUiMenu },
		{ "ui.command", tr::fresh_PermUiCommand },
		{ "ui.link", tr::fresh_PermUiLink },
		{ "ui.settings_page", tr::fresh_PermUiSettingsPage },
		{ "ui.composer_button", tr::fresh_PermUiComposerButton },
		{ "ui.dialog", tr::fresh_PermUiDialog },
		{ "ui.toast", tr::fresh_PermUiToast },
		{ "ui.badges", tr::fresh_PermUiBadges },
		{ "notifications", tr::fresh_PermNotifications },
		{ "notifications.suppress", tr::fresh_PermNotificationsSuppress },
		{ "net.https", tr::fresh_PermNetHttps },
		{ "net.tcp", tr::fresh_PermNetTcp },
		{ "net.udp", tr::fresh_PermNetUdp },
		{ "net.ws", tr::fresh_PermNetWs },
		{ "net.local", tr::fresh_PermNetLocal },
		{ "storage.private", tr::fresh_PermStorage },
		{ "storage.sql", tr::fresh_PermStorageSql },
		{ "plugins.message", tr::fresh_PermPluginsMessage },
		{ "fs.user_selected", tr::fresh_PermFiles },
		{ "clipboard", tr::fresh_PermClipboard },
		{ "background", tr::fresh_PermBackground },
		{ "messages.edit", tr::fresh_PermMessagesEdit },
		{ "messages.delete", tr::fresh_PermMessagesDelete },
		{ "messages.react", tr::fresh_PermMessagesReact },
		{ "users.info", tr::fresh_PermUsersInfo },
		{ "chats.active", tr::fresh_PermChatsActive },
		{ "messages.ids", tr::fresh_PermMessagesIds },
		{ "chats.activity", tr::fresh_PermChatsActivity },
		{ "users.presence", tr::fresh_PermUsersPresence },
		{ "stories.read", tr::fresh_PermStoriesRead },
		{ "calls.activity", tr::fresh_PermCallsActivity },
		{ "image.process", tr::fresh_PermImageProcess },
		{ "app.activity", tr::fresh_PermAppActivity },
		{ "translate.provide", tr::fresh_PermTranslateProvide },
		{ "ai.provide", tr::fresh_PermAiProvide },
		{ "transcribe.provide", tr::fresh_PermTranscribeProvide },
		{ "bots.inline", tr::fresh_PermBotsInline },
		{ "chats.manage", tr::fresh_PermChatsManage },
		{ "chats.moderate", tr::fresh_PermChatsModerate },
		{ "contacts.manage", tr::fresh_PermContactsManage },
		{ "ghost.control", tr::fresh_PermGhostControl },
	};
	const auto i = titles.find(id);
	return (i != titles.end()) ? i->second(tr::now) : Utf8(id);
}

QString PermissionLabel(const std::string &id) {
	return PermissionTitle(id, std::string());
}

bool HasComposerItems(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer) {
	return !EntriesFor(session, "composer", peer).empty();
}

class ComposerButton final
	: public Ui::IconButton
	, public Ui::AbstractTooltipShower {
public:
	ComposerButton(QWidget *parent, Entry entry, bool more)
	: IconButton(parent, st::historyPluginsToggle)
	, _entry(std::move(entry))
	, _more(more) {
		setAccessibleName(_more ? tr::fresh_Plugins(tr::now) : _entry.text);
	}

	[[nodiscard]] const Entry &entry() const {
		return _entry;
	}

	QString tooltipText() const override {
		return _more ? tr::fresh_Plugins(tr::now) : _entry.text;
	}
	QPoint tooltipPos() const override {
		return QCursor::pos();
	}
	bool tooltipWindowActive() const override {
		return Ui::AppInFocus() && Ui::InFocusChain(window());
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		const auto &st = this->st();
		paintRipple(p, st.rippleAreaPosition);
		const auto color = anim::color(
			st::historyComposeIconFg,
			st::historyComposeIconFgOver,
			iconOverOpacity());
		const auto size = st::menuIconBot.size();
		const auto position = QPoint(
			(width() - size.width()) / 2,
			(height() - size.height()) / 2);
		if (_more) {
			st::menuIconBot.paint(p, position, width(), color);
		} else {
			PaintPluginIcon(p, position, width(), _entry.plugin, _entry.icon, st::menuIconBot, color);
		}
	}
	void enterEventHook(QEnterEvent *e) override {
		Ui::Tooltip::Show(1000, this);
		IconButton::enterEventHook(e);
	}
	void leaveEventHook(QEvent *e) override {
		Ui::Tooltip::Hide();
		IconButton::leaveEventHook(e);
	}

private:
	const Entry _entry;
	const bool _more = false;

};

struct ComposerButtons::State {
	not_null<Window::SessionController*> controller;
	std::vector<base::unique_qptr<ComposerButton>> buttons;
	base::unique_qptr<Ui::PopupMenu> menu;
	std::vector<Entry> overflow;
	QString key;
	PeerId peer = 0;
	MsgId topicRootId = 0;
	Fn<MsgId()> replyTo;
	Fn<void()> replyTaken;
};

ComposerButtons::ComposerButtons(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _state(std::make_unique<State>(State{ .controller = controller })) {
	resize(0, st::historyPluginsToggle.height);
}

ComposerButtons::~ComposerButtons() = default;

bool ComposerButtons::empty() const {
	return _state->buttons.empty();
}

void ComposerButtons::setReply(Fn<MsgId()> current, Fn<void()> taken) {
	_state->replyTo = std::move(current);
	_state->replyTaken = std::move(taken);
}

bool ComposerButtons::refresh(PeerData *peer, MsgId topicRootId) {
	const auto session = &_state->controller->session();
	const auto entries = peer
		? EntriesFor(session, "composer", peer)
		: std::vector<Entry>();
	auto key = QStringList();
	for (const auto &entry : entries) {
		key.push_back(Utf8(entry.plugin + '/' + entry.menuId + '/' + entry.icon) + ' ' + entry.text);
	}
	_state->peer = peer ? peer->id : PeerId();
	_state->topicRootId = topicRootId;
	if (_state->key == key.join('\n')) {
		return false;
	}
	_state->key = key.join('\n');
	_state->buttons.clear();
	_state->overflow.clear();
	const auto weak = base::make_weak(session);
	const auto click = [=](const Entry &entry, bool right = false) {
		const auto strong = weak.get();
		const auto found = strong ? strong->data().peerLoaded(_state->peer) : nullptr;
		if (!found) {
			return;
		}
		const auto replyToId = _state->replyTo ? _state->replyTo() : MsgId();
		Send(strong, entry.plugin, ClickEvent(
			"composer",
			entry.menuId,
			found,
			nullptr,
			_state->topicRootId,
			replyToId,
			right));
		if (replyToId && _state->replyTaken) {
			// The plugin answers to it, like a sent message would.
			_state->replyTaken();
		}
	};
	const auto fits = (int(entries.size()) <= kMaxComposerButtons);
	const auto direct = fits ? int(entries.size()) : (kMaxComposerButtons - 1);
	for (auto i = 0; i != int(entries.size()); ++i) {
		if (i >= direct) {
			_state->overflow.push_back(entries[i]);
			continue;
		}
		auto button = base::make_unique_q<ComposerButton>(this, entries[i], false);
		const auto entry = entries[i];
		button->setClickedCallback([=] { click(entry); });
		button->setAcceptBoth(true);
		button->clicks(
		) | rpl::on_next([=](Qt::MouseButton which) {
			if (which == Qt::RightButton) {
				click(entry, true);
			}
		}, button->lifetime());
		_state->buttons.push_back(std::move(button));
	}
	if (!_state->overflow.empty()) {
		auto more = base::make_unique_q<ComposerButton>(this, Entry(), true);
		const auto raw = more.get();
		more->setClickedCallback([=] {
			_state->menu = base::make_unique_q<Ui::PopupMenu>(raw, st::popupMenuWithIcons);
			const auto add = Ui::Menu::CreateAddActionCallback(_state->menu.get());
			for (const auto &entry : _state->overflow) {
				AddPluginAction(add, entry, [=] { click(entry); });
			}
			_state->menu->popup(raw->mapToGlobal(QPoint(raw->width(), 0)));
		});
		_state->buttons.push_back(std::move(more));
	}
	auto left = 0;
	for (const auto &button : _state->buttons) {
		button->moveToLeft(left, 0);
		button->show();
		left += button->width();
	}
	resize(left, st::historyPluginsToggle.height);
	return true;
}

namespace {

constexpr auto kBadgeGap = 3;

struct EmojiBadge {
	std::shared_ptr<Ui::DynamicImage> image;
	QColor color;
};

using EmojiKey = std::pair<Main::Session*, uint64>;

struct BadgeStore {
	std::map<std::pair<std::string, int64_t>, std::vector<PluginBadge>> users;
	std::map<EmojiKey, std::unique_ptr<EmojiBadge>> emoji;
	std::set<Main::Session*> watched;
	rpl::event_stream<> changes;
	rpl::event_stream<> animated;
};

[[nodiscard]] BadgeStore &GetBadgeStore() {
	static auto result = BadgeStore();
	return result;
}

[[nodiscard]] bool IsEmojiBadge(const std::string &icon) {
	return fgpl::ui::ValidEmojiIcon(icon);
}

[[nodiscard]] uint64 EmojiBadgeId(const std::string &icon) {
	return uint64(std::strtoull(icon.c_str() + icon.find(':') + 1, nullptr, 10));
}

void RepaintEmojiBadgeViews() {
	auto users = std::set<int64_t>();
	for (const auto &[key, list] : GetBadgeStore().users) {
		for (const auto &badge : list) {
			if (IsEmojiBadge(badge.icon)) {
				users.insert(key.second);
				break;
			}
		}
	}
	if (users.empty() || !Core::App().domain().started()) {
		return;
	}
	for (const auto &entry : Core::App().domain().accounts()) {
		const auto session = entry.account->maybeSession();
		if (!session) {
			continue;
		}
		session->data().requestViewsRepaint([&](not_null<const HistoryItem*> item) {
			const auto from = item->from();
			const auto shown = item->displayFrom();
			return (from && users.contains(int64_t(from->id.value)))
				|| (shown && users.contains(int64_t(shown->id.value)));
		});
	}
}

[[nodiscard]] EmojiBadge &EmojiBadgeFor(
		not_null<Main::Session*> session,
		uint64 id) {
	auto &store = GetBadgeStore();
	auto &slot = store.emoji[{ session.get(), id }];
	if (slot) {
		return *slot;
	}
	if (store.watched.emplace(session.get()).second) {
		session->lifetime().add([=] {
			auto &store = GetBadgeStore();
			store.watched.erase(session.get());
			for (auto i = store.emoji.begin(); i != store.emoji.end();) {
				i = (i->first.first == session.get())
					? store.emoji.erase(i)
					: std::next(i);
			}
		});
	}
	slot = std::make_unique<EmojiBadge>();
	const auto raw = slot.get();
	raw->image = Ui::MakeEmojiThumbnail(
		&session->data(),
		Data::SerializeCustomEmojiId(DocumentId(id)),
		[] { return PowerSaving::On(PowerSaving::kEmojiStatus); },
		[=] { return raw->color; });
	raw->image->subscribeToUpdates([] {
		RepaintEmojiBadgeViews();
		GetBadgeStore().animated.fire({});
	});
	return *raw;
}

[[nodiscard]] QImage EmojiBadgeGlyph(
		const PluginBadge &badge,
		int side,
		QColor color) {
	if (!badge.session) {
		return QImage();
	}
	auto &emoji = EmojiBadgeFor(badge.session, EmojiBadgeId(badge.icon));
	emoji.color = color;
	const auto ratio = style::DevicePixelRatio();
	const auto full = QSize(side, side) * ratio;
	const auto native = Ui::Text::AdjustCustomEmojiSize(
		Ui::Emoji::GetSizeLarge() / ratio);
	auto frame = emoji.image->image(native);
	if (frame.isNull()) {
		return QImage();
	}
	frame.setDevicePixelRatio(1.);
	return frame.scaled(
		full,
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation);
}

using GlyphKey = std::tuple<std::string, std::string, size_t, int, int, QRgb>;

[[nodiscard]] std::map<GlyphKey, QImage> &GlyphCache() {
	static auto result = std::map<GlyphKey, QImage>();
	return result;
}

[[nodiscard]] QImage MakeBadgeGlyph(
		const PluginBadge &badge,
		int side,
		QColor color) {
	const auto ratio = style::DevicePixelRatio();
	const auto full = QSize(side, side) * ratio;
	auto source = QImage();
	if (!badge.image.isEmpty()) {
		auto bytes = badge.image;
		auto buffer = QBuffer(&bytes);
		buffer.open(QIODevice::ReadOnly);
		auto reader = QImageReader(&buffer);
		const auto size = reader.size();
		if (size.isEmpty() || size.width() > 512 || size.height() > 512) {
			return QImage();
		}
		source = reader.read();
	} else {
		const auto size = st::menuIconBot.size();
		source = QImage(size * ratio, QImage::Format_ARGB32_Premultiplied);
		source.fill(Qt::transparent);
		source.setDevicePixelRatio(ratio);
		auto p = QPainter(&source);
		PaintPluginIcon(
			p,
			QPoint(),
			size.width(),
			badge.plugin,
			badge.icon,
			st::menuIconBot,
			color);
	}
	if (source.isNull()) {
		return QImage();
	}
	source.setDevicePixelRatio(1.);
	const auto fitted = source.scaled(
		full,
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation);
	auto result = QImage(full, QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::transparent);
	{
		auto p = QPainter(&result);
		p.drawImage(
			(full.width() - fitted.width()) / 2,
			(full.height() - fitted.height()) / 2,
			fitted);
	}
	result.setDevicePixelRatio(ratio);
	return result;
}

[[nodiscard]] QImage BadgeGlyph(
		const PluginBadge &badge,
		int side,
		QColor color) {
	if (IsEmojiBadge(badge.icon)) {
		auto glyph = EmojiBadgeGlyph(badge, side, color);
		glyph.setDevicePixelRatio(style::DevicePixelRatio());
		return glyph;
	}
	const auto ratio = style::DevicePixelRatio();
	const auto picture = !badge.image.isEmpty();
	const auto key = GlyphKey{
		badge.plugin,
		badge.icon,
		picture ? size_t(qHash(badge.image)) : size_t(0),
		side,
		ratio,
		picture ? QRgb() : color.rgba(),
	};
	auto &cache = GlyphCache();
	if (const auto i = cache.find(key); i != cache.end()) {
		return i->second;
	}
	if (cache.size() > 512) {
		cache.clear();
	}
	auto glyph = MakeBadgeGlyph(badge, side, color);
	if (glyph.isNull()) {
		return glyph; // WHY: a failed picture must not hide the badge for good.
	}
	return cache.emplace(key, std::move(glyph)).first->second;
}

struct BadgeRefresh {
	base::Timer timer;
	std::set<int64_t> users;
	bool all = false;
};

[[nodiscard]] BadgeRefresh &GetBadgeRefresh() {
	static auto result = BadgeRefresh();
	return result;
}

// Many calls in a row are joined into one pass.
void RefreshBadgeViews(int64_t user) {
	auto &refresh = GetBadgeRefresh();
	if (user) {
		refresh.users.insert(user);
	} else {
		refresh.all = true;
	}
	if (refresh.timer.isActive()) {
		return;
	}
	refresh.timer.setCallback([] {
		auto &refresh = GetBadgeRefresh();
		const auto all = std::exchange(refresh.all, false);
		const auto users = std::move(refresh.users);
		refresh.users.clear();
		if (!Core::App().domain().started()) {
			return;
		}
		for (const auto &entry : Core::App().domain().accounts()) {
			const auto session = entry.account->maybeSession();
			if (!session) {
				continue;
			}
			session->data().requestViewsResize([&](not_null<const HistoryItem*> item) {
				// WHY: the name may show another peer than the sender,
				// e.g. the author of a channel post.
				const auto from = item->from();
				const auto shown = item->displayFrom();
				return all
					|| (from && users.contains(int64_t(from->id.value)))
					|| (shown && users.contains(int64_t(shown->id.value)));
			});
		}
	});
	refresh.timer.callOnce(50);
}

class BadgeLinkHandler final : public ClickHandler {
public:
	BadgeLinkHandler(
		PeerId peer,
		PluginBadge badge,
		const char *surface,
		FullMsgId item)
	: _peer(peer)
	, _badge(std::move(badge))
	, _surface(surface)
	, _item(item) {
	}

	void onClick(ClickContext context) const override {
		if (context.button != Qt::LeftButton) {
			return;
		}
		const auto my = context.other.value<ClickHandlerContext>();
		const auto controller = my.sessionWindow.get();
		const auto peer = controller
			? controller->session().data().peerLoaded(_peer)
			: nullptr;
		if (peer) {
			ClickBadge(controller, peer, _badge, _surface, _item);
		}
	}

	QString tooltip() const override {
		return _badge.tooltip;
	}

private:
	const PeerId _peer;
	const PluginBadge _badge;
	const char *_surface;
	const FullMsgId _item;

};

} // namespace

void StoreBadges(
		const std::string &plugin,
		const std::string &account,
		int64_t user,
		const cbor::Value *items) {
	auto &store = GetBadgeStore();
	const auto mine = [&](const PluginBadge &badge) {
		return badge.plugin == plugin;
	};
	if (!items && !user) {
		for (auto i = store.users.begin(); i != store.users.end();) {
			if (i->first.first == account) {
				auto &list = i->second;
				list.erase(std::remove_if(list.begin(), list.end(), mine), list.end());
			}
			i = i->second.empty() ? store.users.erase(i) : std::next(i);
		}
	} else {
		auto &list = store.users[{ account, user }];
		list.erase(std::remove_if(list.begin(), list.end(), mine), list.end());
		const auto array = items ? items->asArray() : nullptr;
		for (const auto &item : array ? *array : cbor::Array()) {
			const auto text = [&](const char *name) {
				const auto field = item.find(name);
				return (field && field->asText()) ? *field->asText() : std::string();
			};
			const auto image = item.find("image");
			const auto bytes = image ? image->asBytes() : nullptr;
			list.push_back({
				plugin,
				text("id"),
				text("icon"),
				bytes
					? QByteArray(
						reinterpret_cast<const char*>(bytes->data()),
						qsizetype(bytes->size()))
					: QByteArray(),
				Utf8(text("tooltip")),
			});
		}
		if (list.empty()) {
			store.users.erase({ account, user });
		}
	}
	GlyphCache().clear();
	store.changes.fire({});
	RefreshBadgeViews(user);
}

void ForgetBadges(const std::string &plugin) {
	auto &store = GetBadgeStore();
	auto users = std::vector<int64_t>();
	for (auto i = store.users.begin(); i != store.users.end();) {
		auto &list = i->second;
		const auto was = list.size();
		list.erase(
			std::remove_if(list.begin(), list.end(), [&](const PluginBadge &badge) {
				return badge.plugin == plugin;
			}),
			list.end());
		if (list.size() != was) {
			users.push_back(i->first.second);
		}
		i = list.empty() ? store.users.erase(i) : std::next(i);
	}
	if (users.empty()) {
		return;
	}
	GlyphCache().clear();
	store.changes.fire({});
	for (const auto user : users) {
		RefreshBadgeViews(user);
	}
}

namespace {

bool BadgesHiddenFlag = false;

} // namespace

void SetBadgesHidden(bool hidden) {
	BadgesHiddenFlag = hidden;
}

std::vector<PluginBadge> BadgesFor(not_null<PeerData*> peer) {
	const auto &store = GetBadgeStore();
	if (store.users.empty()
		|| BadgesHiddenFlag
		|| AyuFeatures::StreamerMode::spoilersActive()) {
		return {};
	}
	// WHY: the key is the peer id as the plugin API shows it, so a group or
	// a channel (a type in the high bits) never clashes with a user id.
	const auto user = int64_t(peer->id.value);
	const auto i = store.users.find({ AccountOf(&peer->session()), user });
	const auto snapshot = Snapshot();
	if (i == store.users.end()
		|| !snapshot
		|| snapshot->hidden
		|| snapshot->locked
		|| user == fgpl::api::kServiceChat) {
		return {};
	}
	auto result = std::vector<PluginBadge>();
	for (const auto &badge : i->second) {
		const auto info = snapshot->plugin(badge.plugin);
		const auto grants = snapshot->grantsOf(
			badge.plugin,
			AccountOf(&peer->session()));
		if (!info
			|| !info->enabled
			|| !grants
			|| !grants->granted.contains("ui.badges")) {
			continue;
		} else if (badge.image.isEmpty()
			&& !IsEmojiBadge(badge.icon)
			&& !BuiltinIcon(badge.icon)
			&& !HasCustomIcon(badge.plugin, badge.icon)) {
			continue;
		}
		result.push_back(badge);
		result.back().session = &peer->session();
	}
	return result;
}

rpl::producer<> BadgesChanged() {
	return rpl::merge(
		GetBadgeStore().changes.events(),
		ListChanges(),
		AyuFeatures::StreamerMode::spoilersActiveValue()
			| rpl::skip(1)
			| rpl::to_empty);
}

rpl::producer<> BadgesAnimated() {
	return GetBadgeStore().animated.events();
}

int BadgesWidth(const std::vector<PluginBadge> &badges, int side) {
	return badges.empty()
		? 0
		: (int(badges.size()) * side + (int(badges.size()) - 1) * kBadgeGap);
}

void PaintBadges(
		QPainter &p,
		int left,
		int top,
		int side,
		int outerWidth,
		const std::vector<PluginBadge> &badges,
		QColor color) {
	for (const auto &badge : badges) {
		const auto glyph = BadgeGlyph(badge, side, color);
		if (!glyph.isNull()) {
			p.drawImage(
				style::rtlrect(QRect(left, top, side, side), outerWidth).topLeft(),
				glyph);
		}
		left += side + kBadgeGap;
	}
}

QRect BadgeRect(int index, int left, int top, int side) {
	return QRect(left + index * (side + kBadgeGap), top, side, side);
}

namespace {

[[nodiscard]] std::map<const void*, std::vector<QRect>> &ListBadgeRects() {
	static auto result = std::map<const void*, std::vector<QRect>>();
	return result;
}

} // namespace

void NoteListBadges(const void *row, std::vector<QRect> rects) {
	auto &all = ListBadgeRects();
	if (rects.empty()) {
		all.erase(row);
	} else {
		all[row] = std::move(rects);
	}
}

int ListBadgeAt(const void *row, QPoint point) {
	const auto &all = ListBadgeRects();
	const auto i = all.find(row);
	if (i == all.end()) {
		return -1;
	}
	for (auto k = 0; k != int(i->second.size()); ++k) {
		if (i->second[k].contains(point)) {
			return k;
		}
	}
	return -1;
}

int BadgeIndexAt(
		const std::vector<PluginBadge> &badges,
		int side,
		int x) {
	if (x < 0 || side <= 0) {
		return -1;
	}
	const auto index = x / (side + kBadgeGap);
	return (index < int(badges.size()) && x % (side + kBadgeGap) < side)
		? index
		: -1;
}

void ClickBadge(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		const PluginBadge &badge,
		const char *surface,
		FullMsgId item) {
	auto map = cbor::Map();
	map.push_back({ "type", cbor::Value::FromText("badge.click") });
	map.push_back({ "id", cbor::Value::FromText(badge.id) });
	map.push_back({ "user", Number(int64_t(peer->id.value)) });
	map.push_back({ "surface", cbor::Value::FromText(surface) });
	if (item) {
		map.push_back({ "chat", Number(int64_t(item.peer.value)) });
		map.push_back({ "message", Number(item.msg.bare) });
	}
	Send(
		&controller->session(),
		badge.plugin,
		cbor::Value::FromMap(std::move(map)));
}

ClickHandlerPtr BadgeLink(
		not_null<PeerData*> peer,
		const PluginBadge &badge,
		const char *surface,
		FullMsgId item) {
	static auto cache = std::map<std::string, ClickHandlerPtr>();
	auto key = std::to_string(peer->session().uniqueId())
		+ '|' + badge.plugin
		+ '|' + badge.id
		+ '|' + surface
		+ '|' + std::to_string(peer->id.value)
		+ '|' + std::to_string(item.peer.value)
		+ '|' + std::to_string(item.msg.bare)
		+ '|' + badge.tooltip.toStdString();
	if (const auto i = cache.find(key); i != cache.end()) {
		return i->second;
	}
	if (cache.size() > 1024) {
		cache.clear();
	}
	return cache.emplace(
		std::move(key),
		std::make_shared<BadgeLinkHandler>(peer->id, badge, surface, item)
	).first->second;
}

QString TrayItemsKey() {
	const auto session = Core::App().domain().started()
		? Core::App().activeAccount().maybeSession()
		: nullptr;
	auto key = QStringList();
	for (const auto &entry : session ? EntriesFor(session, "tray") : std::vector<Entry>()) {
		key.push_back(Utf8(entry.plugin + '/' + entry.menuId) + ' ' + entry.text);
	}
	return key.join('\n');
}

void AddTrayItems(Fn<void(const QString &text, Fn<void()> handler)> add) {
	const auto session = Core::App().domain().started()
		? Core::App().activeAccount().maybeSession()
		: nullptr;
	if (!session) {
		return;
	}
	const auto weak = base::make_weak(session);
	for (const auto &entry : EntriesFor(session, "tray")) {
		add(entry.text, [=] {
			if (const auto strong = weak.get()) {
				Send(strong, entry.plugin, ClickEvent("tray", entry.menuId, nullptr, nullptr));
			}
		});
	}
}

[[nodiscard]] Window::SessionController *ControllerFor(
		not_null<Main::Session*> session) {
	const auto ours = [&](Window::Controller *other) {
		const auto controller = other ? other->sessionController() : nullptr;
		return (controller && &controller->session() == session) ? controller : nullptr;
	};
	const auto separate = Window::SeparateId(&session->account());
	if (const auto found = ours(Core::App().windowFor(separate))) {
		return found;
	}
	return ours(Core::App().ensureSeparateWindowFor(separate));
}

void ShowPluginWindow(
		const std::string &id,
		const std::string &account,
		const std::string &window,
		const std::string &mode,
		const cbor::Value *page) {
	auto &dialogs = GetDialogs();
	const auto key = DialogKey(id, account, window);
	if (!page) {
		dialogs.pages.erase(key);
		dialogs.changes.fire_copy(key);
		return;
	}
	const auto refuse = [&] {
		dialogs.pages.erase(key);
		SendClosed(id, account, window);
	};
	const auto session = SessionFor(account);
	if (!session || Core::App().passcodeLocked()) {
		refuse();
		return;
	}
	const auto boxOpen = dialogs.boxes.find(key);
	if ((boxOpen != dialogs.boxes.end() && boxOpen->second)
		|| dialogs.panels.contains(key)) {
		dialogs.pages[key] = *page;
		dialogs.changes.fire_copy(key);
		return;
	}
	dialogs.pages[key] = *page;
	const auto controller = ControllerFor(session);
	if (!controller) {
		refuse();
		return;
	}
	if (mode == "window") {
		ShowPluginPanel(controller, key);
		return;
	}
	auto box = Box(FillDialogBox, controller, id, account, window);
	dialogs.boxes[key] = box.data();
	controller->show(std::move(box));
}

void ShowPluginDialog(
		const std::string &id,
		const std::string &account,
		const cbor::Value *page) {
	ShowPluginWindow(id, account, std::string(), "layer", page);
}

void OpenPluginSettings(const std::string &id, const std::string &account) {
	const auto session = SessionFor(account);
	if (!session || Core::App().passcodeLocked()) {
		return;
	}
	if (const auto controller = ControllerFor(session)) {
		ShowPluginSettings(controller, QString::fromStdString(id));
	}
}

void ShowNetworkLog(not_null<Window::SessionController*> controller) {
	controller->show(Box(FillNetworkLogBox));
}

void ShowActionLog(not_null<Window::SessionController*> controller) {
	controller->show(Box(FillActionLogBox, QString(), QString()));
}

void ShowNetworkPanel(not_null<Window::SessionController*> controller) {
	controller->show(Box(FillNetworkBox, controller));
}

void ForgetSettingsPages(const std::string &id) {
	auto &pages = GetPages();
	auto removed = std::vector<std::pair<std::string, std::string>>();
	for (auto i = pages.pages.begin(); i != pages.pages.end();) {
		if (i->first.first == id) {
			removed.push_back(i->first);
			i = pages.pages.erase(i);
		} else {
			++i;
		}
	}
	for (const auto &key : removed) {
		pages.changes.fire_copy(key);
	}
}

void ShowPluginDetails(
		not_null<Window::SessionController*> controller,
		const QString &pluginId) {
	controller->show(Box(FillDetailsBox, controller, pluginId.toStdString()));
}

void StoreSettingsPage(
		const std::string &id,
		const std::string &account,
		const cbor::Value &page) {
	auto &pages = GetPages();
	const auto key = std::make_pair(id, account);
	pages.pages[key] = page;
	pages.changes.fire_copy(key);
}

void AddMessageMenuItems(
		not_null<Ui::PopupMenu*> menu,
		not_null<HistoryItem*> item) {
	const auto peer = item->history()->peer;
	if (item->isService() || !item->isRegular() || !IsServerMsgId(item->id)) {
		return;
	}
	const auto session = &item->history()->session();
	const auto entries = EntriesFor(
		session,
		"message",
		peer,
		{ ContextOf(peer, item) });
	if (entries.empty()) {
		return;
	}
	menu->addSeparator();
	const auto itemId = item->fullId();
	const auto weak = base::make_weak(session);
	const auto add = Ui::Menu::CreateAddActionCallback(menu);
	for (const auto &entry : entries) {
		AddPluginAction(add, entry, [=] {
			const auto strong = weak.get();
			const auto found = strong ? strong->data().message(itemId) : nullptr;
			if (!found) {
				return;
			}
			Send(strong, entry.plugin, ClickEvent(
				"message",
				entry.menuId,
				found->history()->peer,
				found));
		});
	}
}

namespace {

[[nodiscard]] cbor::Value BatchEvent(
		const char *surface,
		const std::string &menuId,
		not_null<PeerData*> peer,
		const std::vector<MsgId> &ids) {
	auto map = cbor::Map();
	map.push_back({ "type", cbor::Value::FromText("menu.click") });
	map.push_back({ "surface", cbor::Value::FromText(surface) });
	map.push_back({ "id", cbor::Value::FromText(menuId) });
	map.push_back({ "chat", Number(int64_t(peer->id.value)) });
	map.push_back({ "secret", Flag(FreshSecret::IsSecretPeerId(peer->id)) });
	map.push_back({ "self", Flag(peer->isSelf()) });
	auto list = cbor::Array();
	for (const auto &id : ids) {
		list.push_back(Number(id.bare));
	}
	map.push_back({ "ids", cbor::Value::FromArray(std::move(list)) });
	return cbor::Value::FromMap(std::move(map));
}

void AddBatchMenuItems(
		not_null<Ui::PopupMenu*> menu,
		not_null<Main::Session*> session,
		const std::vector<FullMsgId> &ids,
		const char *surface) {
	constexpr auto kMaxBatch = 100;
	if (ids.empty() || ids.size() > kMaxBatch) {
		return;
	}
	auto peer = static_cast<PeerData*>(nullptr);
	auto contexts = std::vector<fgpl::MenuContext>();
	for (const auto &id : ids) {
		const auto item = session->data().message(id);
		if (!item
			|| item->isService()
			|| !item->isRegular()
			|| !IsServerMsgId(item->id)
			|| (peer && peer != item->history()->peer)) {
			return;
		}
		peer = item->history()->peer;
		contexts.push_back(ContextOf(peer, item));
	}
	const auto entries = EntriesFor(session, surface, peer, contexts);
	if (entries.empty()) {
		return;
	}
	menu->addSeparator();
	const auto weak = base::make_weak(session);
	const auto add = Ui::Menu::CreateAddActionCallback(menu);
	for (const auto &entry : entries) {
		AddPluginAction(add, entry, [=] {
			const auto strong = weak.get();
			const auto found = strong ? strong->data().peerLoaded(peer->id) : nullptr;
			if (!found) {
				return;
			}
			auto alive = std::vector<MsgId>();
			for (const auto &id : ids) {
				if (strong->data().message(id)) {
					alive.push_back(id.msg);
				}
			}
			if (!alive.empty()) {
				Send(strong, entry.plugin, BatchEvent(surface, entry.menuId, found, alive));
			}
		});
	}
}

} // namespace

void AddSelectionMenuItems(
		not_null<Ui::PopupMenu*> menu,
		not_null<Main::Session*> session,
		const std::vector<FullMsgId> &ids) {
	AddBatchMenuItems(menu, session, ids, "selection");
}

void AddSharedMediaMenuItems(
		not_null<Ui::PopupMenu*> menu,
		not_null<Main::Session*> session,
		const std::vector<FullMsgId> &ids) {
	AddBatchMenuItems(menu, session, ids, "shared_media");
}

void AddPeerMenuItems(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		MsgId topicRootId,
		bool profile,
		const Ui::Menu::MenuCallback &add) {
	if (HiddenPeer(peer)) {
		return;
	}
	const auto surface = profile ? "profile" : "chat";
	const auto session = &controller->session();
	const auto weak = base::make_weak(session);
	const auto peerId = peer->id;
	const auto entries = EntriesFor(session, surface, peer, { ContextOf(peer) });
	if (!entries.empty()) {
		add({ .isSeparator = true });
	}
	for (const auto &entry : entries) {
		AddPluginAction(add, entry, [=] {
			const auto strong = weak.get();
			const auto found = strong ? strong->data().peerLoaded(peerId) : nullptr;
			if (found) {
				Send(strong, entry.plugin, ClickEvent(surface, entry.menuId, found, nullptr, topicRootId));
			}
		});
	}
}

void AddMainMenuItems(
		not_null<Ui::VerticalLayout*> container,
		not_null<Window::SessionController*> controller) {
	const auto inner = container->add(object_ptr<Ui::VerticalLayout>(container));
	const auto session = &controller->session();
	const auto weak = base::make_weak(session);
	const auto shown = inner->lifetime().make_state<std::optional<QString>>();
	const auto rebuild = [=] {
		const auto strong = weak.get();
		const auto entries = strong
			? EntriesFor(strong, "main_menu")
			: std::vector<Entry>();
		auto key = QStringList();
		for (const auto &entry : entries) {
			key.push_back(Utf8(entry.plugin + '/' + entry.menuId + '/' + entry.icon) + ' ' + entry.text);
		}
		if (*shown == key.join('\n')) {
			return;
		}
		*shown = key.join('\n');
		inner->clear();
		for (const auto &entry : entries) {
			const auto builtin = BuiltinIcon(entry.icon);
			const auto custom = !builtin && HasCustomIcon(entry.plugin, entry.icon);
			const auto button = FA::Ui::AddMainMenuButton(
				inner,
				rpl::single(entry.text),
				st::mainMenuButton,
				{ custom ? nullptr : builtin ? builtin : &st::menuIconBot });
			if (custom) {
				AddButtonIcon(
					button,
					st::mainMenuButton,
					entry.plugin,
					entry.icon,
					(FA::Ui::Enabled()
						? std::make_optional(FA::Ui::NavDrawerButton::IconLeft())
						: std::nullopt));
			}
			button->setClickedCallback([=] {
				if (const auto again = weak.get()) {
					Send(again, entry.plugin, ClickEvent("main_menu", entry.menuId, nullptr, nullptr));
				}
			});
		}
		if (container->width() > 0) {
			inner->resizeToWidth(
				container->width() - 2 * container->rowInset());
		}
	};
	rebuild();
	ListChanges(
	) | rpl::on_next([=] {
		Ui::PostponeCall(inner, rebuild);
	}, inner->lifetime());
}

[[nodiscard]] bool BotHasCommand(not_null<PeerData*> peer, const QString &name) {
	const auto matches = [&](const std::vector<Data::BotCommand> &commands) {
		return ranges::any_of(commands, [&](const Data::BotCommand &command) {
			return !command.command.compare(name, Qt::CaseInsensitive);
		});
	};
	if (const auto user = peer->asUser()) {
		return user->isBot() && user->botInfo && matches(user->botInfo->commands);
	}
	const auto list = peer->isChat()
		? &peer->asChat()->botCommands()
		: peer->isMegagroup()
		? &peer->asChannel()->mgInfo->botCommands()
		: nullptr;
	return list && ranges::any_of(*list, [&](const auto &entry) {
		return matches(entry.second);
	});
}

std::vector<PluginCommand> CommandsFor(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer) {
	auto result = std::vector<PluginCommand>();
	const auto snapshot = Snapshot();
	if (!snapshot
		|| HiddenPeer(peer)
		|| int64_t(peer->id.value) == fgpl::api::kServiceChat) {
		return result;
	}
	for (const auto &plugin : snapshot->contributions(AccountOf(session), Language())) {
		const auto grant = snapshot->grantsOf(plugin.id, AccountOf(session));
		const auto info = snapshot->plugin(plugin.id);
		const auto parsed = snapshot->manifest(plugin.id);
		const auto startable = info
			&& (info->status == fgpl::PluginStatus::Running
				|| (parsed && parsed->activation.contains("command")));
		if (!startable
			|| (grant
				&& grant->chats
				&& !grant->chats->contains(int64_t(peer->id.value)))) {
			continue;
		}
		for (const auto &command : plugin.commands) {
			result.push_back({
				.name = Utf8(command.name),
				.description = Utf8(command.description).isEmpty()
					? Utf8(plugin.name)
					: (Utf8(command.description) + u" · "_q + Utf8(plugin.name)),
				.plugin = Utf8(plugin.id),
			});
		}
	}
	for (auto &command : result) {
		command.ambiguous = BotHasCommand(peer, command.name)
			|| (ranges::count(result, command.name, &PluginCommand::name) > 1);
	}
	return result;
}

CommandResult RunCommand(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		MsgId topicRootId,
		MsgId replyToId,
		const QString &text) {
	const auto trimmed = text.trimmed();
	const auto snapshot = Snapshot();
	if (!snapshot
		|| !trimmed.startsWith('/')
		|| HiddenPeer(peer)) {
		return CommandResult::None;
	}
	const auto space = trimmed.indexOf(QRegularExpression(u"\\s"_q));
	const auto head = trimmed.mid(1, space < 0 ? -1 : space - 1);
	const auto at = head.indexOf('@');
	const auto name = (at < 0 ? head : head.mid(0, at)).toLower();
	const auto target = (at < 0) ? QString() : head.mid(at + 1).toLower();
	if (name.isEmpty()) {
		return CommandResult::None;
	}
	const auto args = (space < 0) ? QString() : trimmed.mid(space + 1).trimmed();
	const auto session = &controller->session();
	for (const auto &plugin : snapshot->contributions(AccountOf(session), Language())) {
		if (!target.isEmpty() && Utf8(plugin.id).toLower() != target) {
			continue;
		}
		const auto grant = snapshot->grantsOf(plugin.id, AccountOf(session));
		if (grant
			&& grant->chats
			&& !grant->chats->contains(int64_t(peer->id.value))) {
			continue;
		}
		for (const auto &command : plugin.commands) {
			if (Utf8(command.name) != name) {
				continue;
			} else if (target.isEmpty() && BotHasCommand(peer, name)) {
				return CommandResult::None;
			}
			const auto info = snapshot->plugin(plugin.id);
			const auto parsed = snapshot->manifest(plugin.id);
			const auto startable = parsed && parsed->activation.contains("command");
			if (!info
				|| (info->status != fgpl::PluginStatus::Running && !startable)) {
				controller->showToast(tr::fresh_PluginNotRunning(tr::now));
				return CommandResult::Refused;
			}
			auto map = cbor::Map{
				{ "type", cbor::Value::FromText("command") },
				{ "name", Text(name) },
				{ "args", Text(args) },
				{ "chat", Number(int64_t(peer->id.value)) },
				{ "secret", Flag(false) },
			};
			if (topicRootId) {
				map.push_back({ "topic", Number(topicRootId.bare) });
			}
			if (replyToId) {
				map.push_back({ "reply_to", Number(replyToId.bare) });
			}
			Send(session, plugin.id, cbor::Value::FromMap(std::move(map)));
			return CommandResult::Sent;
		}
	}
	return CommandResult::None;
}

void OpenPluginLink(
		not_null<Window::SessionController*> controller,
		const QString &pluginId,
		const QString &path,
		const QMap<QString, QString> &query) {
	static auto last = base::flat_map<QString, crl::time>();
	const auto now = crl::now();
	auto &when = last[pluginId];
	if (when && now - when < kLinkEachMs) {
		return;
	}
	when = now;
	auto fields = cbor::Map();
	for (auto i = query.begin(); i != query.end() && fields.size() < kMaxLinkFields; ++i) {
		if (i.key().size() <= kMaxLinkKey && i.value().size() <= kMaxLinkValue) {
			fields.push_back({ i.key().toStdString(), Text(i.value()) });
		}
	}
	Send(&controller->session(), pluginId.toStdString(), cbor::Value::FromMap({
		{ "type", cbor::Value::FromText("link.open") },
		{ "path", Text(path) },
		{ "query", cbor::Value::FromMap(std::move(fields)) },
	}));
}

void ShowPluginSettings(
		not_null<Window::SessionController*> controller,
		const QString &pluginId,
		const QString &alias) {
	const auto snapshot = Snapshot();
	const auto id = pluginId.toStdString();
	const auto account = AccountOf(&controller->session());
	const auto info = snapshot ? snapshot->plugin(id) : nullptr;
	if (!info || !info->enabled) {
		controller->showToast(tr::fresh_PluginNotRunning(tr::now));
		return;
	}
	Send(&controller->session(), id, cbor::Value::FromMap({
		{ "type", cbor::Value::FromText("settings.open") },
	}));
	const auto parsed = snapshot->manifest(id);
	const auto name = parsed ? Utf8(parsed->name.get(Language())) : pluginId;
	controller->show(Box(FillSettingsBox, controller, id, account, name, alias));
}

#else

void StoreSettingsPage(
	const std::string &,
	const std::string &,
	const fgpl::cbor::Value &) {
}

void AddMessageMenuItems(not_null<Ui::PopupMenu*>, not_null<HistoryItem*>) {
}

void AddSelectionMenuItems(
	not_null<Ui::PopupMenu*>,
	not_null<Main::Session*>,
	const std::vector<FullMsgId> &) {
}

void AddSharedMediaMenuItems(
	not_null<Ui::PopupMenu*>,
	not_null<Main::Session*>,
	const std::vector<FullMsgId> &) {
}

void AddPeerMenuItems(
	not_null<Window::SessionController*>,
	not_null<PeerData*>,
	MsgId,
	bool,
	const Ui::Menu::MenuCallback &) {
}

void AddMainMenuItems(
	not_null<Ui::VerticalLayout*>,
	not_null<Window::SessionController*>) {
}

CommandResult RunCommand(
		not_null<Window::SessionController*>,
		not_null<PeerData*>,
		MsgId,
		MsgId,
		const QString &) {
	return CommandResult::None;
}

std::vector<PluginCommand> CommandsFor(
		not_null<Main::Session*>,
		not_null<PeerData*>) {
	return {};
}

void ShowPluginSettings(
	not_null<Window::SessionController*>,
	const QString &,
	const QString &) {
}

void OpenPluginSettings(const std::string &, const std::string &) {
}

void OpenPluginLink(
		not_null<Window::SessionController*>,
		const QString &,
		const QString &,
		const QMap<QString, QString> &) {
}

void ShowPluginDetails(not_null<Window::SessionController*>, const QString &) {
}

QString PermissionTitle(const std::string &id, const std::string &) {
	return QString::fromStdString(id);
}

QString PermissionLabel(const std::string &id) {
	return QString::fromStdString(id);
}

QString AcceptsFrom(const std::vector<std::string> &) {
	return QString();
}

QString LimitsText(const fgpl::Manifest &) {
	return QString();
}

bool HasComposerItems(not_null<Main::Session*>, not_null<PeerData*>) {
	return false;
}

struct ComposerButtons::State {
};

ComposerButtons::ComposerButtons(
	QWidget *parent,
	not_null<Window::SessionController*>)
: RpWidget(parent)
, _state(std::make_unique<State>()) {
}

ComposerButtons::~ComposerButtons() = default;

bool ComposerButtons::refresh(PeerData *, MsgId) {
	return false;
}

bool ComposerButtons::empty() const {
	return true;
}

void ComposerButtons::setReply(Fn<MsgId()>, Fn<void()>) {
}

void AddTrayItems(Fn<void(const QString &text, Fn<void()> handler)>) {
}

QString TrayItemsKey() {
	return QString();
}

void ShowNetworkLog(not_null<Window::SessionController*>) {
}

void ShowActionLog(not_null<Window::SessionController*>) {
}

void ShowNetworkPanel(not_null<Window::SessionController*>) {
}

void ForgetSettingsPages(const std::string &) {
}

void StoreBadges(
	const std::string &,
	const std::string &,
	int64_t,
	const fgpl::cbor::Value *) {
}

void ForgetBadges(const std::string &) {
}

std::vector<PluginBadge> BadgesFor(not_null<PeerData*>) {
	return {};
}

void SetBadgesHidden(bool) {
}

rpl::producer<> BadgesChanged() {
	return rpl::never<>();
}

rpl::producer<> BadgesAnimated() {
	return rpl::never<>();
}

int BadgesWidth(const std::vector<PluginBadge> &, int) {
	return 0;
}

void PaintBadges(
	QPainter &,
	int,
	int,
	int,
	int,
	const std::vector<PluginBadge> &,
	QColor) {
}

QRect BadgeRect(int, int, int, int) {
	return QRect();
}

void NoteListBadges(const void *, std::vector<QRect>) {
}

int ListBadgeAt(const void *, QPoint) {
	return -1;
}

int BadgeIndexAt(const std::vector<PluginBadge> &, int, int) {
	return -1;
}

void ClickBadge(
	not_null<Window::SessionController*>,
	not_null<PeerData*>,
	const PluginBadge &,
	const char *,
	FullMsgId) {
}

ClickHandlerPtr BadgeLink(
		not_null<PeerData*>,
		const PluginBadge &,
		const char *,
		FullMsgId) {
	return nullptr;
}

#endif

} // namespace FreshPlugins

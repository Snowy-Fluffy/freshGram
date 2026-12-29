#pragma once

#include "fgpl/cbor.h"
#include "fgpl/runtime.h"
#include "fgpl/text_entity.h"
#include "fgpl/websocket.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace fgpl {

namespace api {

constexpr auto kVersion = int64_t(9);
constexpr auto kServiceChat = int64_t(777000);

namespace error {

constexpr auto kDenied = "denied";
constexpr auto kInvalid = "invalid";
constexpr auto kNotFound = "not_found";
constexpr auto kQuota = "quota";
constexpr auto kLimit = "limit";
constexpr auto kUnavailable = "unavailable";
constexpr auto kFailed = "failed";
constexpr auto kCancelled = "cancelled";

} // namespace error

[[nodiscard]] cbor::Value Ok(cbor::Value value = cbor::Value());
[[nodiscard]] cbor::Value Fail(
	std::string_view code,
	std::string_view message = {});

} // namespace api

struct Grants {
	std::string pluginId;
	std::string account;
	std::set<std::string> permissions;
	std::optional<std::set<int64_t>> chats;
	std::vector<std::pair<int, int>> localPorts;
	// The folder the user picked for fs.folder, empty when none.
	std::string folder;
	bool folderWritable = false;
	uint64_t storageQuotaBytes = uint64_t(10) << 20;
	int callsPerSecond = 200;
	int maxPending = 32;
};

struct NotifyRule {
	int64_t chat = 0;
	int64_t sender = 0;
	std::string contains;
};

class Storage {
public:
	virtual ~Storage() = default;

	[[nodiscard]] virtual std::optional<cbor::Bytes> get(
		const std::string &key) = 0;
	virtual void set(const std::string &key, cbor::Bytes value) = 0;
	virtual bool remove(const std::string &key) = 0;
	[[nodiscard]] virtual std::vector<std::string> keys(
		const std::string &prefix,
		size_t limit) = 0;
	[[nodiscard]] virtual uint64_t usedBytes() = 0;
	[[nodiscard]] virtual size_t count() = 0;

	enum class SetResult : uint8_t {
		Ok,
		TooManyKeys,
		OverQuota,
	};
	// Checks the limits and writes as one step; overridden where the store is shared.
	[[nodiscard]] virtual SetResult trySet(
			const std::string &key,
			cbor::Bytes value,
			uint64_t quotaBytes,
			size_t maxKeys) {
		const auto existing = get(key);
		const auto freed = existing ? key.size() + existing->size() : 0;
		if (!existing && count() >= maxKeys) {
			return SetResult::TooManyKeys;
		} else if (usedBytes() - freed + key.size() + value.size() > quotaBytes) {
			return SetResult::OverQuota;
		}
		set(key, std::move(value));
		return SetResult::Ok;
	}
};

class MemoryStorage final : public Storage {
public:
	std::optional<cbor::Bytes> get(const std::string &key) override;
	void set(const std::string &key, cbor::Bytes value) override;
	bool remove(const std::string &key) override;
	std::vector<std::string> keys(
		const std::string &prefix,
		size_t limit) override;
	uint64_t usedBytes() override;
	size_t count() override;

private:
	std::map<std::string, cbor::Bytes> _items;

};

struct Chat {
	int64_t id = 0;
	std::string title;
	std::string type;
	int64_t unread = 0;
	bool pinned = false;
	bool secret = false;
	bool archived = false;

	// Secret chats and Saved Messages are never shown to plugins.
	[[nodiscard]] bool restricted() const {
		return secret || type == "self";
	}
};

struct StickerInfo {
	int64_t id = 0;
	std::string emoji;
	std::string set;
	bool animated = false;
	bool video = false;
};

// A custom emoji inside a text, offset and length in UTF-16 units.
struct TextEmoji {
	int64_t offset = 0;
	int64_t length = 0;
	int64_t id = 0;
};

// A reaction is a unicode emoji, a custom emoji or the paid star.
struct ReactionKind {
	std::string emoji;
	int64_t customEmoji = 0;
	bool paid = false;
};

struct ReactionCount {
	ReactionKind kind;
	int64_t count = 0;
	bool my = false;
};

struct ReactionEntry {
	int64_t user = 0;
	std::string name;
	ReactionKind kind;
	int64_t date = 0;
};

struct MessageButton {
	std::string text;
	std::string type;
	std::string url;
};

struct Message {
	int64_t id = 0;
	int64_t chat = 0;
	int64_t from = 0;
	int64_t date = 0;
	std::string text;
	int64_t topic = 0;
	int64_t replyTo = 0;
	bool out = false;
	bool deleted = false;
	std::string media;
	std::string fromKind;
	std::optional<StickerInfo> sticker;
	bool emojiOnly = false;
	std::vector<TextEntity> entities;
	std::vector<ReactionCount> reactions;
	std::vector<std::vector<MessageButton>> buttons;
};

[[nodiscard]] cbor::Value MessageValue(const Message &message);

struct Account {
	int64_t id = 0;
	std::string name;
	std::string username;
	bool premium = false;
	std::string phone;
};

struct Contact {
	int64_t id = 0;
	std::string name;
	std::string username;
	std::string phone;
};

struct Folder {
	int64_t id = 0;
	std::string title;
	std::vector<int64_t> chats;
};

struct AppSettings {
	std::string language;
	std::string theme;
	bool streamerMode = false;
};

struct SettingsChange {
	std::optional<std::string> theme;
	std::optional<bool> streamerMode;
};

struct Media {
	std::string kind;
	std::string mime;
	std::string name;
	cbor::Bytes bytes;
	bool deleted = false;
};

struct OutgoingMessage {
	int64_t chat = 0;
	std::string text;
	int64_t replyTo = 0;
	int64_t topic = 0;
	bool silent = false;
	int64_t schedule = 0;
	bool waitForServerId = false;
	std::vector<TextEmoji> customEmoji;
	std::vector<TextEntity> entities;
};

// Which hook a plugin is answering: the calls it may make depend on it.
enum class HookKind {
	None,
	Outgoing,
	Incoming,
};

// What a plugin asked for while handling message.outgoing or message.incoming.
struct OutgoingEdit {
	std::optional<std::string> text;
	std::optional<std::vector<TextEntity>> entities;
	std::optional<bool> silent;
	std::optional<int64_t> schedule;
	std::optional<int64_t> replyTo;
	std::optional<int64_t> topic;
	bool drop = false;
	std::string dropReason;
	bool silence = false;
};

struct ToastAction {
	std::string plugin;
	std::string title;
	std::string text;
	std::string id;
	std::string label;
	bool undo = false;
	int seconds = 5;
	bool formatted = false;
	std::vector<TextEntity> entities;
};

struct SendResult {
	std::string error;
	int64_t localId = 0;
	int64_t serverId = 0;
};

struct OutgoingMedia {
	OutgoingMessage message;
	std::string name;
	std::string kind;
	cbor::Bytes bytes;
	bool spoiler = false;
	int64_t duration = 0;
};

struct OutgoingMediaEdit {
	int64_t chat = 0;
	int64_t id = 0;
	std::string name;
	std::string kind;
	cbor::Bytes bytes;
	std::string caption;
	bool spoiler = false;
	std::vector<TextEntity> entities;
};

struct InlineResult {
	int64_t queryId = 0;
	std::string id;
	std::string title;
	std::string description;
	std::string text;
};

struct Member {
	int64_t id = 0;
	std::string name;
	std::string username;
	std::string role;
	bool bot = false;
};

struct OutgoingPoll {
	int64_t chat = 0;
	std::string question;
	std::vector<std::string> options;
	bool anonymous = true;
	bool multiple = false;
	bool quiz = false;
	int64_t correct = -1;
	std::string explanation;
	int64_t closePeriod = 0;
	bool silent = false;
	int64_t replyTo = 0;
	int64_t topic = 0;
};

struct GhostState {
	bool active = false;
	bool readMessages = false;
	bool readStories = false;
	bool onlinePackets = false;
	bool uploadProgress = false;
};

struct ButtonAnswer {
	std::string text;
	bool alert = false;
	std::string url;
};

struct OutgoingInline {
	int64_t chat = 0;
	int64_t queryId = 0;
	std::string resultId;
	bool silent = false;
	int64_t replyTo = 0;
	int64_t topic = 0;
};

struct UserInfo {
	int64_t id = 0;
	std::string name;
	std::string username;
	bool bot = false;
	bool premium = false;
	bool contact = false;
	bool self = false;
	std::string status;
	int64_t lastSeen = 0;
	bool hasPhoto = false;
};

struct ChannelInfo {
	int64_t id = 0;
	std::string title;
	std::string username;
	std::string type;
	std::string about;
	int64_t members = -1;
	bool verified = false;
	bool scam = false;
	bool fake = false;
	bool hasPhoto = false;
};

struct PickedFile {
	std::string name;
	cbor::Bytes bytes;
};

// A picture to look at or to change; the app decodes and encodes it.
struct ImageRequest {
	// info, resize, convert or crop.
	std::string op;
	cbor::Bytes data;
	// resize: the box to fit (0 keeps the ratio from the other side); crop: the part to keep.
	int64_t width = 0;
	int64_t height = 0;
	int64_t x = 0;
	int64_t y = 0;
	// resize: contain, cover or exact.
	std::string fit;
	// png, jpeg or webp; empty keeps the format of the input.
	std::string format;
	int64_t quality = 90;
};

struct ImageResult {
	std::string format;
	int64_t width = 0;
	int64_t height = 0;
	// Empty for info.
	cbor::Bytes data;
};

class DataProvider {
public:
	virtual ~DataProvider() = default;

	[[nodiscard]] virtual Result<ImageResult, std::string> image(const ImageRequest &request) {
		(void)request;
		return std::string(api::error::kUnavailable);
	}

	[[nodiscard]] virtual std::vector<Chat> chats(size_t limit) = 0;
	[[nodiscard]] virtual std::optional<Chat> chat(int64_t id) = 0;
	[[nodiscard]] virtual std::vector<Message> history(
		int64_t chat,
		size_t limit,
		int64_t before,
		int64_t topic,
		int64_t fromUser) = 0;
	// True once after a call that could not get an answer from the app in time.
	[[nodiscard]] virtual bool takeTimedOut() {
		return false;
	}
	[[nodiscard]] virtual Account account() = 0;
	[[nodiscard]] virtual int64_t serverTime() {
		return int64_t(std::chrono::duration_cast<std::chrono::seconds>(
			std::chrono::system_clock::now().time_since_epoch()).count());
	}
	[[nodiscard]] virtual int64_t stars() = 0;
	[[nodiscard]] virtual std::string draft(int64_t chat) = 0;
	virtual bool setDraft(int64_t chat, const std::string &text) = 0;
	[[nodiscard]] virtual std::vector<TextEntity> draftEntities(int64_t chat) {
		(void)chat;
		return {};
	}
	virtual bool setDraftFormatted(
			int64_t chat,
			const std::string &text,
			const std::vector<TextEntity> &entities) {
		(void)entities;
		return setDraft(chat, text);
	}
	virtual bool send(int64_t chat, const std::string &text) = 0;
	virtual void toast(const std::string &text) = 0;
	// A toast with a button; the app tells the plugin about the click and the end.
	virtual void toastAction(const ToastAction &toast) {
		this->toast(toast.text);
	}
	[[nodiscard]] virtual std::vector<Contact> contacts(size_t limit) {
		(void)limit;
		return {};
	}
	[[nodiscard]] virtual std::vector<Folder> folders() {
		return {};
	}
	[[nodiscard]] virtual AppSettings settings() {
		return {};
	}
	[[nodiscard]] virtual std::optional<Media> media(
			int64_t chat,
			int64_t message,
			bool thumbnail,
			size_t maxBytes) {
		(void)chat;
		(void)message;
		(void)thumbnail;
		(void)maxBytes;
		return std::nullopt;
	}

	// A file the user is sending, while its message.outgoing hook runs.
	[[nodiscard]] virtual std::optional<Media> outgoingFile(
			int64_t chat,
			uint64_t send,
			size_t index,
			bool thumbnail,
			size_t maxBytes) {
		(void)chat;
		(void)send;
		(void)index;
		(void)thumbnail;
		(void)maxBytes;
		return std::nullopt;
	}

	[[nodiscard]] virtual Result<Media, std::string> downloadMedia(
			int64_t chat,
			int64_t message,
			bool thumbnail,
			size_t maxBytes,
			std::function<void(uint64_t loaded, uint64_t total)> progress) {
		(void)chat;
		(void)message;
		(void)thumbnail;
		(void)maxBytes;
		(void)progress;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual std::vector<Message> mediaMessages(
			int64_t chat,
			const std::string &kind,
			size_t limit,
			int64_t before) {
		(void)chat;
		(void)kind;
		(void)limit;
		(void)before;
		return {};
	}
	[[nodiscard]] virtual SendResult sendMedia(const OutgoingMedia &media) {
		(void)media;
		return { .error = api::error::kUnavailable };
	}

	// The sends answer an error code, or an empty one on success.
	// A message id may be a server id or a local one (negative).
	[[nodiscard]] virtual SendResult sendMessage(const OutgoingMessage &message) {
		if (message.replyTo || message.topic
			|| message.silent || message.schedule || !message.entities.empty()) {
			return { .error = api::error::kUnavailable };
		}
		return {
			.error = send(message.chat, message.text)
				? std::string()
				: std::string(api::error::kFailed),
		};
	}

	// The calls below answer an error code, or an empty string on success.
	[[nodiscard]] virtual std::string editMedia(const OutgoingMediaEdit &edit) {
		(void)edit;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string edit(
			int64_t chat,
			int64_t id,
			const std::string &text,
			const std::vector<TextEntity> &entities) {
		(void)chat;
		(void)id;
		(void)text;
		(void)entities;
		return api::error::kUnavailable;
	}
	// An empty text restores the original; the plugin id lets the app drop the text when it stops.
	[[nodiscard]] virtual std::string setDisplay(
			const std::string &,
			int64_t,
			int64_t,
			const std::optional<std::string> &,
			const std::vector<TextEntity> &) {
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string remove(
			int64_t chat,
			const std::vector<int64_t> &ids,
			bool everyone) {
		(void)chat;
		(void)ids;
		(void)everyone;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string react(
			int64_t chat,
			int64_t id,
			const ReactionKind &reaction) {
		(void)chat;
		(void)id;
		(void)reaction;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual Result<std::vector<ReactionEntry>, std::string> reactionsList(
			int64_t chat,
			int64_t id,
			const std::optional<ReactionKind> &filter,
			size_t limit) {
		(void)chat;
		(void)id;
		(void)filter;
		(void)limit;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual SendResult sendSticker(
			int64_t chat,
			int64_t id,
			int64_t replyTo,
			int64_t topic,
			bool silent) {
		(void)chat;
		(void)id;
		(void)replyTo;
		(void)topic;
		(void)silent;
		return { .error = api::error::kUnavailable };
	}
	// An empty emoji lists the recent stickers.
	[[nodiscard]] virtual std::vector<StickerInfo> stickers(
			const std::string &emoji,
			size_t limit) {
		(void)emoji;
		(void)limit;
		return {};
	}
	[[nodiscard]] virtual std::string forward(
			int64_t from,
			const std::vector<int64_t> &ids,
			int64_t to,
			bool silent) {
		(void)from;
		(void)ids;
		(void)to;
		(void)silent;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string markRead(int64_t chat) {
		(void)chat;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string chatAction(
			int64_t chat,
			int64_t topic,
			const std::string &kind) {
		(void)chat;
		(void)topic;
		(void)kind;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::vector<Message> search(
			int64_t chat,
			const std::string &query,
			size_t limit) {
		(void)chat;
		(void)query;
		(void)limit;
		return {};
	}
	[[nodiscard]] virtual std::optional<UserInfo> user(int64_t id) {
		(void)id;
		return std::nullopt;
	}
	[[nodiscard]] virtual Result<UserInfo, std::string> resolveUser(
			const std::string &username) {
		(void)username;
		return std::string(api::error::kUnavailable);
	}
	// The bot is a positive id, or a normalized username when the id is 0.
	[[nodiscard]] virtual Result<std::vector<InlineResult>, std::string> inlineQuery(
			int64_t bot,
			const std::string &username,
			const std::string &query,
			int64_t chat) {
		(void)bot;
		(void)username;
		(void)query;
		(void)chat;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual SendResult sendInlineResult(const OutgoingInline &result) {
		(void)result;
		return { .error = api::error::kUnavailable };
	}
	[[nodiscard]] virtual Result<std::vector<Member>, std::string> members(
			int64_t chat,
			const std::string &kind,
			const std::string &query,
			size_t offset,
			size_t limit) {
		(void)chat;
		(void)kind;
		(void)query;
		(void)offset;
		(void)limit;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual SendResult sendPoll(const OutgoingPoll &poll) {
		(void)poll;
		return { .error = api::error::kUnavailable };
	}
	[[nodiscard]] virtual Result<GhostState, std::string> ghostState() {
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual std::string setGhost(bool enabled) {
		(void)enabled;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual Result<ButtonAnswer, std::string> pressButton(
			int64_t chat,
			int64_t id,
			int64_t row,
			int64_t column) {
		(void)chat;
		(void)id;
		(void)row;
		(void)column;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual Result<Message, std::string> message(
			int64_t chat,
			int64_t id) {
		(void)chat;
		(void)id;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual Result<std::vector<Message>, std::string> pinnedMessages(
			int64_t chat,
			size_t limit) {
		(void)chat;
		(void)limit;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual Result<std::vector<Message>, std::string> scheduledMessages(
			int64_t chat) {
		(void)chat;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual std::string deleteScheduled(
			int64_t chat,
			const std::vector<int64_t> &ids) {
		(void)chat;
		(void)ids;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string pinMessage(
			int64_t chat,
			int64_t id,
			bool pinned,
			bool silent) {
		(void)chat;
		(void)id;
		(void)pinned;
		(void)silent;
		return api::error::kUnavailable;
	}
	// Seconds to mute for: 0 unmutes, -1 mutes for good.
	[[nodiscard]] virtual std::string muteChat(int64_t chat, int64_t seconds) {
		(void)chat;
		(void)seconds;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string changeFolder(int64_t folder, int64_t chat, bool add) {
		(void)folder;
		(void)chat;
		(void)add;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string changeSettings(const SettingsChange &change) {
		(void)change;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string archiveChat(int64_t chat, bool archived) {
		(void)chat;
		(void)archived;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string pinChat(int64_t chat, bool pinned) {
		(void)chat;
		(void)pinned;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string moderate(
			int64_t chat,
			int64_t user,
			bool ban) {
		(void)chat;
		(void)user;
		(void)ban;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string blockUser(int64_t id, bool blocked) {
		(void)id;
		(void)blocked;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string addContact(
			int64_t id,
			const std::string &firstName,
			const std::string &lastName) {
		(void)id;
		(void)firstName;
		(void)lastName;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string composerInsert(
			int64_t chat,
			const std::string &text) {
		(void)chat;
		(void)text;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string composerInsertFormatted(
			int64_t chat,
			const std::string &text,
			const std::vector<TextEntity> &entities) {
		(void)entities;
		return composerInsert(chat, text);
	}
	[[nodiscard]] virtual Result<Media, std::string> peerPhoto(
			int64_t id,
			bool channel,
			size_t maxBytes) {
		(void)id;
		(void)channel;
		(void)maxBytes;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual Result<ChannelInfo, std::string> channel(int64_t id) {
		(void)id;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual Result<ChannelInfo, std::string> resolveChannel(
			const std::string &username) {
		(void)username;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual std::string notify(
			const std::string &title,
			const std::string &text) {
		(void)title;
		(void)text;
		return api::error::kUnavailable;
	}
	// Replaces the plugin's rules; an incoming message that matches one raises no notification.
	[[nodiscard]] virtual std::string setNotifyRules(
			const std::string &plugin,
			std::vector<NotifyRule> rules) {
		(void)plugin;
		(void)rules;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::string clipboardWrite(const std::string &text) {
		(void)text;
		return api::error::kUnavailable;
	}
	[[nodiscard]] virtual std::optional<std::string> clipboardRead() {
		return std::nullopt;
	}
	[[nodiscard]] virtual Result<PickedFile, std::string> pickFile(
			const std::string &title,
			const std::string &filter,
			size_t maxBytes) {
		(void)title;
		(void)filter;
		(void)maxBytes;
		return std::string(api::error::kUnavailable);
	}
	[[nodiscard]] virtual std::string saveFile(
			const std::string &name,
			const cbor::Bytes &bytes) {
		(void)name;
		(void)bytes;
		return api::error::kUnavailable;
	}
};

struct NetOwner {
	std::string plugin;
	std::string account;
};

struct FetchRequest {
	NetOwner owner;
	std::string method;
	std::string url;
	std::string host;
	int port = 443;
	std::vector<std::pair<std::string, std::string>> headers;
	cbor::Bytes body;
	int timeoutMs = 10000;
	size_t maxResponseBytes = 0;
	// An http or https URL of this computer: no redirects, no proxy.
	bool local = false;
	std::function<bool(const std::string &url)> allowRedirect;
};

struct FetchResponse {
	int status = 0;
	std::vector<std::pair<std::string, std::string>> headers;
	cbor::Bytes body;
};

struct FetchError {
	std::string code;
	std::string message;
};

enum class SocketKind : uint8_t {
	Tcp,
	Udp,
	Ws,
};

struct WsState {
	ws::Parser parser;
	cbor::Bytes message;
	uint8_t messageOpcode = 0;
	bool partial = false;
	bool closeSent = false;
	bool closed = false;
};

struct SocketRequest {
	SocketKind kind = SocketKind::Tcp;
	std::string host;
	int port = 0;
	bool ip = false;
	bool tls = false;
	bool local = false;
	int timeoutMs = 10000;
};

struct SocketRead {
	cbor::Bytes data;
	bool closed = false;
};

struct NetTraffic {
	uint64_t received = 0;
	uint64_t sent = 0;
	int open = 0;
};

class Transport {
public:
	virtual ~Transport() = default;

	[[nodiscard]] virtual Result<FetchResponse, FetchError> fetch(
		const FetchRequest &request) = 0;

	[[nodiscard]] virtual Result<int64_t, FetchError> open(
			const NetOwner &owner,
			const SocketRequest &request) {
		(void)owner;
		(void)request;
		return FetchError{ "unavailable", "sockets are not available" };
	}
	[[nodiscard]] virtual Result<size_t, FetchError> write(
			int64_t id,
			std::span<const uint8_t> data,
			int timeoutMs) {
		(void)id;
		(void)data;
		(void)timeoutMs;
		return FetchError{ "unavailable", "sockets are not available" };
	}
	[[nodiscard]] virtual Result<SocketRead, FetchError> read(
			int64_t id,
			size_t maxBytes,
			int timeoutMs) {
		(void)id;
		(void)maxBytes;
		(void)timeoutMs;
		return FetchError{ "unavailable", "sockets are not available" };
	}
	virtual void close(int64_t id) {
		(void)id;
	}
	virtual void abort(const NetOwner &owner) {
		(void)owner;
	}
	[[nodiscard]] virtual NetTraffic traffic(const std::string &plugin) {
		(void)plugin;
		return {};
	}
};

class Database;

struct BrokerServices {
	Storage *storage = nullptr;
	std::shared_ptr<Database> database;
	DataProvider *data = nullptr;
	Transport *transport = nullptr;
	std::function<int64_t()> clockMs;
	std::function<void(std::string_view line)> log;
	std::function<void(std::string_view op, std::string_view outcome)> audit;
	std::function<void(
		std::string_view op,
		std::string_view details,
		std::string_view outcome)> action;
	std::function<bool(std::string_view kind, const cbor::Value &payload)> ui;
	std::function<void()> unload;
	std::function<std::string(const std::string &to, cbor::Value data)> sendToPlugin;
	std::function<std::vector<std::string>()> pluginPeers;
	std::function<std::string(const std::string &id, int64_t delayMs, bool repeat)> setTimer;
	std::function<bool(const std::string &id)> clearTimer;
	std::function<std::vector<std::string>()> timers;
	// Remembers an action id that may come back as toast.click.
	std::function<void(const std::string &id)> toastOffered;
	// Answers an empty string, or an error code (not_found, invalid).
	std::function<std::string(
		int64_t ticket,
		std::vector<std::string> items,
		std::vector<std::vector<TextEntity>> entities,
		std::string error)> translateReply;
	// Answers an empty string, or an error code (not_found, invalid).
	std::function<std::string(
		int64_t ticket,
		std::string text,
		std::vector<TextEntity> entities,
		std::string error)> aiReply;

	// Answers an empty string, or an error code (not_found).
	std::function<std::string(
		int64_t ticket,
		std::string text,
		std::string error)> transcribeReply;

	std::function<void(std::function<void()> work)> post;
	std::function<void(int64_t delayMs, std::function<void()> work)> after;
	std::function<void(int64_t ticket, cbor::Value result)> complete;
	std::function<void(cbor::Value event)> emit;
	std::shared_ptr<void> keepAlive;
};

[[nodiscard]] std::optional<cbor::Value> FilterEvent(
	const Grants &grants,
	const cbor::Value &event);

// Names what a call touches: ids, hosts and sizes, never the content.
[[nodiscard]] std::string DescribeCall(const cbor::Value *args);

class SocketWorker;

class Broker final
	: public Bridge
	, public std::enable_shared_from_this<Broker> {
public:
	Broker(Grants grants, BrokerServices services);
	~Broker();

	cbor::Value call(const cbor::Value &request) override;
	void log(std::string_view line) override;

	[[nodiscard]] std::optional<cbor::Value> filterEvent(
		const cbor::Value &event) const;
	[[nodiscard]] cbor::Value filterTargeted(const cbor::Value &event) const;

	[[nodiscard]] const Grants &grants() const {
		return _grants;
	}

	void beginOutgoing(
		bool media = false,
		int64_t chat = 0,
		size_t memoryBytes = 0,
		uint64_t send = 0);
	void beginIncoming(bool service = false);
	[[nodiscard]] OutgoingEdit finishOutgoing();
	void releaseSockets();

	[[nodiscard]] int pending() const {
		return _pending.load();
	}
	void close() {
		_closed = true;
	}
	void noteUserAction(std::string_view type, std::string_view window = {});

private:
	[[nodiscard]] cbor::Value schedule(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] SocketWorker &sockets();
	void postShared(std::function<void()> work);
	void pumpShared();
	[[nodiscard]] bool has(const char *permission) const;
	[[nodiscard]] bool chatVisible(int64_t id, bool secret) const;
	[[nodiscard]] bool chatInScope(int64_t id) const;
	[[nodiscard]] cbor::Value dispatch(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] cbor::Value storageCall(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] cbor::Value sqlCall(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] cbor::Value netFetch(const cbor::Value *args);
	[[nodiscard]] cbor::Value socketCall(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] bool localPortAllowed(int port) const;
	[[nodiscard]] cbor::Value wsConnect(const cbor::Value *args);
	[[nodiscard]] cbor::Value wsCall(
		const std::string &op,
		int64_t id,
		const cbor::Value *args);
	[[nodiscard]] cbor::Value wsReceive(int64_t id, WsState &state, int timeoutMs);
	[[nodiscard]] std::string wsWrite(int64_t id, std::span<const uint8_t> data, int timeoutMs);
	[[nodiscard]] cbor::Value uiCall(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] cbor::Value dataCall(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] cbor::Value dataAnswer(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] cbor::Value actionAnswer(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] cbor::Value deviceAnswer(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] cbor::Value timerCall(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] cbor::Value folderAnswer(
		const std::string &op,
		const cbor::Value *args);
	[[nodiscard]] bool takeFolderWriteBudget(uint64_t bytes);
	[[nodiscard]] bool takeUserAction();
	[[nodiscard]] bool admit();
	[[nodiscard]] std::optional<cbor::Value> throttle(const std::string &op);

	Grants _grants;
	BrokerServices _services;
	std::vector<int64_t> _recent;
	std::map<int64_t, SocketKind> _sockets;
	std::set<int64_t> _localSockets;
	std::map<int64_t, WsState> _ws;
	std::unique_ptr<SocketWorker> _socketWorker;
	std::mutex _socketWorkerMutex;
	std::mutex _storageMutex;
	std::atomic<int> _pending = 0;
	std::mutex _poolMutex;
	std::deque<std::function<void()>> _poolQueue;
	int _poolRunning = 0;
	std::atomic<bool> _closed = false;
	std::mutex _limitsMutex;
	double _sendTokens = 5.;
	double _actionTokens = 20.;
	int64_t _actionRefilled = 0;
	int64_t _sendRefilled = 0;
	int64_t _lastToast = 0;
	int64_t _folderWindow = 0;
	uint64_t _folderWritten = 0;
	int64_t _lastNotify = 0;
	int64_t _lastSettings = 0;
	int64_t _lastResolve = 0;
	int64_t _lastImage = 0;
	int64_t _lastInline = 0;
	int64_t _lastMembers = 0;
	int64_t _lastModerate = 0;
	std::map<int64_t, int64_t> _lastChatAction;
	int64_t _lastDialog = 0;
	int64_t _lastUserAction = 0;
	int _userActionCalls = 0;
	bool _dialogOpen = false;
	std::set<int64_t> _badgeUsers;
	std::map<std::string, std::string> _windows;
	std::map<std::string, int64_t> _windowUpdated;
	int64_t _nextTicket = 1;
	HookKind _hook = HookKind::None;
	bool _serviceHook = false;
	bool _mediaHook = false;
	int64_t _hookChat = 0;
	uint64_t _hookSend = 0;
	size_t _hookMemoryBytes = 0;
	OutgoingEdit _outgoingEdit;

};

} // namespace fgpl

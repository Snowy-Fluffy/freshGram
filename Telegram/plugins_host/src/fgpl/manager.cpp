#include "fgpl/manager.h"
#include "fgpl/ui_tree.h"

#include "fgpl/base64.h"
#include "fgpl/folder.h"
#include "fgpl/json.h"
#include "fgpl/os.h"
#include "fgpl/sha256.h"

#include <algorithm>
#include <cwctype>
#include <chrono>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>


#ifdef __GLIBC__
#include <malloc.h>
#endif // __GLIBC__

namespace fgpl {
namespace {

namespace fs = std::filesystem;

constexpr auto kMaxMail = size_t(1024);
constexpr auto kAllAccounts = "*";
constexpr auto kAsyncThreads = 8;
constexpr auto kIdleWatchEach = std::chrono::milliseconds(1000);
constexpr auto kResultOverhead = size_t(1024);
constexpr auto kMaxEmittedEvents = size_t(256);
constexpr auto kMaxTimers = size_t(32);
constexpr auto kMaxIconBytes = size_t(64) << 10;
constexpr auto kUnknownEventBytes = size_t(64) << 10;

[[nodiscard]] size_t EncodedSize(const cbor::Value &event);

[[nodiscard]] bool ValidAccount(const std::string &account) {
	if (account.empty() || account.size() > 32) {
		return false;
	}
	for (const auto ch : account) {
		if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')
			|| (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] std::vector<fs::path> PathParts(const fs::path &path) {
	auto error = std::error_code();
	auto result = std::vector<fs::path>();
	for (const auto &part : fs::weakly_canonical(path, error).lexically_normal()) {
		if (!part.empty()) {
#ifdef _WIN32
			auto text = part.native();
			std::transform(text.begin(), text.end(), text.begin(), ::towlower);
			result.emplace_back(std::move(text));
#else // _WIN32
			result.push_back(part);
#endif // _WIN32
		}
	}
	return result;
}

[[nodiscard]] bool FolderOverlaps(
		const std::string &folder,
		const std::vector<fs::path> &privateFolders) {
	const auto chosen = PathParts(os::PathFromUtf8(folder));
	for (const auto &item : privateFolders) {
		const auto other = PathParts(item);
		const auto common = std::min(chosen.size(), other.size());
		if (std::equal(chosen.begin(), chosen.begin() + common, other.begin())) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] cbor::Bytes ReadFile(const fs::path &path) {
	auto error = std::error_code();
	const auto size = fs::file_size(path, error);
	if (error) {
		return {};
	}
	auto stream = std::ifstream(path, std::ios::binary);
	auto result = cbor::Bytes(size_t(size));
	if (!stream.read(
			reinterpret_cast<char *>(result.data()),
			std::streamsize(result.size()))) {
		return {};
	}
	return result;
}

[[nodiscard]] bool WriteFileAtomic(const fs::path &path, std::span<const uint8_t> data) {
	auto error = std::error_code();
	fs::create_directories(path.parent_path(), error);
	if (error) {
		return false;
	}
	const auto temporary = path.string() + ".tmp";
	{
		auto stream = std::ofstream(temporary, std::ios::binary | std::ios::trunc);
		if (!stream.write(
				reinterpret_cast<const char *>(data.data()),
				std::streamsize(data.size()))) {
			return false;
		}
	}
	fs::rename(temporary, path, error);
	if (error) {
		fs::remove(temporary, error);
		return false;
	}
	return true;
}

[[nodiscard]] cbor::Value Text(std::string_view text) {
	return cbor::Value::FromText(std::string(text));
}

[[nodiscard]] cbor::Value Strings(const std::set<std::string> &items) {
	auto result = cbor::Array();
	for (const auto &item : items) {
		result.push_back(Text(item));
	}
	return cbor::Value::FromArray(std::move(result));
}

} // namespace

PluginManager::PluginManager(ManagerConfig config)
: _config(std::move(config))
, _pool(std::make_unique<AsyncPool>(kAsyncThreads)) {
	if (!_config.services.clockMs) {
		_config.services.clockMs = [] {
			return int64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now().time_since_epoch()).count());
		};
	}
	_freeSlots = std::max(1, _config.maxConcurrentStarts);
	loadState();
	rebuildRoutes();
}

PluginManager::~PluginManager() {
	shutdown();
}

int64_t PluginManager::now() const {
	return _config.services.clockMs();
}

fs::path PluginManager::versionDirectory(
		const std::string &id,
		const std::string &version) const {
	return _config.root / id / version;
}

fs::path PluginManager::archivePath(
		const std::string &id,
		const std::string &version) const {
	return versionDirectory(id, version) / "package.fgpl";
}

Result<Package, std::string> PluginManager::openInstalled(
		const std::string &id,
		const std::string &version,
		const std::string &hash) const {
	const auto bytes = ReadFile(archivePath(id, version));
	if (bytes.empty()) {
		return std::string("the package file is missing");
	} else if (!hash.empty() && HashText(bytes) != hash) {
		return std::string("the package file was changed after it was installed");
	}
	auto opened = OpenPackage(bytes);
	if (!opened.ok()) {
		return opened.error().details.empty()
			? std::string("the package is damaged")
			: opened.error().details.front();
	} else if (opened.value().manifest.id != id) {
		return std::string("the package belongs to another plugin");
	}
	return std::move(opened.value());
}

cbor::Value PluginManager::stateDocument() const {
	auto plugins = cbor::Map();
	for (const auto &item : _records) {
		const auto &record = item.second;
		auto grants = cbor::Map();
		for (const auto &grant : record.grants) {
			auto entry = cbor::Map();
			entry.push_back({ "granted", Strings(grant.second.granted) });
			if (!grant.second.folder.empty()) {
				entry.push_back({ "folder", Text(grant.second.folder) });
			}
			const auto list = [](const std::set<int64_t> &chats) {
				auto result = cbor::Array();
				for (const auto chat : chats) {
					result.push_back(cbor::Value::FromInt(chat));
				}
				return cbor::Value::FromArray(std::move(result));
			};
			if (grant.second.selectedChats) {
				auto chats = cbor::Map();
				for (const auto &[account, chosen] : grant.second.chats) {
					chats.push_back({ account, list(chosen) });
				}
				entry.push_back({ "chats", cbor::Value::FromMap(std::move(chats)) });
			}
			if (grant.second.unclaimedChats) {
				entry.push_back({ "unclaimed", list(*grant.second.unclaimedChats) });
			}
			grants.push_back({ grant.first, cbor::Value::FromMap(std::move(entry)) });
		}
		plugins.push_back({ record.id, cbor::Value::FromMap({
			{ "name", Text(record.name) },
			{ "enabled", cbor::Value::FromBool(record.enabled) },
			{ "current", Text(record.current) },
			{ "previous", Text(record.previous) },
			{ "pending", cbor::Value::FromBool(record.pendingUpdate) },
			{ "publisher", Text(record.publisher) },
			{ "archive", Text(record.archiveHash) },
			{ "previousArchive", Text(record.previousArchiveHash) },
			{ "reason", Text(record.disabledReason) },
			{ "events", cbor::Value::FromInt(int64_t(record.stats.events)) },
			{ "failures", cbor::Value::FromInt(int64_t(record.stats.failures)) },
			{ "dropped", cbor::Value::FromInt(int64_t(record.stats.dropped)) },
			{ "grants", cbor::Value::FromMap(std::move(grants)) },
		}) });
	}
	return cbor::Value::FromMap({
		{ "schema", cbor::Value::FromInt(1) },
		{ "plugins", cbor::Value::FromMap(std::move(plugins)) },
	});
}

void PluginManager::saveState() {
	auto document = stateDocument();
	const auto text = json::Canonical(document);
	const auto mac = HmacSha256(
		_config.stateKey,
		{ reinterpret_cast<const uint8_t *>(text.data()), text.size() });
	document.asMap()->push_back({ "mac", Text(Base64Encode(mac)) });
	const auto out = json::Canonical(document);
	_saveFailed = !WriteFileAtomic(
		_config.root / "state.json",
		{ reinterpret_cast<const uint8_t *>(out.data()), out.size() });
	rebuildRoutes();
}

void PluginManager::rebuildRoutes() {
	auto routes = std::map<std::string, std::map<std::string, Route>>();
	for (const auto &[id, record] : _records) {
		const auto parsed = record.enabled ? manifest(id) : nullptr;
		if (!parsed) {
			continue;
		}
		for (const auto &[key, grant] : record.grants) {
			if (!grant.granted.contains("plugins.message")) {
				continue;
			}
			auto entry = Route();
			for (const auto &sender : parsed->messagesFrom) {
				if (sender == "*") {
					entry.acceptsAny = true;
				} else {
					entry.from.insert(sender);
				}
			}
			routes[key][id] = std::move(entry);
		}
	}
	const auto lock = std::scoped_lock(_routesMutex);
	_routes = std::move(routes);
}

std::string PluginManager::route(
		const std::string &from,
		const std::string &account,
		const std::string &to,
		cbor::Value data) {
	{
		const auto lock = std::scoped_lock(_routesMutex);
		const auto plugins = _routes.find(kAllAccounts);
		if (plugins == _routes.end() || !plugins->second.contains(from)) {
			return api::error::kDenied;
		}
		const auto target = plugins->second.find(to);
		if (target == plugins->second.end()) {
			return api::error::kNotFound;
		} else if (!target->second.acceptsAny && !target->second.from.contains(from)) {
			return api::error::kDenied;
		}
	}
	{
		const auto lock = std::scoped_lock(_mailMutex);
		if (_mail.size() >= kMaxMail) {
			return api::error::kLimit;
		}
		_mail.push_back({ from, to, account, std::move(data) });
	}
	_outboxWake.notify_all();
	return std::string();
}

std::vector<std::string> PluginManager::peers(
		const std::string &from,
		const std::string &account) const {
	auto result = std::vector<std::string>();
	if (!ValidAccount(account)) {
		return result;
	}
	const auto lock = std::scoped_lock(_routesMutex);
	const auto plugins = _routes.find(kAllAccounts);
	if (plugins == _routes.end() || !plugins->second.contains(from)) {
		return result;
	}
	for (const auto &[id, entry] : plugins->second) {
		if (id != from && (entry.acceptsAny || entry.from.contains(from))) {
			result.push_back(id);
		}
	}
	return result;
}

bool PluginManager::enqueue(Instance &instance, Record &record, const cbor::Value &event) {
	const auto size = EncodedSize(event);
	{
		const auto lock = std::scoped_lock(instance.mutex);
		if (instance.closing || instance.finished) {
			return false;
		}
		while (!instance.queue.empty()
			&& (instance.queue.size() >= _config.maxQueuedEvents
				|| instance.queuedBytes + size > _config.maxQueuedBytes)) {
			instance.queuedBytes -= instance.queue.front().second;
			instance.queue.pop_front();
			++record.stats.dropped;
		}
		instance.queue.emplace_back(event, size);
		instance.queuedBytes += size;
	}
	instance.wake.notify_one();
	return true;
}

bool PluginManager::mailAllowed(
		const std::string &from,
		const std::string &to) const {
	const auto lock = std::scoped_lock(_routesMutex);
	const auto plugins = _routes.find(kAllAccounts);
	if (plugins == _routes.end() || !plugins->second.contains(from)) {
		return false;
	}
	const auto target = plugins->second.find(to);
	return (target != plugins->second.end())
		&& (target->second.acceptsAny || target->second.from.contains(from));
}

void PluginManager::deliverMail() {
	auto batch = std::deque<Mail>();
	{
		const auto lock = std::scoped_lock(_mailMutex);
		batch.swap(_mail);
	}
	for (auto &mail : batch) {
		const auto found = _records.find(mail.to);
		if (found == _records.end() || !mayRun()) {
			continue;
		}
		auto &record = found->second;
		if (!mailAllowed(mail.from, mail.to)) {
			++record.stats.dropped;
			continue;
		}
		auto *instance = ensure(record, mail.account, "message");
		if (!instance) {
			++record.stats.dropped;
			continue;
		}
		enqueue(*instance, record, cbor::Value::FromMap({
			{ "type", Text("plugin.message") },
			{ "from", Text(mail.from) },
			{ "data", std::move(mail.data) },
		}));
	}
}

std::string PluginManager::setTimer(
		const Key &key,
		const std::string &id,
		int64_t delayMs,
		bool repeat) {
	const auto lock = std::scoped_lock(_timersMutex);
	auto &timers = _timers[key];
	if (!timers.contains(id) && timers.size() >= kMaxTimers) {
		return api::error::kLimit;
	}
	timers[id] = { now() + delayMs, repeat ? delayMs : 0 };
	return {};
}

void PluginManager::clearTimers(const std::function<bool(const Key &key)> &matches) {
	const auto lock = std::scoped_lock(_timersMutex);
	std::erase_if(_timers, [&](const auto &entry) {
		return matches(entry.first);
	});
}

void PluginManager::fireTimers() {
	if (!mayRun()) {
		return;
	}
	const auto time = now();
	auto due = std::vector<std::pair<Key, std::string>>();
	{
		const auto lock = std::scoped_lock(_timersMutex);
		for (auto i = _timers.begin(); i != _timers.end();) {
			auto &timers = i->second;
			for (auto j = timers.begin(); j != timers.end();) {
				if (j->second.due > time) {
					++j;
					continue;
				}
				due.emplace_back(i->first, j->first);
				if (j->second.period) {
					j->second.due = time + j->second.period;
					++j;
				} else {
					j = timers.erase(j);
				}
			}
			i = timers.empty() ? _timers.erase(i) : std::next(i);
		}
	}
	for (const auto &[key, id] : due) {
		const auto found = _records.find(key.first);
		if (found == _records.end() || !_accounts.contains(key.second)) {
			continue;
		}
		auto &record = found->second;
		auto *instance = ensure(record, key.second, "timer");
		if (!instance) {
			++record.stats.dropped;
			continue;
		}
		enqueue(*instance, record, cbor::Value::FromMap({
			{ "type", Text("timer") },
			{ "id", Text(id) },
		}));
	}
}

void PluginManager::loadState() {
	const auto bytes = ReadFile(_config.root / "state.json");
	if (bytes.empty()) {
		return;
	}
	const auto parsed = json::Parse(
		std::string(bytes.begin(), bytes.end()),
		[] {
			auto limits = json::Limits();
			limits.maxBytes = size_t(16) << 20;
			limits.maxItems = 400000;
			return limits;
		}());
	auto trusted = parsed.ok() && parsed.value().asMap();
	if (trusted) {
		auto stripped = cbor::Map();
		auto mac = std::string();
		for (const auto &entry : *parsed.value().asMap()) {
			if (entry.key == "mac" && entry.value.asText()) {
				mac = *entry.value.asText();
			} else {
				stripped.push_back(entry);
			}
		}
		const auto text = json::Canonical(cbor::Value::FromMap(std::move(stripped)));
		const auto expected = HmacSha256(
			_config.stateKey,
			{ reinterpret_cast<const uint8_t *>(text.data()), text.size() });
		const auto given = Base64Decode(mac);
		trusted = given && ConstantTimeEqual(expected, *given);
	}
	_tampered = !trusted;
	const auto plugins = parsed.ok() ? parsed.value().find("plugins") : nullptr;
	if (!plugins || !plugins->asMap()) {
		return;
	}
	const auto text = [](const cbor::Value &map, const char *key) {
		const auto found = map.find(key);
		return (found && found->asText()) ? *found->asText() : std::string();
	};
	for (const auto &entry : *plugins->asMap()) {
		if (!entry.value.asMap()) {
			continue;
		}
		auto record = Record();
		record.id = entry.key;
		record.name = text(entry.value, "name");
		record.current = text(entry.value, "current");
		record.previous = text(entry.value, "previous");
		record.publisher = text(entry.value, "publisher");
		record.archiveHash = text(entry.value, "archive");
		record.previousArchiveHash = text(entry.value, "previousArchive");
		record.disabledReason = text(entry.value, "reason");
		const auto integer = [&](const char *key) {
			const auto found = entry.value.find(key);
			return (found && found->asInt()) ? uint64_t(*found->asInt()) : uint64_t(0);
		};
		record.stats = { integer("events"), integer("failures"), integer("dropped") };
		if (_tampered) {
			record.enabled = false;
			record.archiveHash.clear();
			record.previousArchiveHash.clear();
			record.pendingUpdate = false;
			record.disabledReason = "the plugin list was changed outside the app";
		} else {
			const auto enabled = entry.value.find("enabled");
			record.enabled = enabled && enabled->asBool().value_or(false);
			const auto pending = entry.value.find("pending");
			record.pendingUpdate = pending && pending->asBool().value_or(false);
			const auto grants = entry.value.find("grants");
			auto merged = std::optional<StoredGrant>();
			for (const auto &grant : (grants && grants->asMap()) ? *grants->asMap() : cbor::Map()) {
				if ((grant.key != kAllAccounts && !ValidAccount(grant.key))
					|| !grant.value.asMap()) {
					continue;
				}
				auto stored = StoredGrant();
				if (const auto list = grant.value.find("granted")) {
					for (const auto &item : list->asArray() ? *list->asArray() : cbor::Array()) {
						if (const auto id = item.asText()) {
							stored.granted.insert(*id);
						}
					}
				}
				if (const auto folder = grant.value.find("folder")) {
					if (const auto text = folder->asText()) {
						stored.folder = *text;
					}
				}
				const auto ids = [](const cbor::Value &value) {
					auto result = std::set<int64_t>();
					for (const auto &item : value.asArray() ? *value.asArray() : cbor::Array()) {
						if (const auto id = item.asInt()) {
							result.insert(*id);
						}
					}
					return result;
				};
				if (const auto chats = grant.value.find("chats")) {
					stored.selectedChats = true;
					if (const auto map = chats->asMap()) {
						for (const auto &chosen : *map) {
							if (ValidAccount(chosen.key)) {
								stored.chats.emplace(chosen.key, ids(chosen.value));
							}
						}
					} else if (grant.key == kAllAccounts) {
						stored.unclaimedChats = ids(*chats);
					} else {
						stored.chats.emplace(grant.key, ids(*chats));
					}
				}
				if (const auto unclaimed = grant.value.find("unclaimed")) {
					stored.unclaimedChats = ids(*unclaimed);
				}
				if (grant.key == kAllAccounts || !merged) {
					merged = std::move(stored);
					if (grant.key == kAllAccounts) {
						break;
					}
					continue;
				}
				if (stored.folder != merged->folder) {
					merged->granted.erase("fs.folder");
					merged->folder.clear();
				}
				std::erase_if(merged->granted, [&](const std::string &id) {
					return !stored.granted.contains(id);
				});
				if (stored.selectedChats) {
					merged->selectedChats = true;
					merged->chats.merge(stored.chats);
				}
			}
			if (merged) {
				record.grants.emplace(kAllAccounts, std::move(*merged));
			}
		}
		record.log->plugin = record.id;
		record.log->sink = _config.services.logSink;
		_records.emplace(record.id, std::move(record));
	}
}

bool PluginManager::mayRun() const {
	return !_locked && !_hidden && !_closed;
}

namespace {

void AppendLog(LogRing &ring, size_t maxLines, std::string_view line, bool fromApp) {
	const auto time = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::system_clock::now().time_since_epoch()).count();
	auto added = LogLine{ int64_t(time), std::string(line.substr(0, 500)), fromApp };
	{
		const auto lock = std::scoped_lock(ring.mutex);
		ring.lines.push_back(added);
		while (ring.lines.size() > maxLines) {
			ring.lines.pop_front();
		}
	}
	if (ring.sink) {
		ring.sink(ring.plugin, added);
	}
}

[[nodiscard]] size_t EncodedSize(const cbor::Value &event) {
	auto bytes = cbor::Bytes();
	return cbor::Encode(event, bytes, 16) ? bytes.size() : kUnknownEventBytes;
}

} // namespace

void PluginManager::addLog(Record &record, std::string_view line) {
	AppendLog(*record.log, _config.logLines, line, true);
}

std::vector<std::string> PluginManager::log(const std::string &id) const {
	const auto found = _records.find(id);
	if (found == _records.end()) {
		return {};
	}
	auto result = std::vector<std::string>();
	const auto lock = std::scoped_lock(found->second.log->mutex);
	for (const auto &line : found->second.log->lines) {
		result.push_back(line.text);
	}
	return result;
}

void PluginManager::clearLog(const std::string &id) {
	const auto found = _records.find(id);
	if (found != _records.end()) {
		const auto lock = std::scoped_lock(found->second.log->mutex);
		found->second.log->lines.clear();
	}
}

void PluginManager::post(Completion completion) {
	{
		const auto lock = std::scoped_lock(_outboxMutex);
		_outbox.push_back(std::move(completion));
	}
	_outboxWake.notify_all();
}

void PluginManager::stopMany(const std::vector<Key> &keys) {
	auto victims = std::vector<Instance *>();
	for (const auto &key : keys) {
		failTranslations(key.first, key.second, "the plugin stopped");
		failAi(key.first, key.second, "the plugin stopped");
		failTranscribes(key.first, key.second, "the plugin stopped");
		const auto i = _instances.find(key);
		if (i == _instances.end()) {
			continue;
		}
		auto &instance = *i->second;
		_finishedCpuMs[key.first] += os::ProcessUsage(instance.pid.load()).cpuMs;
		{
			const auto lock = std::scoped_lock(instance.mutex);
			instance.closing = true;
			if (const auto record = _records.find(key.first); record != _records.end()) {
				record->second.stats.dropped += instance.queue.size();
			}
			instance.queue.clear();
			instance.queuedBytes = 0;
			for (const auto &pending : instance.outgoing) {
				const auto done = std::scoped_lock(pending->mutex);
				pending->finished = true;
				pending->done.notify_all();
			}
			instance.outgoing.clear();
		}
		instance.cancel.store(true);
		instance.broker->close();
		instance.wake.notify_all();
		if (const auto client = instance.live.load()) {
			client->abort();
		}
		if (_config.services.transport) {
			_config.services.transport->abort({ instance.id, instance.account });
		}
		victims.push_back(&instance);
	}
	{
		const auto lock = std::scoped_lock(_slotMutex);
	}
	_slotWake.notify_all();
	for (const auto instance : victims) {
		if (instance->thread.joinable()) {
			instance->thread.join();
		}
		if (instance->client) {
			instance->client->kill();
		}
		if (instance->storage) {
			instance->storage->flush();
		}
	}
	for (const auto &key : keys) {
		const auto i = _instances.find(key);
		if (i == _instances.end()) {
			continue;
		}
		_instances.erase(i);
		if (_config.services.stopped) {
			_config.services.stopped(key.first, key.second);
		}
	}
}

void PluginManager::stop(const Key &key) {
	stopMany({ key });
}

void PluginManager::stopPlugin(const std::string &id) {
	auto keys = std::vector<Key>();
	for (const auto &item : _instances) {
		if (item.first.first == id) {
			keys.push_back(item.first);
		}
	}
	stopMany(keys);
}

void PluginManager::stopAll() {
	auto keys = std::vector<Key>();
	for (const auto &item : _instances) {
		keys.push_back(item.first);
	}
	stopMany(keys);
}

Result<InstallReport, InstallFailure> PluginManager::install(
		std::span<const uint8_t> archive,
		const InstallOptions &options) {
	const auto fail = [](InstallError error, std::vector<std::string> details) {
		return InstallFailure{ error, std::move(details) };
	};
	if (_locked || _hidden) {
		return fail(InstallError::Locked, { "plugins cannot be installed now" });
	}
	auto opened = OpenPackage(archive);
	if (!opened.ok()) {
		return fail(InstallError::Package, opened.error().details);
	}
	auto &package = opened.value();
	const auto &manifest = package.manifest;

	const auto issues = CheckCompatibility(manifest, _config.environment);
	if (!issues.empty()) {
		auto details = std::vector<std::string>();
		for (const auto &issue : issues) {
			details.push_back(issue.detail);
		}
		return fail(InstallError::Incompatible, std::move(details));
	} else if (package.signature == SignatureState::Unsigned
		&& !options.acceptUnsigned) {
		return fail(InstallError::UnsignedRefused, { "the package is not signed" });
	} else if (!options.allowReserved
		&& ClaimedReservedName(manifest) != ReservedName::None) {
		return fail(InstallError::ReservedName, { manifest.id });
	}
	for (const auto &dependency : manifest.dependencies) {
		const auto found = _records.find(dependency.id);
		const auto version = (found != _records.end())
			? ParseVersion(found->second.current)
			: std::nullopt;
		if (!version || !dependency.range || !dependency.range->matches(*version)) {
			return fail(InstallError::MissingDependency, { dependency.id });
		}
	}
	for (const auto &conflict : manifest.conflicts) {
		const auto found = _records.find(conflict.id);
		if (found == _records.end()) {
			continue;
		}
		const auto version = ParseVersion(found->second.current);
		if (!conflict.range || (version && conflict.range->matches(*version))) {
			return fail(InstallError::Conflict, { conflict.id });
		}
	}
	for (const auto &item : _records) {
		if (item.first == manifest.id) {
			continue;
		}
		const auto other = this->manifest(item.first);
		for (const auto &conflict : other ? other->conflicts : std::vector<Dependency>()) {
			if (conflict.id == manifest.id
				&& (!conflict.range || conflict.range->matches(manifest.version))) {
				return fail(InstallError::Conflict, { item.first });
			}
		}
	}

	auto report = InstallReport();
	report.id = manifest.id;
	report.version = manifest.version.text();
	report.signedPackage = package.signature == SignatureState::Valid;
	report.publisher = package.publisher;

	const auto existing = _records.find(manifest.id);
	auto previousManifest = std::optional<Manifest>();
	if (existing != _records.end()) {
		const auto current = ParseVersion(existing->second.current);
		if (current) {
			const auto order = Compare(manifest.version, *current);
			if (order == 0) {
				return fail(InstallError::SameVersion, { existing->second.current });
			} else if (order < 0 && !options.allowDowngrade) {
				return fail(InstallError::DowngradeRefused, { existing->second.current });
			}
		}
		if ((existing->second.publisher.empty()
				|| existing->second.publisher != package.publisher)
			&& !options.acceptNewPublisher) {
			return fail(InstallError::PublisherChanged, {
				existing->second.publisher,
				package.publisher,
			});
		}
		const auto old = openInstalled(
			existing->second.id,
			existing->second.current,
			existing->second.archiveHash);
		if (old.ok()) {
			previousManifest = old.value().manifest;
		}
	}

	if (!WriteFileAtomic(archivePath(manifest.id, report.version), archive)) {
		return fail(InstallError::Io, { "cannot store the package" });
	}
	if (existing == _records.end()) {
		auto record = Record();
		record.id = manifest.id;
		record.name = manifest.name.get("default");
		record.current = report.version;
		record.publisher = package.publisher;
		record.archiveHash = HashText(archive);
		record.log->plugin = record.id;
		record.log->sink = _config.services.logSink;
		_records.emplace(record.id, std::move(record));
	} else {
		auto &record = existing->second;
		stopPlugin(record.id);
		if (!record.previous.empty() && record.previous != record.current) {
			auto error = std::error_code();
			fs::remove_all(versionDirectory(record.id, record.previous), error);
		}
		record.previous = record.current;
		record.previousArchiveHash = record.archiveHash;
		record.current = report.version;
		record.archiveHash = HashText(archive);
		record.pendingUpdate = true;
		record.publisher = package.publisher;
		record.name = manifest.name.get("default");
		record.disabledReason.clear();
		record.failures.clear();
		auto requested = std::set<std::string>();
		for (const auto &request : manifest.permissions) {
			requested.insert(request.id);
		}
		for (auto &grant : record.grants) {
			std::erase_if(grant.second.granted, [&](const std::string &id) {
				return !requested.contains(id);
			});
		}
		report.updated = true;
		if (previousManifest) {
			report.newRequests = NewRequests(*previousManifest, manifest);
		}
	}
	saveState();
	return report;
}

bool PluginManager::uninstall(const std::string &id, bool removeData) {
	const auto found = _records.find(id);
	if (found == _records.end()) {
		return false;
	}
	stopPlugin(id);
	clearTimers([&](const Key &key) { return key.first == id; });
	if (found->second.store) {
		found->second.store->discard();
	}
	if (found->second.database) {
		found->second.database->close();
	}
	auto error = std::error_code();
	if (removeData) {
		fs::remove_all(_config.root / id, error);
	} else {
		for (const auto &version : { found->second.current, found->second.previous }) {
			if (!version.empty()) {
				fs::remove_all(versionDirectory(id, version), error);
			}
		}
	}
	_records.erase(found);
	saveState();
	return true;
}

bool PluginManager::setEnabled(const std::string &id, bool enabled) {
	const auto found = _records.find(id);
	if (found == _records.end()) {
		return false;
	}
	auto &record = found->second;
	if (!enabled) {
		record.enabled = false;
		stopPlugin(id);
		clearTimers([&](const Key &key) { return key.first == id; });
		saveState();
		return true;
	}
	const auto opened = openInstalled(record.id, record.current, record.archiveHash);
	if (!opened.ok()) {
		record.disabledReason = opened.error();
		saveState();
		return false;
	}
	if (record.archiveHash.empty()) {
		const auto bytes = ReadFile(archivePath(id, record.current));
		record.archiveHash = HashText(bytes);
	}
	record.enabled = true;
	record.disabledReason.clear();
	record.lastFailure.clear();
	record.failures.clear();
	for (auto i = _notBefore.begin(); i != _notBefore.end();) {
		i = (i->first.first == id) ? _notBefore.erase(i) : std::next(i);
	}
	saveState();
	startEverywhere(record);
	return true;
}

bool PluginManager::start(const std::string &id) {
	const auto found = _records.find(id);
	if (found == _records.end() || !found->second.enabled || !mayRun()) {
		return false;
	}
	auto &record = found->second;
	std::erase_if(_notBefore, [&](const auto &entry) {
		return entry.first.first == id;
	});
	auto started = false;
	for (const auto &account : _accounts) {
		started = (ensure(record, account) != nullptr) || started;
	}
	return started;
}

void PluginManager::startEverywhere(Record &record) {
	for (const auto &account : _accounts) {
		(void)ensure(record, account, "startup");
	}
}

bool PluginManager::grant(
		const std::string &id,
		const std::string &account,
		const GrantDecision &decision) {
	const auto found = _records.find(id);
	if (found == _records.end() || !ValidAccount(account)) {
		return false;
	}
	auto &record = found->second;
	const auto opened = openInstalled(record.id, record.current, record.archiveHash);
	if (!opened.ok()) {
		return false;
	}
	auto stored = StoredGrant();
	for (const auto &request : opened.value().manifest.permissions) {
		if (decision.granted.contains(request.id)) {
			stored.granted.insert(request.id);
		}
	}
	if (decision.chats) {
		const auto previous = record.grants.find(kAllAccounts);
		if (previous != record.grants.end()) {
			stored.chats = previous->second.chats;
			stored.unclaimedChats = previous->second.unclaimedChats;
		}
		stored.selectedChats = true;
		stored.chats[account] = *decision.chats;
	}
	if (stored.granted.contains("fs.folder")) {
		const auto checked = folder::CheckRoot(decision.folder);
		if (checked.ok()
			&& !FolderOverlaps(checked.value(), _config.privateFolders)) {
			stored.folder = checked.value();
		} else {
			stored.granted.erase("fs.folder");
		}
	}
	record.grants.clear();
	record.grants[kAllAccounts] = std::move(stored);
	stopPlugin(id);
	saveState();
	startEverywhere(record);
	return true;
}

std::optional<GrantDecision> PluginManager::grants(
		const std::string &id,
		const std::string &account) const {
	const auto found = _records.find(id);
	if (found == _records.end() || !ValidAccount(account)) {
		return std::nullopt;
	}
	const auto grant = found->second.grants.find(kAllAccounts);
	if (grant == found->second.grants.end()) {
		return std::nullopt;
	}
	return grant->second.decisionFor(account);
}

void PluginManager::claimChats(const std::string &account) {
	if (!ValidAccount(account)) {
		return;
	}
	auto claimed = false;
	for (auto &[id, record] : _records) {
		const auto grant = record.grants.find(kAllAccounts);
		if (grant == record.grants.end() || !grant->second.unclaimedChats) {
			continue;
		}
		auto &stored = grant->second;
		stored.chats.try_emplace(account, std::move(*stored.unclaimedChats));
		stored.unclaimedChats.reset();
		claimed = true;
	}
	if (claimed) {
		saveState();
	}
}

std::vector<PluginInfo> PluginManager::list() const {
	auto result = std::vector<PluginInfo>();
	if (_hidden) {
		return result;
	}
	for (const auto &item : _records) {
		const auto &record = item.second;
		auto info = PluginInfo();
		info.id = record.id;
		info.name = record.name;
		info.version = record.current;
		info.previousVersion = record.previous;
		info.enabled = record.enabled;
		info.pendingUpdate = record.pendingUpdate;
		info.publisher = record.publisher;
		info.signedPackage = !record.publisher.empty();
		info.disabledReason = record.disabledReason;
		info.stats = record.stats;
		if (const auto finished = _finishedCpuMs.find(record.id); finished != _finishedCpuMs.end()) {
			info.stats.cpuMs = finished->second;
		}
		for (const auto &instance : _instances) {
			if (instance.first.first == record.id) {
				const auto usage = os::ProcessUsage(instance.second->pid.load());
				info.stats.cpuMs += usage.cpuMs;
				info.stats.memoryBytes += usage.rssBytes;
				++info.stats.running;
			}
		}
		if (_config.services.transport) {
			const auto traffic = _config.services.transport->traffic(record.id);
			info.stats.netReceived = traffic.received;
			info.stats.netSent = traffic.sent;
			info.stats.openSockets = traffic.open;
		}
		if (const auto parsed = manifest(record.id)) {
			info.requests = parsed->permissions;
			info.issues = CheckCompatibility(*parsed, _config.environment);
			info.testedWith = parsed->testedWith
				? parsed->testedWith->text()
				: std::string();
			info.outdated = Outdated(*parsed, _config.environment);
		} else {
			const auto opened = openInstalled(record.id, record.current, record.archiveHash);
			info.problem = opened.ok()
				? std::string("the manifest cannot be read")
				: opened.error();
		}
		auto running = false;
		for (const auto &instance : _instances) {
			running = running || instance.first.first == record.id;
		}
		info.status = running
			? PluginStatus::Running
			: (!record.enabled ? PluginStatus::Disabled : PluginStatus::Stopped);
		info.onDemand = !activatedBy(record, "startup");
		info.lastFailure = record.lastFailure;
		for (const auto &[key, until] : _notBefore) {
			if (key.first == record.id) {
				info.retryInMs = std::max(info.retryInMs, until - now());
			}
		}
		result.push_back(std::move(info));
	}
	return result;
}

std::shared_ptr<const Manifest> PluginManager::manifest(const std::string &id) const {
	const auto found = _records.find(id);
	if (found == _records.end()) {
		return nullptr;
	}
	const auto &record = found->second;
	const auto key = record.current + "/" + record.archiveHash;
	if (const auto cached = _manifests.find(id);
		cached != _manifests.end() && cached->second.first == key) {
		return cached->second.second;
	}
	const auto opened = openInstalled(record.id, record.current, record.archiveHash);
	std::erase_if(_customIcons, [&](const auto &entry) {
		return entry.first.first == id;
	});
	if (!opened.ok()) {
		_manifests.erase(id);
		_icons.erase(id);
		return nullptr;
	}
	const auto &package = opened.value();
	auto result = std::make_shared<const Manifest>(package.manifest);
	_manifests[id] = { key, result };
	const auto icon = package.files.find(package.manifest.icon);
	if (icon != package.files.end()) {
		_icons[id] = std::make_shared<const cbor::Bytes>(icon->second);
	} else {
		_icons.erase(id);
	}
	for (const auto &[name, path] : package.manifest.icons) {
		const auto file = package.files.find(path);
		if (file != package.files.end() && file->second.size() <= kMaxIconBytes) {
			_customIcons[{ id, name }] = std::make_shared<const cbor::Bytes>(file->second);
		}
	}
	return result;
}

std::vector<Contribution> PluginManager::contributions(
		const std::string &account,
		const std::string &language) const {
	return snapshot().contributions(account, language);
}

ManagerSnapshot PluginManager::snapshot() const {
	auto result = ManagerSnapshot();
	result.loaded = true;
	result.plugins = list();
	result.environment = _config.environment;
	result.wantsEvents = wantsEvents();
	if (result.wantsEvents) {
		for (const auto &event : KnownEvents()) {
			if (wantsEvents(event.c_str())) {
				result.wantedEvents.insert(event);
			}
		}
	}
	result.locked = _locked;
	result.hidden = _hidden;
	for (const auto &[id, record] : _records) {
		if (const auto parsed = manifest(id)) {
			result.manifests.emplace(id, parsed);
			if (const auto icon = _icons.find(id); icon != _icons.end()) {
				result.icons.emplace(id, icon->second);
			}
			for (const auto &[key, bytes] : _customIcons) {
				if (key.first == id) {
					result.customIcons.emplace(key, bytes);
				}
			}
		}
		if (const auto grant = record.grants.find(kAllAccounts); grant != record.grants.end()) {
			result.grants.emplace(id, grant->second);
		}
		result.logs.emplace(id, record.log);
	}
	return result;
}

const PluginInfo *ManagerSnapshot::plugin(const std::string &id) const {
	const auto i = std::find_if(plugins.begin(), plugins.end(), [&](const PluginInfo &info) {
		return info.id == id;
	});
	return (i == plugins.end()) ? nullptr : &*i;
}

std::shared_ptr<const Manifest> ManagerSnapshot::manifest(const std::string &id) const {
	const auto i = manifests.find(id);
	return (i == manifests.end()) ? nullptr : i->second;
}

std::shared_ptr<const cbor::Bytes> ManagerSnapshot::customIcon(
		const std::string &id,
		const std::string &name) const {
	const auto i = customIcons.find({ id, name });
	return (i == customIcons.end()) ? nullptr : i->second;
}

std::shared_ptr<const cbor::Bytes> ManagerSnapshot::icon(const std::string &id) const {
	const auto i = icons.find(id);
	return (i == icons.end()) ? nullptr : i->second;
}

std::optional<std::set<int64_t>> StoredGrant::chatsOf(
		const std::string &account) const {
	if (!selectedChats) {
		return std::nullopt;
	}
	const auto i = chats.find(account);
	return (i == chats.end()) ? std::set<int64_t>() : i->second;
}

bool StoredGrant::allows(const std::string &account, int64_t chat) const {
	if (!selectedChats) {
		return true;
	}
	const auto i = chats.find(account);
	return (i != chats.end()) && i->second.contains(chat);
}

bool StoredGrant::allowsAnywhere(int64_t chat) const {
	return !selectedChats || std::any_of(chats.begin(), chats.end(), [&](const auto &entry) {
		return entry.second.contains(chat);
	});
}

GrantDecision StoredGrant::decisionFor(const std::string &account) const {
	return GrantDecision{ granted, chatsOf(account), folder };
}

std::optional<GrantDecision> ManagerSnapshot::grantsOf(
		const std::string &id,
		const std::string &account) const {
	const auto i = grants.find(id);
	return (i == grants.end())
		? std::nullopt
		: std::make_optional(i->second.decisionFor(account));
}

std::vector<std::string> ManagerSnapshot::log(const std::string &id) const {
	auto result = std::vector<std::string>();
	for (auto &line : logLines(id)) {
		result.push_back(std::move(line.text));
	}
	return result;
}

std::vector<LogLine> ManagerSnapshot::logLines(const std::string &id) const {
	const auto i = logs.find(id);
	if (i == logs.end() || !i->second) {
		return {};
	}
	const auto lock = std::scoped_lock(i->second->mutex);
	return { i->second->lines.begin(), i->second->lines.end() };
}

std::vector<Contribution> ManagerSnapshot::contributions(
		const std::string &account,
		const std::string &language) const {
	auto result = std::vector<Contribution>();
	if (hidden || locked || !ValidAccount(account)) {
		return result;
	}
	for (const auto &info : plugins) {
		const auto grant = grants.find(info.id);
		if (!info.enabled || grant == grants.end()) {
			continue;
		}
		const auto parsed = manifest(info.id);
		if (!parsed || !CheckCompatibility(*parsed, environment).empty()) {
			continue;
		}
		const auto has = [&](const char *name) {
			return grant->second.granted.contains(name);
		};
		auto entry = Contribution();
		entry.id = info.id;
		entry.name = parsed->name.get(language);
		if (has("ui.menu")) {
			for (const auto &menu : parsed->menus) {
				if (menu.surface == "composer" && !has("ui.composer_button")) {
					continue;
				}
				entry.menus.push_back({
					menu.surface,
					menu.id,
					menu.title.get(language),
					menu.icon,
					menu.when,
					menu.priority,
				});
			}
		}
		if (has("ui.command")) {
			for (const auto &command : parsed->commands) {
				entry.commands.push_back({ command.name, command.description.get(language) });
			}
		}
		entry.settingsPage = parsed->settingsPage && has("ui.settings_page");
		if (parsed->aiProvider.declared && has("ai.provide")) {
			entry.aiProvider = {
				true,
				parsed->aiProvider.name,
				parsed->aiProvider.maxChars,
			};
		}
		if (parsed->transcriber.declared && has("transcribe.provide")) {
			entry.transcriber = {
				true,
				parsed->transcriber.name,
				parsed->transcriber.maxSeconds,
			};
		}
		if (parsed->translator.declared && has("translate.provide")) {
			entry.translator = {
				true,
				parsed->translator.name,
				parsed->translator.languages,
				parsed->translator.maxChars,
			};
		}
		if (!entry.menus.empty()
			|| !entry.commands.empty()
			|| entry.settingsPage
			|| entry.translator.declared
			|| entry.aiProvider.declared
			|| entry.transcriber.declared) {
			result.push_back(std::move(entry));
		}
	}
	return result;
}

bool ManagerSnapshot::transformsOutgoing(
		const std::string &account,
		int64_t chat,
		bool secret) const {
	auto info = OutgoingInfo();
	info.chat = chat;
	info.secret = secret;
	return transformsOutgoing(account, info);
}

IncomingMode ManagerSnapshot::transformsIncoming(
		const std::string &account,
		const IncomingInfo &info) const {
	const auto chat = info.chat;
	if (hidden
		|| locked
		|| info.secret
		|| info.chatType == "self"
		|| chat == api::kServiceChat) {
		return IncomingMode::None;
	}
	auto result = IncomingMode::None;
	for (const auto &plugin : plugins) {
		const auto grant = grants.find(plugin.id);
		const auto parsed = manifest(plugin.id);
		if (plugin.enabled
			&& grant != grants.end()
			&& grant->second.granted.contains("messages.transform_incoming")
			&& parsed
			&& parsed->incoming.declared
			&& (!info.service || parsed->incoming.service)
			&& Matches(parsed->incoming.filter, info)
			&& grant->second.allows(account, chat)) {
			if (parsed->incoming.hold) {
				return IncomingMode::Hold;
			}
			result = IncomingMode::Swap;
		}
	}
	return result;
}

bool ManagerSnapshot::transformsOutgoing(
		const std::string &account,
		const OutgoingInfo &info) const {
	const auto chat = info.chat;
	if (hidden
		|| locked
		|| info.secret
		|| info.chatType == "self"
		|| chat == api::kServiceChat) {
		return false;
	}
	for (const auto &plugin : plugins) {
		const auto grant = grants.find(plugin.id);
		const auto parsed = manifest(plugin.id);
		if (plugin.enabled
			&& grant != grants.end()
			&& grant->second.granted.contains("messages.transform_outgoing")
			&& parsed
			&& parsed->outgoing.declared
			&& (info.files.empty() || parsed->outgoing.media)
			&& Matches(parsed->outgoing.filter, info)
			&& grant->second.allows(account, chat)) {
			return true;
		}
	}
	return false;
}

bool PluginManager::send(
		const std::string &id,
		const std::string &account,
		const cbor::Value &event) {
	if (!ValidAccount(account) || !mayRun() || !event.asMap()) {
		return false;
	}
	const auto found = _records.find(id);
	if (found == _records.end()) {
		return false;
	}
	auto &record = found->second;
	const auto grant = record.grants.find(kAllAccounts);
	const auto typeField = event.find("type");
	const auto type = typeField ? typeField->asText() : nullptr;
	if (!record.enabled || grant == record.grants.end() || !type) {
		return false;
	}
	const auto parsed = manifest(id);
	if (!parsed) {
		return false;
	}
	const auto has = [&](const char *name) {
		return grant->second.granted.contains(name);
	};
	const auto text = [&](const char *name) -> std::string {
		const auto field = event.find(name);
		return field && field->asText() ? *field->asText() : std::string();
	};
	if (*type == "menu.click") {
		const auto surface = text("surface");
		const auto declared = std::any_of(parsed->menus.begin(), parsed->menus.end(), [&](const auto &menu) {
			return menu.surface == surface && menu.id == text("id");
		});
		if (!has("ui.menu")
			|| !declared
			|| (surface == "composer" && !has("ui.composer_button"))) {
			return false;
		}
	} else if (*type == "badge.click") {
		if (!has("ui.badges")) {
			return false;
		}
	} else if (*type == "command") {
		const auto declared = std::any_of(parsed->commands.begin(), parsed->commands.end(), [&](const auto &command) {
			return command.name == text("name");
		});
		if (!has("ui.command") || !declared) {
			return false;
		}
	} else if (*type == "link.open") {
		const auto declared = std::any_of(parsed->links.begin(), parsed->links.end(), [&](const auto &link) {
			return link.path == text("path");
		});
		if (!has("ui.link") || !declared) {
			return false;
		}
	} else if (*type == "settings.change"
		|| *type == "settings.click"
		|| *type == "settings.long_click"
		|| *type == "settings.open") {
		if (!has("ui.settings_page") || !parsed->settingsPage) {
			return false;
		}
	} else if (*type == "toast.click" || *type == "toast.close") {
		const auto offered = [&] {
			const auto lock = std::scoped_lock(_toastMutex);
			const auto i = _toastActions.find(Key{ id, account });
			if (i == _toastActions.end()) {
				return false;
			}
			auto &list = i->second;
			const auto found = std::find(list.begin(), list.end(), text("id"));
			if (found == list.end()) {
				return false;
			} else if (*type == "toast.close") {
				list.erase(found);
			}
			return true;
		}();
		if (!has("ui.toast") || !offered) {
			return false;
		}
	} else if (*type == "dialog.click"
		|| *type == "dialog.change"
		|| *type == "dialog.long_click"
		|| *type == "dialog.close"
		|| *type == "window.click"
		|| *type == "window.change"
		|| *type == "window.long_click"
		|| *type == "window.close") {
		if (!has("ui.dialog")) {
			return false;
		}
	} else {
		return false;
	}
	pump();
	const auto trigger = (*type == "menu.click" || *type == "badge.click")
		? "menu"
		: (*type == "command")
		? "command"
		: (*type == "link.open")
		? "link"
		: (type->rfind("settings.", 0) == 0)
		? "settings"
		: (type->rfind("toast.", 0) == 0)
		? "toast"
		: nullptr;
	auto *instance = trigger
		? ensure(record, account, trigger)
		: running(id, account);
	if (!instance) {
		++record.stats.dropped;
		return false;
	}
	instance->broker->noteUserAction(*type, text("window"));
	const auto filtered = instance->broker->filterTargeted(event);
	const auto size = EncodedSize(filtered);
	{
		const auto lock = std::scoped_lock(instance->mutex);
		if (instance->closing || instance->finished) {
			return false;
		}
		while (!instance->queue.empty()
			&& (instance->queue.size() >= _config.maxQueuedEvents
				|| instance->queuedBytes + size > _config.maxQueuedBytes)) {
			instance->queuedBytes -= instance->queue.front().second;
			instance->queue.pop_front();
			++record.stats.dropped;
		}
		instance->queue.emplace_back(filtered, size);
		instance->queuedBytes += size;
	}
	instance->wake.notify_one();
	return true;
}

bool PluginManager::pythonAvailable() const {
	const auto &python = _config.python;
	auto error = std::error_code();
	return !python.wasm.empty()
		&& fs::exists(python.wasm, error)
		&& fs::exists(python.library, error)
		&& fs::exists(python.sdk, error);
}

std::string PluginManager::fillPython(
		LoadRequest &request,
		const std::atomic<bool> *cancel) {
	// Only Python requests carry arguments, a wasm module is already in place.
	if (request.args.empty()) {
		return {};
	}
	const auto &python = _config.python;
	const auto failed = [&] {
		return (cancel && cancel->load())
			? std::string("cancelled")
			: std::string("the Python runtime is not installed");
	};
	request.wasm = ReadFile(python.wasm);
	if (request.wasm.empty()
		|| (!python.expectedHash.empty()
			&& HashText(request.wasm) != python.expectedHash)) {
		request.wasm.clear();
		return failed();
	}
	const auto before = request.files.size();
	auto error = std::error_code();
	for (const auto &entry : fs::recursive_directory_iterator(python.library, error)) {
		if (cancel && cancel->load()) {
			return failed();
		} else if (entry.is_regular_file()) {
			request.files.emplace_back(
				"runtime/lib/" + fs::relative(entry.path(), python.library).generic_string(),
				ReadFile(entry.path()));
		}
	}
	for (const auto &entry : fs::recursive_directory_iterator(python.sdk, error)) {
		if (entry.is_regular_file() && entry.path().extension() == ".py") {
			request.files.emplace_back(
				"runtime/sdk/" + fs::relative(entry.path(), python.sdk).generic_string(),
				ReadFile(entry.path()));
		}
	}
	if ((cancel && cancel->load()) || request.files.size() == before) {
		return failed();
	}
	return {};
}

Result<LoadRequest, std::string> PluginManager::buildRequest(
		const Package &package) {
	const auto &manifest = package.manifest;
	auto request = LoadRequest();
	request.limits.memoryBytes = uint64_t(manifest.memoryMb) << 20;
	request.limits.callTimeoutMs = uint32_t(manifest.eventTimeoutMs);
	request.files = PluginFiles(package);
	if (manifest.kind == "wasm") {
		request.wasm = package.files.at(manifest.module);
		return request;
	}
	if (!pythonAvailable()) {
		return std::string("the Python runtime is not installed");
	}
	request.args = { "python", "-S", "-B", "/plugin/" + manifest.entry };
	request.env = {
		"PYTHONHOME=/runtime",
		"PYTHONPATH=/runtime/sdk:/plugin",
		"PYTHONDONTWRITEBYTECODE=1",
		"PYTHONNOUSERSITE=1",
		"PYTHONUTF8=1",
		"PYTHONUNBUFFERED=1",
		"PYTHONHASHSEED=0",
	};
	request.limits.memoryBytes = std::max<uint64_t>(request.limits.memoryBytes, uint64_t(128) << 20);
	return request;
}

Result<LoadRequest, std::string> PluginManager::loadRequest(
		const std::string &id,
		const StartPlan &plan) {
	const auto opened = openInstalled(id, plan.version, plan.archiveHash);
	if (!opened.ok()) {
		return "the plugin files are not usable: " + opened.error();
	}
	return buildRequest(opened.value());
}

Result<std::shared_ptr<PluginManager::Instance>, std::string> PluginManager::prepare(
		Record &record,
		const std::string &account) {
	const auto parsed = manifest(record.id);
	if (!parsed) {
		const auto opened = openInstalled(record.id, record.current, record.archiveHash);
		return "the plugin files are not usable: "
			+ (opened.ok() ? std::string("the manifest changed") : opened.error());
	}
	const auto &manifest = *parsed;
	if (!CheckCompatibility(manifest, _config.environment).empty()) {
		return std::string("the plugin is not compatible with this version");
	}
	const auto grant = record.grants.find(kAllAccounts);
	if (grant == record.grants.end()) {
		return std::string("no permissions were granted");
	}

	auto instance = std::make_shared<Instance>();
	instance->id = record.id;
	instance->account = account;
	instance->generation = _nextGeneration++;
	instance->storage = storeOf(record);
	instance->serial = record.serial;
	auto services = BrokerServices();
	services.storage = instance->storage.get();
	services.database = databaseOf(record);
	services.keepAlive = instance->storage;
	services.data = _config.services.dataFor
		? _config.services.dataFor(account)
		: _config.services.data;
	services.transport = _config.services.transport;
	services.clockMs = _config.services.clockMs;
	const auto ring = record.log;
	const auto maxLines = _config.logLines;
	services.log = [ring, maxLines](std::string_view line) {
		AppendLog(*ring, maxLines, line, false);
	};
	instance->appLog = [ring, maxLines](std::string_view line) {
		AppendLog(*ring, maxLines, line, true);
	};
	for (const auto &menu : manifest.menus) {
		instance->declared.menus.insert(menu.surface + "/" + menu.id);
	}
	for (const auto &command : manifest.commands) {
		instance->declared.commands.insert(command.name);
	}
	instance->declared.settingsPage = manifest.settingsPage;
	const auto settings = manifest.settingsPage
		? _config.services.settingsPage
		: nullptr;
	const auto openSettings = manifest.settingsPage
		? _config.services.openSettings
		: nullptr;
	const auto dialog = _config.services.dialog;
	const auto window = _config.services.window;
	const auto badges = _config.services.badges;
	const auto pluginId = record.id;
	services.ui = [settings, openSettings, dialog, window, badges, pluginId, account](std::string_view kind, const cbor::Value &payload) {
		if (kind == "settings" && settings) {
			settings(pluginId, account, payload);
			return true;
		} else if (kind == "open_settings" && openSettings) {
			openSettings(pluginId, account);
			return true;
		} else if (kind == "badges" && badges) {
			const auto user = payload.find("user");
			const auto items = payload.find("items");
			if (!user || !user->asInt() || !items) {
				return false;
			}
			badges(pluginId, account, *user->asInt(), items);
			return true;
		} else if (kind == "badges.clear" && badges) {
			badges(pluginId, account, 0, nullptr);
			return true;
		} else if (kind == "dialog" && dialog) {
			dialog(pluginId, account, &payload);
			return true;
		} else if (kind == "dialog.close" && dialog) {
			dialog(pluginId, account, nullptr);
			return true;
		} else if (kind == "window" && window) {
			const auto id = payload.find("id");
			const auto mode = payload.find("mode");
			const auto page = payload.find("page");
			if (!id || !id->asText() || !mode || !mode->asText() || !page) {
				return false;
			}
			window(pluginId, account, *id->asText(), *mode->asText(), page);
			return true;
		} else if (kind == "window.close" && window) {
			const auto id = payload.find("id");
			if (!id || !id->asText()) {
				return false;
			}
			window(pluginId, account, *id->asText(), std::string(), nullptr);
			return true;
		}
		return false;
	};
	if (const auto sink = _config.services.actionSink) {
		services.action = [sink, pluginId, account](
				std::string_view op,
				std::string_view details,
				std::string_view outcome) {
			sink(pluginId, account, op, details, outcome);
		};
	}
	const auto raw = instance.get();
	services.unload = [raw] {
		raw->unload.store(true);
	};
	services.sendToPlugin = [this, pluginId, account](const std::string &to, cbor::Value data) {
		return route(pluginId, account, to, std::move(data));
	};
	services.pluginPeers = [this, pluginId, account] {
		return peers(pluginId, account);
	};
	const auto key = Key{ pluginId, account };
	services.toastOffered = [this, key = Key{ pluginId, account }](const std::string &id) {
		const auto lock = std::scoped_lock(_toastMutex);
		auto &offered = _toastActions[key];
		if (std::find(offered.begin(), offered.end(), id) == offered.end()) {
			offered.push_back(id);
			while (offered.size() > 16) {
				offered.pop_front();
			}
		}
	};
	services.translateReply = [this, pluginId, account](
			int64_t ticket,
			std::vector<std::string> items,
			std::vector<std::vector<TextEntity>> entities,
			std::string error) {
		return acceptTranslation(
			pluginId,
			account,
			ticket,
			std::move(items),
			std::move(entities),
			std::move(error));
	};
	services.aiReply = [this, pluginId, account](
			int64_t ticket,
			std::string text,
			std::vector<TextEntity> entities,
			std::string error) {
		return acceptAi(pluginId, account, ticket, std::move(text), std::move(entities), std::move(error));
	};
	services.transcribeReply = [this, pluginId, account](
			int64_t ticket,
			std::string text,
			std::string error) {
		return acceptTranscribe(pluginId, account, ticket, std::move(text), std::move(error));
	};
	services.setTimer = [this, key](const std::string &id, int64_t delayMs, bool repeat) {
		return setTimer(key, id, delayMs, repeat);
	};
	services.clearTimer = [this, key](const std::string &id) {
		const auto lock = std::scoped_lock(_timersMutex);
		const auto i = _timers.find(key);
		return (i != _timers.end()) && i->second.erase(id) > 0;
	};
	services.timers = [this, key] {
		const auto lock = std::scoped_lock(_timersMutex);
		auto result = std::vector<std::string>();
		if (const auto i = _timers.find(key); i != _timers.end()) {
			for (const auto &[id, timer] : i->second) {
				result.push_back(id);
			}
		}
		return result;
	};
	services.post = [this](std::function<void()> work) {
		_pool->post(std::move(work));
	};
	services.after = [this](int64_t delayMs, std::function<void()> work) {
		_pool->postAfter(delayMs, std::move(work));
	};
	services.complete = [weak = std::weak_ptr<Instance>(instance)](
			int64_t ticket,
			cbor::Value result) {
		const auto strong = weak.lock();
		if (!strong) {
			return;
		}
		if (EncodedSize(result) + kResultOverhead > RuntimeLimits().maxMessageBytes) {
			result = api::Fail(api::error::kLimit, "the answer is too large");
		}
		auto event = cbor::Map{
			{ "type", Text("call.result") },
			{ "ticket", cbor::Value::FromInt(ticket) },
		};
		for (const auto &entry : result.asMap() ? *result.asMap() : cbor::Map()) {
			event.push_back(entry);
		}
		{
			const auto lock = std::scoped_lock(strong->mutex);
			if (strong->closing || strong->finished) {
				return;
			}
			strong->results.push_back(cbor::Value::FromMap(std::move(event)));
		}
		strong->wake.notify_one();
	};
	services.emit = [weak = std::weak_ptr<Instance>(instance)](cbor::Value event) {
		const auto strong = weak.lock();
		if (!strong) {
			return;
		}
		{
			const auto lock = std::scoped_lock(strong->mutex);
			if (strong->closing || strong->finished
				|| strong->results.size() >= kMaxEmittedEvents) {
				return;
			}
			strong->results.push_back(std::move(event));
		}
		strong->wake.notify_one();
	};
	auto grants = MakeGrants(manifest, grant->second.decisionFor(account));
	if (!grants.folder.empty()
		&& FolderOverlaps(grants.folder, _config.privateFolders)) {
		grants.folder.clear();
		grants.permissions.erase("fs.folder");
	}
	grants.account = account;
	instance->broker = std::make_shared<Broker>(std::move(grants), std::move(services));

	instance->plan.version = record.current;
	instance->plan.archiveHash = record.archiveHash;
	instance->plan.host = _config.host;
	if (manifest.kind == "python") {
		instance->plan.host.addressSpaceMb = std::max(
			instance->plan.host.addressSpaceMb,
			2048);
	}
	instance->plan.cache = _config.cache;
	instance->plan.init = cbor::Value::FromMap({
		{ "account", Text(account) },
		{ "plugin", Text(record.id) },
		{ "version", Text(record.current) },
		{ "api", cbor::Value::FromInt(api::kVersion) },
	});
	return instance;
}

void PluginManager::run(Instance &instance) {
	struct Release {
		Broker *broker = nullptr;
		~Release() {
			broker->releaseSockets();
		}
	} release{ instance.broker.get() };
	const auto unloaded = [&] {
		if (!instance.unload.load()) {
			return false;
		}
		post({
			instance.id,
			instance.account,
			instance.generation,
			Completion::Kind::Unloaded,
			{},
		});
		const auto lock = std::scoped_lock(instance.mutex);
		instance.finished = true;
		return true;
	};
	const auto fail = [&](std::string detail) {
		post({
			instance.id,
			instance.account,
			instance.generation,
			Completion::Kind::Failed,
			std::move(detail),
		});
		const auto lock = std::scoped_lock(instance.mutex);
		instance.finished = true;
	};
	{
		auto request = loadRequest(instance.id, instance.plan);
		if (!request.ok()) {
			fail(request.error());
			return;
		}
		instance.plan.request = std::move(request.value());
	}
	{
		auto lock = std::unique_lock(_slotMutex);
		_slotWake.wait(lock, [&] {
			return _freeSlots > 0 || instance.cancel.load();
		});
		if (instance.cancel.load()) {
			lock.unlock();
			fail("cancelled");
			return;
		}
		--_freeSlots;
	}
	const auto releaseSlot = [&] {
		{
			const auto lock = std::scoped_lock(_slotMutex);
			++_freeSlots;
		}
		_slotWake.notify_one();
	};

	auto problem = std::string();
	auto started = HostClient::Start(instance.plan.host);
	if (!started.ok()) {
		problem = "the host did not start: " + started.error().detail;
	} else {
		instance.client = std::move(started.value());
		instance.live.store(instance.client.get());
		instance.pid.store(instance.client->pid());
		if (instance.cancel.load()) {
			problem = "cancelled";
		} else if (auto filled = fillPython(instance.plan.request, &instance.cancel);
				!filled.empty()) {
			problem = std::move(filled);
		} else {
			const auto loaded = LoadWithCache(
				*instance.client,
				instance.plan.host,
				std::move(instance.plan.request),
				instance.plan.cache,
				&instance.cancel);
			if (!loaded.ok()) {
				problem = "the module did not load: " + loaded.error().detail;
			} else {
				const auto serial = std::scoped_lock(*instance.serial);
				const auto init = instance.client->init(
					instance.plan.init,
					*instance.broker);
				if (!init.ok()) {
					problem = "the plugin failed to start: " + init.error().detail;
				} else if (init.value() != 0 && instance.appLog) {
					instance.appLog("failure: the start handler returned "
						+ std::to_string(init.value()));
				}
			}
		}
	}
	releaseSlot();
	instance.plan.request = LoadRequest();
#ifdef __GLIBC__
	// The request buffers are gone by now, give their heap back.
	malloc_trim(0);
#endif // __GLIBC__
	if (!problem.empty()) {
		fail(std::move(problem));
		return;
	}
	instance.storage->flush();
	post({
		instance.id,
		instance.account,
		instance.generation,
		Completion::Kind::Started,
		{},
	});
	{
		const auto lock = std::scoped_lock(instance.mutex);
		instance.ready = true;
	}
	if (unloaded()) {
		return;
	}

	while (true) {
		auto event = cbor::Value();
		auto outgoing = std::shared_ptr<Outgoing>();
		{
			auto lock = std::unique_lock(instance.mutex);
			const auto ready = [&] {
				return instance.closing
					|| !instance.queue.empty()
					|| !instance.outgoing.empty()
					|| !instance.results.empty();
			};
			while (!instance.wake.wait_for(lock, kIdleWatchEach, ready)) {
				lock.unlock();
				auto overuse = instance.client->watchIdle();
				if (!overuse.empty()) {
					fail(std::move(overuse));
					return;
				}
				lock.lock();
			}
			if (instance.closing) {
				return;
			}
			if (!instance.outgoing.empty()) {
				outgoing = std::move(instance.outgoing.front());
				instance.outgoing.pop_front();
				event = outgoing->event;
			} else if (!instance.results.empty()) {
				event = std::move(instance.results.front());
				instance.results.pop_front();
			} else {
				event = std::move(instance.queue.front().first);
				instance.queuedBytes -= instance.queue.front().second;
				instance.queue.pop_front();
			}
			instance.busy = true;
		}
		auto serial = std::unique_lock(*instance.serial);
		if (outgoing) {
			if (outgoing->kind == HookKind::Incoming) {
				instance.broker->beginIncoming(outgoing->service);
			} else {
				instance.broker->beginOutgoing(
					outgoing->media,
					outgoing->chat,
					outgoing->memoryBytes,
					outgoing->send);
			}
		}
		const auto result = instance.client->deliver(event, *instance.broker);
		serial.unlock();
		if (outgoing) {
			auto edit = instance.broker->finishOutgoing();
			const auto lock = std::scoped_lock(outgoing->mutex);
			outgoing->ok = result.ok() && result.value() == 0;
			outgoing->edit = std::move(edit);
			outgoing->finished = true;
			outgoing->done.notify_all();
		}
		if (outgoing) {
			post({
				instance.id,
				instance.account,
				instance.generation,
				Completion::Kind::Outgoing,
				{},
			});
		}
		instance.storage->flushIfDue(
			std::chrono::milliseconds(_config.storageFlushMs));
		if (result.ok()) {
			post({
				instance.id,
				instance.account,
				instance.generation,
				Completion::Kind::Delivered,
				{},
			});
			{
				const auto lock = std::scoped_lock(instance.mutex);
				instance.busy = false;
			}
			if (unloaded()) {
				return;
			}
			continue;
		}
		fail(result.error().detail.empty()
			? std::string("the plugin stopped answering")
			: result.error().detail);
		return;
	}
}

SharedStorage::SharedStorage(fs::path file)
: _storage(std::make_unique<FileStorage>(std::move(file))) {
}

std::optional<cbor::Bytes> SharedStorage::get(const std::string &key) {
	const auto lock = std::scoped_lock(_mutex);
	return _storage ? _storage->get(key) : std::nullopt;
}

void SharedStorage::set(const std::string &key, cbor::Bytes value) {
	const auto lock = std::scoped_lock(_mutex);
	if (_storage) {
		_storage->set(key, std::move(value));
	}
}

Storage::SetResult SharedStorage::trySet(
		const std::string &key,
		cbor::Bytes value,
		uint64_t quotaBytes,
		size_t maxKeys) {
	const auto lock = std::scoped_lock(_mutex);
	return _storage
		? _storage->trySet(key, std::move(value), quotaBytes, maxKeys)
		: SetResult::OverQuota;
}

bool SharedStorage::remove(const std::string &key) {
	const auto lock = std::scoped_lock(_mutex);
	return _storage && _storage->remove(key);
}

std::vector<std::string> SharedStorage::keys(const std::string &prefix, size_t limit) {
	const auto lock = std::scoped_lock(_mutex);
	return _storage ? _storage->keys(prefix, limit) : std::vector<std::string>();
}

uint64_t SharedStorage::usedBytes() {
	const auto lock = std::scoped_lock(_mutex);
	return _storage ? _storage->usedBytes() : 0;
}

size_t SharedStorage::count() {
	const auto lock = std::scoped_lock(_mutex);
	return _storage ? _storage->count() : 0;
}

bool SharedStorage::flush() {
	const auto lock = std::scoped_lock(_mutex);
	_flushed = std::chrono::steady_clock::now();
	return !_storage || _storage->flush();
}

bool SharedStorage::healthy() {
	const auto lock = std::scoped_lock(_mutex);
	return !_storage || _storage->healthy();
}

bool SharedStorage::recovered() {
	const auto lock = std::scoped_lock(_mutex);
	return _storage && _storage->recovered();
}

void SharedStorage::flushIfDue(std::chrono::milliseconds interval) {
	auto lock = std::unique_lock(_mutex, std::try_to_lock);
	if (!lock.owns_lock() || !_storage || !_storage->dirty()) {
		return;
	}
	const auto now = std::chrono::steady_clock::now();
	if (now - _flushed >= interval) {
		_flushed = now;
		_storage->flush();
	}
}

void SharedStorage::discard() {
	const auto lock = std::scoped_lock(_mutex);
	_storage = nullptr;
}

std::shared_ptr<SharedStorage> PluginManager::storeOf(Record &record) {
	if (record.store) {
		return record.store;
	}
	const auto data = _config.root / record.id / "data";
	const auto file = data / "store.cbor";
	auto error = std::error_code();
	if (!fs::exists(file, error)) {
		auto newest = fs::path();
		auto newestTime = fs::file_time_type::min();
		for (const auto &entry : fs::directory_iterator(data, error)) {
			const auto old = entry.path() / "store.cbor";
			if (entry.is_directory(error) && fs::exists(old, error)) {
				const auto time = fs::last_write_time(old, error);
				if (!error && (newest.empty() || time > newestTime)) {
					newest = old;
					newestTime = time;
				}
			}
		}
		if (!newest.empty()) {
			fs::copy_file(newest, file, error);
		}
	}
	record.store = std::make_shared<SharedStorage>(file);
	if (record.store->recovered()) {
		AppendLog(*record.log, _config.logLines, "failure: the storage file was damaged, restored the previous copy, the latest changes may be lost", true);
	} else if (!record.store->healthy()) {
		AppendLog(*record.log, _config.logLines, "failure: the storage file was damaged and there was no copy, started with empty storage", true);
	}
	return record.store;
}

std::shared_ptr<Database> PluginManager::databaseOf(Record &record) {
	if (!record.database) {
		record.database = std::make_shared<SqliteDatabase>(
			_config.root / record.id / "data" / "store.sqlite");
	}
	return record.database;
}

bool PluginManager::wantsEvents(const char *event) const {
	if (!mayRun()) {
		return false;
	}
	for (const auto &[id, record] : _records) {
		if (!record.enabled || record.grants.empty()) {
			continue;
		}
		const auto parsed = manifest(id);
		if (!parsed || parsed->events.empty()) {
			continue;
		}
		if (event) {
			const auto permission = EventPermission(event);
			const auto listed = std::find(
				parsed->events.begin(),
				parsed->events.end(),
				event) != parsed->events.end();
			const auto granted = permission
				&& std::any_of(record.grants.begin(), record.grants.end(), [&](const auto &entry) {
					return entry.second.granted.contains(permission);
				});
			if (!listed || !granted) {
				continue;
			}
		}
		const auto active = std::any_of(_instances.begin(), _instances.end(), [&](const auto &entry) {
			return entry.first.first == id;
		});
		if (active || parsed->activation.contains("event")) {
			return true;
		}
	}
	return false;
}

bool PluginManager::activatedBy(const Record &record, const char *trigger) const {
	const auto parsed = manifest(record.id);
	if (!parsed) {
		return false;
	} else if (std::string_view(trigger) == "startup") {
		const auto transforms = parsed->outgoing.declared
			&& std::any_of(record.grants.begin(), record.grants.end(), [](const auto &entry) {
				return entry.second.granted.contains("messages.transform_outgoing");
			});
		const auto background = parsed->background
			&& std::any_of(record.grants.begin(), record.grants.end(), [](const auto &entry) {
				return entry.second.granted.contains("background");
			});
		const auto transformsIncoming = parsed->incoming.declared
			&& std::any_of(record.grants.begin(), record.grants.end(), [](const auto &entry) {
				return entry.second.granted.contains("messages.transform_incoming");
			});
		return parsed->activation.contains("startup")
			|| background
			|| transforms
			|| transformsIncoming;
	}
	return parsed->activation.contains(trigger);
}

PluginManager::Instance *PluginManager::running(
		const std::string &id,
		const std::string &account) {
	const auto i = _instances.find({ id, account });
	return (i == _instances.end()) ? nullptr : i->second.get();
}

PluginManager::Instance *PluginManager::ensure(
		Record &record,
		const std::string &account,
		const char *trigger) {
	const auto key = Key{ record.id, account };
	if (const auto i = _instances.find(key); i != _instances.end()) {
		return i->second.get();
	}
	if (trigger && !activatedBy(record, trigger)) {
		return nullptr;
	} else if (!mayRun() || !record.enabled || !record.grants.contains(kAllAccounts)) {
		return nullptr;
	} else if (const auto gate = _notBefore.find(key);
		gate != _notBefore.end() && now() < gate->second) {
		return nullptr;
	}
	auto prepared = prepare(record, account);
	if (!prepared.ok()) {
		noteFailure(record, account, prepared.error());
		return nullptr;
	}
	const auto instance = prepared.value().get();
	_instances.emplace(key, std::move(prepared.value()));
	instance->thread = std::thread([this, instance] {
		run(*instance);
	});
	return instance;
}

void PluginManager::noteFailure(
		Record &record,
		const std::string &account,
		const std::string &why) {
	addLog(record, "failure: " + why);
	record.lastFailure = why;
	++record.stats.failures;
	const auto time = now();
	record.failures.push_back(time);
	while (!record.failures.empty()
		&& record.failures.front() < time - _config.failureWindowMs) {
		record.failures.pop_front();
	}
	const auto key = Key{ record.id, account };
	const auto streak = std::min(++_streak[key], 6);
	_notBefore[key] = time + (int64_t(1000) << (streak - 1));

	if (record.pendingUpdate && !record.previous.empty()) {
		stopPlugin(record.id);
		auto error = std::error_code();
		fs::remove_all(versionDirectory(record.id, record.current), error);
		record.current = record.previous;
		record.archiveHash = record.previousArchiveHash;
		record.previous.clear();
		record.previousArchiveHash.clear();
		record.pendingUpdate = false;
		record.failures.clear();
		_streak.erase(key);
		_notBefore.erase(key);
		addLog(record, "rolled back to " + record.current);
	} else if (int(record.failures.size()) >= _config.maxFailures) {
		record.enabled = false;
		record.disabledReason = "stopped after repeated failures: " + why;
		stopPlugin(record.id);
	}
	saveState();
}

void PluginManager::commitUpdate(Record &record) {
	if (!record.pendingUpdate) {
		return;
	}
	record.pendingUpdate = false;
	if (!record.previous.empty()) {
		auto error = std::error_code();
		fs::remove_all(versionDirectory(record.id, record.previous), error);
	}
	record.previous.clear();
	record.previousArchiveHash.clear();
	saveState();
}

int PluginManager::pump() {
	deliverMail();
	fireTimers();
	for (const auto &[id, record] : _records) {
		if (record.store) {
			record.store->flushIfDue(
				std::chrono::milliseconds(_config.storageFlushMs));
		}
	}
	auto batch = std::deque<Completion>();
	{
		const auto lock = std::scoped_lock(_outboxMutex);
		batch.swap(_outbox);
	}
	auto handled = 0;
	for (auto &completion : batch) {
		if (completion.kind == Completion::Kind::Outgoing) {
			continue;
		}
		const auto key = Key{ completion.id, completion.account };
		const auto found = _instances.find(key);
		const auto record = _records.find(completion.id);
		if (found == _instances.end()
			|| found->second->generation != completion.generation
			|| record == _records.end()) {
			continue;
		}
		++handled;
		auto &instance = *found->second;
		switch (completion.kind) {
		case Completion::Kind::Started:
			addLog(record->second, "started for " + completion.account);
			break;
		case Completion::Kind::Delivered:
			++record->second.stats.events;
			++_deliveredTotal;
			_streak.erase(key);
			record->second.lastFailure.clear();
			if (!instance.committed) {
				instance.committed = true;
				commitUpdate(record->second);
			}
			break;
		case Completion::Kind::Failed:
			++_failedTotal;
			stop(key);
			noteFailure(record->second, completion.account, completion.detail);
			break;
		case Completion::Kind::Unloaded:
			++record->second.stats.unloads;
			_streak.erase(key);
			addLog(record->second, "unloaded itself for " + completion.account);
			stop(key);
			break;
		case Completion::Kind::Outgoing:
			break;
		}
	}
	advanceOutgoing();
	expireTranslations();
	expireAi();
	expireTranscribes();
	return handled;
}

bool PluginManager::drain(int timeoutMs) {
	const auto deadline = std::chrono::steady_clock::now()
		+ std::chrono::milliseconds(timeoutMs);
	while (true) {
		pump();
		auto idle = true;
		for (const auto &item : _instances) {
			auto &instance = *item.second;
			const auto lock = std::scoped_lock(instance.mutex);
			idle = idle && (instance.finished
				|| (instance.ready
					&& instance.queue.empty()
					&& instance.results.empty()
					&& !instance.busy
					&& !instance.broker->pending()));
		}
		{
			const auto lock = std::scoped_lock(_outboxMutex);
			idle = idle && _outbox.empty();
		}
		{
			const auto lock = std::scoped_lock(_mailMutex);
			idle = idle && _mail.empty();
		}
		idle = idle && _chains.empty();
		if (idle) {
			return true;
		} else if (std::chrono::steady_clock::now() >= deadline) {
			return false;
		}
		auto lock = std::unique_lock(_outboxMutex);
		_outboxWake.wait_for(lock, std::chrono::milliseconds(20), [&] {
			return !_outbox.empty();
		});
	}
}

void PluginManager::waitForWork(int timeoutMs, const std::function<bool()> &ready) {
	auto lock = std::unique_lock(_outboxMutex);
	_outboxWake.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] {
		if (!_outbox.empty() || ready()) {
			return true;
		}
		const auto mail = std::scoped_lock(_mailMutex);
		return !_mail.empty();
	});
}

void PluginManager::wake() {
	{
		const auto lock = std::scoped_lock(_outboxMutex);
	}
	_outboxWake.notify_all();
}

DispatchReport PluginManager::dispatch(
		const std::string &account,
		const cbor::Value &event) {
	auto report = DispatchReport();
	if (!ValidAccount(account) || !mayRun()) {
		return report;
	}
	pump();
	auto ids = std::vector<std::string>();
	for (const auto &item : _records) {
		ids.push_back(item.first);
	}
	for (const auto &id : ids) {
		const auto found = _records.find(id);
		if (found == _records.end()) {
			continue;
		}
		auto &record = found->second;
		if (!record.enabled || !record.grants.contains(kAllAccounts)) {
			continue;
		}
		const auto parsed = manifest(id);
		const auto typeField = event.find("type");
		const auto type = typeField ? typeField->asText() : nullptr;
		if (!parsed || !type
			|| std::find(parsed->events.begin(), parsed->events.end(), *type)
				== parsed->events.end()) {
			++report.skipped;
			continue;
		}
		const auto grant = record.grants.find(kAllAccounts);
		if (!FilterEvent(MakeGrants(*parsed, grant->second.decisionFor(account)), event)) {
			++report.skipped;
			continue;
		}
		const auto narrowed = parsed->eventFilters.find(*type);
		if (narrowed != parsed->eventFilters.end()
			&& !MatchesEvent(narrowed->second, event)) {
			++report.skipped;
			continue;
		}
		const auto before = _instances.size();
		auto *instance = ensure(record, account, "event");
		if (!instance) {
			if (activatedBy(record, "event")) {
				++record.stats.dropped;
			}
			++report.skipped;
			continue;
		}
		report.started += int(_instances.size() > before);
		const auto filtered = instance->broker->filterEvent(event);
		if (!filtered) {
			++report.skipped;
			continue;
		}
		const auto size = EncodedSize(*filtered);
		{
			const auto lock = std::scoped_lock(instance->mutex);
			if (instance->closing || instance->finished) {
				++report.skipped;
				continue;
			}
			while (!instance->queue.empty()
				&& (instance->queue.size() >= _config.maxQueuedEvents
					|| instance->queuedBytes + size > _config.maxQueuedBytes)) {
				instance->queuedBytes -= instance->queue.front().second;
				instance->queue.pop_front();
				++record.stats.dropped;
				++report.dropped;
			}
			instance->queue.emplace_back(*filtered, size);
			instance->queuedBytes += size;
		}
		instance->wake.notify_one();
		++report.queued;
	}
	return report;
}

DispatchReport PluginManager::dispatchAndWait(
		const std::string &account,
		const cbor::Value &event,
		int timeoutMs) {
	const auto delivered = _deliveredTotal;
	const auto failed = _failedTotal;
	auto report = dispatch(account, event);
	drain(timeoutMs);
	report.delivered = int(_deliveredTotal - delivered);
	report.failed = int(_failedTotal - failed);
	return report;
}

DispatchReport PluginManager::startEnabled(const std::string &account) {
	auto report = DispatchReport();
	if (!ValidAccount(account)) {
		return report;
	}
	_accounts.insert(account);
	if (!mayRun()) {
		return report;
	}
	auto ids = std::vector<std::string>();
	for (const auto &item : _records) {
		ids.push_back(item.first);
	}
	for (const auto &id : ids) {
		const auto found = _records.find(id);
		if (found == _records.end()) {
			continue;
		}
		const auto before = _instances.size();
		if (ensure(found->second, account, "startup")) {
			report.started += int(_instances.size() > before);
		}
	}
	return report;
}

OutgoingResult PluginManager::transformOutgoing(
		const std::string &account,
		int64_t chat,
		bool secret,
		const std::string &text,
		int timeoutMs) {
	auto result = std::optional<OutgoingResult>();
	transformOutgoingAsync(account, chat, secret, text, timeoutMs, [&](OutgoingResult value) {
		result = std::move(value);
	});
	while (!result) {
		pump();
		if (result) {
			break;
		}
		auto lock = std::unique_lock(_outboxMutex);
		_outboxWake.wait_for(lock, std::chrono::milliseconds(20), [&] {
			return !_outbox.empty();
		});
	}
	return std::move(*result);
}

std::vector<std::string> PluginManager::hookOrder(bool incoming) {
	auto order = std::vector<std::pair<int, std::string>>();
	for (const auto &item : _records) {
		const auto parsed = manifest(item.first);
		const auto priority = !parsed
			? 0
			: incoming
			? parsed->incoming.priority
			: parsed->outgoing.priority;
		order.emplace_back(priority, item.first);
	}
	std::stable_sort(order.begin(), order.end(), [](const auto &a, const auto &b) {
		return a.first > b.first;
	});
	auto result = std::vector<std::string>();
	for (const auto &item : order) {
		result.push_back(item.second);
	}
	return result;
}

void PluginManager::transformOutgoingAsync(
		const std::string &account,
		int64_t chat,
		bool secret,
		const std::string &text,
		int timeoutMs,
		std::function<void(OutgoingResult)> done) {
	auto info = OutgoingInfo();
	info.chat = chat;
	info.secret = secret;
	info.text = text;
	transformOutgoingAsync(account, std::move(info), timeoutMs, std::move(done));
}

void PluginManager::transformOutgoingAsync(
		const std::string &account,
		OutgoingInfo info,
		int timeoutMs,
		std::function<void(OutgoingResult)> done) {
	auto chain = std::make_shared<OutgoingChain>();
	chain->account = account;
	chain->timeoutMs = timeoutMs;
	chain->result.text = info.text;
	const auto allowed = !info.secret
		&& info.chatType != "self"
		&& info.chat != api::kServiceChat;
	chain->info = std::move(info);
	chain->done = std::move(done);
	if (ValidAccount(account) && mayRun() && allowed) {
		chain->plugins = hookOrder(false);
	}
	_chains.push_back(std::move(chain));
	advanceOutgoing();
}

void PluginManager::transformIncomingAsync(
		const std::string &account,
		IncomingInfo info,
		int timeoutMs,
		std::function<void(IncomingResult)> done) {
	auto chain = std::make_shared<OutgoingChain>();
	chain->kind = HookKind::Incoming;
	chain->account = account;
	chain->timeoutMs = timeoutMs;
	const auto allowed = !info.secret
		&& info.chatType != "self"
		&& info.chat != api::kServiceChat;
	chain->incoming = std::move(info);
	chain->incomingDone = std::move(done);
	if (ValidAccount(account) && mayRun() && allowed) {
		chain->plugins = hookOrder(true);
	}
	_chains.push_back(std::move(chain));
	advanceOutgoing();
}

bool PluginManager::advanceIncoming(
		OutgoingChain &chain,
		std::chrono::steady_clock::time_point now) {
	auto &result = chain.incomingResult;
	const auto refuse = [&](const std::string &plugin, std::string reason) {
		result.hidden = true;
		result.plugin = plugin;
		result.reason = std::move(reason);
		return true;
	};
	while (true) {
		if (const auto pending = chain.current) {
			auto finished = false;
			auto ok = false;
			auto edit = OutgoingEdit();
			{
				const auto lock = std::scoped_lock(pending->mutex);
				finished = pending->finished;
				ok = pending->ok;
				edit = pending->edit;
			}
			if (!finished && now < chain.deadline) {
				return false;
			}
			chain.current = nullptr;
			if (finished && ok) {
				auto &info = chain.incoming;
				if (edit.silence) {
					result.silenced = true;
				}
				if (edit.drop) {
					result.hidden = true;
					result.plugin = chain.plugins[chain.next - 1];
					result.reason = std::move(edit.dropReason);
					return true;
				}
				if (edit.text) {
					if (*edit.text != info.text) {
						result.entities = info.entities = std::vector<TextEntity>();
					}
					result.text = *edit.text;
					info.text = *edit.text;
				}
				if (edit.entities) {
					result.entities = info.entities = *edit.entities;
				}
			} else if (chain.blocking) {
				return refuse(
					chain.plugins[chain.next - 1],
					finished ? "the plugin failed" : "the plugin did not answer in time");
			}
			continue;
		}
		if (chain.next >= chain.plugins.size() || !mayRun()) {
			return true;
		}
		const auto &id = chain.plugins[chain.next++];
		const auto found = _records.find(id);
		if (found == _records.end()) {
			continue;
		}
		auto &record = found->second;
		const auto grant = record.grants.find(kAllAccounts);
		const auto parsed = manifest(record.id);
		if (!record.enabled
			|| grant == record.grants.end()
			|| !grant->second.granted.contains("messages.transform_incoming")
			|| !parsed
			|| !parsed->incoming.declared
			|| (chain.incoming.service && !parsed->incoming.service)
			|| !Matches(parsed->incoming.filter, chain.incoming)
			|| !grant->second.allows(chain.account, chain.incoming.chat)) {
			continue;
		}
		const auto blocking = parsed->incoming.block;
		auto *instance = ensure(record, chain.account, nullptr);
		auto ready = false;
		auto busy = false;
		if (instance) {
			const auto lock = std::scoped_lock(instance->mutex);
			ready = instance->ready && !instance->closing && !instance->finished;
			busy = (instance->outgoing.size() >= _config.maxPendingHooks);
		}
		if (!ready || busy) {
			if (blocking && !ready) {
				return refuse(record.id, "the plugin is not ready yet");
			}
			continue;
		}
		auto pending = std::make_shared<Outgoing>();
		pending->kind = HookKind::Incoming;
		pending->service = chain.incoming.service;
		const auto &info = chain.incoming;
		auto event = info.message;
		event.push_back({ "type", Text("message.incoming") });
		event.push_back({ "chat_type", Text(info.chatType) });
		event.push_back({ "edited", cbor::Value::FromBool(info.edited) });
		if (info.service) {
			event.push_back({ "service", cbor::Value::FromBool(true) });
		}
		std::erase_if(event, [](const auto &entry) {
			return entry.key == "text" || entry.key == "entities";
		});
		event.push_back({ "text", Text(info.text) });
		event.push_back({ "entities", TextEntitiesValue(info.entities) });
		pending->event = cbor::Value::FromMap(std::move(event));
		{
			const auto lock = std::scoped_lock(instance->mutex);
			instance->outgoing.push_back(pending);
		}
		instance->wake.notify_one();
		chain.current = std::move(pending);
		chain.blocking = blocking;
		chain.deadline = now + std::chrono::milliseconds(chain.timeoutMs);
		return false;
	}
}

bool PluginManager::advance(
		OutgoingChain &chain,
		std::chrono::steady_clock::time_point now) {
	const auto refuse = [&](const std::string &plugin, std::string reason) {
		chain.result.blocked = true;
		chain.result.plugin = plugin;
		chain.result.reason = std::move(reason);
		return true;
	};
	while (true) {
		if (const auto pending = chain.current) {
			auto finished = false;
			auto ok = false;
			auto edit = OutgoingEdit();
			{
				const auto lock = std::scoped_lock(pending->mutex);
				finished = pending->finished;
				ok = pending->ok;
				edit = pending->edit;
			}
			if (!finished && now < chain.deadline) {
				return false;
			}
			chain.current = nullptr;
			if (finished && ok) {
				auto &result = chain.result;
				auto &info = chain.info;
				if (edit.drop) {
					result.dropped = true;
					result.plugin = chain.plugins[chain.next - 1];
					result.reason = std::move(edit.dropReason);
					return true;
				}
				if (edit.text) {
					if (*edit.text != info.text) {
						result.entities = info.entities = std::vector<TextEntity>();
					}
					result.text = *edit.text;
					info.text = *edit.text;
				}
				if (edit.entities) {
					result.entities = info.entities = *edit.entities;
				}
				if (edit.silent) {
					result.silent = info.silent = *edit.silent;
				}
				if (edit.schedule) {
					result.schedule = info.scheduled = *edit.schedule;
				}
				if (edit.replyTo) {
					result.replyTo = info.replyTo = *edit.replyTo;
				}
				if (edit.topic) {
					result.topic = info.topic = *edit.topic;
				}
				const auto changed = edit.text || edit.entities || edit.silent
					|| edit.schedule || edit.replyTo || edit.topic;
				const auto parsed = changed
					? manifest(chain.plugins[chain.next - 1])
					: nullptr;
				if (parsed && parsed->outgoing.final) {
					chain.finalized = true;
				}
			} else if (chain.blocking) {
				return refuse(
					chain.plugins[chain.next - 1],
					finished ? "the plugin failed" : "the plugin did not answer in time");
			}
			continue;
		}
		if (chain.next >= chain.plugins.size() || !mayRun()) {
			return true;
		}
		const auto &id = chain.plugins[chain.next++];
		const auto found = _records.find(id);
		if (found == _records.end()) {
			continue;
		}
		auto &record = found->second;
		const auto grant = record.grants.find(kAllAccounts);
		const auto parsed = manifest(record.id);
		if (!record.enabled
			|| grant == record.grants.end()
			|| !grant->second.granted.contains("messages.transform_outgoing")
			|| !parsed
			|| !parsed->outgoing.declared
			|| (!chain.info.files.empty() && !parsed->outgoing.media)
			|| !Matches(parsed->outgoing.filter, chain.info)
			|| !grant->second.allows(chain.account, chain.info.chat)
			|| (chain.finalized && !parsed->outgoing.block)) {
			continue;
		}
		const auto blocking = parsed->outgoing.block;
		auto *instance = ensure(record, chain.account, nullptr);
		auto ready = false;
		if (instance) {
			const auto lock = std::scoped_lock(instance->mutex);
			ready = instance->ready && !instance->closing && !instance->finished;
		}
		if (!ready) {
			if (blocking) {
				return refuse(record.id, "the plugin is not ready yet");
			}
			continue;
		}
		auto pending = std::make_shared<Outgoing>();
		const auto &info = chain.info;
		pending->chat = info.chat;
		pending->send = info.send;
		pending->memoryBytes = size_t(parsed->memoryMb) << 20;
		auto event = cbor::Map{
			{ "type", Text("message.outgoing") },
			{ "chat", cbor::Value::FromInt(info.chat) },
			{ "text", Text(chain.result.text) },
			{ "chat_type", Text(info.chatType) },
			{ "silent", cbor::Value::FromBool(info.silent) },
			{ "entities", TextEntitiesValue(info.entities) },
		};
		const auto optional = [&](const char *key, int64_t value) {
			if (value) {
				event.push_back({ key, cbor::Value::FromInt(value) });
			}
		};
		optional("topic", info.topic);
		optional("reply_to", info.replyTo);
		optional("scheduled", info.scheduled);
		if (!info.files.empty()) {
			auto files = cbor::Array();
			for (const auto &file : info.files) {
				files.push_back(cbor::Value::FromMap({
					{ "kind", Text(file.kind) },
					{ "name", Text(file.name) },
					{ "size", cbor::Value::FromInt(file.size) },
				}));
			}
			event.push_back({ "media", cbor::Value::FromArray(std::move(files)) });
			pending->media = true;
		}
		pending->event = cbor::Value::FromMap(std::move(event));
		{
			const auto lock = std::scoped_lock(instance->mutex);
			instance->outgoing.push_back(pending);
		}
		instance->wake.notify_one();
		chain.current = std::move(pending);
		chain.blocking = blocking;
		chain.deadline = now + std::chrono::milliseconds(chain.timeoutMs);
		return false;
	}
}

void PluginManager::advanceOutgoing() {
	const auto now = std::chrono::steady_clock::now();
	auto finished = std::vector<std::shared_ptr<OutgoingChain>>();
	for (const auto &chain : _chains) {
		const auto done = (chain->kind == HookKind::Incoming)
			? advanceIncoming(*chain, now)
			: advance(*chain, now);
		if (done) {
			finished.push_back(chain);
		}
	}
	if (finished.empty()) {
		return;
	}
	std::erase_if(_chains, [&](const std::shared_ptr<OutgoingChain> &chain) {
		return std::find(finished.begin(), finished.end(), chain) != finished.end();
	});
	for (const auto &chain : finished) {
		if (chain->kind == HookKind::Incoming) {
			chain->incomingDone(std::move(chain->incomingResult));
		} else {
			chain->done(std::move(chain->result));
		}
	}
}

constexpr auto kSettingsFormat = "freshgram.plugin-settings";
constexpr auto kMaxSettingsKeys = size_t(4096);
constexpr auto kMaxSettingsValue = size_t(1) << 20;

Result<cbor::Bytes, std::string> PluginManager::exportSettings(
		const std::string &id) {
	const auto found = _records.find(id);
	const auto parsed = manifest(id);
	if (found == _records.end() || !parsed || !parsed->storageExport.declared) {
		return std::string("unavailable");
	}
	auto &record = found->second;
	const auto store = storeOf(record);
	auto items = cbor::Map();
	for (const auto &key : store->keys(std::string(), kMaxSettingsKeys)) {
		if (!parsed->storageExport.includes(key)) {
			continue;
		}
		const auto stored = store->get(key);
		const auto decoded = stored ? cbor::Decode(*stored) : Result<cbor::Value, cbor::Error>(cbor::Error::Malformed);
		if (decoded.ok()) {
			items.push_back({ key, decoded.value() });
		}
	}
	auto bytes = cbor::Bytes();
	if (!cbor::Encode(cbor::Value::FromMap({
			{ "format", Text(kSettingsFormat) },
			{ "v", cbor::Value::FromInt(1) },
			{ "plugin", Text(id) },
			{ "pluginVersion", Text(record.current) },
			{ "storageSchema", cbor::Value::FromInt(parsed->storageSchema) },
			{ "exported", cbor::Value::FromInt(now() / 1000) },
			{ "items", cbor::Value::FromMap(std::move(items)) },
		}), bytes, 20)) {
		return std::string("invalid");
	}
	return bytes;
}

Result<size_t, std::string> PluginManager::importSettings(
		const std::string &id,
		std::span<const uint8_t> data) {
	const auto found = _records.find(id);
	const auto parsed = manifest(id);
	if (found == _records.end() || !parsed || !parsed->storageExport.declared) {
		return std::string("unavailable");
	}
	const auto document = cbor::Decode(data);
	const auto text = [&](const char *key) -> std::string {
		const auto field = document.ok() ? document.value().find(key) : nullptr;
		return (field && field->asText()) ? *field->asText() : std::string();
	};
	const auto items = document.ok() ? document.value().find("items") : nullptr;
	const auto version = document.ok() ? document.value().find("v") : nullptr;
	const auto schema = document.ok() ? document.value().find("storageSchema") : nullptr;
	if (!items
		|| !items->asMap()
		|| text("format") != kSettingsFormat
		|| !version
		|| version->asInt() != std::optional<int64_t>(1)
		|| !schema
		|| !schema->asInt()) {
		return std::string("invalid");
	} else if (text("plugin") != id) {
		return std::string("wrong_plugin");
	} else if (*schema->asInt() > parsed->storageSchema) {
		return std::string("newer");
	}
	auto &record = found->second;
	const auto store = storeOf(record);
	auto prepared = std::vector<std::pair<std::string, cbor::Bytes>>();
	for (const auto &entry : *items->asMap()) {
		auto bytes = cbor::Bytes();
		if (entry.key.empty()
			|| entry.key.size() > 128
			|| !ui::SafeText(entry.key, 128, false)
			|| !parsed->storageExport.includes(entry.key)
			|| !cbor::Encode(entry.value, bytes, 16)
			|| bytes.empty()
			|| bytes.size() > kMaxSettingsValue) {
			return std::string("invalid");
		}
		prepared.emplace_back(entry.key, std::move(bytes));
	}
	auto used = store->usedBytes();
	auto count = store->count();
	for (const auto &[key, bytes] : prepared) {
		if (const auto existing = store->get(key)) {
			used -= std::min<uint64_t>(used, key.size() + existing->size());
			--count;
		}
		used += key.size() + bytes.size();
		++count;
	}
	if (count > kMaxSettingsKeys || used > (uint64_t(parsed->storageMb) << 20)) {
		return std::string("quota");
	}
	stopPlugin(id);
	for (auto &[key, bytes] : prepared) {
		store->set(key, std::move(bytes));
	}
	store->flush();
	addLog(record, "settings imported (" + std::to_string(prepared.size()) + " values)");
	return prepared.size();
}

constexpr auto kMaxTranslateRequests = size_t(8);
constexpr auto kMaxTranslateItems = size_t(20);
constexpr auto kMaxTranslateBytes = size_t(24) << 10;

void PluginManager::translateAsync(
		const std::string &account,
		const std::string &plugin,
		TranslateRequest request,
		int timeoutMs,
		std::function<void(TranslateResult)> done) {
	const auto fail = [&](const char *why) {
		auto result = TranslateResult();
		result.error = why;
		done(std::move(result));
	};
	auto bytes = size_t(0);
	for (const auto &item : request.items) {
		bytes += item.size();
	}
	const auto found = _records.find(plugin);
	if (!ValidAccount(account) || !mayRun() || found == _records.end()) {
		return fail("unavailable");
	} else if (request.items.empty()
		|| request.items.size() > kMaxTranslateItems
		|| bytes > kMaxTranslateBytes
		|| request.to.empty()
		|| request.to.size() > 12) {
		return fail("invalid");
	}
	auto &record = found->second;
	const auto grant = record.grants.find(kAllAccounts);
	const auto parsed = manifest(plugin);
	if (!record.enabled
		|| grant == record.grants.end()
		|| !grant->second.granted.contains("translate.provide")
		|| !parsed
		|| !parsed->translator.declared) {
		return fail("unavailable");
	}
	{
		const auto lock = std::scoped_lock(_translationsMutex);
		const auto busy = std::count_if(
			_translations.begin(),
			_translations.end(),
			[&](const auto &entry) { return entry.second.plugin == plugin; });
		if (size_t(busy) >= kMaxTranslateRequests) {
			return fail("busy");
		}
	}
	pump();
	auto *instance = ensure(record, account, "translate");
	if (!instance) {
		return fail("unavailable");
	}
	auto ticket = int64_t(0);
	{
		const auto lock = std::scoped_lock(_translationsMutex);
		ticket = _nextTranslation++;
		_translations.emplace(ticket, PendingTranslation{
			plugin,
			account,
			request.items.size(),
			std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs),
			std::move(done),
		});
	}
	auto items = cbor::Array();
	for (const auto &item : request.items) {
		items.push_back(Text(item));
	}
	const auto event = cbor::Value::FromMap({
		{ "type", Text("translate.request") },
		{ "ticket", cbor::Value::FromInt(ticket) },
		{ "to", Text(request.to) },
		{ "format", Text("plain") },
		{ "items", cbor::Value::FromArray(std::move(items)) },
	});
	const auto size = EncodedSize(event);
	auto queued = false;
	{
		const auto lock = std::scoped_lock(instance->mutex);
		if (!instance->closing && !instance->finished) {
			instance->queue.emplace_back(event, size);
			instance->queuedBytes += size;
			queued = true;
		}
	}
	if (!queued) {
		failTranslations(plugin, account, "unavailable");
		return;
	}
	instance->wake.notify_one();
}

std::string PluginManager::acceptTranslation(
		const std::string &plugin,
		const std::string &account,
		int64_t ticket,
		std::vector<std::string> items,
		std::vector<std::vector<TextEntity>> entities,
		std::string error) {
	auto pending = std::optional<PendingTranslation>();
	{
		const auto lock = std::scoped_lock(_translationsMutex);
		const auto i = _translations.find(ticket);
		if (i == _translations.end()
			|| i->second.plugin != plugin
			|| i->second.account != account) {
			return api::error::kNotFound;
		} else if (error.empty() && items.size() != i->second.count) {
			return api::error::kInvalid;
		}
		pending = std::move(i->second);
		_translations.erase(i);
	}
	auto result = TranslateResult();
	if (error.empty()) {
		result.items = std::move(items);
		result.entities = std::move(entities);
	} else {
		result.error = std::move(error);
	}
	pending->done(std::move(result));
	return {};
}

void PluginManager::expireTranslations() {
	auto expired = std::vector<PendingTranslation>();
	{
		const auto lock = std::scoped_lock(_translationsMutex);
		const auto now = std::chrono::steady_clock::now();
		for (auto i = _translations.begin(); i != _translations.end();) {
			if (now >= i->second.deadline) {
				expired.push_back(std::move(i->second));
				i = _translations.erase(i);
			} else {
				++i;
			}
		}
	}
	for (auto &pending : expired) {
		auto result = TranslateResult();
		result.error = "timeout";
		pending.done(std::move(result));
	}
}

void PluginManager::failTranslations(
		const std::string &plugin,
		const std::string &account,
		const std::string &reason) {
	auto failed = std::vector<PendingTranslation>();
	{
		const auto lock = std::scoped_lock(_translationsMutex);
		for (auto i = _translations.begin(); i != _translations.end();) {
			if (i->second.plugin == plugin && i->second.account == account) {
				failed.push_back(std::move(i->second));
				i = _translations.erase(i);
			} else {
				++i;
			}
		}
	}
	for (auto &pending : failed) {
		auto result = TranslateResult();
		result.error = reason;
		pending.done(std::move(result));
	}
}

constexpr auto kMaxAiRequests = size_t(4);
constexpr auto kMaxAiBytes = size_t(32) << 10;
constexpr auto kMaxAiPrompt = size_t(2048);
constexpr auto kMaxTranscribeRequests = size_t(4);

int64_t PluginManager::aiAsync(
		const std::string &account,
		const std::string &plugin,
		AiRequest request,
		int timeoutMs,
		std::function<void(AiResult)> done) {
	const auto fail = [&](const char *why) {
		auto result = AiResult();
		result.error = why;
		done(std::move(result));
		return int64_t(0);
	};
	const auto found = _records.find(plugin);
	if (!ValidAccount(account) || !mayRun() || found == _records.end()) {
		return fail("unavailable");
	} else if (request.text.empty()
		|| request.text.size() > kMaxAiBytes
		|| request.translateTo.size() > 12
		|| request.tone.size() > kMaxAiPrompt
		|| request.prompt.size() > kMaxAiPrompt) {
		return fail("invalid");
	}
	auto &record = found->second;
	const auto grant = record.grants.find(kAllAccounts);
	const auto parsed = manifest(plugin);
	if (!record.enabled
		|| grant == record.grants.end()
		|| !grant->second.granted.contains("ai.provide")
		|| !parsed
		|| !parsed->aiProvider.declared) {
		return fail("unavailable");
	} else if (request.text.size() > size_t(parsed->aiProvider.maxChars) * 4) {
		return fail("invalid");
	}
	{
		const auto lock = std::scoped_lock(_aiMutex);
		const auto busy = std::count_if(
			_ai.begin(),
			_ai.end(),
			[&](const auto &entry) { return entry.second.plugin == plugin; });
		if (size_t(busy) >= kMaxAiRequests) {
			return fail("busy");
		}
	}
	pump();
	auto *instance = ensure(record, account, "ai");
	if (!instance) {
		return fail("unavailable");
	}
	auto ticket = int64_t(0);
	{
		const auto lock = std::scoped_lock(_aiMutex);
		ticket = _nextAi++;
		_ai.emplace(ticket, PendingAi{
			plugin,
			account,
			std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs),
			std::move(done),
		});
	}
	auto fields = cbor::Map{
		{ "type", Text("ai.request") },
		{ "ticket", cbor::Value::FromInt(ticket) },
		{ "text", Text(request.text) },
		{ "format", Text("plain") },
		{ "proofread", cbor::Value::FromBool(request.proofread) },
		{ "emojify", cbor::Value::FromBool(request.emojify) },
	};
	if (!request.translateTo.empty()) {
		fields.push_back({ "translate_to", Text(request.translateTo) });
	}
	if (!request.tone.empty()) {
		fields.push_back({ "tone", Text(request.tone) });
	}
	if (!request.prompt.empty()) {
		fields.push_back({ "prompt", Text(request.prompt) });
	}
	const auto event = cbor::Value::FromMap(std::move(fields));
	const auto size = EncodedSize(event);
	auto queued = false;
	{
		const auto lock = std::scoped_lock(instance->mutex);
		if (!instance->closing && !instance->finished) {
			instance->queue.emplace_back(event, size);
			instance->queuedBytes += size;
			queued = true;
		}
	}
	if (!queued) {
		failAi(plugin, account, "unavailable");
		return 0;
	}
	instance->wake.notify_one();
	return ticket;
}

void PluginManager::cancelAi(int64_t ticket) {
	const auto lock = std::scoped_lock(_aiMutex);
	_ai.erase(ticket);
}

std::string PluginManager::acceptAi(
		const std::string &plugin,
		const std::string &account,
		int64_t ticket,
		std::string text,
		std::vector<TextEntity> entities,
		std::string error) {
	auto pending = std::optional<PendingAi>();
	{
		const auto lock = std::scoped_lock(_aiMutex);
		const auto i = _ai.find(ticket);
		if (i == _ai.end()
			|| i->second.plugin != plugin
			|| i->second.account != account) {
			return api::error::kNotFound;
		}
		pending = std::move(i->second);
		_ai.erase(i);
	}
	auto result = AiResult();
	if (error.empty()) {
		result.text = std::move(text);
		result.entities = std::move(entities);
	} else {
		result.error = std::move(error);
	}
	pending->done(std::move(result));
	return {};
}

void PluginManager::expireAi() {
	auto expired = std::vector<PendingAi>();
	{
		const auto lock = std::scoped_lock(_aiMutex);
		const auto now = std::chrono::steady_clock::now();
		for (auto i = _ai.begin(); i != _ai.end();) {
			if (now >= i->second.deadline) {
				expired.push_back(std::move(i->second));
				i = _ai.erase(i);
			} else {
				++i;
			}
		}
	}
	for (auto &pending : expired) {
		auto result = AiResult();
		result.error = "timeout";
		pending.done(std::move(result));
	}
}

void PluginManager::failAi(
		const std::string &plugin,
		const std::string &account,
		const std::string &reason) {
	auto failed = std::vector<PendingAi>();
	{
		const auto lock = std::scoped_lock(_aiMutex);
		for (auto i = _ai.begin(); i != _ai.end();) {
			if (i->second.plugin == plugin && i->second.account == account) {
				failed.push_back(std::move(i->second));
				i = _ai.erase(i);
			} else {
				++i;
			}
		}
	}
	for (auto &pending : failed) {
		auto result = AiResult();
		result.error = reason;
		pending.done(std::move(result));
	}
}

int64_t PluginManager::transcribeAsync(
		const std::string &account,
		const std::string &plugin,
		TranscribeRequest request,
		int timeoutMs,
		std::function<void(TranscribeResult)> done) {
	const auto fail = [&](const char *why) {
		auto result = TranscribeResult();
		result.error = why;
		done(std::move(result));
		return int64_t(0);
	};
	const auto found = _records.find(plugin);
	if (!ValidAccount(account) || !mayRun() || found == _records.end()) {
		return fail("unavailable");
	} else if (request.message <= 0 || request.duration < 0) {
		return fail("invalid");
	}
	auto &record = found->second;
	const auto grant = record.grants.find(kAllAccounts);
	const auto parsed = manifest(plugin);
	if (!record.enabled
		|| grant == record.grants.end()
		|| !grant->second.granted.contains("transcribe.provide")
		|| !parsed
		|| !parsed->transcriber.declared) {
		return fail("unavailable");
	} else if (request.chat == api::kServiceChat
		|| !grant->second.allows(account, request.chat)) {
		return fail("denied");
	} else if (request.duration > parsed->transcriber.maxSeconds) {
		return fail("too_long");
	}
	{
		const auto lock = std::scoped_lock(_transcribeMutex);
		const auto busy = std::count_if(
			_transcribes.begin(),
			_transcribes.end(),
			[&](const auto &entry) { return entry.second.plugin == plugin; });
		if (size_t(busy) >= kMaxTranscribeRequests) {
			return fail("busy");
		}
	}
	pump();
	auto *instance = ensure(record, account, "transcribe");
	if (!instance) {
		return fail("unavailable");
	}
	auto ticket = int64_t(0);
	{
		const auto lock = std::scoped_lock(_transcribeMutex);
		ticket = _nextTranscribe++;
		_transcribes.emplace(ticket, PendingTranscribe{
			plugin,
			account,
			std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs),
			std::move(done),
		});
	}
	const auto event = cbor::Value::FromMap({
		{ "type", Text("transcribe.request") },
		{ "ticket", cbor::Value::FromInt(ticket) },
		{ "chat", cbor::Value::FromInt(request.chat) },
		{ "message", cbor::Value::FromInt(request.message) },
		{ "duration", cbor::Value::FromInt(request.duration) },
		{ "video", cbor::Value::FromBool(request.video) },
	});
	const auto size = EncodedSize(event);
	auto queued = false;
	{
		const auto lock = std::scoped_lock(instance->mutex);
		if (!instance->closing && !instance->finished) {
			instance->queue.emplace_back(event, size);
			instance->queuedBytes += size;
			queued = true;
		}
	}
	if (!queued) {
		failTranscribes(plugin, account, "unavailable");
		return 0;
	}
	instance->wake.notify_one();
	return ticket;
}

void PluginManager::cancelTranscribe(int64_t ticket) {
	const auto lock = std::scoped_lock(_transcribeMutex);
	_transcribes.erase(ticket);
}

std::string PluginManager::acceptTranscribe(
		const std::string &plugin,
		const std::string &account,
		int64_t ticket,
		std::string text,
		std::string error) {
	auto pending = std::optional<PendingTranscribe>();
	{
		const auto lock = std::scoped_lock(_transcribeMutex);
		const auto i = _transcribes.find(ticket);
		if (i == _transcribes.end()
			|| i->second.plugin != plugin
			|| i->second.account != account) {
			return api::error::kNotFound;
		}
		pending = std::move(i->second);
		_transcribes.erase(i);
	}
	auto result = TranscribeResult();
	if (error.empty()) {
		result.text = std::move(text);
	} else {
		result.error = std::move(error);
	}
	pending->done(std::move(result));
	return {};
}

void PluginManager::expireTranscribes() {
	auto expired = std::vector<PendingTranscribe>();
	{
		const auto lock = std::scoped_lock(_transcribeMutex);
		const auto now = std::chrono::steady_clock::now();
		for (auto i = _transcribes.begin(); i != _transcribes.end();) {
			if (now >= i->second.deadline) {
				expired.push_back(std::move(i->second));
				i = _transcribes.erase(i);
			} else {
				++i;
			}
		}
	}
	for (auto &pending : expired) {
		auto result = TranscribeResult();
		result.error = "timeout";
		pending.done(std::move(result));
	}
}

void PluginManager::failTranscribes(
		const std::string &plugin,
		const std::string &account,
		const std::string &reason) {
	auto failed = std::vector<PendingTranscribe>();
	{
		const auto lock = std::scoped_lock(_transcribeMutex);
		for (auto i = _transcribes.begin(); i != _transcribes.end();) {
			if (i->second.plugin == plugin && i->second.account == account) {
				failed.push_back(std::move(i->second));
				i = _transcribes.erase(i);
			} else {
				++i;
			}
		}
	}
	for (auto &pending : failed) {
		auto result = TranscribeResult();
		result.error = reason;
		pending.done(std::move(result));
	}
}

void PluginManager::onLock() {
	_locked = true;
	stopAll();
}

void PluginManager::onUnlock() {
	_locked = false;
	for (const auto &account : std::set<std::string>(_accounts)) {
		startEnabled(account);
	}
}

void PluginManager::setHidden(bool hidden) {
	_hidden = hidden;
	if (hidden) {
		stopAll();
	}
}

void PluginManager::onLogout(const std::string &account) {
	_accounts.erase(account);
	clearTimers([&](const Key &key) { return key.second == account; });
	auto keys = std::vector<Key>();
	for (const auto &item : _instances) {
		if (item.first.second == account) {
			keys.push_back(item.first);
		}
	}
	stopMany(keys);
}

void PluginManager::shutdown() {
	if (std::exchange(_closed, true)) {
		return;
	}
	stopAll();
	advanceOutgoing();
	_pool->stop();
	if (!_records.empty()) {
		saveState();
	}
}

} // namespace fgpl

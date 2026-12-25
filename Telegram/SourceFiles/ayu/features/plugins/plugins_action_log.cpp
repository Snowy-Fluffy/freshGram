// This is the source code of freshGram.
#include "ayu/features/plugins/plugins_action_log.h"

#include "ayu/data/fresh_vault.h"
#include "ayu/features/plugins/plugins_transport.h"
#include "settings.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>

#include <atomic>
#include <deque>
#include <mutex>

namespace FreshPlugins {
namespace {

constexpr auto kMaxPerPlugin = 500;
constexpr auto kMergeLookback = 20;
constexpr auto kMergeWithin = crl::time(60 * 1000);

struct Actions {
	std::mutex mutex;
	std::deque<ActionEvent> list;
	std::atomic<uint64> version = 0;
};

struct Store {
	std::mutex mutex;
	bool loaded = false;
	uint64 savedActions = 0;
	uint64 savedNetwork = 0;
};

[[nodiscard]] Actions &GetActions() {
	static auto result = Actions();
	return result;
}

[[nodiscard]] Store &GetStore() {
	static auto result = Store();
	return result;
}

[[nodiscard]] QString Directory() {
	return cWorkingDir() + u"tdata/plugins/logs"_q;
}

[[nodiscard]] QString ActionsPath() {
	return Directory() + u"/actions"_q;
}

[[nodiscard]] QString NetworkPath() {
	return Directory() + u"/network"_q;
}

[[nodiscard]] bool Routine(std::string_view action, bool ok, bool denied) {
	const auto in = [&](std::string_view prefix) {
		return action.starts_with(prefix);
	};
	return (action == "log")
		|| (action == "meta.info")
		|| in("time.")
		|| (ok && (in("storage.") || in("timers.")))
		|| (!denied && in("net."));
}

void TrimPlugin(std::deque<ActionEvent> &list, const QString &plugin) {
	auto extra = ranges::count(list, plugin, &ActionEvent::plugin)
		- kMaxPerPlugin;
	for (auto i = list.begin(); extra > 0 && i != list.end();) {
		if (i->plugin == plugin) {
			i = list.erase(i);
			--extra;
		} else {
			++i;
		}
	}
}

[[nodiscard]] QByteArray Pack(const QJsonArray &list) {
	return QJsonDocument(list).toJson(QJsonDocument::Compact);
}

[[nodiscard]] QJsonArray Unpack(const QString &path) {
	const auto bytes = FreshVault::ReadFile(path, true);
	return bytes ? QJsonDocument::fromJson(*bytes).array() : QJsonArray();
}

[[nodiscard]] QByteArray PackActions(const std::vector<ActionEvent> &list) {
	auto result = QJsonArray();
	for (const auto &event : list) {
		result.push_back(QJsonArray{
			double(event.when),
			event.plugin,
			event.account,
			event.action,
			event.details,
			event.outcome,
			event.count,
		});
	}
	return Pack(result);
}

[[nodiscard]] QByteArray PackNetwork(const std::vector<NetworkEvent> &list) {
	auto result = QJsonArray();
	for (const auto &event : list) {
		result.push_back(QJsonArray{
			double(event.when),
			event.plugin,
			event.kind,
			event.action,
			event.target,
			event.result,
			event.failed,
			double(event.received),
			double(event.sent),
			double(event.duration),
		});
	}
	return Pack(result);
}

void RestoreActions() {
	auto &actions = GetActions();
	auto list = std::deque<ActionEvent>();
	for (const auto &value : Unpack(ActionsPath())) {
		const auto fields = value.toArray();
		if (fields.size() < 7) {
			continue;
		}
		list.push_back({
			.when = crl::time(fields[0].toDouble()),
			.plugin = fields[1].toString(),
			.account = fields[2].toString(),
			.action = fields[3].toString(),
			.details = fields[4].toString(),
			.outcome = fields[5].toString(),
			.count = std::max(fields[6].toInt(), 1),
		});
	}
	if (list.empty()) {
		return;
	}
	const auto lock = std::scoped_lock(actions.mutex);
	actions.list.insert(actions.list.begin(), list.begin(), list.end());
	auto plugins = base::flat_set<QString>();
	for (const auto &event : actions.list) {
		plugins.emplace(event.plugin);
	}
	for (const auto &plugin : plugins) {
		TrimPlugin(actions.list, plugin);
	}
	++actions.version;
}

void RestoreNetwork() {
	auto list = std::vector<NetworkEvent>();
	for (const auto &value : Unpack(NetworkPath())) {
		const auto fields = value.toArray();
		if (fields.size() < 10) {
			continue;
		}
		list.push_back({
			.when = crl::time(fields[0].toDouble()),
			.plugin = fields[1].toString(),
			.kind = fields[2].toString(),
			.action = fields[3].toString(),
			.target = fields[4].toString(),
			.result = fields[5].toString(),
			.failed = fields[6].toBool(),
			.received = uint64(fields[7].toDouble()),
			.sent = uint64(fields[8].toDouble()),
			.duration = crl::time(fields[9].toDouble()),
		});
	}
	if (!list.empty()) {
		RestoreNetworkLog(std::move(list));
	}
}

[[nodiscard]] bool Remove(const QString &path) {
	return !QFile::exists(path) || FreshVault::WipeFile(path);
}

[[nodiscard]] bool Write(const QString &path, const QByteArray &bytes) {
	return QDir().mkpath(Directory()) && FreshVault::WriteSealedFile(path, bytes);
}

} // namespace

void AddAction(
		std::string_view plugin,
		std::string_view account,
		std::string_view action,
		std::string_view details,
		std::string_view outcome) {
	if (Routine(action, outcome == "ok", outcome == "denied")) {
		return;
	}
	const auto text = [](std::string_view value) {
		return QString::fromUtf8(value.data(), int(value.size()));
	};
	auto event = ActionEvent{
		.when = QDateTime::currentMSecsSinceEpoch(),
		.plugin = text(plugin),
		.account = text(account),
		.action = text(action),
		.details = text(details),
		.outcome = text(outcome),
	};
	auto &actions = GetActions();
	const auto lock = std::scoped_lock(actions.mutex);
	auto &list = actions.list;
	const auto till = std::min(int(list.size()), kMergeLookback);
	for (auto i = 1; i <= till; ++i) {
		const auto was = list.end() - i;
		if (event.when - was->when > kMergeWithin) {
			break;
		} else if (was->plugin == event.plugin
			&& was->account == event.account
			&& was->action == event.action
			&& was->details == event.details
			&& was->outcome == event.outcome) {
			event.count += was->count;
			list.erase(was);
			break;
		}
	}
	const auto id = event.plugin;
	list.push_back(std::move(event));
	TrimPlugin(list, id);
	++actions.version;
}

std::vector<ActionEvent> ActionLog(const QString &plugin) {
	auto &actions = GetActions();
	auto result = std::vector<ActionEvent>();
	const auto lock = std::scoped_lock(actions.mutex);
	for (const auto &event : actions.list) {
		if (plugin.isEmpty() || event.plugin == plugin) {
			result.push_back(event);
		}
	}
	return result;
}

void ClearActionLog(const QString &plugin) {
	auto &actions = GetActions();
	const auto lock = std::scoped_lock(actions.mutex);
	std::erase_if(actions.list, [&](const ActionEvent &event) {
		return plugin.isEmpty() || event.plugin == plugin;
	});
	++actions.version;
}

void LoadLogs() {
	auto &store = GetStore();
	const auto lock = std::scoped_lock(store.mutex);
	if (store.loaded || !FreshVault::HasKey()) {
		return;
	}
	store.loaded = true;
	RestoreActions();
	RestoreNetwork();
}

void SaveLogs() {
	auto &store = GetStore();
	const auto lock = std::scoped_lock(store.mutex);
	if (!store.loaded) {
		return;
	}
	const auto actions = GetActions().version.load();
	if (store.savedActions != actions) {
		const auto list = ActionLog();
		if (list.empty()
			? Remove(ActionsPath())
			: Write(ActionsPath(), PackActions(list))) {
			store.savedActions = actions;
		}
	}
	const auto network = NetworkLogVersion();
	if (store.savedNetwork != network) {
		const auto list = NetworkLog();
		if (list.empty()
			? Remove(NetworkPath())
			: Write(NetworkPath(), PackNetwork(list))) {
			store.savedNetwork = network;
		}
	}
}

void ForgetLogs() {
	auto &store = GetStore();
	const auto lock = std::scoped_lock(store.mutex);
	ClearActionLog();
	ClearNetworkLog();
	if (Remove(ActionsPath())) {
		store.savedActions = GetActions().version.load();
	}
	if (Remove(NetworkPath())) {
		store.savedNetwork = NetworkLogVersion();
	}
}

} // namespace FreshPlugins

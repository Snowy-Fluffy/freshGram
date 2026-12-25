// This is the source code of freshGram.
#pragma once

#include "base/basic_types.h"
#include "crl/crl_time.h"

#include <string_view>

namespace FreshPlugins {

struct ActionEvent {
	crl::time when = 0;
	QString plugin;
	QString account;
	QString action;
	QString details;
	QString outcome;
	int count = 1;

	[[nodiscard]] bool failed() const {
		return outcome != u"ok"_q;
	}
};

void AddAction(
	std::string_view plugin,
	std::string_view account,
	std::string_view action,
	std::string_view details,
	std::string_view outcome);
[[nodiscard]] std::vector<ActionEvent> ActionLog(const QString &plugin = QString());
void ClearActionLog(const QString &plugin = QString());

void LoadLogs();
void SaveLogs();
void ForgetLogs();

} // namespace FreshPlugins

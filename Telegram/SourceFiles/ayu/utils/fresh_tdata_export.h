// This is the source code of freshGram.
#pragma once

#include "storage/storage_domain.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <vector>

namespace Main {
class Session;
} // namespace Main

namespace MTP {
class AuthKey;
using AuthKeyPtr = std::shared_ptr<AuthKey>;
} // namespace MTP

namespace FreshTdataExport {

inline constexpr auto kMaxAccounts = 6; // Official Telegram Desktop rejects more

enum class Result : uchar {
	Success,
	AlreadyExists,
	Failed,
};

enum class AddResult : uchar {
	Success,
	Duplicate,
	Full,
	Failed,
};

[[nodiscard]] QString TargetPath(const QString &folder);
[[nodiscard]] Result Export(
	const std::vector<not_null<Main::Session*>> &sessions,
	const QString &folder,
	const QByteArray &passcode);

struct AccountsCount {
	Storage::KeyFileStatus status = Storage::KeyFileStatus::Unreadable;
	int count = 0;
};

// Should be called on a worker.
[[nodiscard]] AccountsCount CountAccounts(const QString &tdata);

// Null localKey means that the tdata has no accounts key file yet.
[[nodiscard]] AddResult AddAccount(
	not_null<Main::Session*> session,
	const QString &tdata,
	const MTP::AuthKeyPtr &localKey);

} // namespace FreshTdataExport

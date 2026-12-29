// This is the source code of freshGram.
#pragma once

#include <QtCore/QString>

#include <optional>
#include <vector>

namespace FreshProfiles {

struct Profile {
	QString name;
	QString path;
	bool main = false;
	bool current = false;
	bool byDefault = false;
};

enum class FindStatus : uchar {
	Success,
	NotFound,
	Duplicate,
	Running,
};

struct Found {
	FindStatus status = FindStatus::NotFound;
	Profile profile;
};

[[nodiscard]] std::vector<Profile> List();
[[nodiscard]] Found Find(const QString &folder);
[[nodiscard]] QString MakeFolder();

// Copies tdata without caches, should be called on a worker.
[[nodiscard]] bool Copy(const QString &from, const QString &to);
[[nodiscard]] bool Add(const QString &name, const QString &path);
[[nodiscard]] bool Create(const QString &name);
[[nodiscard]] bool Rename(const QString &path, const QString &name);

[[nodiscard]] QString RemovalPath(const Profile &profile);
// Takes the folder aside and forgets the profile. The result, if not empty,
// is what is left to delete with Erase() on a worker.
[[nodiscard]] std::optional<QString> Remove(const Profile &profile);
[[nodiscard]] bool Erase(const QString &path);

// Empty when the main folder is opened by default.
[[nodiscard]] QString DefaultPath();
[[nodiscard]] bool SetDefault(const Profile &profile);

[[nodiscard]] bool CopyAppearanceFiles(const QString &from, const QString &to);

[[nodiscard]] bool Running(const Profile &profile);
[[nodiscard]] bool Open(const Profile &profile);

} // namespace FreshProfiles

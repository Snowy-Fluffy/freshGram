// This is the source code of freshGram.
#include "ayu/utils/fresh_profiles.h"

#include "core/launcher.h"
#include "platform/platform_specific.h"
#include "settings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtNetwork/QLocalSocket>

#include <filesystem>

namespace FreshProfiles {
namespace {

[[nodiscard]] QString MainPath() {
	return Core::Launcher::Instance().defaultWorkingDir();
}

[[nodiscard]] QString ListPath() {
	return MainPath() + u"tdata/fresh_profiles.json"_q;
}

[[nodiscard]] QString DefaultFilePath() {
	return MainPath() + u"tdata/fresh_default_profile"_q;
}

[[nodiscard]] QString Normalized(const QString &path) {
	const auto canonical = QFileInfo(path).canonicalFilePath();
	return (canonical.isEmpty()
		? QDir::cleanPath(QDir(path).absolutePath())
		: canonical) + '/';
}

[[nodiscard]] bool Same(const QString &a, const QString &b) {
	return Normalized(a) == Normalized(b);
}

[[nodiscard]] QString FolderName(const QString &path) {
	const auto name = QDir(path).dirName();
	return name.isEmpty() ? QDir::toNativeSeparators(path) : name;
}

[[nodiscard]] bool IsTdata(const QString &path) {
	for (const auto suffix : { 's', '0', '1' }) {
		if (QFileInfo::exists(path + u"/key_data"_q + suffix)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] std::vector<Profile> Read() {
	auto file = QFile(ListPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return {};
	}
	auto result = std::vector<Profile>();
	const auto list = QJsonDocument::fromJson(file.readAll()).array();
	for (const auto &value : list) {
		const auto object = value.toObject();
		const auto path = object.value(u"path"_q).toString();
		if (!path.isEmpty()) {
			result.push_back({
				.name = object.value(u"name"_q).toString(),
				.path = path,
			});
		}
	}
	return result;
}

[[nodiscard]] bool Write(const std::vector<Profile> &list) {
	auto array = QJsonArray();
	for (const auto &profile : list) {
		array.push_back(QJsonObject{
			{ u"name"_q, profile.name },
			{ u"path"_q, profile.path },
		});
	}
	const auto bytes = QJsonDocument(array).toJson();
	auto file = QSaveFile(ListPath());
	return file.open(QIODevice::WriteOnly)
		&& (file.write(bytes) == bytes.size())
		&& file.commit();
}

[[nodiscard]] bool SkipInCopy(const QString &relative) {
	static const auto Expression = QRegularExpression(
		u"^(user_data[^/]*/(cache|media_cache)|temp_[^/]*"
		"|fresh_profiles\\.json|fresh_default_profile)$"_q);
	return Expression.match(relative).hasMatch();
}

[[nodiscard]] bool CopyFolder(
		const QString &from,
		const QString &to,
		const QString &relative) {
	if (!QDir(from).isReadable() || !QDir().mkpath(to)) {
		return false;
	}
	const auto list = QDir(from).entryInfoList(QDir::AllEntries
		| QDir::Hidden
		| QDir::System
		| QDir::NoDotAndDotDot);
	for (const auto &info : list) {
		const auto name = info.fileName();
		const auto target = to + '/' + name;
		if (SkipInCopy(relative + name)) {
			continue;
		} else if (info.isSymLink()) {
			auto error = std::error_code();
			std::filesystem::copy_symlink(
				info.filesystemFilePath(),
				QFileInfo(target).filesystemFilePath(),
				error);
		} else if (info.isDir()) {
			const auto inner = relative + name + '/';
			if (!CopyFolder(info.filePath(), target, inner)) {
				return false;
			}
		} else if (info.isFile() && !QFile::copy(info.filePath(), target)) {
			LOG(("Profiles Error: could not copy '%1'.").arg(name));
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool ReplaceWithCopy(const QString &from, const QString &to) {
	if (!QFileInfo(from).isDir()) {
		const auto partial = to + u".partial"_q;
		QFile::remove(partial);
		if (!QFile::copy(from, partial)) {
			return false;
		}
		QFile::remove(to);
		return QFile::rename(partial, to);
	} else if (!QDir().mkpath(to)) {
		return false;
	}
	const auto list = QDir(from).entryInfoList(QDir::AllEntries
		| QDir::Hidden
		| QDir::NoSymLinks
		| QDir::NoDotAndDotDot);
	for (const auto &info : list) {
		if (!ReplaceWithCopy(info.filePath(), to + '/' + info.fileName())) {
			return false;
		}
	}
	return true;
}

} // namespace

std::vector<Profile> List() {
	const auto working = cWorkingDir();
	auto result = std::vector<Profile>{ {
		.path = MainPath(),
		.main = true,
		.current = Same(MainPath(), working),
	} };
	auto found = result.front().current;
	for (auto &profile : Read()) {
		profile.current = Same(profile.path, working);
		found = found || profile.current;
		result.push_back(std::move(profile));
	}
	if (!found) {
		result.push_back({
			.name = FolderName(working),
			.path = working,
			.current = true,
		});
	}
	const auto chosen = DefaultPath();
	const auto i = chosen.isEmpty()
		? begin(result)
		: ranges::find_if(result, [&](const Profile &profile) {
			return Same(profile.path, chosen);
		});
	if (i != end(result)) {
		i->byDefault = true;
	}
	return result;
}

Found Find(const QString &folder) {
	const auto selected = QFileInfo(folder).canonicalFilePath();
	if (selected.isEmpty()) {
		return { .status = FindStatus::NotFound };
	}
	const auto isTdata = (QFileInfo(selected).fileName() == u"tdata"_q)
		&& IsTdata(selected);
	if (!isTdata && !IsTdata(selected + u"/tdata"_q)) {
		return { .status = FindStatus::NotFound };
	}
	const auto path = Normalized(isTdata
		? QFileInfo(selected).absolutePath()
		: selected);
	for (const auto &profile : List()) {
		if (Same(profile.path, path)) {
			return { .status = FindStatus::Duplicate };
		}
	}
	const auto result = Profile{ .name = FolderName(path), .path = path };
	return Running(result)
		? Found{ .status = FindStatus::Running }
		: Found{ .status = FindStatus::Success, .profile = result };
}

QString MakeFolder() {
	const auto base = MainPath() + u"profiles/"_q;
	auto index = 1;
	while (QFileInfo::exists(base + QString::number(index))) {
		++index;
	}
	const auto path = base + QString::number(index) + '/';
	return QDir().mkpath(path) ? Normalized(path) : QString();
}

bool Copy(const QString &from, const QString &to) {
	const auto source = Normalized(from) + u"tdata"_q;
	const auto partial = to + u"tdata.partial"_q;
	if (!to.startsWith(source + '/')
		&& CopyFolder(source, partial, QString())
		&& IsTdata(partial)
		&& QDir().rename(partial, to + u"tdata"_q)) {
		return true;
	}
	LOG(("Profiles Error: could not copy tdata."));
	QDir(partial).removeRecursively();
	QDir().rmdir(to);
	return false;
}

bool Add(const QString &name, const QString &path) {
	auto list = Read();
	list.push_back({ .name = name, .path = path });
	return Write(list);
}

bool Create(const QString &name) {
	const auto path = MakeFolder();
	return !path.isEmpty()
		&& QDir().mkpath(path + u"tdata"_q)
		&& Add(name, path);
}

bool Rename(const QString &path, const QString &name) {
	auto list = Read();
	const auto i = ranges::find(list, path, &Profile::path);
	if (i != end(list)) {
		i->name = name;
	} else {
		list.push_back({ .name = name, .path = path });
	}
	return Write(list);
}

QString RemovalPath(const Profile &profile) {
	const auto path = QDir::cleanPath(profile.path);
	const auto managed = Same(
		QFileInfo(path).absolutePath(),
		MainPath() + u"profiles"_q);
	return managed ? path : (path + u"/tdata"_q);
}

std::optional<QString> Remove(const Profile &profile) {
	const auto path = RemovalPath(profile);
	const auto inside = [&](const QString &other) {
		return Normalized(other).startsWith(Normalized(path));
	};
	if (profile.main || inside(MainPath()) || inside(cWorkingDir())) {
		return std::nullopt;
	}
	auto list = Read();
	for (const auto &other : list) {
		if (other.path != profile.path && inside(other.path)) {
			return std::nullopt;
		}
	}
	auto result = QString();
	const auto info = QFileInfo(path);
	if (info.isSymLink()) {
		if (!QFile::remove(path)) {
			return std::nullopt;
		}
	} else if (info.exists()) {
		auto aside = path + u".deleted"_q;
		for (auto i = 2; QFileInfo::exists(aside); ++i) {
			aside = path + u".deleted"_q + QString::number(i);
		}
		if (!QDir().rename(path, aside)) {
			LOG(("Profiles Error: could not take the folder aside."));
			return std::nullopt;
		}
		result = aside;
	}
	if (profile.byDefault) {
		QFile::remove(DefaultFilePath());
	}
	list.erase(
		ranges::remove(list, profile.path, &Profile::path),
		end(list));
	if (!Write(list)) {
		LOG(("Profiles Error: could not save the list after a removal."));
	}
	return result;
}

bool Erase(const QString &path) {
	return QDir(path).removeRecursively();
}

QString DefaultPath() {
	auto file = QFile(DefaultFilePath());
	if (!file.open(QIODevice::ReadOnly)) {
		return QString();
	}
	const auto path = QString::fromUtf8(file.readAll());
	return (!path.isEmpty()
		&& path.endsWith('/')
		&& QDir::isAbsolutePath(path)
		&& QFileInfo(path + u"tdata"_q).isDir())
		? path
		: QString();
}

bool SetDefault(const Profile &profile) {
	if (profile.main) {
		return !QFileInfo::exists(DefaultFilePath())
			|| QFile::remove(DefaultFilePath());
	}
	const auto listed = ranges::contains(
		Read(),
		profile.path,
		&Profile::path);
	if (!listed && !Add(profile.name, profile.path)) {
		return false;
	}
	const auto path = QDir(profile.path).absolutePath() + '/';
	const auto bytes = path.toUtf8();
	auto file = QSaveFile(DefaultFilePath());
	return QDir().mkpath(MainPath() + u"tdata"_q)
		&& file.open(QIODevice::WriteOnly)
		&& (file.write(bytes) == bytes.size())
		&& file.commit();
}

bool CopyAppearanceFiles(const QString &from, const QString &to) {
	const auto names = {
		u"custom_icons"_q,
		u"dictionaries"_q,
		u"emoji"_q,
		u"experimental_options.json"_q,
		u"fonts"_q,
		u"lock_avatar.jpg"_q,
		u"lock_background.jpg"_q,
		u"shortcuts-custom.json"_q,
	};
	for (const auto &name : names) {
		const auto source = from + '/' + name;
		if (QFileInfo::exists(source)
			&& !ReplaceWithCopy(source, to + '/' + name)) {
			LOG(("Profiles Error: could not copy '%1'.").arg(name));
			return false;
		}
	}
	return true;
}

bool Running(const Profile &profile) {
	const auto paths = {
		QDir(profile.path).absolutePath(),
		QFileInfo(profile.path).canonicalFilePath(),
	};
	for (const auto &path : paths) {
		const auto encoded = QFile::encodeName(path);
		char hash[33] = { 0 };
		hashMd5Hex(encoded.constData(), encoded.size(), hash);
		auto socket = QLocalSocket();
#if defined Q_OS_LINUX && QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
		socket.setSocketOptions(QLocalSocket::AbstractNamespaceOption);
#endif // Q_OS_LINUX && Qt >= 6.2.0
		socket.connectToServer(Platform::SingleInstanceLocalServerName(hash));
		if (socket.waitForConnected(1000)) {
			return true;
		}
	}
	return false;
}

bool Open(const Profile &profile) {
	if (!QFileInfo(profile.path).isDir()) {
		return false;
	}
#ifdef Q_OS_MAC
	const auto program = QCoreApplication::applicationFilePath();
#else // Q_OS_MAC
	const auto program = cExeDir() + cExeName();
#endif // Q_OS_MAC
	const auto arguments = (profile.main && DefaultPath().isEmpty())
		? QStringList()
		: QStringList{ u"-workdir"_q, profile.path };
	return QProcess::startDetached(program, arguments, profile.path);
}

} // namespace FreshProfiles

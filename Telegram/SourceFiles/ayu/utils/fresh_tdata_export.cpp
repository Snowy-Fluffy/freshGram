// This is the source code of freshGram.
#include "ayu/utils/fresh_tdata_export.h"

#include "base/random.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "mtproto/mtp_instance.h"
#include "mtproto/mtproto_auth_key.h"
#include "mtproto/mtproto_config.h"
#include "storage/details/storage_file_utilities.h"
#include "storage/details/storage_settings_scheme.h"
#include "storage/serialize_common.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QSaveFile>

namespace FreshTdataExport {
namespace {

using namespace Storage::details;

constexpr auto kFileVersion = qint32(5'000'000); // Telegram Desktop rejects files newer than itself
constexpr auto kWideIdsTag = ~quint64(0);
constexpr char kMagic[] = { 'T', 'D', 'F', '$' };

struct File {
	QString name;
	QByteArray bytes;
};

[[nodiscard]] QByteArray PrepareFile(
		const std::vector<QByteArray> &parts,
		qint32 version = kFileVersion) {
	auto data = QByteArray();
	{
		auto stream = QDataStream(&data, QIODevice::WriteOnly);
		stream.setVersion(QDataStream::Qt_5_1);
		for (const auto &part : parts) {
			stream << part;
		}
	}
	const auto size = int32(data.size());
	auto md5 = HashMd5();
	md5.feed(data.constData(), size);
	md5.feed(&size, sizeof(size));
	md5.feed(&version, sizeof(version));
	md5.feed(kMagic, sizeof(kMagic));

	auto result = QByteArray(kMagic, sizeof(kMagic));
	result.append(
		reinterpret_cast<const char*>(&version),
		sizeof(version));
	result.append(data);
	result.append(reinterpret_cast<const char*>(md5.result()), 16);
	return result;
}

[[nodiscard]] QByteArray SerializeAuthorization(
		UserId userId,
		const MTP::AuthKeyPtr &key) {
	auto result = QByteArray();
	auto stream = QDataStream(&result, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_1);
	stream
		<< kWideIdsTag
		<< quint64(userId.bare)
		<< qint32(key->dcId())
		<< qint32(1)
		<< qint32(key->dcId());
	key->write(stream);
	stream << qint32(0);
	return result;
}

[[nodiscard]] QString AccountFilePart(int index) {
	const auto name = (index > 0)
		? "data#" + QByteArray::number(index + 1)
		: QByteArray("data");
	Storage::FileKey hash[2] = { 0 };
	hashMd5(name.constData(), name.size(), hash);
	return ToFilePart(hash[0]);
}

[[nodiscard]] MTP::AuthKeyPtr MainKey(not_null<Main::Session*> session) {
	const auto keys = session->mtp().getKeysForWrite();
	const auto mainDcId = session->mtp().mainDcId();
	const auto key = ranges::find(keys, mainDcId, &MTP::AuthKey::dcId);
	return (key != end(keys)) ? *key : nullptr;
}

[[nodiscard]] std::vector<File> PrepareAccountFiles(
		not_null<Main::Session*> session,
		const MTP::AuthKeyPtr &authKey,
		const MTP::AuthKeyPtr &localKey,
		int index,
		qint32 version) {
	const auto authorization = SerializeAuthorization(
		session->userId(),
		authKey);
	auto mtp = EncryptedDescriptor(
		sizeof(quint32) + Serialize::bytearraySize(authorization));
	mtp.stream << quint32(dbiMtpAuthorization) << authorization;

	auto map = EncryptedDescriptor(0);

	const auto account = AccountFilePart(index);
	auto result = std::vector<File>();
	result.push_back({
		account + 's',
		PrepareFile({ PrepareEncrypted(mtp, localKey) }, version),
	});
	result.push_back({
		account + u"/maps"_q,
		PrepareFile({
			QByteArray(),
			QByteArray(),
			PrepareEncrypted(map, localKey),
		}, version),
	});
	if (session->mtp().isTestMode()) {
		const auto serialized = session->mtp().config().serialize();
		auto config = EncryptedDescriptor(
			Serialize::bytearraySize(serialized));
		config.stream << serialized;
		result.push_back({
			account + u"/configs"_q,
			PrepareFile({ PrepareEncrypted(config, localKey) }, version),
		});
	}
	return result;
}

[[nodiscard]] QByteArray PrepareInfo(
		const std::vector<qint32> &indices,
		qint32 active,
		const MTP::AuthKeyPtr &localKey) {
	auto info = EncryptedDescriptor((indices.size() + 2) * sizeof(qint32));
	info.stream << qint32(indices.size());
	for (const auto index : indices) {
		info.stream << index;
	}
	info.stream << active;
	return PrepareEncrypted(info, localKey);
}

[[nodiscard]] std::vector<File> PrepareFiles(
		const std::vector<not_null<Main::Session*>> &sessions,
		const QByteArray &passcode) {
	auto localKeyData = MTP::AuthKey::Data();
	base::RandomFill(localKeyData.data(), localKeyData.size());
	const auto localKey = std::make_shared<MTP::AuthKey>(localKeyData);

	auto salt = QByteArray(LocalEncryptSaltSize, Qt::Uninitialized);
	base::RandomFill(salt.data(), salt.size());
	auto wrapped = EncryptedDescriptor(MTP::AuthKey::kSize);
	localKey->write(wrapped.stream);

	auto result = std::vector<File>();
	auto indices = std::vector<qint32>();
	for (const auto &session : sessions) {
		const auto key = MainKey(session);
		if (!key) {
			LOG(("Export Error: no authorization key for the main dc."));
			return {};
		}
		const auto index = int(indices.size());
		auto files = PrepareAccountFiles(
			session,
			key,
			localKey,
			index,
			kFileVersion);
		ranges::move(files, std::back_inserter(result));
		indices.push_back(index);
	}
	result.push_back({
		u"key_datas"_q,
		PrepareFile({
			salt,
			PrepareEncrypted(wrapped, CreateLocalKey(passcode, salt)),
			PrepareInfo(indices, 0, localKey),
		}),
	});
	return result;
}

[[nodiscard]] quint64 ReadUserId(
		const QString &base,
		int index,
		const MTP::AuthKeyPtr &localKey) {
	FileReadDescriptor file;
	if (!ReadEncryptedFile(file, AccountFilePart(index), base, localKey)) {
		return 0;
	}
	auto blockId = quint32();
	auto serialized = QByteArray();
	file.stream >> blockId >> serialized;
	if (!CheckStreamStatus(file.stream) || blockId != dbiMtpAuthorization) {
		return 0;
	}
	auto stream = QDataStream(serialized);
	stream.setVersion(QDataStream::Qt_5_1);
	auto tag = quint64();
	auto userId = quint64();
	stream >> tag >> userId;
	return (stream.status() != QDataStream::Ok)
		? 0
		: (tag == kWideIdsTag)
		? userId
		: (tag >> 32);
}

[[nodiscard]] std::vector<qint32> ReadIndices(
		EncryptedDescriptor &info,
		qint32 &active) {
	auto count = qint32();
	info.stream >> count;
	if (!CheckStreamStatus(info.stream)
		|| count <= 0
		|| count > Main::Domain::kPremiumMaxAccounts) {
		return {};
	}
	auto result = std::vector<qint32>(count);
	for (auto &index : result) {
		info.stream >> index;
	}
	active = result.front();
	if (!info.stream.atEnd()) {
		info.stream >> active;
	}
	return CheckStreamStatus(info.stream)
		? result
		: std::vector<qint32>();
}

[[nodiscard]] bool ReplaceFile(const QString &path, const QByteArray &bytes) {
	{
		auto file = QSaveFile(path);
		if (!file.open(QIODevice::WriteOnly)
			|| !file.setPermissions(
				QFileDevice::ReadOwner | QFileDevice::WriteOwner)
			|| (file.write(bytes) != bytes.size())
			|| !file.commit()) {
			return false;
		}
	}
	auto check = QFile(path);
	return check.open(QIODevice::ReadOnly) && (check.readAll() == bytes);
}

[[nodiscard]] bool WriteFile(const QString &path, const QByteArray &bytes) {
	auto file = QFile(path);
	return file.open(QIODevice::WriteOnly | QIODevice::NewOnly)
		&& file.setPermissions(
			QFileDevice::ReadOwner | QFileDevice::WriteOwner)
		&& (file.write(bytes) == bytes.size())
		&& file.flush();
}

[[nodiscard]] bool PrepareFolder(const QString &path) {
	return QDir().mkpath(path)
		&& QFile::setPermissions(
			path,
			QFileDevice::ReadOwner
				| QFileDevice::WriteOwner
				| QFileDevice::ExeOwner);
}

} // namespace

QString TargetPath(const QString &folder) {
	return QDir(folder).absoluteFilePath(u"tdata"_q);
}

Result Export(
		const std::vector<not_null<Main::Session*>> &sessions,
		const QString &folder,
		const QByteArray &passcode) {
	Expects(!sessions.empty() && sessions.size() <= kMaxAccounts);

	const auto target = TargetPath(folder);
	const auto info = QFileInfo(target);
	if (info.isSymLink()
		|| (info.exists()
			&& (!info.isDir()
				|| !QDir(target).isEmpty(QDir::AllEntries
					| QDir::Hidden
					| QDir::System
					| QDir::NoDotAndDotDot)))) {
		return Result::AlreadyExists;
	}

	const auto files = PrepareFiles(sessions, passcode);
	if (files.empty()) {
		return Result::Failed;
	}
	auto success = PrepareFolder(target);
	for (const auto &file : files) {
		const auto path = target + '/' + file.name;
		success = success
			&& PrepareFolder(QFileInfo(path).absolutePath())
			&& WriteFile(path, file.bytes);
	}
	if (!success) {
		LOG(("Export Error: could not write tdata."));
		QDir(target).removeRecursively();
		return Result::Failed;
	}
	return Result::Success;
}

AccountsCount CountAccounts(const QString &tdata) {
	using Status = Storage::KeyFileStatus;
	const auto access = Storage::OpenKeyFile(tdata, QByteArray());
	if (access.status != Status::Opened) {
		return { .status = access.status };
	}
	const auto folder = tdata + '/';
	auto salt = QByteArray();
	auto key = QByteArray();
	auto encrypted = QByteArray();
	auto active = qint32();
	FileReadDescriptor file;
	EncryptedDescriptor info;
	if (!ReadFile(file, u"key_data"_q, folder)) {
		return { .status = Status::Unreadable };
	}
	file.stream >> salt >> key >> encrypted;
	if (!CheckStreamStatus(file.stream)
		|| !DecryptLocal(info, encrypted, access.localKey)) {
		return { .status = Status::Unreadable };
	}
	auto users = base::flat_set<quint64>();
	for (const auto index : ReadIndices(info, active)) {
		if (const auto id = ReadUserId(folder, index, access.localKey)) {
			users.emplace(id);
		}
	}
	return { .status = Status::Opened, .count = int(users.size()) };
}

AddResult AddAccount(
		not_null<Main::Session*> session,
		const QString &tdata,
		const MTP::AuthKeyPtr &localKey) {
	const auto base = tdata + '/';
	const auto authKey = MainKey(session);
	if (!authKey) {
		LOG(("Export Error: no authorization key for the main dc."));
		return AddResult::Failed;
	}
	if (!localKey) {
		if (QFileInfo::exists(base + AccountFilePart(0))) {
			LOG(("Export Error: account data without a key file."));
			return AddResult::Failed;
		}
		for (const auto &file : PrepareFiles({ session }, QByteArray())) {
			const auto path = base + file.name;
			if (!PrepareFolder(QFileInfo(path).absolutePath())
				|| !ReplaceFile(path, file.bytes)) {
				LOG(("Export Error: could not write a new tdata."));
				return AddResult::Failed;
			}
		}
		return AddResult::Success;
	}

	FileReadDescriptor file;
	if (!ReadFile(file, u"key_data"_q, base)) {
		return AddResult::Failed;
	}
	auto parts = std::vector<QByteArray>();
	while (!file.stream.atEnd()) {
		auto part = QByteArray();
		file.stream >> part;
		if (!CheckStreamStatus(file.stream)) {
			return AddResult::Failed;
		}
		parts.push_back(std::move(part));
	}
	EncryptedDescriptor info;
	if (parts.size() < 3 || !DecryptLocal(info, parts[2], localKey)) {
		return AddResult::Failed;
	}
	auto active = qint32();
	auto indices = ReadIndices(info, active);
	if (indices.empty()) {
		return AddResult::Failed;
	}
	for (const auto index : indices) {
		if (ReadUserId(base, index, localKey) == session->userId().bare) {
			return AddResult::Duplicate;
		}
	}
	auto index = 0;
	while (ranges::contains(indices, index)) {
		++index;
	}
	if (int(indices.size()) >= Main::Domain::kPremiumMaxAccounts
		|| index >= Main::Domain::kPremiumMaxAccounts) {
		return AddResult::Full;
	}

	const auto config = base + AccountFilePart(index) + u"/config"_q;
	for (const auto suffix : { 's', '0', '1' }) {
		const auto stale = config + suffix;
		if (QFileInfo::exists(stale) && !QFile::remove(stale)) {
			return AddResult::Failed;
		}
	}
	const auto files = PrepareAccountFiles(
		session,
		authKey,
		localKey,
		index,
		file.version);
	for (const auto &entry : files) {
		const auto path = base + entry.name;
		if (!PrepareFolder(QFileInfo(path).absolutePath())
			|| !ReplaceFile(path, entry.bytes)) {
			LOG(("Export Error: could not write the account files."));
			return AddResult::Failed;
		}
	}

	// The key file lists the accounts, so writing it last commits the move.
	indices.push_back(index);
	parts[2] = PrepareInfo(indices, active, localKey);
	if (!ReplaceFile(
			base + u"key_datas"_q,
			PrepareFile(parts, file.version))) {
		LOG(("Export Error: could not write the key file."));
		return AddResult::Failed;
	}
	return AddResult::Success;
}

} // namespace FreshTdataExport

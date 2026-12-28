// This is the source code of freshGram.
#include "storage/details/storage_passcode_kdf.h"

#include "mtproto/mtproto_auth_key.h"

#include <QtCore/QDataStream>

namespace Storage {
namespace {

using details::PasscodeKdf;

constexpr auto kMagic = quint32(0x314B4746); // "FGK1"
constexpr auto kMaximumMemoryKiB = quint32(256 * 1024);
constexpr auto kMaximumTime = quint32(4);

} // namespace

bool PasscodeKdfArgon2Supported() {
	return details::DefaultPasscodeKdf().kind
		== details::kPasscodeKdfArgon2id;
}

PasscodeKdf PasscodeKdfFor(PasscodeKdfLevel level) {
	if (level == PasscodeKdfLevel::Maximum) {
		return {
			.kind = details::kPasscodeKdfArgon2id,
			.memory = kMaximumMemoryKiB,
			.time = kMaximumTime,
			.parallel = 1,
		};
	}
	return details::DefaultPasscodeKdf();
}

PasscodeKdfLevel PasscodeKdfLevelOf(const PasscodeKdf &kdf) {
	return (kdf.kind != details::kPasscodeKdfArgon2id)
		? PasscodeKdfLevel::Standard
		: (kdf.memory >= kMaximumMemoryKiB)
		? PasscodeKdfLevel::Maximum
		: PasscodeKdfLevel::Strong;
}

QByteArray SerializePasscodeKdf(const PasscodeKdf &kdf) {
	if (!kdf.kind) {
		return QByteArray();
	}
	auto result = QByteArray();
	auto stream = QDataStream(&result, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_1);
	stream
		<< kMagic
		<< kdf.kind
		<< kdf.memory
		<< kdf.time
		<< kdf.parallel;
	return result;
}

bool HasPasscodeKdfMagic(const QByteArray &data) {
	auto stream = QDataStream(data);
	stream.setVersion(QDataStream::Qt_5_1);
	auto magic = quint32();
	stream >> magic;
	return (stream.status() == QDataStream::Ok) && (magic == kMagic);
}

std::optional<PasscodeKdf> DeserializePasscodeKdf(const QByteArray &data) {
	if (data.isEmpty()) {
		return PasscodeKdf();
	}
	auto stream = QDataStream(data);
	stream.setVersion(QDataStream::Qt_5_1);
	auto magic = quint32();
	auto result = PasscodeKdf();
	stream
		>> magic
		>> result.kind
		>> result.memory
		>> result.time
		>> result.parallel;
	if (stream.status() != QDataStream::Ok
		|| magic != kMagic
		|| !result.costWithinLimits()
		|| !result.valid()) {
		return std::nullopt;
	}
	return result;
}

MTP::AuthKeyPtr DerivePasscodeKey(
		const QByteArray &passcode,
		const QByteArray &salt,
		const PasscodeKdf &kdf) {
	return (passcode.isEmpty() || !kdf.kind)
		? details::CreateLocalKey(passcode, salt)
		: details::CreatePasscodeKey(passcode, salt, kdf);
}

} // namespace Storage

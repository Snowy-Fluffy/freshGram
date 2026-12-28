// This is the source code of freshGram.
#pragma once

#include "storage/details/storage_file_utilities.h"

namespace Storage::details {

[[nodiscard]] inline bool operator==(
		const PasscodeKdf &a,
		const PasscodeKdf &b) {
	return (a.kind == b.kind)
		&& (a.memory == b.memory)
		&& (a.time == b.time)
		&& (a.parallel == b.parallel);
}

} // namespace Storage::details

namespace Storage {

// Standard is only reported for the wraps made without Argon2id.
enum class PasscodeKdfLevel : uchar {
	Standard,
	Strong,
	Maximum,
};

[[nodiscard]] bool PasscodeKdfArgon2Supported();
[[nodiscard]] details::PasscodeKdf PasscodeKdfFor(PasscodeKdfLevel level);
[[nodiscard]] PasscodeKdfLevel PasscodeKdfLevelOf(
	const details::PasscodeKdf &kdf);

// Empty for PBKDF2, which has the zero kind, so old files keep their layout.
[[nodiscard]] QByteArray SerializePasscodeKdf(
	const details::PasscodeKdf &kdf);
[[nodiscard]] bool HasPasscodeKdfMagic(const QByteArray &data);
[[nodiscard]] std::optional<details::PasscodeKdf> DeserializePasscodeKdf(
	const QByteArray &data);

// Thread safe. Returns nullptr when the KDF is not available.
[[nodiscard]] MTP::AuthKeyPtr DerivePasscodeKey(
	const QByteArray &passcode,
	const QByteArray &salt,
	const details::PasscodeKdf &kdf);

} // namespace Storage

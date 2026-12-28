// This is the source code of freshGram.
#pragma once

namespace Ui {
struct PreparedList;
} // namespace Ui

namespace FreshFilename {

[[nodiscard]] bool CanRandomize(
	const Ui::PreparedList &list,
	bool compressed);

void Randomize(Ui::PreparedList &list);

} // namespace FreshFilename

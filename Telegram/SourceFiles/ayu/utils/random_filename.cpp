// This is the source code of freshGram.
#include "ayu/utils/random_filename.h"

#include "base/random.h"
#include "core/mime_type.h"
#include "ui/chat/attach/attach_prepare.h"

#include <QtCore/QFileInfo>

namespace FreshFilename {
namespace {

[[nodiscard]] QString ExtensionOf(const Ui::PreparedFile &file) {
	const auto name = file.displayName.isEmpty()
		? QFileInfo(file.path).fileName()
		: file.displayName;
	const auto info = QFileInfo(name);
	const auto suffix = info.suffix();
	if (!suffix.isEmpty()) {
		const auto tar = info.completeBaseName().endsWith(
			u".tar"_q,
			Qt::CaseInsensitive);
		return (tar ? u".tar."_q : u"."_q) + suffix;
	} else if (!name.isEmpty()) {
		return QString();
	} else if (file.content.isEmpty()) {
		return u".png"_q; // a pasted image is uploaded as PNG
	}
	const auto patterns = Core::MimeTypeForData(file.content).globPatterns();
	return patterns.isEmpty()
		? QString()
		: QString(patterns.front()).remove(QChar('*'));
}

} // namespace

bool CanRandomize(const Ui::PreparedList &list, bool compressed) {
	return ranges::any_of(list.files, [&](const Ui::PreparedFile &file) {
		// A compressed photo is uploaded without any filename.
		return !compressed || (file.type != Ui::PreparedFile::Type::Photo);
	});
}

void Randomize(Ui::PreparedList &list) {
	for (auto &file : list.files) {
		const auto random = base::RandomValue<uint64>();
		file.displayName = u"%1"_q.arg(random, 16, 16, QChar('0'))
			+ ExtensionOf(file);
	}
}

} // namespace FreshFilename

#pragma once

#include "ayu/data/save_exclusions.h"

namespace Window {
class SessionController;
} // namespace Window

namespace AyuUi {

void ShowSaveExclusionsBox(
	not_null<Window::SessionController*> controller,
	FreshExclusions::Kind kind);

} // namespace AyuUi

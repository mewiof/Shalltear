#pragma once

#include <cstdlib>

namespace Shalltear::Platform {

	inline bool HasDisplay() {
		for (const char* name : {"DISPLAY", "WAYLAND_DISPLAY"}) {
			if (const char* value = std::getenv(name); value && *value) {
				return true;
			}
		}
		return false;
	}

} // namespace Shalltear::Platform

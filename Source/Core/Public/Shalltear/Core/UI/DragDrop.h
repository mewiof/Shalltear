#pragma once

#include "Shalltear/Core/Reflection/Variant.h"
#include "Shalltear/Core/StringHash.h"
#include "Shalltear/Core/Types.h"

#include <vector>

namespace Shalltear::UI {

	inline constexpr StringHash FilesPayload = "Files"_hash;

	struct DragPayload {
		StringHash type{};
		Variant data;
		str display;
		// set for FilesPayload, empty on Web until dropped
		std::vector<str> files;
	};

} // namespace Shalltear::UI

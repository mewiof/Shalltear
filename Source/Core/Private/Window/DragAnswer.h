#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear::WindowInternal {

	enum class DragAnswer : u8 {
		None = 0,
		Refused,
		Accepted,
	};

} // namespace Shalltear::WindowInternal

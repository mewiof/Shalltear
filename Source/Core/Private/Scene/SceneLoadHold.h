#pragma once

#include "Shalltear/Core/Types.h"

namespace Shalltear::SceneInternal {

	// async load is done once count() is 0
	void SetPendingLoadWork(u32 (*count)());

} // namespace Shalltear::SceneInternal

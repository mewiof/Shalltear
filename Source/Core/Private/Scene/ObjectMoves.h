#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear {

	class SceneObject;

	namespace SceneInternal {

		// call again after each move
		SHALLTEAR_CORE_API void WatchMove(const SceneObject& object);

		// object ids, valid until next move
		SHALLTEAR_CORE_API std::span<const u64> GetMovedObjects();
		SHALLTEAR_CORE_API void ClearMovedObjects();

	} // namespace SceneInternal

} // namespace Shalltear

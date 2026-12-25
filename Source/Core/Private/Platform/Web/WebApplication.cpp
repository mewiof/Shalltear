#include "Shalltear/Core/Application.h"

#include "Platform/Services.h"

namespace Shalltear {

	bool Platform::Services::FinishActivity() {
		return false;
	}

	NativeApplicationHandle Application::GetNativeHandle() {
		return {};
	}

} // namespace Shalltear

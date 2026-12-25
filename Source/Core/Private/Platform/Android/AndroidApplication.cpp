#include "Shalltear/Core/Application.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/Services.h"

namespace Shalltear {

	bool Platform::Services::FinishActivity() {
		const auto finish = Android::GetBridge().GetHooks().finishActivity;
		if (finish) {
			finish();
		}
		return finish != nullptr;
	}

	NativeApplicationHandle Application::GetNativeHandle() {
		return {Android::GetVM(), Android::GetBridge().GetActivity(), Android::GetClassLoader()};
	}

} // namespace Shalltear

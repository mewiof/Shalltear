#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Types.h"

#include <functional>
#include <span>

namespace Shalltear {

	class Window;

	struct FileDialogFilter {
		str name;
		// like "png" (empty = all files)
		Vector<str> extensions;
	};

	struct FileDialogDesc {
		str title;
		// offered types (other files can still be chosen)
		Vector<FileDialogFilter> filters;
		str folder;
		// suggested by save dialogs ("untitled" when empty)
		str fileName;
		bool multiple = false;
		// focused window when null
		Handle<Window> window;
	};

	// called at EndFrame (no paths when cancelled), dropped with its window/module
	using FileDialogClosed = std::function<void(std::span<const str> paths)>;

	// one at a time, false when nothing was shown
	namespace FileDialogs {

		// paths of copies on Android/Web (valid until exit)
		SHALLTEAR_CORE_API bool ShowOpen(const FileDialogDesc& desc, FileDialogClosed onClosed);

		// write file inside onClosed (sent on right after on Android/Web)
		SHALLTEAR_CORE_API bool ShowSave(const FileDialogDesc& desc, FileDialogClosed onClosed);

		// false on Android/Web
		SHALLTEAR_CORE_API bool ShowFolder(const FileDialogDesc& desc, FileDialogClosed onClosed);

	} // namespace FileDialogs

} // namespace Shalltear

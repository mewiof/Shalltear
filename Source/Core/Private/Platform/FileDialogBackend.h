#pragma once

#include "Shalltear/Core/NativeWindow.h"
#include "Shalltear/Core/Types.h"

#include <string_view>
#include <vector>

namespace Shalltear {

	enum class FileDialogKind : u8 {
		Open = 0,
		Save,
		Folder,
	};

	struct FileDialogRequest {
		struct Filter {
			str name;
			std::vector<str> extensions;
		};

		FileDialogKind kind = FileDialogKind::Open;
		str title;
		std::vector<Filter> filters;
		str folder;
		str fileName;
		bool multiple = false;
		NativeWindowHandle owner;

		str WithExtension(std::string_view name) const;
		// like ".png,.jpg" (empty = all files)
		str JoinExtensions() const;
	};

	struct FileDialogResult {
		std::vector<str> paths;
		str error;
	};

	struct FileDialogBackend {
		bool (*show)(const FileDialogRequest& request, str& outError) = nullptr;
		bool (*poll)(FileDialogResult& out) = nullptr;
		// path of a save, once onClosed returned
		void (*deliver)(const str& path) = nullptr;
		void (*abandon)() = nullptr;
	};

} // namespace Shalltear

namespace Shalltear::Platform {

	const FileDialogBackend& GetFileDialogBackend();

} // namespace Shalltear::Platform

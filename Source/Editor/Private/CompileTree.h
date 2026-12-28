#pragma once

#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/CppToolchain.h"
#include "Shalltear/Editor/EditorAPI.h"

#include <span>
#include <string_view>

namespace Shalltear::CompileTree {

	struct Inputs {
		str folder;
		str sourceFolder;
		CppToolchain::ToolInfo compiler;
		str toolchainFile;

		// NAME=VALUE or NAME:TYPE=VALUE
		std::span<const str> definitions;
	};

	Inputs MakeScriptInputs(const str& projectPath, std::string_view configName, const CppToolchain::ToolchainInfo& toolchain);

	str ReadCacheEntry(const str& folder, std::string_view key);

	// CMake can't change these inputs in a configured tree
	SHALLTEAR_EDITOR_API bool IsStale(const Inputs& inputs, str* outReason = nullptr);

	// for the configure command line (read back by IsStale)
	SHALLTEAR_EDITOR_API str MakeStampArgument(const Inputs& inputs);

	// outMessage: error on false, else a note (may be empty)
	SHALLTEAR_EDITOR_API bool Remove(const str& folder, str& outMessage);
	SHALLTEAR_EDITOR_API bool RemoveStale(const Inputs& inputs, str& outMessage);

} // namespace Shalltear::CompileTree

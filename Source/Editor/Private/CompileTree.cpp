#include "CompileTree.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringHash.h"

#include "Shalltear/Editor/ScriptProjectOps.h"

#include "CppToolchainInternal.h"
#include "Platform/EditorPlatform.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <system_error>
#include <utility>

namespace Shalltear::CompileTree {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view StampEntry = "SHALLTEAR_TOOLCHAIN_STAMP";
		constexpr std::string_view ToolchainFileEntry = "CMAKE_TOOLCHAIN_FILE";

		str ReadText(const fs::path& file) {
			return FileSystem::ReadTextFile(Path(file.generic_string()), MemTag::Editor);
		}

		str FindEntry(const str& cache, std::string_view key) {
			const str needle = str(key) + ":";
			size_t at = cache.find(needle);
			while (at != str::npos && at != 0 && cache[at - 1] != '\n') {
				at = cache.find(needle, at + needle.size());
			}
			const size_t equals = at == str::npos ? str::npos : cache.find('=', at + needle.size());
			if (equals == str::npos) {
				return {};
			}
			const size_t end = std::min(cache.find_first_of("\r\n", equals), cache.size());
			return cache.substr(equals + 1, end - equals - 1);
		}

		str FindQuoted(const str& text, std::string_view before) {
			const size_t at = text.find(before);
			if (at == str::npos) {
				return {};
			}
			const size_t begin = at + before.size();
			const size_t end = text.find('"', begin);
			return end == str::npos ? str() : text.substr(begin, end - begin);
		}

		str Normalized(const str& path) {
			str generic = fs::path(path).lexically_normal().generic_string();
			while (generic.size() > 1 && generic.back() == '/') {
				generic.pop_back();
			}
			return generic;
		}

		// same rule as CMake's (links, case, short names)
		bool IsSamePath(const str& a, const str& b) {
			std::error_code ec;
			return Normalized(a) == Normalized(b) || fs::equivalent(fs::path(a), fs::path(b), ec);
		}

		str VersionNumber(std::string_view line) {
			constexpr std::string_view Word = "version ";
			const size_t at = line.find(Word);
			if (at == std::string_view::npos) {
				return {};
			}
			const std::string_view rest = line.substr(at + Word.size());
			return str(rest.substr(0, rest.find_first_not_of("0123456789.")));
		}

		str NameOf(const str& definition) {
			return definition.substr(0, definition.find_first_of(":="));
		}

		str ToolchainFileOf(const Inputs& inputs) {
			str file = inputs.toolchainFile;
			for (const str& definition : inputs.definitions) {
				if (NameOf(definition) == ToolchainFileEntry) {
					file = definition.substr(definition.find('=') + 1);
				}
			}
			// relative to source folder, as in CMake
			return file.empty() ? file : (fs::path(inputs.sourceFolder) / file).generic_string();
		}

		str ReadToolchain(const str& toolchainFile) {
			if (toolchainFile.empty()) {
				return {};
			}
			const fs::path file(toolchainFile);
			const str script = ReadText(file);
			Vector<fs::path> named{GetMemoryResource(MemTag::Editor)};
			std::error_code ec;
			for (fs::directory_iterator it(file.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
				std::error_code typeError;
				if (it->is_regular_file(typeError) && script.find(it->path().filename().generic_string()) != str::npos) {
					named.push_back(it->path());
				}
			}
			std::sort(named.begin(), named.end());
			str text = script;
			for (const fs::path& path : named) {
				text += "\n" + ReadText(path);
			}
			return text;
		}

		str Stamp(const str& toolchain) {
			return std::format("{:016x}", StringHash(std::string_view(toolchain)).GetValue());
		}

	} // anonymous namespace

	Inputs MakeScriptInputs(const str& projectPath, std::string_view configName, const CppToolchain::ToolchainInfo& toolchain) {
		Inputs inputs;
		inputs.folder = ScriptProjectOps::GetCompileDirectory(projectPath, configName);
		inputs.sourceFolder = projectPath;
		inputs.compiler = toolchain.compiler;
		inputs.toolchainFile = toolchain.sdkToolchainFile;
		return inputs;
	}

	str ReadCacheEntry(const str& folder, std::string_view key) {
		return FindEntry(ReadText(fs::path(folder) / "CMakeCache.txt"), key);
	}

	bool IsStale(const Inputs& inputs, str* outReason) {
		auto stale = [outReason](str reason) {
			if (outReason) {
				*outReason = std::move(reason);
			}
			return true;
		};
		auto changed = [&stale](std::string_view key, const str& recorded) {
			return stale(std::format("{} was '{}'", key, recorded));
		};

		std::error_code ec;
		const fs::path folder(inputs.folder);
		if (!fs::is_directory(folder, ec) || fs::is_empty(folder, ec)) {
			return false;
		}
		const str cache = ReadText(folder / "CMakeCache.txt");
		if (cache.empty()) {
			return stale("no CMakeCache.txt");
		}

		const std::pair<std::string_view, const str&> places[] = {{"CMAKE_CACHEFILE_DIR", inputs.folder}, {"CMAKE_HOME_DIRECTORY", inputs.sourceFolder}};
		for (const auto& [key, wanted] : places) {
			const str recorded = FindEntry(cache, key);
			if (!IsSamePath(recorded, wanted)) {
				return changed(key, recorded);
			}
		}

		const str toolchainFile = ToolchainFileOf(inputs);
		const str toolchain = ReadToolchain(toolchainFile);
		const str compiler = Normalized(inputs.compiler.path);
		auto isOther = [&compiler](const str& recorded) {
			return !compiler.empty() && fs::path(recorded).is_absolute() && Normalized(recorded) != compiler;
		};
		if (const str recorded = FindEntry(cache, "CMAKE_CXX_COMPILER"); isOther(recorded)) {
			return changed("CMAKE_CXX_COMPILER", recorded);
		}

		// damn CMake ignores a changed cache for these records
		for (fs::directory_iterator it(folder / "CMakeFiles", ec), end; !ec && it != end; it.increment(ec)) {
			const str system = ReadText(it->path() / "CMakeSystem.cmake");
			const str usedFile = FindQuoted(system, "\ninclude(\"");
			if (!system.empty() && !IsSamePath(usedFile, toolchainFile)) {
				return changed(ToolchainFileEntry, usedFile);
			}
			const str record = ReadText(it->path() / "CMakeCXXCompiler.cmake");
			if (const str used = FindQuoted(record, "set(CMAKE_CXX_COMPILER \""); isOther(used)) {
				return changed("CMAKE_CXX_COMPILER", used);
			}
			const str usedVersion = FindQuoted(record, "set(CMAKE_CXX_COMPILER_VERSION \"");
			if (usedVersion.empty() || compiler.empty()) {
				continue;
			}
			const str version = VersionNumber(inputs.compiler.version.empty() ? CppToolchainInternal::ProbeVersion(inputs.compiler.path) : inputs.compiler.version);
			if (!version.empty() && usedVersion != version) {
				return changed("CMAKE_CXX_COMPILER_VERSION", usedVersion);
			}
		}

		if (const str stamp = FindEntry(cache, StampEntry); !stamp.empty() && stamp != Stamp(toolchain)) {
			return stale("its toolchain file changed");
		}
		for (const str& definition : inputs.definitions) {
			const size_t equals = definition.find('=');
			const str name = NameOf(definition);
			if (equals == str::npos || name == ToolchainFileEntry || toolchain.find(name) == str::npos) {
				continue;
			}
			const str recorded = FindEntry(cache, name);
			if (Normalized(recorded) != Normalized(definition.substr(equals + 1))) {
				return changed(name, recorded);
			}
		}
		return false;
	}

	str MakeStampArgument(const Inputs& inputs) {
		const str toolchainFile = ToolchainFileOf(inputs);
		return toolchainFile.empty() ? str() : std::format(" -D{}={}", StampEntry, Stamp(ReadToolchain(toolchainFile)));
	}

	bool Remove(const str& folder, str& outMessage) {
		outMessage.clear();
		str error;
		if (EditorPlatform::RemoveTree(folder, error)) {
			return true;
		}
		// empty folders are fine (a shell's working directory can't be removed)
		std::error_code ec;
		for (fs::recursive_directory_iterator it(fs::path(folder), ec), end; !ec && it != end; it.increment(ec)) {
			std::error_code entryError;
			if (!it->is_directory(entryError)) {
				outMessage = std::format("couldn't remove '{}' ({}). Close programs that use it", it->path().generic_string(), error);
				return false;
			}
		}
		return true;
	}

	bool RemoveStale(const Inputs& inputs, str& outMessage) {
		outMessage.clear();
		str reason;
		if (!IsStale(inputs, &reason)) {
			return true;
		}
		if (!Remove(inputs.folder, outMessage)) {
			return false;
		}
		outMessage = std::format("'{}' was configured for another toolchain or folder ({}). Configuring it fresh", inputs.folder, reason);
		return true;
	}

} // namespace Shalltear::CompileTree

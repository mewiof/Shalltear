#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/StringUtil.h"

#include "CompileTree.h"
#include "Platform/EditorPlatform.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	void Write(const fs::path& file, std::string_view text) {
		std::error_code ec;
		fs::create_directories(file.parent_path(), ec);
		std::ofstream stream(file, std::ios::binary | std::ios::trunc);
		stream << text;
	}

	class ScratchFolderTest : public ::testing::Test {
	protected:
		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / std::format("shalltear_tree_{}_{}", stamp, counter.fetch_add(1));
			fs::create_directories(_root);
		}

		void TearDown() override {
			str error;
			EXPECT_TRUE(EditorPlatform::RemoveTree(_root.generic_string(), error)) << error;
		}

		str At(std::string_view relative) const { return (_root / relative).generic_string(); }

		fs::path _root;
	};

	class CompileTreeTest : public ScratchFolderTest {
	protected:
		void SetUp() override {
			ScratchFolderTest::SetUp();
			Write(_root / "Engine/Toolchains/Phone.cmake",
				  "file(READ \"${CMAKE_CURRENT_LIST_DIR}/PhoneVersions.json\" versions)\nset(PHONE_ABI \"${PHONE_ABI}\" CACHE STRING \"\")\n");
			Write(_root / "Engine/Toolchains/PhoneVersions.json", "{ \"sdk\": 1 }");
			Write(_root / "Engine/Toolchains/Tablet.cmake", "set(TABLET ON)");
			fs::create_directories(_root / "Engine/Toolchains/versions");
			_definitions = {"PHONE_ABI=arm64", "GAME_MEMORY=2048"};
			_inputs.folder = At("Game/Library/Compile");
			_inputs.sourceFolder = At("Game");
			_inputs.compiler.path = At("Engine/bin/clang++");
			_inputs.compiler.version = "clang version 23.1.1 (https://example.com/llvm 6dfe1677)";
			_inputs.toolchainFile = At("Engine/Toolchains/Phone.cmake");
			_inputs.definitions = _definitions;
			Configure();
		}

		void Configure() {
			str cache = "# This is the CMakeCache file.\n//Path to a program.\nCMAKE_CXX_COMPILER_AR:FILEPATH=" + At("Other/ar") +
						"\nCMAKE_CXX_COMPILER:UNINITIALIZED=" + _inputs.compiler.path + "\nCMAKE_CACHEFILE_DIR:INTERNAL=" + _inputs.folder +
						"\nCMAKE_HOME_DIRECTORY:INTERNAL=" + _inputs.sourceFolder + "\nLAST_PHONE_ABI:STRING=mips\n";
			for (const str& definition : _definitions) {
				const size_t equals = definition.find('=');
				cache += definition.substr(0, equals) + ":STRING" + definition.substr(equals) + "\n";
			}
			if (const str stamp = CompileTree::MakeStampArgument(_inputs); !stamp.empty()) {
				const str entry = stamp.substr(str(" -D").size());
				const size_t equals = entry.find('=');
				cache += entry.substr(0, equals) + ":UNINITIALIZED" + entry.substr(equals) + "\n";
			}
			Write(fs::path(_inputs.folder) / "CMakeCache.txt", cache);
			Write(fs::path(_inputs.folder) / "CMakeFiles/TargetDirectories.txt", "x");
			fs::create_directories(_inputs.folder + "/CMakeFiles/pkgRedirects");
			WriteRecords("23.1.1");
		}

		void WriteRecords(std::string_view version) {
			const fs::path records = fs::path(_inputs.folder) / "CMakeFiles/4.2.0";
			Write(records / "CMakeSystem.cmake", "set(CMAKE_HOST_SYSTEM \"Host\")\n\n" +
													 (_inputs.toolchainFile.empty() ? str() : "include(\"" + _inputs.toolchainFile + "\")\n") +
													 "\nset(CMAKE_SYSTEM \"Phone-1\")\n");
			Write(records / "CMakeCXXCompiler.cmake",
				  "set(CMAKE_CXX_COMPILER \"" + _inputs.compiler.path + "\")\nset(CMAKE_CXX_COMPILER_ARG1 \"\")\nset(CMAKE_CXX_COMPILER_VERSION \"" + str(version) + "\")\n");
		}

		void ReplaceInCache(const str& from, const str& to) {
			const fs::path file = fs::path(_inputs.folder) / "CMakeCache.txt";
			std::ifstream stream(file, std::ios::binary);
			const str text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
			stream.close();
			ASSERT_NE(text.find(from), str::npos) << from;
			Write(file, StringUtil::Replace(text, from, to));
		}

		str Reason() const {
			str reason;
			return CompileTree::IsStale(_inputs, &reason) ? reason : str("not stale");
		}

		Vector<str> _definitions{GetMemoryResource(MemTag::Editor)};
		CompileTree::Inputs _inputs;
	};

	using RemoveTreeTest = ScratchFolderTest;

} // namespace

TEST_F(CompileTreeTest, UnchangedInputsAreNotStale) {
	EXPECT_EQ(Reason(), "not stale");
	EXPECT_FALSE(CompileTree::IsStale(_inputs));
}

TEST_F(CompileTreeTest, AbsentTreeIsNotStale) {
	_inputs.folder = At("Game/Library/None");
	EXPECT_EQ(Reason(), "not stale");
	fs::create_directories(_inputs.folder);
	EXPECT_EQ(Reason(), "not stale");
}

TEST_F(CompileTreeTest, TreeWithoutCacheIsStale) {
	fs::remove(fs::path(_inputs.folder) / "CMakeCache.txt");
	EXPECT_EQ(Reason(), "no CMakeCache.txt");
}

TEST_F(CompileTreeTest, CacheCutShortIsStale) {
	Write(fs::path(_inputs.folder) / "CMakeCache.txt", "# This is the CMakeCache file.\nCMAKE_CXX_COMP");
	EXPECT_EQ(Reason(), "CMAKE_CACHEFILE_DIR was ''");
}

TEST_F(CompileTreeTest, MovedTreeIsStale) {
	fs::rename(_root / "Game", _root / "Renamed");
	const str old = _inputs.folder;
	_inputs.folder = At("Renamed/Library/Compile");
	_inputs.sourceFolder = At("Renamed");
	EXPECT_EQ(Reason(), "CMAKE_CACHEFILE_DIR was '" + old + "'");
}

TEST_F(CompileTreeTest, CopiedTreeIsStale) {
	fs::copy(_root / "Game", _root / "Copy", fs::copy_options::recursive);
	const str old = _inputs.folder;
	_inputs.folder = At("Copy/Library/Compile");
	_inputs.sourceFolder = At("Copy");
	EXPECT_EQ(Reason(), "CMAKE_CACHEFILE_DIR was '" + old + "'");
}

TEST_F(CompileTreeTest, TreeFromOtherSystemIsStale) {
	for (const char* folder : {"/home/me/Game/Library/Compile", "C:/Users/me/Game/Library/Compile"}) {
		Configure();
		ReplaceInCache("CMAKE_CACHEFILE_DIR:INTERNAL=" + _inputs.folder, str("CMAKE_CACHEFILE_DIR:INTERNAL=") + folder);
		EXPECT_EQ(Reason(), str("CMAKE_CACHEFILE_DIR was '") + folder + "'");
	}
}

TEST_F(CompileTreeTest, OtherSourceFolderIsStale) {
	const str old = _inputs.sourceFolder;
	_inputs.sourceFolder = At("Game/Library");
	EXPECT_EQ(Reason(), "CMAKE_HOME_DIRECTORY was '" + old + "'");
}

TEST_F(CompileTreeTest, SameFolderThroughLinkIsNotStale) {
	if (!TestPlatform::MakeFolderLink(At("Link"), At("Game"))) {
		GTEST_SKIP() << "folder links can't be made here";
	}
	_inputs.folder = At("Link/Library/Compile");
	_inputs.sourceFolder = At("Link") + "/";
	EXPECT_EQ(Reason(), "not stale");
}

TEST_F(CompileTreeTest, OtherCompilerIsStale) {
	const str old = _inputs.compiler.path;
	_inputs.compiler.path = At("NewEngine/bin/clang++");
	EXPECT_EQ(Reason(), "CMAKE_CXX_COMPILER was '" + old + "'");
	ReplaceInCache(old, _inputs.compiler.path);
	EXPECT_EQ(Reason(), "CMAKE_CXX_COMPILER was '" + old + "'");
}

TEST_F(CompileTreeTest, CompilerNamedWithoutFolderIsNotStale) {
	ReplaceInCache("CMAKE_CXX_COMPILER:UNINITIALIZED=" + _inputs.compiler.path, "CMAKE_CXX_COMPILER:STRING=clang++");
	EXPECT_EQ(Reason(), "not stale");
}

TEST_F(CompileTreeTest, CompilerOfToolchainFileIsNotCompared) {
	_inputs.compiler = {};
	EXPECT_EQ(Reason(), "not stale");
}

TEST_F(CompileTreeTest, OtherCompilerVersionIsStale) {
	WriteRecords("22.1.8");
	EXPECT_EQ(Reason(), "CMAKE_CXX_COMPILER_VERSION was '22.1.8'");
	WriteRecords("23.1.10");
	EXPECT_EQ(Reason(), "CMAKE_CXX_COMPILER_VERSION was '23.1.10'");
	WriteRecords("24.0.0");
	_inputs.compiler.version = "clang version 24.0.0git (https://example.com/llvm)";
	EXPECT_EQ(Reason(), "not stale");
	_inputs.compiler.version = "Ubuntu clang version 24.0.0";
	EXPECT_EQ(Reason(), "not stale");
}

TEST_F(CompileTreeTest, UnknownCompilerVersionIsNotStale) {
	WriteRecords("22.1.8");
	for (const char* version : {"", "a compiler wrapper", "clang version"}) {
		_inputs.compiler.version = version;
		EXPECT_EQ(Reason(), "not stale") << version;
	}
}

TEST_F(CompileTreeTest, OtherToolchainFileIsStale) {
	const str old = _inputs.toolchainFile;
	_inputs.toolchainFile = At("Engine/Toolchains/Tablet.cmake");
	EXPECT_EQ(Reason(), "CMAKE_TOOLCHAIN_FILE was '" + old + "'");
	_inputs.toolchainFile.clear();
	EXPECT_EQ(Reason(), "CMAKE_TOOLCHAIN_FILE was '" + old + "'");
	Configure();
	EXPECT_EQ(Reason(), "not stale");
	_inputs.toolchainFile = old;
	EXPECT_EQ(Reason(), "CMAKE_TOOLCHAIN_FILE was ''");
}

TEST_F(CompileTreeTest, ToolchainFileInDefinitionsCounts) {
	_definitions.push_back("CMAKE_TOOLCHAIN_FILE=" + At("Engine/Toolchains/Tablet.cmake"));
	_inputs.definitions = _definitions;
	EXPECT_EQ(Reason(), "CMAKE_TOOLCHAIN_FILE was '" + _inputs.toolchainFile + "'");
	_inputs.toolchainFile = At("Engine/Toolchains/Tablet.cmake");
	Write(_inputs.toolchainFile, "# CMAKE_TOOLCHAIN_FILE");
	Configure();
	_inputs.toolchainFile.clear();
	EXPECT_EQ(Reason(), "not stale");
	_definitions.back() = "CMAKE_TOOLCHAIN_FILE:FILEPATH=../Engine/Toolchains/Tablet.cmake";
	EXPECT_EQ(Reason(), "not stale");
	Write(_root / "Engine/Toolchains/Tablet.cmake", "set(TABLET OFF)");
	EXPECT_EQ(Reason(), "its toolchain file changed");
}

TEST_F(CompileTreeTest, ChangedToolchainFilesAreStale) {
	Write(_root / "Engine/Toolchains/Tablet.cmake", "set(TABLET OFF)");
	EXPECT_EQ(Reason(), "not stale");
	Write(_root / "Engine/Toolchains/PhoneVersions.json", "{ \"sdk\": 2 }");
	EXPECT_EQ(Reason(), "its toolchain file changed");
	Configure();
	EXPECT_EQ(Reason(), "not stale");
	Write(_inputs.toolchainFile, "set(PHONE_ABI arm64 CACHE STRING \"\")\n");
	EXPECT_EQ(Reason(), "its toolchain file changed");
}

TEST_F(CompileTreeTest, TreeWithoutStampIsNotStale) {
	ReplaceInCache("SHALLTEAR_TOOLCHAIN_STAMP", "SOMETHING_ELSE");
	EXPECT_EQ(Reason(), "not stale");
}

TEST_F(CompileTreeTest, DefinitionsOfToolchainFileCount) {
	_definitions[1] = "GAME_MEMORY=4096";
	EXPECT_EQ(Reason(), "not stale");
	_definitions[0] = "PHONE_ABI=x86_64";
	EXPECT_EQ(Reason(), "PHONE_ABI was 'arm64'");
	_definitions[0] = "PHONE_ABI:STRING=x86_64";
	EXPECT_EQ(Reason(), "PHONE_ABI was 'arm64'");
	_definitions[0] = "PHONE_ABI:STRING=arm64";
	EXPECT_EQ(Reason(), "not stale");
	_inputs.toolchainFile.clear();
	_definitions[0] = "PHONE_ABI=arm64";
	Configure();
	_definitions[0] = "PHONE_ABI=x86_64";
	EXPECT_EQ(Reason(), "not stale");
}

TEST_F(CompileTreeTest, PathsInDefinitionsCompareNormalized) {
	_definitions[0] = "PHONE_ABI=" + At("Tools");
	Configure();
	_definitions[0] = "PHONE_ABI=" + At("Other/../Tools") + "/";
	EXPECT_EQ(Reason(), "not stale");
}

TEST_F(CompileTreeTest, RemoveStaleTakesTheTreeOnly) {
	Write(_root / "Game/Library/symbols/Shipped.map", "x");
	str message = "before";
	EXPECT_TRUE(CompileTree::RemoveStale(_inputs, message));
	EXPECT_EQ(message, "");
	EXPECT_TRUE(fs::exists(_inputs.folder));

	const str old = _inputs.sourceFolder;
	_inputs.sourceFolder = At("Other");
	EXPECT_TRUE(CompileTree::RemoveStale(_inputs, message));
	EXPECT_NE(message.find("CMAKE_HOME_DIRECTORY was '" + old + "'"), str::npos) << message;
	EXPECT_FALSE(fs::exists(_inputs.folder));
	EXPECT_TRUE(fs::exists(_root / "Game/Library/symbols/Shipped.map"));
}

TEST_F(CompileTreeTest, HeldTreeIsReportedAndStaysStale) {
	if (!TestPlatform::OpenFileRefusesDelete()) {
		GTEST_SKIP() << "open files can be deleted here";
	}
	const str held = _inputs.folder + "/CMakeFiles/4.2.0/CMakeCXXCompiler.cmake";
	TestPlatform::HeldFile* file = TestPlatform::HoldFile(held);
	ASSERT_NE(file, nullptr);
	_inputs.sourceFolder = At("Other");
	str message;
	EXPECT_FALSE(CompileTree::RemoveStale(_inputs, message));
	constexpr int SharingViolation = 32;
	str reason = std::system_category().message(SharingViolation);
	if (reason.ends_with('.')) {
		reason.pop_back();
	}
	EXPECT_EQ(message, "couldn't remove '" + held + "' (" + reason + "). Close programs that use it");
	EXPECT_FALSE(fs::exists(_inputs.folder + "/CMakeFiles/4.2.0/CMakeSystem.cmake"));
	EXPECT_FALSE(CompileTree::RemoveStale(_inputs, message));
	TestPlatform::ReleaseFile(file);
	EXPECT_TRUE(CompileTree::RemoveStale(_inputs, message));
	EXPECT_FALSE(fs::exists(_inputs.folder));
}

TEST_F(CompileTreeTest, WorkingFolderInsideTreeIsFine) {
	const fs::path before = fs::current_path();
	fs::current_path(_inputs.folder + "/CMakeFiles");
	str message;
	EXPECT_TRUE(CompileTree::Remove(_inputs.folder, message)) << message;
	fs::current_path(before);
	EXPECT_FALSE(fs::exists(_inputs.folder + "/CMakeCache.txt"));
	EXPECT_FALSE(fs::exists(_inputs.folder + "/CMakeFiles/4.2.0"));
}

TEST_F(RemoveTreeTest, LeavesFilesBehindLinks) {
	Write(_root / "Shared/Texture.png", "x");
	Write(_root / "Tree/Inner/File.txt", "x");
	if (!TestPlatform::MakeFolderLink(At("Tree/Inner/Link"), At("Shared")) || !TestPlatform::MakeFolderLink(At("Whole"), At("Shared"))) {
		GTEST_SKIP() << "folder links can't be made here";
	}
	ASSERT_TRUE(fs::exists(_root / "Tree/Inner/Link/Texture.png"));
	str error;
	EXPECT_TRUE(EditorPlatform::RemoveTree(At("Tree"), error)) << error;
	EXPECT_FALSE(fs::exists(_root / "Tree"));
	EXPECT_TRUE(fs::exists(_root / "Shared/Texture.png"));
	EXPECT_TRUE(EditorPlatform::RemoveTree(At("Whole"), error)) << error;
	EXPECT_FALSE(fs::exists(_root / "Whole"));
	EXPECT_TRUE(fs::exists(_root / "Shared/Texture.png"));
}

TEST_F(RemoveTreeTest, RemovesReadOnlyFiles) {
	const fs::path object = _root / "Tree/.git/objects/pack.idx";
	Write(object, "x");
	fs::permissions(object, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
	str error;
	EXPECT_TRUE(EditorPlatform::RemoveTree(At("Tree") + "/", error)) << error;
	EXPECT_FALSE(fs::exists(_root / "Tree"));
}

TEST_F(RemoveTreeTest, RemovesOneFileAndIgnoresMissingPaths) {
	Write(_root / "Single.txt", "x");
	str error = "before";
	EXPECT_TRUE(EditorPlatform::RemoveTree(At("Single.txt"), error));
	EXPECT_EQ(error, "");
	EXPECT_FALSE(fs::exists(_root / "Single.txt"));
	EXPECT_TRUE(EditorPlatform::RemoveTree(At("Single.txt"), error));
	EXPECT_TRUE(EditorPlatform::RemoveTree(At("None/Deeper"), error));
}

TEST_F(RemoveTreeTest, RemovesNothingForEmptyPath) {
	const fs::path before = fs::current_path();
	Write(_root / "Work/File.txt", "x");
	fs::current_path(_root / "Work");
	str error;
	EXPECT_TRUE(EditorPlatform::RemoveTree("", error));
	EXPECT_TRUE(fs::exists(_root / "Work/File.txt"));
	fs::current_path(before);
}

TEST_F(RemoveTreeTest, RemovesNamesOutsideAscii) {
	const str name = "\xD0\x98\xD0\xB3\xD1\x80\xD0\xB0 \xC3\xA9";
	Write(_root / fs::path(std::u8string(name.begin(), name.end())) / "File.txt", "x");
	str error;
	EXPECT_TRUE(EditorPlatform::RemoveTree(At("") + name, error)) << error;
	EXPECT_TRUE(fs::is_empty(_root));
}

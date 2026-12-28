#include "TestsPCH.h"

#include "Platform/EditorPlatform.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>

using namespace Shalltear;

TEST(WindowsRemoveTreeTest, RemovesPathsOver260Characters) {
	namespace fs = std::filesystem;
	const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
	const fs::path root = fs::temp_directory_path() / std::format("shalltear_long_{}", stamp);
	fs::create_directories(root);
	fs::path deep(L"\\\\?\\" + fs::path(root).make_preferred().wstring());
	for (int depth = 0; depth < 4; ++depth) {
		deep /= std::wstring(100, L'd');
		ASSERT_TRUE(fs::create_directory(deep));
	}
	{
		std::ofstream file(deep / "File.txt");
		file << "x";
		ASSERT_TRUE(file.good());
	}
	str error;
	EXPECT_TRUE(EditorPlatform::RemoveTree(root.generic_string(), error)) << error;
	EXPECT_FALSE(fs::exists(root));
}

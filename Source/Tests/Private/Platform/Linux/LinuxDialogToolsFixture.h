#pragma once

#include "TestsPCH.h"

#include "TestPlatform.h"

#include "Shalltear/Core/FileSystem.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

#include <unistd.h>

class LinuxDialogToolsFixture : public ::testing::Test {
protected:
	std::filesystem::path _tools;
	Shalltear::str _path;
	Shalltear::str _display;
	Shalltear::str _wayland;
	Shalltear::str _desktop;

	void SetUp() override {
		_tools = std::filesystem::temp_directory_path() / ("shalltear_dialog_tools_" + std::to_string(::getpid()));
		std::filesystem::remove_all(_tools);
		std::filesystem::create_directories(_tools);
		_path = TestPlatform::GetEnvironment("PATH");
		_display = TestPlatform::GetEnvironment("DISPLAY");
		_wayland = TestPlatform::GetEnvironment("WAYLAND_DISPLAY");
		_desktop = TestPlatform::GetEnvironment("XDG_CURRENT_DESKTOP");
		TestPlatform::SetEnvironment("PATH", _tools.generic_string());
		TestPlatform::SetEnvironment("DISPLAY", ":0");
		TestPlatform::SetEnvironment("WAYLAND_DISPLAY", "");
		TestPlatform::SetEnvironment("XDG_CURRENT_DESKTOP", "");
		TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", (_tools / "receipt.txt").generic_string());
	}

	void TearDown() override {
		TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_RECEIPT", "");
		TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_EXIT", "");
		TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_SAY", "");
		TestPlatform::SetEnvironment("XDG_CURRENT_DESKTOP", _desktop);
		TestPlatform::SetEnvironment("WAYLAND_DISPLAY", _wayland);
		TestPlatform::SetEnvironment("DISPLAY", _display);
		TestPlatform::SetEnvironment("PATH", _path);
		std::filesystem::remove_all(_tools);
	}

	void Install(const char* name) const {
		std::filesystem::copy_file(
			std::filesystem::path(Shalltear::FileSystem::GetExecutablePath().ToString()).parent_path() / "ShalltearToolStandIn", _tools / name);
	}

	void InstallScript(const char* name, std::string_view script) const {
		std::ofstream(_tools / name) << script;
		std::filesystem::permissions(_tools / name, std::filesystem::perms::owner_all);
	}

	Shalltear::str Receipt() const {
		std::ifstream file(_tools / "receipt.txt", std::ios::binary);
		return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	}
};

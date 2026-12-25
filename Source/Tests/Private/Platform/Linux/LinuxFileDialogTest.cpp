#include "LinuxDialogToolsFixture.h"

#include "Shalltear/Core/FileDialogs.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Window.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <thread>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	using Paths = std::vector<str>;

	class LinuxFileDialogTest : public LinuxDialogToolsFixture {
	protected:
		Handle<Window> _window;
		std::optional<Paths> _answer;
		FileDialogDesc _desc;

		void SetUp() override {
			LinuxDialogToolsFixture::SetUp();
			TestPlatform::SetEnvironment("DISPLAY", _display);
			WindowSystem::Initialize();
			WindowDesc desc;
			desc.clientSize = {64, 64};
			desc.flags = WindowFlags::Hidden;
			_window = WindowSystem::Create(desc);
			ASSERT_TRUE(_window.IsValid());
			_desc.title = "Choose Levels";
			_desc.folder = _tools.generic_string();
			_desc.filters.push_back({"Levels", {"lvl", "l2"}});
			_desc.filters.push_back({"All Files", {}});
		}

		void TearDown() override {
			WindowSystem::Terminate();
			LinuxDialogToolsFixture::TearDown();
		}

		template <typename TDone>
		static bool RunFramesUntil(TDone&& done) {
			const auto start = std::chrono::steady_clock::now();
			while (std::chrono::steady_clock::now() - start < std::chrono::seconds(10)) {
				WindowSystem::PumpEvents();
				FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
				if (done()) {
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			return false;
		}

		std::optional<Paths> Ask(bool (*show)(const FileDialogDesc&, FileDialogClosed)) {
			_answer.reset();
			fs::remove(_tools / "receipt.txt");
			if (show(_desc, [this](std::span<const str> paths) { _answer.emplace(paths.begin(), paths.end()); })) {
				EXPECT_TRUE(RunFramesUntil([this] { return _answer.has_value(); }));
			}
			return _answer;
		}
	};

} // anonymous namespace

TEST_F(LinuxFileDialogTest, ZenityListsChosenFiles) {
	Install("zenity");
	Install("kdialog");
	const str folder = _tools.generic_string();
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_SAY", "/maps/a b.lvl\n/maps/c.lvl");
	_desc.multiple = true;
	EXPECT_EQ(Ask(&FileDialogs::ShowOpen), (Paths{"/maps/a b.lvl", "/maps/c.lvl"}));
	EXPECT_EQ(Receipt(), "RUN --file-selection --filename=" + folder +
							 "/untitled --title=Choose Levels --multiple --separator=\n"
							 " --file-filter=Levels | *.[lL][vV][lL] *.[lL]2 --file-filter=All Files | *\nEND\n");

	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_SAY", "/maps");
	EXPECT_EQ(Ask(&FileDialogs::ShowFolder), Paths{"/maps"});
	EXPECT_EQ(Receipt(), "RUN --file-selection --filename=" + folder + "/ --title=Choose Levels --directory\nEND\n");
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_SAY", "/maps\n2");
	EXPECT_EQ(Ask(&FileDialogs::ShowFolder), Paths{"/maps\n2"});
}

TEST_F(LinuxFileDialogTest, SaveAddsItsExtensionOnceFree) {
	Install("zenity");
	_desc.fileName = "new";
	const str typed = (_tools / "level").generic_string();
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_SAY", typed);
	EXPECT_EQ(Ask(&FileDialogs::ShowSave), Paths{typed + ".lvl"});
	EXPECT_EQ(Receipt(), "RUN --file-selection --filename=" + (_tools / "new.lvl").generic_string() +
							 " --title=Choose Levels --save --confirm-overwrite"
							 " --file-filter=Levels | *.[lL][vV][lL] *.[lL]2 --file-filter=All Files | *\nEND\n");
	std::ofstream(typed + ".lvl") << "1";
	EXPECT_EQ(Ask(&FileDialogs::ShowSave), Paths{typed});
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_SAY", typed + ".lvl");
	EXPECT_EQ(Ask(&FileDialogs::ShowSave), Paths{typed + ".lvl"});
}

TEST_F(LinuxFileDialogTest, KDialogComesFirstOnPlasma) {
	Install("zenity");
	Install("kdialog");
	TestPlatform::SetEnvironment("XDG_CURRENT_DESKTOP", "KDE");
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_SAY", "/maps/a.lvl\n/maps/b.lvl");
	const str folder = _tools.generic_string();
	const str common = "RUN --attach " + std::to_string(reinterpret_cast<std::uintptr_t>(_window->GetNativeHandle().window)) + " --title Choose Levels ";
	_desc.multiple = true;
	EXPECT_EQ(Ask(&FileDialogs::ShowOpen), (Paths{"/maps/a.lvl", "/maps/b.lvl"}));
	EXPECT_EQ(Receipt(), common + "--multiple --separate-output --getopenfilename " + folder + "/ Levels (*.lvl *.l2)|All Files (*)\nEND\n");
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_SAY", "/maps/a.lvl");
	EXPECT_EQ(Ask(&FileDialogs::ShowSave), Paths{"/maps/a.lvl"});
	EXPECT_EQ(Receipt(), common + "--getsavefilename " + folder + "/untitled.lvl Levels (*.lvl *.l2)|All Files (*)\nEND\n");
	EXPECT_EQ(Ask(&FileDialogs::ShowFolder), Paths{"/maps/a.lvl"});
	EXPECT_EQ(Receipt(), common + "--getexistingdirectory " + folder + "/\nEND\n");
}

TEST_F(LinuxFileDialogTest, BrokenToolLeavesTheNext) {
	Install("zenity");
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_EXIT", "1");
	EXPECT_EQ(Ask(&FileDialogs::ShowOpen), Paths{});
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_EXIT", "5");
	EXPECT_EQ(Ask(&FileDialogs::ShowOpen), Paths{});
	InstallScript("kdialog", "#!/bin/sh\necho /maps/a.lvl\n");
	EXPECT_EQ(Ask(&FileDialogs::ShowOpen), Paths{"/maps/a.lvl"});
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_EXIT", "1");
	EXPECT_EQ(Ask(&FileDialogs::ShowOpen), Paths{});
}

TEST_F(LinuxFileDialogTest, NoToolShowsNothing) {
	EXPECT_EQ(Ask(&FileDialogs::ShowOpen), std::nullopt);
	Install("kdialog");
	TestPlatform::SetEnvironment("SLT_TEST_STAND_IN_SAY", "/maps/a.lvl");
	EXPECT_EQ(Ask(&FileDialogs::ShowOpen), Paths{"/maps/a.lvl"});
	TestPlatform::SetEnvironment("DISPLAY", "");
	EXPECT_EQ(Ask(&FileDialogs::ShowOpen), std::nullopt);
	TestPlatform::SetEnvironment("DISPLAY", _display);
}

TEST_F(LinuxFileDialogTest, ClosedWindowEndsTheTool) {
	InstallScript("zenity", "#!/bin/sh\n"
							"trap 'kill $!; echo ended > \"$0.ended\"; exit 1' TERM\n"
							"/bin/sleep 30 &\n"
							"echo shown > \"$0.shown\"\n"
							"wait\n");
	ASSERT_TRUE(FileDialogs::ShowOpen(_desc, [this](std::span<const str>) { _answer.emplace(); }));
	ASSERT_TRUE(RunFramesUntil([this] { return fs::exists(_tools / "zenity.shown"); }));
	EXPECT_FALSE(fs::exists(_tools / "zenity.ended"));
	WindowSystem::RequestDestroy(_window);
	EXPECT_TRUE(RunFramesUntil([this] { return fs::exists(_tools / "zenity.ended"); }));
	EXPECT_FALSE(_answer.has_value());
}

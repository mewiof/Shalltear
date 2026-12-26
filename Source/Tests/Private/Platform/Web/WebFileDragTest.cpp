#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "FileDragTestSupport.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Window.h"

#include <chrono>
#include <thread>

using namespace Shalltear;
using FileDragTestSupport::Calls;
using FileDragTestSupport::Listener;

extern "C" {
void ShalltearTestsDragFiles(const char* type, i32 x, i32 y, const char* names, char* answer, i32 size);
}

namespace {

	class WebFileDragTest : public ::testing::Test {
	protected:
		void SetUp() override {
			WindowSystem::Initialize();
			_window = WindowSystem::Create({});
			ASSERT_TRUE(_window.IsValid());
		}

		void TearDown() override {
			Drag("dragleave", 0, 0);
			WindowSystem::PumpEvents();
			WindowSystem::Terminate();
		}

		static str Drag(const char* type, i32 x, i32 y, const char* names = "a.png") {
			char answer[64] = {};
			ShalltearTestsDragFiles(type, x, y, names, answer, static_cast<i32>(sizeof(answer)));
			return answer;
		}

		static void Hover(i32 x, i32 y) {
			Drag("dragenter", x, y);
			WindowSystem::PumpEvents();
			EXPECT_EQ(Drag("dragover", x, y), "true copy");
		}

		template <typename TDone>
		static bool PumpUntil(TDone&& done) {
			const auto start = std::chrono::steady_clock::now();
			while (std::chrono::steady_clock::now() - start < std::chrono::seconds(10)) {
				WindowSystem::PumpEvents();
				if (done()) {
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			return false;
		}

		Handle<Window> _window;
	};

} // anonymous namespace

TEST_F(WebFileDragTest, PageShowsGamesAnswer) {
	Listener listener;
	listener.refuseFromX = 200;
	EXPECT_EQ(Drag("dragenter", 20, 30), "true none");
	WindowSystem::PumpEvents();
	EXPECT_EQ(Drag("dragover", 20, 30), "true copy");
	Drag("dragover", 250, 40);
	WindowSystem::PumpEvents();
	EXPECT_EQ(Drag("dragover", 250, 40), "true none");
	Drag("dragleave", 250, 40);
	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.TakeCalls(), (Calls{"enter 20,30 ", "over 250,40 ", "left"}));

	EXPECT_EQ(Drag("dragenter", 20, 30), "true none");
	WindowSystem::PumpEvents();
	EXPECT_EQ(Drag("dragover", 20, 30), "true copy");
	EXPECT_EQ(listener.TakeCalls(), Calls{"enter 20,30 "});
}

TEST_F(WebFileDragTest, DroppedFilesAreCopied) {
	Listener listener;
	Hover(20, 30);
	EXPECT_EQ(Drag("drop", 25, 35, "a.png,caf\xC3\xA9 1.png,a.png"), "true copy");
	ASSERT_TRUE(PumpUntil([&listener] { return listener.drops == 1; }));
	EXPECT_EQ(listener.leaves, 0u);
	EXPECT_EQ(listener.point, (Vec2I{25, 35}));
	ASSERT_EQ(listener.paths.size(), 3u);
	EXPECT_TRUE(listener.paths[1].ends_with("/caf\xC3\xA9 1.png")) << listener.paths[1];
	EXPECT_EQ(FileSystem::ReadTextFile(listener.paths[0]), "0 a.png");
	EXPECT_EQ(FileSystem::ReadTextFile(listener.paths[1]), "1 caf\xC3\xA9 1.png");
	EXPECT_EQ(FileSystem::ReadTextFile(listener.paths[2]), "2 a.png");

	const str first = listener.paths[0];
	Hover(20, 30);
	Drag("drop", 25, 35, "a.png");
	ASSERT_TRUE(PumpUntil([&listener] { return listener.drops == 2; }));
	ASSERT_EQ(listener.paths.size(), 1u);
	EXPECT_NE(listener.paths[0], first);
	EXPECT_TRUE(FileSystem::Exists(first));
}

TEST_F(WebFileDragTest, DroppedFoldersAreCopied) {
	Listener listener;
	Hover(20, 30);
	Drag("drop", 20, 30, "Mods/");
	ASSERT_TRUE(PumpUntil([&listener] { return listener.drops == 1; }));
	ASSERT_EQ(listener.paths.size(), 1u);
	EXPECT_TRUE(listener.paths[0].ends_with("/Mods")) << listener.paths[0];
	EXPECT_TRUE(FileSystem::IsDirectory(listener.paths[0]));
	EXPECT_EQ(FileSystem::ReadTextFile(listener.paths[0] + "/1.txt"), "0 1.txt");
	EXPECT_EQ(FileSystem::ReadTextFile(listener.paths[0] + "/Inner/2.txt"), "0 2.txt");
}

TEST_F(WebFileDragTest, HoverLastsUntilFilesAreRead) {
	Listener listener;
	Hover(20, 30);
	Drag("drop", 20, 30, "slow.png");
	EXPECT_EQ(Drag("dragenter", 50, 60), "true none");
	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.Last(), "over 20,30 ");
	EXPECT_EQ(listener.leaves + listener.drops, 0u);
	ASSERT_TRUE(PumpUntil([&listener] { return listener.drops == 1; }));
	EXPECT_EQ(listener.leaves, 0u);

	EXPECT_EQ(Drag("dragover", 50, 60), "true none");
	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.Last(), "enter 50,60 ");
	EXPECT_EQ(Drag("dragover", 50, 60), "true copy");
}

TEST_F(WebFileDragTest, UnreadableFilesEndHover) {
	DeviceLossTest::ScopedLog log;
	Listener listener;
	Hover(20, 30);
	Drag("drop", 20, 30, "a.png,unreadable.png");
	ASSERT_TRUE(PumpUntil([&listener] { return listener.leaves == 1; }));
	EXPECT_EQ(listener.drops, 0u);
	EXPECT_EQ(log.Delivered().Count("couldn't read dropped files (NotReadableError: unreadable)"), 1u) << log.Delivered().Joined();
	Hover(20, 30);
	Drag("drop", 20, 30, "nothing");
	ASSERT_TRUE(PumpUntil([&listener] { return listener.leaves == 2; }));
	EXPECT_EQ(listener.drops, 0u);
}

TEST_F(WebFileDragTest, OtherDragsStayWithThePage) {
	Listener listener;
	EXPECT_EQ(Drag("dragenter", 20, 30, ""), "false unset");
	EXPECT_EQ(Drag("dragover", 20, 30, ""), "false unset");
	EXPECT_EQ(Drag("drop", 20, 30, ""), "false unset");
	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.TakeCalls(), Calls{});
}

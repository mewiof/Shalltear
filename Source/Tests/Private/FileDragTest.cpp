#include "TestsPCH.h"

#include "Shalltear/Core/Window.h"
#include "ScreenInternal.h"
#include "Window/WindowInternal.h"

#include "FileDragTestSupport.h"

using namespace Shalltear;
using namespace FileDragTestSupport;

namespace {

	class FileDragTest : public DragTest {};

} // namespace

TEST_F(FileDragTest, DropFollowsHover) {
	Listener listener;
	Step(Kind::Entered, _window, {10, 20}, {"C:/a.png", "C:/b c.png"});
	EXPECT_TRUE(WindowInternal::IsFileDragAccepted());
	Step(Kind::Moved, _window, {30, 40});
	EXPECT_EQ(listener.TakeCalls(), (Calls{"enter 10,20 C:/a.png|C:/b c.png", "over 30,40 C:/a.png|C:/b c.png"}));
	EXPECT_EQ(listener.window, _window);

	Step(Kind::Dropped, _window, {50, 60}, {"C:/a.png", "C:/b c.png"});
	EXPECT_EQ(listener.TakeCalls(), (Calls{"over 50,60 C:/a.png|C:/b c.png", "drop 50,60 C:/a.png|C:/b c.png"}));
	EXPECT_FALSE(WindowInternal::IsFileDragAccepted());
	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.TakeCalls(), Calls{});
}

TEST_F(FileDragTest, StillPointerIsAskedPerPump) {
	Listener listener;
	Step(Kind::Entered, _window, {1, 2}, {"a"});
	listener.refuse = true;
	WindowSystem::PumpEvents();
	EXPECT_FALSE(WindowInternal::IsFileDragAccepted());
	listener.refuse = false;
	WindowSystem::PumpEvents();
	EXPECT_TRUE(WindowInternal::IsFileDragAccepted());
	EXPECT_EQ(listener.TakeCalls(), (Calls{"enter 1,2 a", "over 1,2 a", "over 1,2 a"}));
}

TEST_F(FileDragTest, RefusedFilesAreNotDropped) {
	Listener listener;
	listener.refuse = true;
	Step(Kind::Entered, _window, {1, 2}, {"a"});
	EXPECT_FALSE(WindowInternal::IsFileDragAccepted());
	Step(Kind::Dropped, _window, {3, 4}, {"a"});
	EXPECT_EQ(listener.TakeCalls(), (Calls{"enter 1,2 a", "over 3,4 a", "left"}));
}

TEST_F(FileDragTest, LeavingEndsHover) {
	Listener listener;
	Step(Kind::Entered, _window, {1, 2}, {"a"});
	Step(Kind::Left, _window);
	EXPECT_EQ(listener.TakeCalls(), (Calls{"enter 1,2 a", "left"}));
	EXPECT_EQ(listener.window, _window);
	EXPECT_FALSE(WindowInternal::IsFileDragAccepted());
	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.TakeCalls(), Calls{});

	Step(Kind::Entered, _window, {5, 6}, {"b"});
	EXPECT_EQ(listener.TakeCalls(), Calls{"enter 5,6 b"});
	Step(Kind::Entered, _window, {7, 8}, {"c"});
	EXPECT_EQ(listener.TakeCalls(), (Calls{"left", "enter 7,8 c"}));
}

TEST_F(FileDragTest, StepsOfOnePumpRunInOrder) {
	Listener listener;
	WindowInternal::PostFileDrag({Kind::Entered, _window, {1, 1}, {"a"}});
	WindowInternal::PostFileDrag({Kind::Moved, _window, {2, 2}, {}});
	WindowInternal::PostFileDrag({Kind::Dropped, _window, {3, 3}, {"a"}});
	WindowInternal::PostFileDrag({Kind::Entered, _window, {4, 4}, {"b"}});
	WindowInternal::PostFileDrag({Kind::Moved, _window, {5, 5}, {}});
	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.TakeCalls(), (Calls{"enter 3,3 a", "drop 3,3 a", "enter 5,5 b"}));
}

TEST_F(FileDragTest, NobodyListeningRefuses) {
	Step(Kind::Entered, _window, {1, 2}, {"a"});
	EXPECT_FALSE(WindowInternal::IsFileDragAccepted());

	Listener hoverOnly(false);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(WindowInternal::IsFileDragAccepted());
	Step(Kind::Dropped, _window, {1, 2}, {"a"});
	EXPECT_EQ(hoverOnly.TakeCalls(), (Calls{"enter 1,2 a", "over 1,2 a", "left"}));
}

TEST_F(FileDragTest, ClosedWindowEndsHover) {
	Listener listener;
	Step(Kind::Entered, _window, {1, 2}, {"a"});
	WindowSystem::RequestDestroy(_window);
	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.TakeCalls(), (Calls{"enter 1,2 a", "left"}));
	Step(Kind::Dropped, _window, {1, 2}, {"a"});
	EXPECT_EQ(listener.TakeCalls(), Calls{});
}

TEST_F(FileDragTest, PositionIsInContentPixels) {
	const Vec2I client = _window->GetClientSize();
	WindowInternal::SetRenderSize(*_window, {client.x * 2, client.y * 2});
	Listener listener;
	Step(Kind::Entered, _window, {10, 20}, {"a"});
	Step(Kind::Dropped, _window, {30, 40}, {"a"});
	EXPECT_EQ(listener.TakeCalls(), (Calls{"enter 20,40 a", "over 60,80 a", "drop 60,80 a"}));
}

TEST_F(FileDragTest, GameWindowTakesFiles) {
	Handle<Window> game = ScreenInternal::CreateGameWindow({}, WindowFlags::Hidden);
	if (!game.IsValid()) {
		GTEST_SKIP() << "no 2nd window on this system";
	}
	EXPECT_TRUE(HasFlag(game->GetFlags(), WindowFlags::AcceptFileDrops) || !TestPlatform::OpensMoreWindows());
}

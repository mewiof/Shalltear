#include "TestsPCH.h"

#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/UI.h"
#include "Shalltear/Core/Window.h"

#include "FileDragTestSupport.h"

using namespace Shalltear;
using namespace FileDragTestSupport;

namespace {

	class UIDragTest : public DragTest {
	protected:
		void SetUp() override {
			DragTest::SetUp();
			RenderSystem::Initialize();
			UISystem::Initialize();
		}

		void TearDown() override {
			UISystem::Terminate();
			RenderSystem::Terminate();
			DragTest::TearDown();
		}

		struct Slot {
			UI::Context* context = nullptr;
			UI::ElementHandle element;
			bool accepts = true;
			std::vector<str> calls;

			bool IsLit() const { return HasFlag(context->GetElement(element)->flags, UI::ElementFlags::DropHover); }
			Calls TakeCalls() { return std::exchange(calls, {}); }
			str Last() const { return calls.empty() ? "nothing" : calls.back(); }
		};

		static void Listen(UI::Context& context, UI::ElementHandle element, Slot& slot) {
			slot.context = &context;
			slot.element = element;
			context.Events(element).onDragOver = [&slot](const UI::DragPayload& payload) {
				const Vec2 pointer = slot.context->GetPointerPosition();
				slot.calls.push_back(std::format("over {},{} {}{}", pointer.x, pointer.y, payload.type == UI::FilesPayload ? "files " : "",
												 Join(payload.files)));
				return slot.accepts;
			};
			context.Events(element).onDrop = [&slot](const UI::DragPayload& payload, Vec2 point) {
				slot.calls.push_back(std::format("drop {},{} {}", point.x, point.y, Join(payload.files)));
			};
		}

		static UI::ElementHandle Box(UI::Context& context, f32 x, f32 y, f32 size) {
			UI::ElementHandle element = context.CreateElement();
			context.AppendChild(context.GetRoot(), element);
			UI::Style style;
			style.position = UI::Position::Absolute;
			style.left = UI::Length::Pixel(x);
			style.top = UI::Length::Pixel(y);
			style.width = UI::Length::Pixel(size);
			style.height = UI::Length::Pixel(size);
			style.background = UI::Brush::SolidColor(Color::Red());
			context.SetStyle(element, style);
			return element;
		}

		UI::Context& MakeWindowContext() {
			UI::Context* context = UISystem::CreateContext(_window);
			context->SetContentScale(1.0f);
			return *context;
		}

		static UI::Context& MakeSurface(f32 sortOrder = 0.0f) {
			UIScreenSurfaceDesc desc;
			desc.sortOrder = sortOrder;
			const UISurfaceId id = UISystem::CreateScreenSurface(desc);
			UISystem::Update();
			UI::Context* context = UISystem::GetSurfaceContext(id);
			context->SetContentScale(1.0f);
			return *context;
		}

		void Press(Vec2I point) {
			TestPlatform::PostMouseMove(_window, point);
			TestPlatform::PostMouseButton(_window, MouseButton::Left, true, point);
			Frame();
		}
		void Move(Vec2I point) {
			TestPlatform::PostMouseMove(_window, point);
			Frame();
		}
		void Release(Vec2I point) {
			TestPlatform::PostMouseButton(_window, MouseButton::Left, false, point);
			Frame();
		}
		static void Frame() {
			WindowSystem::PumpEvents();
			UISystem::Update();
		}

		static UI::DragPayload Sword() {
			UI::DragPayload payload;
			payload.type = "Item"_hash;
			payload.display = "Sword";
			return payload;
		}

		static bool ShowsText(const UI::Context& context, std::string_view text) {
			for (u32 child = context.GetElement(context.GetRoot())->firstChild; child != UI::INVALID_UI_INDEX;) {
				const UI::ElementHandle handle = context.MakeHandle(child);
				if (context.GetTextString(handle) == text) {
					return true;
				}
				child = context.GetElement(handle)->nextSibling;
			}
			return false;
		}
	};

} // namespace

TEST_F(UIDragTest, GameUITakesPayloads) {
	if (!TestPlatform::PostsInput()) {
		GTEST_SKIP() << "no posted input on this system";
	}
	_window->Show();
	UI::Context& surface = MakeSurface();
	Slot slot;
	Listen(surface, Box(surface, 10.0f, 10.0f, 50.0f), slot);
	Frame();
	Press({100, 100});
	UISystem::BeginDragPayload(Sword());
	Move({30, 40});
	ASSERT_NE(UISystem::GetDragPayload(), nullptr);
	EXPECT_EQ(slot.Last(), "over 30,40 ");
	EXPECT_TRUE(slot.IsLit());
	EXPECT_TRUE(ShowsText(surface, "Sword"));
	Move({100, 100});
	EXPECT_FALSE(slot.IsLit());

	Move({35, 45});
	Release({35, 45});
	EXPECT_EQ(slot.Last(), "drop 35,45 ");
	EXPECT_FALSE(UISystem::IsDragPayloadActive());
	EXPECT_FALSE(slot.IsLit());
	Frame();
	EXPECT_FALSE(ShowsText(surface, "Sword"));
}

TEST_F(UIDragTest, PayloadDragHidesHoverInGameUI) {
	if (!TestPlatform::PostsInput()) {
		GTEST_SKIP() << "no posted input on this system";
	}
	UI::Context& surface = MakeSurface();
	const UI::ElementHandle box = Box(surface, 10.0f, 10.0f, 50.0f);
	Press({100, 100});
	const auto moveHovers = [&] {
		InputEvent move{};
		move.type = InputEventType::MouseMove;
		move.mousePosPx = {20, 30};
		UISystem::InjectScreenInput(move);
		surface.Update();
		return surface.GetHovered() == box;
	};
	EXPECT_TRUE(moveHovers());
	UISystem::BeginDragPayload(Sword());
	Frame();
	ASSERT_TRUE(UISystem::IsDragPayloadActive());
	EXPECT_FALSE(moveHovers());
	UISystem::CancelDragPayload();
	Frame();
	EXPECT_TRUE(moveHovers());
}

TEST_F(UIDragTest, HandlerMayCancelPayloadDrag) {
	if (!TestPlatform::PostsInput()) {
		GTEST_SKIP() << "no posted input on this system";
	}
	_window->Show();
	UI::Context& surface = MakeSurface();
	const UI::ElementHandle box = Box(surface, 10.0f, 10.0f, 50.0f);
	u32 asked = 0;
	surface.Events(box).onDragOver = [&asked](const UI::DragPayload&) {
		++asked;
		UISystem::CancelDragPayload();
		return true;
	};
	Frame();
	Press({100, 100});
	UISystem::BeginDragPayload(Sword());
	Move({30, 40});
	Frame();
	EXPECT_EQ(asked, 1u);
	EXPECT_FALSE(UISystem::IsDragPayloadActive());
	EXPECT_FALSE(HasFlag(surface.GetElement(box)->flags, UI::ElementFlags::DropHover));
	EXPECT_TRUE(surface.MakeHandle(surface.GetElement(surface.GetRoot())->lastChild) == box);
}

TEST_F(UIDragTest, ScreenInAnElementTakesPayloads) {
	UI::Context& surface = MakeSurface();
	Slot slot;
	Listen(surface, Box(surface, 10.0f, 10.0f, 50.0f), slot);
	surface.Update();
	EXPECT_TRUE(UISystem::DragOverScreen(Sword(), {20.0f, 30.0f}));
	EXPECT_TRUE(slot.IsLit());
	EXPECT_FALSE(UISystem::DragOverScreen(Sword(), {100.0f, 100.0f}));
	EXPECT_FALSE(slot.IsLit());
	EXPECT_FALSE(UISystem::DropOnScreen(Sword(), {100.0f, 100.0f}));
	slot.TakeCalls();
	EXPECT_TRUE(UISystem::DropOnScreen(Sword(), {25.0f, 35.0f}));
	EXPECT_EQ(slot.TakeCalls(), (Calls{"over 25,35 ", "drop 25,35 "}));
}

TEST_F(UIDragTest, ElementTakesFiles) {
	UI::Context& context = MakeWindowContext();
	Slot slot;
	Listen(context, Box(context, 10.0f, 10.0f, 50.0f), slot);
	context.Update();
	Listener listener;

	Step(Kind::Entered, _window, {20, 30}, {"a", "b"});
	EXPECT_TRUE(WindowInternal::IsFileDragAccepted());
	EXPECT_TRUE(slot.IsLit());
	ASSERT_NE(UISystem::GetDragPayload(), nullptr);
	EXPECT_EQ(UISystem::GetDragPayload()->files, (std::vector<str>{"a", "b"}));
	EXPECT_EQ(slot.TakeCalls(), Calls{"over 20,30 files a|b"});

	Step(Kind::Dropped, _window, {25, 35}, {"a", "b"});
	EXPECT_EQ(slot.TakeCalls(), (Calls{"over 25,35 files a|b", "drop 25,35 a|b"}));
	EXPECT_FALSE(slot.IsLit());
	EXPECT_EQ(UISystem::GetDragPayload(), nullptr);
	EXPECT_EQ(listener.TakeCalls(), Calls{});
}

TEST_F(UIDragTest, RefusingElementHidesWindowEvents) {
	UI::Context& context = MakeWindowContext();
	Slot slot;
	slot.accepts = false;
	Listen(context, Box(context, 10.0f, 10.0f, 50.0f), slot);
	context.Update();
	Listener listener;

	Step(Kind::Entered, _window, {20, 30}, {"a"});
	EXPECT_FALSE(WindowInternal::IsFileDragAccepted());
	EXPECT_FALSE(slot.IsLit());
	Step(Kind::Dropped, _window, {20, 30}, {"a"});
	EXPECT_EQ(slot.TakeCalls(), (Calls{"over 20,30 files a", "over 20,30 files a"}));
	EXPECT_EQ(listener.TakeCalls(), Calls{});
}

TEST_F(UIDragTest, HoverMovesBetweenElementAndWindow) {
	UI::Context& context = MakeWindowContext();
	Slot slot;
	Listen(context, Box(context, 10.0f, 10.0f, 50.0f), slot);
	context.Update();
	Listener listener;

	Step(Kind::Entered, _window, {100, 100}, {"a"});
	EXPECT_EQ(listener.TakeCalls(), Calls{"enter 100,100 a"});
	Step(Kind::Moved, _window, {20, 20});
	EXPECT_EQ(listener.TakeCalls(), Calls{"left"});
	EXPECT_TRUE(slot.IsLit());
	Step(Kind::Moved, _window, {100, 100});
	EXPECT_EQ(listener.TakeCalls(), Calls{"enter 100,100 a"});
	EXPECT_FALSE(slot.IsLit());
	Step(Kind::Moved, _window, {20, 20});
	listener.TakeCalls();
	Step(Kind::Left, _window);
	EXPECT_FALSE(slot.IsLit());
	EXPECT_EQ(listener.TakeCalls(), Calls{});
}

TEST_F(UIDragTest, GameUITakesFiles) {
	UI::Context& surface = MakeSurface();
	Slot slot;
	Listen(surface, Box(surface, 10.0f, 10.0f, 50.0f), slot);
	surface.Update();
	Listener listener;

	Step(Kind::Entered, _window, {20, 30}, {"a"});
	EXPECT_TRUE(WindowInternal::IsFileDragAccepted());
	EXPECT_TRUE(slot.IsLit());
	Step(Kind::Moved, _window, {100, 100});
	EXPECT_FALSE(slot.IsLit());
	EXPECT_EQ(listener.TakeCalls(), Calls{"enter 100,100 a"});
	Step(Kind::Dropped, _window, {25, 35}, {"a"});
	EXPECT_EQ(slot.TakeCalls(), (Calls{"over 20,30 files a", "over 25,35 files a", "drop 25,35 a"}));
	EXPECT_EQ(listener.TakeCalls(), Calls{"left"});
}

TEST_F(UIDragTest, CoveredElementsAreNotAsked) {
	UI::Context& below = MakeSurface(0.0f);
	UI::Context& above = MakeSurface(1.0f);
	Slot slot;
	Slot anywhere;
	Listen(below, Box(below, 10.0f, 10.0f, 50.0f), slot);
	Listen(below, below.GetRoot(), anywhere);
	Box(above, 40.0f, 10.0f, 50.0f);
	below.Update();
	above.Update();

	Step(Kind::Entered, _window, {50, 20}, {"a"});
	EXPECT_FALSE(WindowInternal::IsFileDragAccepted());
	EXPECT_EQ(slot.TakeCalls(), Calls{});
	EXPECT_EQ(anywhere.TakeCalls(), Calls{});
	Step(Kind::Moved, _window, {20, 20});
	EXPECT_EQ(slot.TakeCalls(), Calls{"over 20,20 files a"});
	Step(Kind::Moved, _window, {200, 200});
	EXPECT_EQ(anywhere.TakeCalls(), Calls{"over 200,200 files a"});
	EXPECT_TRUE(anywhere.IsLit());
	EXPECT_FALSE(slot.IsLit());

	UI::Context& window = MakeWindowContext();
	Box(window, 0.0f, 0.0f, 100.0f);
	window.Update();
	Step(Kind::Moved, _window, {20, 20});
	EXPECT_EQ(slot.TakeCalls(), Calls{});
	EXPECT_FALSE(anywhere.IsLit());
}

TEST_F(UIDragTest, ScreenInAnElementTakesFiles) {
	UIScreenDesc screen;
	screen.target = UIScreenDesc::Target::Texture;
	screen.sizePx = {200, 150};
	UISystem::SetScreen(screen);
	UI::Context& surface = MakeSurface();
	Slot slot;
	Listen(surface, Box(surface, 10.0f, 10.0f, 50.0f), slot);
	surface.Update();

	UI::Context& window = MakeWindowContext();
	UI::ElementHandle view = Box(window, 100.0f, 50.0f, 100.0f);
	window.Events(view).onDragOver = [&window](const UI::DragPayload& payload) {
		const Vec2 pointer = window.GetPointerPosition();
		return UISystem::DragOverScreen(payload, {pointer.x - 100.0f, pointer.y - 50.0f});
	};
	window.Events(view).onDrop = [](const UI::DragPayload& payload, Vec2 point) {
		UISystem::DropOnScreen(payload, {point.x - 100.0f, point.y - 50.0f});
	};
	window.Update();
	Listener listener;

	Step(Kind::Entered, _window, {120, 70}, {"a"});
	EXPECT_TRUE(WindowInternal::IsFileDragAccepted());
	EXPECT_TRUE(slot.IsLit());
	EXPECT_EQ(slot.TakeCalls(), Calls{"over 20,20 files a"});
	Step(Kind::Moved, _window, {180, 130});
	EXPECT_FALSE(slot.IsLit());
	EXPECT_EQ(listener.TakeCalls(), Calls{"enter 80,80 a"});
	EXPECT_EQ(listener.window, WindowSystem::GetPrimaryWindow());
	Step(Kind::Dropped, _window, {180, 130}, {"a"});
	EXPECT_EQ(listener.TakeCalls(), (Calls{"over 80,80 a", "over 80,80 a", "drop 80,80 a"}));
	EXPECT_EQ(slot.TakeCalls(), Calls{});
	Step(Kind::Entered, _window, {120, 70}, {"b"});
	Step(Kind::Dropped, _window, {120, 70}, {"b"});
	EXPECT_EQ(slot.Last(), "drop 20,20 b");
	EXPECT_EQ(listener.TakeCalls(), Calls{});
}

TEST_F(UIDragTest, HandlerMayRebuildItsElement) {
	UI::Context& context = MakeWindowContext();
	UI::ElementHandle first = Box(context, 10.0f, 10.0f, 50.0f);
	str seen = "nothing";
	const str captured = "a capture long enough for the heap";
	context.Events(first).onDragOver = [&context, &seen, first, captured](const UI::DragPayload&) {
		context.DestroyElement(first);
		seen = captured;
		return true;
	};
	context.Update();
	Step(Kind::Entered, _window, {20, 20}, {"a"});
	EXPECT_EQ(seen, captured);
	EXPECT_FALSE(WindowInternal::IsFileDragAccepted());
	Step(Kind::Left, _window);
}

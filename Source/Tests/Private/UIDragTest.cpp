#include "TestsPCH.h"

#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/UI.h"
#include "Shalltear/Core/Window.h"

#include "TestPlatform.h"
#include "WindowTestSupport.h"

using namespace Shalltear;

namespace {

	using Calls = std::vector<str>;

	class UIDragTest : public ::testing::Test {
	protected:
		void SetUp() override {
			WindowSystem::Initialize();
			RenderSystem::Initialize();
			UISystem::Initialize();
			_window = WindowSystem::Create(WindowTestSupport::HiddenDesc());
			if (!_window.IsValid() || _window->GetClientSize().x == 0) {
				GTEST_SKIP() << "no window on this system";
			}
		}

		void TearDown() override {
			UISystem::Terminate();
			RenderSystem::Terminate();
			WindowSystem::Terminate();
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
			context.Events(element).onDragOver = [&slot](const UI::DragPayload&) {
				const Vec2 pointer = slot.context->GetPointerPosition();
				slot.calls.push_back(std::format("over {},{} ", pointer.x, pointer.y));
				return slot.accepts;
			};
			context.Events(element).onDrop = [&slot](const UI::DragPayload&, Vec2 point) {
				slot.calls.push_back(std::format("drop {},{} ", point.x, point.y));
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

		Handle<Window> _window;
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

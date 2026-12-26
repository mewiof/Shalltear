#include "TestsPCH.h"

#include "Platform/Android/AndroidBridge.h"
#include "Window/WindowInternal.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/NativeWindow.h"
#include "Shalltear/Core/Window.h"
#include "Shalltear/Core/Window/WindowEvents.h"

#include <android/native_window.h>

using namespace Shalltear;

namespace {

	class AndroidWindowTest : public ::testing::Test {
	protected:
		void SetUp() override {
			if (!Android::GetVM()) {
				GTEST_SKIP() << "no activity (run with android_run.py --package)";
			}
			WindowSystem::Initialize();
			_initialized = true;
		}

		void TearDown() override {
			if (_initialized) {
				WindowSystem::Terminate();
			}
		}

		static bool PumpUntilVisible(Handle<Window> window) {
			for (int poll = 0; poll < 200 && window.IsValid() && !window->IsVisible(); ++poll) {
				WindowSystem::WaitEvents(0.05);
				WindowSystem::PumpEvents();
			}
			return window.IsValid() && window->IsVisible();
		}

		bool _initialized = false;
	};

	class AndroidWindowStateTest : public ::testing::Test {
	protected:
		void SetUp() override {
			WindowSystem::Initialize();
			_window = WindowSystem::Create(WindowDesc{});
			ASSERT_TRUE(_window.IsValid());
		}

		void TearDown() override {
			WindowSystem::Terminate();
		}

		static void PostDensity(i32 densityDPI) {
			Android::Record record;
			record.kind = Android::RecordKind::Configuration;
			record.value = densityDPI;
			Android::GetBridge().GetQueue().Post(record);
			WindowSystem::PumpEvents();
		}

		static void PostFinishedActivity() {
			Android::Record record;
			record.kind = Android::RecordKind::Destroy;
			record.value = 1;
			Android::GetBridge().GetQueue().Post(record);
			WindowSystem::PumpEvents();
		}

		Handle<Window> _window;
	};

	class CloseListener : public Object {
	public:
		void Subscribe() {
			WindowEvents::CloseRequested.Subscribe(EventBus::GetGlobal(), Handle<CloseListener>(this), &CloseListener::OnClose);
		}

		~CloseListener() override { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

		void OnClose(const WindowCloseRequestedEvent& event) {
			++asked;
			reason = event.reason;
			canCancel = event.canCancel;
			event.Cancel();
		}

		u32 asked = 0;
		bool canCancel = true;
		WindowCloseReason reason = WindowCloseReason::User;
	};

	class DensityListener : public Object {
	public:
		void Subscribe() {
			WindowEvents::DPIChanged.Subscribe(EventBus::GetGlobal(), Handle<DensityListener>(this), &DensityListener::OnChanged);
		}

		~DensityListener() override { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

		void OnChanged(const WindowDPIChangedEvent& event) {
			++published;
			scale = event.scale;
		}

		u32 published = 0;
		f32 scale = 0.0f;
	};

} // namespace

TEST_F(AndroidWindowTest, SecondWindowIsRefused) {
	const Handle<Window> first = WindowSystem::Create(WindowDesc{});
	ASSERT_TRUE(first.IsValid());
	EXPECT_FALSE(WindowSystem::Create(WindowDesc{}).IsValid());
	EXPECT_EQ(WindowSystem::GetWindowCount(), 1u);
}

TEST_F(AndroidWindowTest, ResizeReportsUprightSize) {
	const Handle<Window> window = WindowSystem::Create(WindowDesc{});
	ASSERT_TRUE(PumpUntilVisible(window));
	const NativeWindowHandle handle = window->GetNativeHandle();
	EXPECT_EQ(handle.system, NativeWindowSystem::Android);
	ASSERT_NE(handle.window, nullptr);
	ANativeWindow* surface = static_cast<ANativeWindow*>(handle.window);
	EXPECT_EQ(window->GetClientSize(), Vec2I(ANativeWindow_getWidth(surface), ANativeWindow_getHeight(surface)));
	EXPECT_GT(window->GetContentScale(), 0.0f);
	EXPECT_EQ(window->GetMonitor().bounds.size, window->GetClientSize());
	EXPECT_GT(window->GetMonitor().refreshRate, 0.0f);
}

TEST_F(AndroidWindowTest, PointsInsideFindTheWindow) {
	const Handle<Window> window = WindowSystem::Create(WindowDesc{});
	ASSERT_TRUE(PumpUntilVisible(window));
	const Vec2I size = window->GetClientSize();
	EXPECT_EQ(WindowSystem::GetWindowAtPoint({0, 0}), window);
	EXPECT_EQ(WindowSystem::GetWindowAtPoint({size.x - 1, size.y - 1}), window);
	EXPECT_FALSE(WindowSystem::GetWindowAtPoint(size).IsValid());
	EXPECT_FALSE(WindowSystem::GetWindowAtPoint({0, 0}, window).IsValid());
}

TEST_F(AndroidWindowTest, ClipboardRoundTrips) {
	const Handle<Window> window = WindowSystem::Create(WindowDesc{});
	ASSERT_TRUE(PumpUntilVisible(window));
	const str previous = WindowSystem::GetClipboardText();
	ASSERT_TRUE(WindowSystem::SetClipboardText("Shalltear clipboard \xc3\xa9"));
	EXPECT_EQ(WindowSystem::GetClipboardText(), "Shalltear clipboard \xc3\xa9");
	WindowSystem::SetClipboardText(previous);
}

TEST_F(AndroidWindowStateTest, RenderSizeIsKept) {
	WindowInternal::SetRenderSize(*_window.Get(), {320, 200});
	EXPECT_EQ(WindowInternal::GetRenderSizeOverride(*_window.Get()), Vec2I(320, 200));
	WindowInternal::SetRenderSize(*_window.Get(), {0, 0});
	EXPECT_EQ(WindowInternal::GetRenderSizeOverride(*_window.Get()), Vec2I());
}

TEST_F(AndroidWindowStateTest, FinishedActivityClosesTheWindow) {
	CloseListener listener;
	listener.Subscribe();
	PostFinishedActivity();
	EXPECT_EQ(listener.asked, 1u);
	EXPECT_EQ(listener.reason, WindowCloseReason::System);
	EXPECT_FALSE(listener.canCancel);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(_window.IsValid());
}

TEST_F(AndroidWindowStateTest, OwnQuitRaisesNoCloseRequest) {
	static u32 finished;
	finished = 0;
	const Android::JavaHooks before = Android::GetBridge().GetHooks();
	Android::JavaHooks hooks = before;
	hooks.finishActivity = [] { ++finished; };
	Android::GetBridge().SetHooks(hooks);
	CloseListener listener;
	listener.Subscribe();
	Application::Quit();
	Android::GetBridge().SetHooks(before);
	WindowSystem::PumpEvents();
	EXPECT_EQ(finished, 1u);
	EXPECT_TRUE(_window.IsValid());

	PostFinishedActivity();
	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.asked, 0u);
	EXPECT_FALSE(_window.IsValid());
}

TEST_F(AndroidWindowStateTest, QuitWithoutActivityClosesTheWindow) {
	const Android::JavaHooks before = Android::GetBridge().GetHooks();
	Android::JavaHooks hooks = before;
	hooks.finishActivity = nullptr;
	Android::GetBridge().SetHooks(hooks);
	Application::Quit();
	Android::GetBridge().SetHooks(before);
	WindowSystem::PumpEvents();
	EXPECT_FALSE(_window.IsValid());
}

TEST_F(AndroidWindowStateTest, DensityChangePublishesDPIChanged) {
	PostDensity(160);
	DensityListener listener;
	listener.Subscribe();
	PostDensity(480);
	EXPECT_EQ(listener.published, 1u);
	EXPECT_FLOAT_EQ(listener.scale, 3.0f);
	EXPECT_FLOAT_EQ(_window->GetContentScale(), 3.0f);
	PostDensity(480);
	EXPECT_EQ(listener.published, 1u);
	PostDensity(320);
	EXPECT_EQ(listener.published, 2u);
	EXPECT_FLOAT_EQ(_window->GetContentScale(), 2.0f);
}

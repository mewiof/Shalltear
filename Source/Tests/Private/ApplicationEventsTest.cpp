#include "TestsPCH.h"

#include "TestPlatform.h"
#include "WindowTestSupport.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Window/WindowEvents.h"
#include "Shalltear/Core/Window/WindowSystem.h"

using namespace Shalltear;
using WindowTestSupport::HiddenDesc;

namespace {

	class CloseRecorder : public Object {
	public:
		void Subscribe() {
			WindowEvents::CloseRequested.Subscribe(EventBus::GetGlobal(), Handle<CloseRecorder>(this), &CloseRecorder::OnClose);
		}

		~CloseRecorder() override { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

		void OnClose(const WindowCloseRequestedEvent& event) {
			++count;
			event.Cancel();
		}

		int count = 0;
	};

	class ApplicationEventsTest : public WindowTest {};

} // namespace

TEST_F(ApplicationEventsTest, QuitClosesEachWindowUnasked) {
	ASSERT_TRUE(WindowSystem::Create(HiddenDesc()).IsValid());
	ASSERT_TRUE(WindowSystem::Create(HiddenDesc()).IsValid());
	auto recorder = MakeShared<CloseRecorder>();
	recorder->Subscribe();

	Application::Quit();
	EXPECT_EQ(WindowSystem::GetWindowCount(), 2u);
	WindowSystem::PumpEvents();

	EXPECT_EQ(recorder->count, 0);
	EXPECT_EQ(WindowSystem::GetWindowCount(), 0u);
}

TEST_F(ApplicationEventsTest, QuitHandlerReplacesClosing) {
	const Handle<Window> window = WindowSystem::Create(HiddenDesc());
	ASSERT_TRUE(window.IsValid());
	u32 calls = 0;
	Application::SetQuitHandler([](void* user) { ++*static_cast<u32*>(user); }, &calls);
	Application::Quit();
	WindowSystem::PumpEvents();
	EXPECT_EQ(calls, 1u);
	EXPECT_TRUE(window.IsValid());

	Application::SetQuitHandler(nullptr, nullptr);
	Application::Quit();
	WindowSystem::PumpEvents();
	EXPECT_EQ(calls, 1u);
	EXPECT_FALSE(window.IsValid());
}

TEST_F(ApplicationEventsTest, TerminateForgetsTheQuitHandler) {
	u32 calls = 0;
	Application::SetQuitHandler([](void* user) { ++*static_cast<u32*>(user); }, &calls);
	WindowSystem::Terminate();
	WindowSystem::Initialize();
	Application::Quit();
	EXPECT_EQ(calls, 0u);
}

TEST_F(ApplicationEventsTest, QuitWithoutWindowsRequestsNothing) {
	auto recorder = MakeShared<CloseRecorder>();
	recorder->Subscribe();
	Application::Quit();
	EXPECT_EQ(recorder->count, 0);
}

TEST_F(ApplicationEventsTest, NativeHandleIsNullOffAndroid) {
	const NativeApplicationHandle handle = Application::GetNativeHandle();
	EXPECT_EQ(handle.javaVM, nullptr);
	EXPECT_EQ(handle.activity, nullptr);
}

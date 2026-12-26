#include "TestsPCH.h"

#include "Shalltear/Core/NativeWindow.h"
#include "Shalltear/Core/Window.h"

#include "FileDragTestSupport.h"
#include "WindowTestSupport.h"

#include <chrono>
#include <optional>
#include <thread>
#include <utility>

#include <dlfcn.h>

#include "Platform/Linux/Window/X11/X11API.h"

using namespace Shalltear;
using FileDragTestSupport::Calls;
using FileDragTestSupport::Listener;

namespace {

	class DragSource {
	public:
		str list = "file:///art/one.png\r\nfile:///art/za%C5%BC%C3%B3%C5%82%C4%87.png\r\n";
		bool answers = true;
		size_t chunkBytes = 0;

		std::vector<bool> statuses;
		std::optional<bool> finished;

		~DragSource() {
			if (_display) {
				_x.XCloseDisplay(_display);
			}
		}

		bool Open(Handle<Shalltear::Window> target) {
			_x.x11 = ::dlopen("libX11.so.6", RTLD_NOW | RTLD_NODELETE);
			if (!_x.x11) {
				return false;
			}
#define SLT_TEST_BIND(name) _x.name = reinterpret_cast<decltype(_x.name)>(::dlsym(_x.x11, #name));
			SLT_X11_FUNCS(SLT_TEST_BIND)
#undef SLT_TEST_BIND
			_display = _x.XOpenDisplay(nullptr);
			if (!_display) {
				return false;
			}
			_window = _x.XCreateWindow(_display, DefaultRootWindow(_display), 0, 0, 1, 1, 0, CopyFromParent, InputOutput, nullptr, 0, nullptr);
			_x.XSetSelectionOwner(_display, Named("XdndSelection"), _window, CurrentTime);
			_target = target;
			return true;
		}

		void Enter(const char* type = "text/uri-list") { Send("XdndEnter", 5L << 24, static_cast<long>(Named(type))); }
		void Move(i32 x, i32 y) {
			const Vec2I at = _target->ClientToScreen({x, y});
			Send("XdndPosition", 0, (static_cast<long>(at.x) << 16) | at.y, CurrentTime, static_cast<long>(Named("XdndActionCopy")));
		}
		void Leave() { Send("XdndLeave"); }
		void Drop() { Send("XdndDrop", 0, CurrentTime); }
		void Crash() {
			_x.XDestroyWindow(_display, _window);
			_x.XFlush(_display);
		}

		void Serve() {
			while (_x.XPending(_display) > 0) {
				XEvent event{};
				_x.XNextEvent(_display, &event);
				if (event.type == SelectionRequest) {
					_requests.push_back(event.xselectionrequest);
				} else if (event.type == ClientMessage && event.xclient.message_type == Named("XdndStatus")) {
					statuses.push_back((event.xclient.data.l[1] & 1) != 0);
				} else if (event.type == ClientMessage && event.xclient.message_type == Named("XdndFinished")) {
					finished = (event.xclient.data.l[1] & 1) != 0;
				} else if (event.type == PropertyNotify && event.xproperty.state == PropertyDelete && _inParts) {
					SendPart(event.xproperty.window, event.xproperty.atom);
				}
			}
			if (answers) {
				for (const XSelectionRequestEvent& request : std::exchange(_requests, {})) {
					Answer(request);
				}
			}
			_x.XFlush(_display);
		}
	private:
		Atom Named(const char* name) { return _x.XInternAtom(_display, name, False); }

		void Send(const char* type, long first = 0, long second = 0, long third = 0, long fourth = 0) {
			const auto window = static_cast<::Window>(reinterpret_cast<uintptr_t>(_target->GetNativeHandle().window));
			XEvent event{};
			event.xclient.type = ClientMessage;
			event.xclient.window = window;
			event.xclient.message_type = Named(type);
			event.xclient.format = 32;
			const long data[] = {static_cast<long>(_window), first, second, third, fourth};
			std::copy(std::begin(data), std::end(data), event.xclient.data.l);
			_x.XSendEvent(_display, window, False, 0, &event);
			_x.XFlush(_display);
		}

		void Answer(const XSelectionRequestEvent& request) {
			if (chunkBytes > 0) {
				_inParts = true;
				_sent = 0;
				_x.XSelectInput(_display, request.requestor, PropertyChangeMask);
				const long size = static_cast<long>(list.size());
				_x.XChangeProperty(_display, request.requestor, request.property, Named("INCR"), 32, PropModeReplace,
								   reinterpret_cast<const unsigned char*>(&size), 1);
			} else {
				Put(request.requestor, request.property, list);
			}
			XEvent reply{};
			reply.xselection.type = SelectionNotify;
			reply.xselection.requestor = request.requestor;
			reply.xselection.selection = request.selection;
			reply.xselection.target = request.target;
			reply.xselection.property = request.property;
			reply.xselection.time = request.time;
			_x.XSendEvent(_display, request.requestor, False, 0, &reply);
		}

		void SendPart(::Window window, Atom property) {
			const str part = list.substr(_sent, chunkBytes);
			_sent += part.size();
			_inParts = !part.empty();
			Put(window, property, part);
		}

		void Put(::Window window, Atom property, const str& text) {
			_x.XChangeProperty(_display, window, property, Named("text/uri-list"), 8, PropModeReplace,
							   reinterpret_cast<const unsigned char*>(text.data()), static_cast<int>(text.size()));
		}

		Linux::X11API _x;
		Display* _display = nullptr;
		::Window _window = 0;
		Handle<Shalltear::Window> _target;
		std::vector<XSelectionRequestEvent> _requests;
		bool _inParts = false;
		size_t _sent = 0;
	};

	class LinuxFileDragTest : public WindowTest {
	protected:
		void SetUp() override {
			WindowTest::SetUp();
			if (IsSkipped()) {
				return;
			}
			WindowDesc desc = WindowTestSupport::HiddenDesc();
			desc.position = Vec2I{40, 60};
			_window = WindowSystem::Create(desc);
			ASSERT_TRUE(_window.IsValid());
			if (_window->GetNativeHandle().system != NativeWindowSystem::Xlib) {
				GTEST_SKIP() << "no X11 window";
			}
			ASSERT_TRUE(_source.Open(_window));
		}

		template <typename TDone>
		bool RunUntil(TDone&& done) {
			const auto start = std::chrono::steady_clock::now();
			while (std::chrono::steady_clock::now() - start < std::chrono::seconds(10)) {
				WindowSystem::PumpEvents();
				_source.Serve();
				if (done()) {
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return false;
		}

		bool MoveAndWait(i32 x, i32 y) {
			const size_t before = _source.statuses.size();
			_source.Move(x, y);
			return RunUntil([this, before] { return _source.statuses.size() > before; });
		}

		static constexpr const char* PATHS = "/art/one.png|/art/za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87.png";

		Handle<Shalltear::Window> _window;
		DragSource _source;
	};

} // namespace

TEST_F(LinuxFileDragTest, SourceHearsGamesAnswer) {
	Listener listener;
	listener.refuseFromX = 100;
	_source.Enter();
	ASSERT_TRUE(MoveAndWait(20, 30));
	ASSERT_TRUE(MoveAndWait(150, 30));
	ASSERT_TRUE(MoveAndWait(40, 50));
	EXPECT_EQ(_source.statuses, (std::vector<bool>{true, false, true}));
	EXPECT_EQ(listener.First(), str("enter 20,30 ") + PATHS);

	_source.Drop();
	ASSERT_TRUE(RunUntil([this] { return _source.finished.has_value(); }));
	EXPECT_TRUE(*_source.finished);
	EXPECT_EQ(listener.Last(), str("drop 40,50 ") + PATHS);
	EXPECT_EQ(listener.drops, 1u);
	EXPECT_EQ(listener.leaves, 0u);
}

TEST_F(LinuxFileDragTest, AnswerMayChangeUnderAStillPointer) {
	Listener listener;
	_source.Enter();
	ASSERT_TRUE(MoveAndWait(20, 30));
	listener.refuse = true;
	ASSERT_TRUE(RunUntil([this] { return _source.statuses.size() == 2; }));
	EXPECT_EQ(_source.statuses, (std::vector<bool>{true, false}));

	_source.Drop();
	ASSERT_TRUE(RunUntil([this] { return _source.finished.has_value(); }));
	EXPECT_FALSE(*_source.finished);
	EXPECT_EQ(listener.drops, 0u);
	EXPECT_EQ(listener.leaves, 1u);
}

TEST_F(LinuxFileDragTest, LinksAndTextAreRefused) {
	Listener listener;
	const str files = std::exchange(_source.list, "https://shalltear.dev/one.png\r\n");
	_source.Enter();
	ASSERT_TRUE(MoveAndWait(20, 30));
	ASSERT_TRUE(MoveAndWait(25, 35));
	_source.Leave();
	_source.list = files;
	_source.Enter("text/plain");
	ASSERT_TRUE(MoveAndWait(20, 30));
	EXPECT_EQ(_source.statuses, (std::vector<bool>{false, false, false}));
	EXPECT_EQ(listener.TakeCalls(), Calls{});
}

TEST_F(LinuxFileDragTest, NamesMayComeAtTheDrop) {
	Listener listener;
	_source.answers = false;
	_source.Enter();
	ASSERT_TRUE(MoveAndWait(20, 30));
	EXPECT_EQ(_source.statuses, std::vector<bool>{true});
	EXPECT_EQ(listener.First(), "enter 20,30 ");

	_source.answers = true;
	_source.Drop();
	ASSERT_TRUE(RunUntil([this] { return _source.finished.has_value(); }));
	EXPECT_TRUE(*_source.finished);
	EXPECT_EQ(listener.Last(), str("drop 20,30 ") + PATHS);
}

TEST_F(LinuxFileDragTest, LongListsArriveInParts) {
	Listener listener;
	_source.chunkBytes = 16;
	_source.Enter();
	ASSERT_TRUE(MoveAndWait(20, 30));
	EXPECT_EQ(listener.First(), str("enter 20,30 ") + PATHS);
	_source.Leave();
	ASSERT_TRUE(RunUntil([&listener] { return listener.leaves == 1; }));
}

TEST_F(LinuxFileDragTest, CrashedSourceEndsHover) {
	Listener listener;
	_source.Enter();
	ASSERT_TRUE(MoveAndWait(20, 30));
	_source.Crash();
	ASSERT_TRUE(RunUntil([&listener] { return listener.leaves == 1; }));
	listener.TakeCalls();
	WindowSystem::PumpEvents();
	EXPECT_EQ(listener.TakeCalls(), Calls{});
}

#pragma once

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Window.h"
#include "Window/FileDrag.h"

#include "WindowTestSupport.h"

#include <gtest/gtest.h>

#include <format>
#include <span>
#include <utility>
#include <vector>

namespace FileDragTestSupport {

	using Shalltear::EventBus;
	using Shalltear::Handle;
	using Shalltear::i32;
	using Shalltear::str;
	using Shalltear::u32;
	using Shalltear::Vec2I;

	using Calls = std::vector<str>;

	inline str Join(std::span<const str> paths) {
		str joined;
		for (const str& path : paths) {
			joined += (joined.empty() ? "" : "|") + path;
		}
		return joined;
	}

	class Listener : public Shalltear::Object {
	public:
		explicit Listener(bool takesDrops = true) {
			EventBus& bus = EventBus::GetGlobal();
			Handle<Listener> self(this);
			Shalltear::WindowEvents::FilesDragged.Subscribe(bus, self, &Listener::OnDragged);
			Shalltear::WindowEvents::FilesDragLeft.Subscribe(bus, self, &Listener::OnLeft);
			if (takesDrops) {
				Shalltear::WindowEvents::FilesDropped.Subscribe(bus, self, &Listener::OnDropped);
			}
		}
		~Listener() override { EventBus::GetGlobal().UnsubscribeAll(GetInstanceId()); }

		void OnDragged(const Shalltear::FilesDraggedEvent& event) {
			Note(event.entered ? "enter" : "over", event.clientPosPx, event.paths);
			window = event.window;
			++hovers;
			if (refuse || event.clientPosPx.x >= refuseFromX) {
				event.Refuse();
			}
		}
		void OnLeft(const Shalltear::FilesDragLeftEvent& event) {
			calls.push_back("left");
			window = event.window;
			++leaves;
		}
		void OnDropped(const Shalltear::FilesDroppedEvent& event) {
			Note("drop", event.clientPosPx, event.paths);
			window = event.window;
			++drops;
		}

		Calls TakeCalls() { return std::exchange(calls, {}); }
		str First() const { return calls.empty() ? "nothing" : calls.front(); }
		str Last() const { return calls.empty() ? "nothing" : calls.back(); }

		Calls calls;
		Handle<Shalltear::Window> window;
		Vec2I point;
		std::vector<str> paths;
		u32 hovers = 0;
		u32 leaves = 0;
		u32 drops = 0;
		bool refuse = false;
		i32 refuseFromX = 100000;
	private:
		void Note(const char* what, Vec2I at, std::span<const str> files) {
			calls.push_back(std::format("{} {},{} {}", what, at.x, at.y, Join(files)));
			point = at;
			paths.assign(files.begin(), files.end());
		}
	};

	class DragTest : public ::testing::Test {
	protected:
		using Kind = Shalltear::WindowInternal::FileDragStep::Kind;

		void SetUp() override {
			Shalltear::WindowSystem::Initialize();
			_window = Shalltear::WindowSystem::Create(WindowTestSupport::HiddenDesc());
			if (!_window.IsValid() || _window->GetClientSize().x == 0) {
				GTEST_SKIP() << "no window on this system";
			}
		}
		void TearDown() override { Shalltear::WindowSystem::Terminate(); }

		static void Step(Kind kind, Handle<Shalltear::Window> window, Vec2I point = {}, std::vector<str> paths = {}) {
			Shalltear::WindowInternal::PostFileDrag({kind, window, point, std::move(paths)});
			Shalltear::WindowSystem::PumpEvents();
		}

		Handle<Shalltear::Window> _window;
	};

} // namespace FileDragTestSupport

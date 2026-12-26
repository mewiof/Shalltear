#include "Window/FileDrag.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/Window/WindowEvents.h"

#include "Window/WindowInternal.h"

#include <utility>

namespace Shalltear::WindowInternal {

	namespace {

		constexpr f64 HIGHLIGHT_FADE_SECONDS = 0.5;

		void PublishLeft(FileDragState& drag) {
			const Handle<Window> window = std::exchange(drag.eventsWindow, Handle<Window>{});
			if (window.GetInstanceId() != 0) {
				WindowEvents::FilesDragLeft.Publish(EventBus::GetGlobal(), FilesDragLeftEvent{window});
			}
		}

		void Offer(FileDragState& drag, bool dropped) {
			drag.eventsAsked = false;
			DragAnswer answer = drag.target ? drag.target->OfferFiles(drag.window, drag.clientPosPx, dropped) : DragAnswer::None;
			if (answer == DragAnswer::None) {
				const Window* window = drag.window.Get();
				answer = OfferFilesToEvents(drag.window, window ? ClientToRender(*window, drag.clientPosPx) : drag.clientPosPx, dropped);
			}
			if (!drag.eventsAsked) {
				PublishLeft(drag);
			}
			if (answer != DragAnswer::None) {
				drag.awakeUntilTicks =
					Time::GetTicks() + static_cast<u64>(HIGHLIGHT_FADE_SECONDS * static_cast<f64>(Time::GetTicksPerSecond()));
			}
			drag.accepted = answer == DragAnswer::Accepted;
		}

		void EndDrag(FileDragState& drag) {
			if (!drag.active) {
				return;
			}
			drag.active = false;
			drag.accepted = false;
			if (drag.target) {
				drag.target->EndFileDrag();
			}
			PublishLeft(drag);
			drag.window = {};
			drag.paths.clear();
		}

		void Apply(FileDragState& drag, FileDragStep& step) {
			switch (step.kind) {
			case FileDragStep::Kind::Entered:
				EndDrag(drag);
				[[fallthrough]];
			case FileDragStep::Kind::Dropped:
				drag.active = true;
				drag.window = step.window;
				drag.clientPosPx = step.clientPosPx;
				drag.paths = std::move(step.paths);
				if (drag.target) {
					drag.target->SetDraggedFiles(drag.paths);
				}
				if (step.kind == FileDragStep::Kind::Dropped) {
					if (drag.window.IsValid()) {
						Offer(drag, true);
					}
					EndDrag(drag);
				}
				break;
			case FileDragStep::Kind::Moved:
				drag.clientPosPx = step.clientPosPx;
				break;
			case FileDragStep::Kind::Left:
				EndDrag(drag);
				break;
			}
		}

	} // anonymous namespace

	void PostFileDrag(FileDragStep step) {
		FileDragState& drag = GetState().fileDrag;
		std::lock_guard<std::mutex> lock(drag.stepsMutex);
		drag.steps.push_back(std::move(step));
	}

	bool IsFileDragAccepted() {
		return GetState().fileDrag.accepted;
	}

	void PumpFileDrag() {
		FileDragState& drag = GetState().fileDrag;
		std::vector<FileDragStep> steps;
		{
			std::lock_guard<std::mutex> lock(drag.stepsMutex);
			steps.swap(drag.steps);
		}
		for (FileDragStep& step : steps) {
			Apply(drag, step);
		}
		if (!drag.active) {
			return;
		}
		if (!drag.window.IsValid()) {
			EndDrag(drag);
			return;
		}
		Offer(drag, false);
		WindowBackend::AnswerFileDrag(drag.accepted);
	}

	void ResetFileDrag() {
		FileDragState& drag = GetState().fileDrag;
		EndDrag(drag);
		drag.steps.clear();
		drag.awakeUntilTicks = 0;
	}

	DragAnswer OfferFilesToEvents(Handle<Window> window, Vec2I posPx, bool dropped) {
		FileDragState& drag = GetState().fileDrag;
		EventBus& bus = EventBus::GetGlobal();
		const bool taken = bus.HasSubscribers(WindowEvents::FilesDropped.GetId());
		if (!drag.active || (!taken && !bus.HasSubscribers(WindowEvents::FilesDragged.GetId()))) {
			return DragAnswer::None;
		}
		drag.eventsAsked = true;
		const bool entered = std::exchange(drag.eventsWindow, window).GetInstanceId() == 0;
		const FilesDraggedEvent event(window, posPx, drag.paths, entered);
		WindowEvents::FilesDragged.Publish(bus, event);
		if (!taken || event.IsRefused()) {
			return DragAnswer::Refused;
		}
		if (dropped) {
			drag.eventsWindow = {};
			WindowEvents::FilesDropped.Publish(bus, FilesDroppedEvent{window, posPx, drag.paths});
		}
		return DragAnswer::Accepted;
	}

} // namespace Shalltear::WindowInternal

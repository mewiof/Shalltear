#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/Window/Window.h"

#include "Window/DragAnswer.h"

#include <mutex>
#include <vector>

namespace Shalltear::WindowInternal {

	struct FileDragStep {
		enum class Kind : u8 {
			Entered = 0,
			Moved,
			Left,
			Dropped,
		};
		Kind kind = Kind::Moved;
		Handle<Window> window;
		Vec2I clientPosPx;
		std::vector<str> paths;
	};

	class IFileDragTarget {
	public:
		virtual ~IFileDragTarget() = default;

		virtual void SetDraggedFiles(const std::vector<str>& paths) = 0;
		virtual DragAnswer OfferFiles(Handle<Window> window, Vec2I clientPosPx, bool dropped) = 0;
		virtual void EndFileDrag() = 0;
	};

	struct FileDragState {
		std::mutex stepsMutex;
		std::vector<FileDragStep> steps;

		IFileDragTarget* target = nullptr;

		bool active = false;
		bool accepted = false;
		Handle<Window> window;
		Vec2I clientPosPx;
		std::vector<str> paths;

		bool eventsAsked = false;
		Handle<Window> eventsWindow;

		u64 awakeUntilTicks = 0;
	};

	SHALLTEAR_CORE_API void PostFileDrag(FileDragStep step);
	SHALLTEAR_CORE_API bool IsFileDragAccepted();

	void PumpFileDrag();
	void ResetFileDrag();
	DragAnswer OfferFilesToEvents(Handle<Window> window, Vec2I posPx, bool dropped);

} // namespace Shalltear::WindowInternal

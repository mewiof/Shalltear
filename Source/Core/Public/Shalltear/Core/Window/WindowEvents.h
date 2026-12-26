#pragma once

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/StringHash.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/Window/Window.h"

#include <span>
#include <vector>

namespace Shalltear {

	struct WindowCreatedEvent {
		Handle<Window> window;
	};

	enum class WindowCloseReason : u8 {
		User = 0,
		// sign-out, shutdown, activity finished by Android
		System,
	};

	struct WindowCloseRequestedEvent {
		Handle<Window> window;
		WindowCloseReason reason = WindowCloseReason::User;
		// false for last chance to save
		bool canCancel = true;

		WindowCloseRequestedEvent() = default;
		WindowCloseRequestedEvent(Handle<Window> window, WindowCloseReason reason, bool canCancel)
			: window(window), reason(reason), canCancel(canCancel) {}
		// Cancel on a copy would be lost
		WindowCloseRequestedEvent(const WindowCloseRequestedEvent&) = delete;
		WindowCloseRequestedEvent& operator=(const WindowCloseRequestedEvent&) = delete;

		void Cancel() const { _cancelled = true; }
		bool IsCancelled() const { return canCancel && _cancelled; }
	private:
		mutable bool _cancelled = false;
	};

	struct WindowDestroyingEvent {
		Handle<Window> window;
	};

	struct WindowDestroyedEvent {
		u64 windowId = 0;
	};

	struct WindowResizedEvent {
		Handle<Window> window;
		Vec2I clientSizePx;
		bool live = false;
	};

	struct WindowMovedEvent {
		Handle<Window> window;
		Vec2I positionPx;
	};

	struct WindowDPIChangedEvent {
		Handle<Window> window;
		f32 scale = 1.0f;
		RectI suggestedRect;
	};

	struct WindowFocusEvent {
		Handle<Window> window;
		bool focused = false;
	};

	struct WindowStateEvent {
		Handle<Window> window;
		WindowState state = WindowState::Normal;
	};

	struct WindowSurfaceEvent {
		Handle<Window> window;
		bool available = false;
	};

	struct WindowDragBeganEvent {
		Handle<Window> window;
		Vec2I screenCursorPx;
	};

	struct WindowDragMovedEvent {
		Handle<Window> window;
		Vec2I screenCursorPx;
		RectI windowRect;
	};

	struct WindowDragEndedEvent {
		Handle<Window> window;
		Vec2I screenCursorPx;
	};

	// per frame while files from other apps are over window
	struct FilesDraggedEvent {
		Handle<Window> window;
		// content pxs like Input::GetMousePosition
		Vec2I clientPosPx;
		// valid during callback, empty on Web until dropped
		std::span<const str> paths;
		bool entered = false;

		FilesDraggedEvent() = default;
		FilesDraggedEvent(Handle<Window> window, Vec2I clientPosPx, std::span<const str> paths, bool entered)
			: window(window), clientPosPx(clientPosPx), paths(paths), entered(entered) {}
		// Refuse on a copy would be lost
		FilesDraggedEvent(const FilesDraggedEvent&) = delete;
		FilesDraggedEvent& operator=(const FilesDraggedEvent&) = delete;

		void Refuse() const { _refused = true; }
		bool IsRefused() const { return _refused; }
	private:
		mutable bool _refused = false;
	};

	struct FilesDragLeftEvent {
		Handle<Window> window;
	};

	struct FilesDroppedEvent {
		Handle<Window> window;
		Vec2I clientPosPx;
		std::vector<str> paths;
	};

	struct MonitorsChangedEvent {};

	namespace WindowEvents {
		inline constexpr Event<WindowCreatedEvent> Created{"Window.Created"_hash};
		inline constexpr Event<WindowCloseRequestedEvent> CloseRequested{"Window.CloseRequested"_hash};
		inline constexpr Event<WindowDestroyingEvent> Destroying{"Window.Destroying"_hash};
		inline constexpr Event<WindowDestroyedEvent> Destroyed{"Window.Destroyed"_hash};
		inline constexpr Event<WindowResizedEvent> Resized{"Window.Resized"_hash};
		inline constexpr Event<WindowMovedEvent> Moved{"Window.Moved"_hash};
		inline constexpr Event<WindowDPIChangedEvent> DPIChanged{"Window.DpiChanged"_hash};
		inline constexpr Event<WindowFocusEvent> Focus{"Window.Focus"_hash};
		inline constexpr Event<WindowStateEvent> StateChanged{"Window.StateChanged"_hash};
		// handlers should drop what draws to the native surface before returning
		inline constexpr Event<WindowSurfaceEvent> SurfaceChanged{"Window.SurfaceChanged"_hash};
		inline constexpr Event<WindowDragBeganEvent> DragBegan{"Window.DragBegan"_hash};
		inline constexpr Event<WindowDragMovedEvent> DragMoved{"Window.DragMoved"_hash};
		inline constexpr Event<WindowDragEndedEvent> DragEnded{"Window.DragEnded"_hash};
		// refused without FilesDropped subscriber
		inline constexpr Event<FilesDraggedEvent> FilesDragged{"Window.FilesDragged"_hash};
		inline constexpr Event<FilesDragLeftEvent> FilesDragLeft{"Window.FilesDragLeft"_hash};
		inline constexpr Event<FilesDroppedEvent> FilesDropped{"Window.FilesDropped"_hash};
		inline constexpr Event<MonitorsChangedEvent> MonitorsChanged{"Window.MonitorsChanged"_hash};
	} // namespace WindowEvents

} // namespace Shalltear

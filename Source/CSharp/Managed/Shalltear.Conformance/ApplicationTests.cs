using System;
using System.Runtime.InteropServices;

using Shalltear.Interop;

namespace Shalltear.Conformance;

static unsafe class ApplicationTests {
	static int _quits;

	[UnmanagedCallersOnly]
	static void CountQuit(void* user) {
		_quits += (int)(nint)user;
	}

	[ConformanceTest]
	internal static void QuitCallsItsHandlerOnly() {
		int asked = 0;
		ulong subscription = WindowEvents.SubscribeCloseRequested(requested => ++asked);
		_quits = 0;
		Application.SetQuitHandler((ulong)(delegate* unmanaged<void*, void>)&CountQuit, 3);
		Application.Quit();
		Application.SetQuitHandler(0, 0);
		EngineEvents.Unsubscribe(subscription);
		Check.Equal(3, _quits);
		Check.Equal(0, asked);
	}

	[ConformanceTest]
	internal static void CancelReachesThePublisher() {
		WindowCloseReason reason = WindowCloseReason.System;
		ulong subscription = WindowEvents.SubscribeCloseRequested(requested => {
			reason = requested.Reason;
			requested.Cancel();
		});
		using WindowCloseRequestedEvent asked = new();
		Check.True(asked.CanCancel && !asked.IsCancelled, "open to a cancel");
		WindowEvents.PublishCloseRequested(asked);
		Check.True(asked.IsCancelled, "cancelled by its handler");
		Check.Equal(WindowCloseReason.User, reason);
		using WindowCloseRequestedEvent last = new();
		last.CanCancel = false;
		last.Reason = WindowCloseReason.System;
		WindowEvents.PublishCloseRequested(last);
		EngineEvents.Unsubscribe(subscription);
		Check.True(!last.IsCancelled, "last request can't be cancelled");
		Check.Equal(WindowCloseReason.System, reason);
	}

	[ConformanceTest]
	internal static void NewBusHasNoSubscribers() {
		using EventBus bus = new();
		Check.True(!bus.HasSubscribers(new StringHash("Window.CloseRequested")), "nobody subscribed");
	}

	[ConformanceTest]
	internal static void EventEndsWithItsHandler() {
		WindowCloseRequestedEvent? late = null;
		ulong subscription = WindowEvents.SubscribeCloseRequested(requested => late = requested);
		using WindowCloseRequestedEvent payload = new();
		WindowEvents.PublishCloseRequested(payload);
		EngineEvents.Unsubscribe(subscription);
		Check.True(late is not null && !late.IsAlive, "ended");
		bool refused = false;
		try {
			late!.Window = null;
		} catch (ObjectDisposedException) {
			refused = true;
		}
		Check.True(refused, "late write refused");
	}

	[ConformanceTest]
	internal static void DraggedFilesCanBeRefused() {
		string seen = "";
		ulong dragged = WindowEvents.SubscribeFilesDragged(files => {
			seen += (files.Entered ? "entered " : "at ") + files.ClientPosPx.x + " " + string.Join("|", files.Paths) + ";";
			if (files.ClientPosPx.x > 100) {
				files.Refuse();
			}
		});
		ulong left = WindowEvents.SubscribeFilesDragLeft(gone => seen += "left");
		using FilesDraggedEvent taken = new() { Entered = true, ClientPosPx = new Vec2I(20, 30), Paths = ["C:/Art/a.png", "C:/Art/b.png"] };
		WindowEvents.PublishFilesDragged(taken);
		Check.True(!taken.IsRefused, "open to a drop");
		using FilesDraggedEvent refused = new() { ClientPosPx = new Vec2I(200, 30) };
		WindowEvents.PublishFilesDragged(refused);
		Check.True(refused.IsRefused, "refused by its handler");
		using FilesDragLeftEvent gone = new();
		WindowEvents.PublishFilesDragLeft(gone);
		EngineEvents.Unsubscribe(dragged);
		EngineEvents.Unsubscribe(left);
		Check.Equal("entered 20 C:/Art/a.png|C:/Art/b.png;at 200 ;left", seen);
	}

	[ConformanceTest]
	internal static void NativeHandleCrossesAsPointers() {
		NativeApplicationHandle handle = Application.NativeHandle;
		Check.Equal(handle.javaVM == 0, handle.activity == 0);
		Check.Equal(handle.javaVM == 0, handle.classLoader == 0);
		Check.Equal((nint)handle.classLoader, handle.ClassLoader);
		Check.Equal((nint)handle.javaVM, handle.JavaVM);
		Check.Equal((nint)handle.activity, handle.Activity);
	}

	[ConformanceTest]
	internal static void LifecycleEventsTakeSubscriptions() {
		ulong suspending = ApplicationEvents.SubscribeSuspending(() => {});
		ulong resumed = ApplicationEvents.SubscribeResumed(() => {});
		ulong memoryLow = ApplicationEvents.SubscribeMemoryLow(() => {});
		Check.True(suspending != 0 && resumed != 0 && memoryLow != 0, "subscribed");
		Check.True(suspending != resumed && resumed != memoryLow, "distinct");
		EngineEvents.Unsubscribe(suspending);
		EngineEvents.Unsubscribe(resumed);
		EngineEvents.Unsubscribe(memoryLow);
	}
}

static class WindowProbe {
	[ConformanceTest]
	internal static void ClosesUnlessCancelled() {
		if (!WindowSystem.IsInitialized) {
			BindingProbe.Record("no windows");
			return;
		}
		using WindowDesc desc = new();
		desc.Flags = WindowFlags.Hidden;
		Window window = WindowSystem.Create(desc)!;
		int asked = 0;
		ulong subscription = WindowEvents.SubscribeCloseRequested(requested => {
			if (++asked == 1) {
				requested.Cancel();
			}
		});
		WindowSystem.RequestClose(window);
		WindowSystem.RequestClose(window);
		EngineEvents.Unsubscribe(subscription);
		BindingProbe.Record("asked " + asked);
	}
}

static class ServiceTests {
	[ConformanceTest]
	internal static void PermissionAnswersReachSubscribers() {
		string seen = "";
		ulong answered = PermissionEvents.SubscribeAnswered(answer => seen = answer.Name + ":" + answer.Status);
		using PermissionAnsweredEvent payload = new();
		payload.Name = "android.permission.CAMERA";
		payload.Status = PermissionStatus.Denied;
		PermissionEvents.PublishAnswered(payload);
		EngineEvents.Unsubscribe(answered);
		Check.Equal("android.permission.CAMERA:Denied", seen);
		Check.Equal(PermissionStatus.Denied, Permissions.GetStatus(""));
	}

	[ConformanceTest]
	internal static void SensorsReadZeroWhileDisabled() {
		Check.Equal(0.0f, MotionSensors.Acceleration.Length);
		Check.Equal(0.0f, MotionSensors.RotationRate.Length);
		MotionSensors.SetEnabled(true);
		MotionSensors.SetEnabled(false);
		Check.Equal(0.0f, MotionSensors.Acceleration.Length);
	}

	[ConformanceTest]
	internal static void ScreenServicesAnswer() {
		RectI safe = Screen.SafeArea;
		Check.True(safe.size.x >= 0 && safe.size.y >= 0, "safe area of negative size");
		ScreenOrientation orientation = Screen.Orientation;
		Check.True(orientation <= ScreenOrientation.LandscapeRight, "orientation out of range");
		Screen.SetKeepAwake(false);
		Haptics.Cancel();
		Check.True(!Application.OpenURL(""), "an empty URL opened");
		Check.True(!Application.ShowErrorDialog("Conformance", ""), "an empty dialog opened");
	}

	[ConformanceTest]
	internal static void UnavailableReasonFollowsTheDevice() {
		bool refused = RenderSystem.IsInitialized && !RenderSystem.IsRenderingAvailable;
		Check.Equal(refused, RenderSystem.UnavailableReason.Length > 0);
	}
}

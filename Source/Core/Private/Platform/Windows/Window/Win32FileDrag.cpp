#include "Platform/Windows/Window/Win32Internal.h"

#include <ole2.h>
#include <shellapi.h>
#include <shobjidl.h>

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/StringUtil.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace Shalltear::Win32 {

	struct FileDragThread {
		struct Request {
			enum class Kind : u8 {
				Add = 0,
				Remove,
				Quit,
			};
			Kind kind = Kind::Add;
			HWND hwnd = nullptr;
			Handle<Window> window;
		};

		std::thread thread;
		HANDLE wake = nullptr;
		HANDLE removed = nullptr;
		HANDLE answered = nullptr;
		std::atomic<bool> accepted{false};
		std::mutex requestsMutex;
		std::vector<Request> requests;
		IDropTargetHelper* dragImage = nullptr;
	};

	namespace {

		using WindowInternal::FileDragStep;

		constexpr CLSID DragDropHelper{0x4657278a, 0x411b, 0x11d2, {0x83, 0x9a, 0x00, 0xc0, 0x4f, 0xd9, 0x18, 0xd0}};
		constexpr DWORD FIRST_ANSWER_TIMEOUT_MS = 100;

		FORMATETC FilesFormat() {
			return {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
		}

		std::vector<str> ReadPaths(IDataObject& data) {
			std::vector<str> paths;
			FORMATETC format = FilesFormat();
			STGMEDIUM medium{};
			if (FAILED(data.GetData(&format, &medium))) {
				return paths;
			}
			const HDROP files = static_cast<HDROP>(medium.hGlobal);
			const UINT count = ::DragQueryFileW(files, 0xFFFFFFFF, nullptr, 0);
			paths.reserve(count);
			std::wstring wide;
			for (UINT i = 0; i < count; ++i) {
				wide.resize(::DragQueryFileW(files, i, nullptr, 0));
				::DragQueryFileW(files, i, wide.data(), static_cast<UINT>(wide.size()) + 1);
				paths.push_back(StringUtil::Replace(StringUtil::WideToUTF8(wide), "\\", "/"));
			}
			::ReleaseStgMedium(&medium);
			return paths;
		}

		// never MOVE, source would delete the damn files
		DWORD EffectFor(DWORD allowed) {
			return allowed & DROPEFFECT_COPY ? DROPEFFECT_COPY : allowed & DROPEFFECT_LINK;
		}

		class FileDropTarget final : public IDropTarget {
		public:
			FileDropTarget(FileDragThread& thread, HWND hwnd, Handle<Window> window)
				: _thread(thread), _hwnd(hwnd), _window(window) {}

			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
				if (id != __uuidof(IUnknown) && id != __uuidof(IDropTarget)) {
					*out = nullptr;
					return E_NOINTERFACE;
				}
				*out = static_cast<IDropTarget*>(this);
				AddRef();
				return S_OK;
			}

			ULONG STDMETHODCALLTYPE AddRef() override {
				return ++_references;
			}

			ULONG STDMETHODCALLTYPE Release() override {
				const ULONG left = --_references;
				if (left == 0) {
					Delete(this);
				}
				return left;
			}

			HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD, POINTL screen, DWORD* effect) override {
				FORMATETC format = FilesFormat();
				_hasFiles = EffectFor(*effect) != DROPEFFECT_NONE && data->QueryGetData(&format) == S_OK;
				if (!_thread.dragImage) {
					::CoCreateInstance(DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IDropTargetHelper),
									   reinterpret_cast<void**>(&_thread.dragImage));
				}
				if (_hasFiles) {
					_thread.accepted = false;
					::ResetEvent(_thread.answered);
					Post(FileDragStep::Kind::Entered, screen, ReadPaths(*data));
					::WaitForSingleObject(_thread.answered, FIRST_ANSWER_TIMEOUT_MS);
				}
				*effect = Answer(*effect);
				POINT point{screen.x, screen.y};
				if (_thread.dragImage) {
					_thread.dragImage->DragEnter(_hwnd, data, &point, *effect);
				}
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL screen, DWORD* effect) override {
				if (_hasFiles && ToClient(screen) != _lastPoint) {
					Post(FileDragStep::Kind::Moved, screen);
				}
				*effect = Answer(*effect);
				POINT point{screen.x, screen.y};
				if (_thread.dragImage) {
					_thread.dragImage->DragOver(&point, *effect);
				}
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE DragLeave() override {
				if (std::exchange(_hasFiles, false)) {
					Post(FileDragStep::Kind::Left, {});
				}
				if (_thread.dragImage) {
					_thread.dragImage->DragLeave();
				}
				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD, POINTL screen, DWORD* effect) override {
				*effect = Answer(*effect);
				if (std::exchange(_hasFiles, false)) {
					std::vector<str> paths = ReadPaths(*data);
					const bool dropped = *effect != DROPEFFECT_NONE && !paths.empty();
					Post(dropped ? FileDragStep::Kind::Dropped : FileDragStep::Kind::Left, screen, std::move(paths));
				}
				POINT point{screen.x, screen.y};
				if (_thread.dragImage) {
					_thread.dragImage->Drop(data, &point, *effect);
				}
				return S_OK;
			}
		private:
			Vec2I ToClient(POINTL screen) const {
				POINT point{screen.x, screen.y};
				::ScreenToClient(_hwnd, &point);
				return {point.x, point.y};
			}

			DWORD Answer(DWORD allowed) const {
				return _hasFiles && _thread.accepted ? EffectFor(allowed) : DROPEFFECT_NONE;
			}

			void Post(FileDragStep::Kind kind, POINTL screen, std::vector<str> paths = {}) {
				_lastPoint = ToClient(screen);
				WindowInternal::PostFileDrag({kind, _window, _lastPoint, std::move(paths)});
				::PostMessageW(_hwnd, WM_NULL, 0, 0);
			}

			std::atomic<ULONG> _references{1};
			FileDragThread& _thread;
			HWND _hwnd;
			Handle<Window> _window;
			Vec2I _lastPoint;
			bool _hasFiles = false;
		};

		bool RunRequests(FileDragThread& self) {
			std::vector<FileDragThread::Request> requests;
			{
				std::lock_guard<std::mutex> lock(self.requestsMutex);
				requests.swap(self.requests);
			}
			for (const FileDragThread::Request& request : requests) {
				switch (request.kind) {
				case FileDragThread::Request::Kind::Add: {
					auto* target = New<FileDropTarget>(MemTag::Platform, self, request.hwnd, request.window);
					if (const HRESULT result = ::RegisterDragDrop(request.hwnd, target); FAILED(result)) {
						SLT_LOG_WARN("Platform", "RegisterDragDrop failed (0x{:08X}, window can't take dropped files)", static_cast<u32>(result));
					}
					target->Release();
					break;
				}
				case FileDragThread::Request::Kind::Remove:
					::RevokeDragDrop(request.hwnd);
					::SetEvent(self.removed);
					break;
				case FileDragThread::Request::Kind::Quit:
					return false;
				}
			}
			return true;
		}

		void RunFileDrags(FileDragThread& self) {
			const HRESULT initialized = ::OleInitialize(nullptr);
			while (RunRequests(self)) {
				::MsgWaitForMultipleObjectsEx(1, &self.wake, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
				MSG msg;
				while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
					::DispatchMessageW(&msg);
				}
			}
			if (self.dragImage) {
				self.dragImage->Release();
			}
			if (SUCCEEDED(initialized)) {
				::OleUninitialize();
			}
		}

		void Send(FileDragThread& thread, const FileDragThread::Request& request) {
			{
				std::lock_guard<std::mutex> lock(thread.requestsMutex);
				thread.requests.push_back(request);
			}
			::SetEvent(thread.wake);
		}

	} // anonymous namespace

	void AddDropTarget(HWND hwnd, Handle<Window> window) {
		FileDragThread*& thread = GetBackendState().fileDragThread;
		if (!thread) {
			thread = New<FileDragThread>(MemTag::Platform);
			thread->wake = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
			thread->removed = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
			thread->answered = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
			thread->thread = std::thread(&RunFileDrags, std::ref(*thread));
		}
		Send(*thread, {FileDragThread::Request::Kind::Add, hwnd, window});
	}

	void RemoveDropTarget(HWND hwnd) {
		FileDragThread& thread = *GetBackendState().fileDragThread;
		Send(thread, {FileDragThread::Request::Kind::Remove, hwnd, {}});
		::WaitForSingleObject(thread.removed, INFINITE);
	}

	void StopFileDragThread() {
		FileDragThread* thread = std::exchange(GetBackendState().fileDragThread, nullptr);
		if (!thread) {
			return;
		}
		Send(*thread, {FileDragThread::Request::Kind::Quit, nullptr, {}});
		thread->thread.join();
		for (HANDLE handle : {thread->wake, thread->removed, thread->answered}) {
			::CloseHandle(handle);
		}
		Delete(thread);
	}

} // namespace Shalltear::Win32

namespace Shalltear::WindowBackend {

	void AnswerFileDrag(bool accepted) {
		if (Win32::FileDragThread* thread = Win32::GetBackendState().fileDragThread) {
			thread->accepted = accepted;
			::SetEvent(thread->answered);
		}
	}

} // namespace Shalltear::WindowBackend

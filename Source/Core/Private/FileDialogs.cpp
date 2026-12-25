#include "Shalltear/Core/FileDialogs.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Module/ModuleEvents.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Window/Window.h"
#include "Shalltear/Core/Window/WindowEvents.h"
#include "Shalltear/Core/Window/WindowSystem.h"

#include "FileDialogsInternal.h"
#include "Platform/Library.h"
#include "Window/WindowInternal.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace Shalltear {

	namespace {

		const int _FRAME_STAGE_OWNER = 0;

		class ShownDialog : public Object {
		public:
			FileDialogKind kind = FileDialogKind::Open;
			FileDialogClosed onClosed;
			const void* image = nullptr;
			Handle<Window> window;

			void OnImageUnloading(const ImageUnloadingEvent& event);
			void OnWindowDestroying(const WindowDestroyingEvent& event);
		};

		ShownDialog* _shown = nullptr;
		const FileDialogBackend* _installed = nullptr;

		const FileDialogBackend& GetBackend() {
			return _installed ? *_installed : Platform::GetFileDialogBackend();
		}

		void Forget() {
			FrameStages::UnregisterOwnedBy(&_FRAME_STAGE_OWNER);
			EventBus::GetGlobal().UnsubscribeAll(_shown->GetInstanceId());
			Delete(_shown);
			_shown = nullptr;
			WindowInternal::GetState().fileDialogShown = false;
		}

		void ShownDialog::OnImageUnloading(const ImageUnloadingEvent& event) {
			if (event.image == image) {
				onClosed = {};
			}
		}

		void ShownDialog::OnWindowDestroying(const WindowDestroyingEvent& event) {
			if (event.window == window) {
				GetBackend().abandon();
				Forget();
			}
		}

		void AnswerOnceClosed(const FrameStageArgs&, void*) {
			FileDialogResult result;
			if (!_shown || !GetBackend().poll(result)) {
				return;
			}
			const FileDialogKind kind = _shown->kind;
			const FileDialogClosed onClosed = std::move(_shown->onClosed);
			Forget();
			if (!result.error.empty()) {
				SLT_LOG_WARN("Application", "the file dialog failed ({})", result.error);
			}
			if (onClosed) {
				onClosed(result.paths);
			}
			if (const auto deliver = GetBackend().deliver; deliver && kind == FileDialogKind::Save) {
				for (const str& path : result.paths) {
					if (!FileSystem::Exists(path)) {
						SLT_LOG_WARN("Application", "nothing to save ({} wasn't written in the file dialog's callback)", path);
					}
					deliver(path);
				}
			}
		}

		bool HasExtension(std::string_view name, std::string_view extension) {
			return name.size() > extension.size() && name[name.size() - extension.size() - 1] == '.' &&
				   std::equal(extension.begin(), extension.end(), name.end() - static_cast<std::ptrdiff_t>(extension.size()),
							  [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
		}

		FileDialogRequest::Filter ReadFilter(const FileDialogFilter& filter) {
			FileDialogRequest::Filter read;
			read.name = filter.name;
			for (const str& extension : filter.extensions) {
				if (const size_t start = extension.find_first_not_of("*."); start != str::npos) {
					read.extensions.push_back(extension.substr(start));
				}
			}
			return read;
		}

		bool Show(FileDialogKind kind, const FileDialogDesc& desc, FileDialogClosed&& onClosed, const void* caller) {
			Handle<Window> window = desc.window;
			if (!window.IsValid()) {
				window = WindowSystem::GetFocusedWindow();
			}
			if (!window.IsValid()) {
				window = WindowSystem::GetPrimaryWindow();
			}
			if (_shown || !window.IsValid()) {
				return false;
			}
			FileDialogRequest request;
			request.kind = kind;
			request.title = desc.title;
			for (const FileDialogFilter& filter : desc.filters) {
				request.filters.push_back(ReadFilter(filter));
			}
			if (!desc.folder.empty() && FileSystem::IsDirectory(desc.folder)) {
				std::error_code ec;
				request.folder = std::filesystem::absolute(FileSystem::Resolve(desc.folder).ToString(), ec).lexically_normal().generic_string();
			}
			if (kind == FileDialogKind::Save) {
				const str name = desc.fileName.substr(desc.fileName.find_last_of("/\\") + 1);
				request.fileName = request.WithExtension(name.empty() ? "untitled" : name);
			}
			request.multiple = desc.multiple;
			request.owner = window->GetNativeHandle();
			str error;
			if (!GetBackend().show(request, error)) {
				SLT_LOG_WARN("Application", "couldn't show a file dialog ({})", error);
				return false;
			}
			_shown = New<ShownDialog>(MemTag::Platform);
			_shown->kind = kind;
			_shown->onClosed = std::move(onClosed);
			_shown->image = Platform::ImageBaseOf(caller);
			_shown->window = window;
			const Handle<ShownDialog> self(_shown);
			ModuleEvents::ImageUnloading.Subscribe(EventBus::GetGlobal(), self, &ShownDialog::OnImageUnloading);
			WindowEvents::Destroying.Subscribe(EventBus::GetGlobal(), self, &ShownDialog::OnWindowDestroying);
			FrameStages::Register(FrameStage::EndFrame, FrameStagePosition::Early, &AnswerOnceClosed, nullptr, &_FRAME_STAGE_OWNER);
			WindowInternal::GetState().fileDialogShown = true;
			return true;
		}

	} // anonymous namespace

	str FileDialogRequest::WithExtension(std::string_view name) const {
		str full(name);
		if (filters.empty() || filters[0].extensions.empty()) {
			return full;
		}
		const size_t mark = name.find_last_of("./");
		const bool dotted = mark != std::string_view::npos && name[mark] == '.';
		for (const Filter& filter : filters) {
			if (filter.extensions.empty() && dotted) {
				return full;
			}
			for (const str& extension : filter.extensions) {
				if (HasExtension(name, extension)) {
					return full;
				}
			}
		}
		return full + "." + filters[0].extensions[0];
	}

	str FileDialogRequest::JoinExtensions() const {
		str joined;
		for (const Filter& filter : filters) {
			if (filter.extensions.empty()) {
				return {};
			}
			for (const str& extension : filter.extensions) {
				joined += (joined.empty() ? "." : ",.") + extension;
			}
		}
		return joined;
	}

	void FileDialogsInternal::InstallBackend(const FileDialogBackend* backend) {
		_installed = backend;
	}

	bool FileDialogs::ShowOpen(const FileDialogDesc& desc, FileDialogClosed onClosed) {
		return Show(FileDialogKind::Open, desc, std::move(onClosed), __builtin_return_address(0));
	}

	bool FileDialogs::ShowSave(const FileDialogDesc& desc, FileDialogClosed onClosed) {
		return Show(FileDialogKind::Save, desc, std::move(onClosed), __builtin_return_address(0));
	}

	bool FileDialogs::ShowFolder(const FileDialogDesc& desc, FileDialogClosed onClosed) {
		return Show(FileDialogKind::Folder, desc, std::move(onClosed), __builtin_return_address(0));
	}

} // namespace Shalltear

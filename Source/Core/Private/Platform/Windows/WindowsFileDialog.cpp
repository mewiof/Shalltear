#include "Platform/Desktop/DesktopFileDialog.h"
#include "Platform/Windows/WindowsHeaders.h"

#include <commctrl.h>
#include <objbase.h>
#include <shobjidl.h>

#include "Shalltear/Core/StringUtil.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <string_view>

namespace Shalltear::Platform {

	namespace {

		constexpr UINT ABANDONED_CHECK_MS = 100;

		thread_local FileDialogRun* _running = nullptr;

		BOOL CALLBACK CloseDialog(HWND window, LPARAM) {
			wchar_t type[8] = {};
			if (!::IsWindowEnabled(window) || ::GetClassNameW(window, type, 8) == 0 || std::wstring_view(type) != L"#32770") {
				return TRUE;
			}
			// overwrite question not closed by WM_CLOSE
			if (::GetWindowThreadProcessId(::GetWindow(window, GW_OWNER), nullptr) == ::GetCurrentThreadId()) {
				::PostMessageW(window, TDM_CLICK_BUTTON, IDNO, 0);
			}
			::PostMessageW(window, WM_CLOSE, 0, 0);
			return TRUE;
		}

		// dialog of another thread not closed with its owner
		void CALLBACK CloseOnceAbandoned(HWND, UINT, UINT_PTR, DWORD) {
			std::lock_guard<std::mutex> lock(_running->mutex);
			if (_running->abandoned) {
				::EnumThreadWindows(::GetCurrentThreadId(), &CloseDialog, 0);
			}
		}

		str PathOf(IShellItem* item) {
			PWSTR wide = nullptr;
			str path;
			if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &wide))) {
				path = StringUtil::WideToUTF8(wide);
				std::replace(path.begin(), path.end(), '\\', '/');
			}
			::CoTaskMemFree(wide);
			return path;
		}

		void AddPath(IShellItem* item, std::vector<str>& out) {
			if (str path = PathOf(item); !path.empty()) {
				out.push_back(std::move(path));
			}
			item->Release();
		}

		void CollectPaths(IFileDialog* dialog, const FileDialogRequest& request, std::vector<str>& out) {
			IShellItem* item = nullptr;
			if (!request.multiple || request.kind != FileDialogKind::Open) {
				if (SUCCEEDED(dialog->GetResult(&item))) {
					AddPath(item, out);
				}
				return;
			}
			IShellItemArray* items = nullptr;
			if (FAILED(static_cast<IFileOpenDialog*>(dialog)->GetResults(&items))) {
				return;
			}
			DWORD count = 0;
			items->GetCount(&count);
			for (DWORD index = 0; index < count; ++index) {
				if (SUCCEEDED(items->GetItemAt(index, &item))) {
					AddPath(item, out);
				}
			}
			items->Release();
		}

		void SetFilters(IFileDialog* dialog, const FileDialogRequest& request) {
			std::vector<std::wstring> texts;
			for (const FileDialogRequest::Filter& filter : request.filters) {
				std::wstring patterns;
				for (const str& extension : filter.extensions) {
					patterns += (patterns.empty() ? L"*." : L";*.") + StringUtil::UTF8ToWide(extension);
				}
				texts.push_back(StringUtil::UTF8ToWide(filter.name));
				texts.push_back(patterns.empty() ? L"*.*" : std::move(patterns));
			}
			std::vector<COMDLG_FILTERSPEC> specs;
			for (size_t index = 0; index < texts.size(); index += 2) {
				specs.push_back({texts[index].c_str(), texts[index + 1].c_str()});
			}
			if (!specs.empty()) {
				dialog->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
			}
			if (!request.filters.empty() && !request.filters[0].extensions.empty()) {
				dialog->SetDefaultExtension(StringUtil::UTF8ToWide(request.filters[0].extensions[0]).c_str());
			}
		}

		HRESULT ShowDialog(const FileDialogRequest& request, std::vector<str>& outPaths) {
			const bool save = request.kind == FileDialogKind::Save;
			IFileDialog* dialog = nullptr;
			HRESULT result = ::CoCreateInstance(save ? __uuidof(FileSaveDialog) : __uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
												save ? __uuidof(IFileSaveDialog) : __uuidof(IFileOpenDialog), reinterpret_cast<void**>(&dialog));
			if (FAILED(result)) {
				return result;
			}
			FILEOPENDIALOGOPTIONS options = 0;
			dialog->GetOptions(&options);
			options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR;
			if (request.kind == FileDialogKind::Folder) {
				options |= FOS_PICKFOLDERS;
			} else if (request.multiple && !save) {
				options |= FOS_ALLOWMULTISELECT;
			}
			dialog->SetOptions(options);
			if (!request.title.empty()) {
				dialog->SetTitle(StringUtil::UTF8ToWide(request.title).c_str());
			}
			if (request.kind != FileDialogKind::Folder) {
				SetFilters(dialog, request);
			}
			if (save) {
				dialog->SetFileName(StringUtil::UTF8ToWide(request.fileName).c_str());
			}
			if (!request.folder.empty()) {
				const std::wstring path = std::filesystem::path(StringUtil::UTF8ToWide(request.folder)).make_preferred().wstring();
				IShellItem* folder = nullptr;
				if (SUCCEEDED(::SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
					dialog->SetFolder(folder);
					folder->Release();
				}
			}
			result = dialog->Show(request.owner.system == NativeWindowSystem::Win32 ? static_cast<HWND>(request.owner.window) : nullptr);
			if (SUCCEEDED(result)) {
				CollectPaths(dialog, request, outPaths);
			}
			dialog->Release();
			return result;
		}

	} // anonymous namespace

	bool CanRunFileDialog(str&) {
		return true;
	}

	void RunFileDialog(FileDialogRun& run, FileDialogResult& out) {
		HRESULT result = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		if (SUCCEEDED(result)) {
			_running = &run;
			const UINT_PTR timer = ::SetTimer(nullptr, 0, ABANDONED_CHECK_MS, &CloseOnceAbandoned);
			result = ShowDialog(run.request, out.paths);
			::KillTimer(nullptr, timer);
			::CoUninitialize();
		}
		if (FAILED(result) && result != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
			out.error = std::format("{:#010x}", static_cast<u32>(result));
		}
	}

	// left to CloseOnceAbandoned on dialog's thread
	void CloseFileDialog(FileDialogRun&) {
	}

} // namespace Shalltear::Platform

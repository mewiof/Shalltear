#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "TestHelperProcess.h"
#include "TestPlatform.h"

#include "Platform/Windows/WindowsHeaders.h"

#include "Shalltear/Core/FileDialogs.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/StringUtil.h"
#include "Shalltear/Core/Window.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	constexpr int FILE_NAME_CONTROL = 1148;
	constexpr int FRAMES_BETWEEN_PRESSES = 20;

	BOOL CALLBACK AddDialog(HWND window, LPARAM list) {
		wchar_t type[8] = {};
		DWORD process = 0;
		::GetWindowThreadProcessId(window, &process);
		if (process == ::GetCurrentProcessId() && ::IsWindowVisible(window) && ::GetClassNameW(window, type, 8) != 0 &&
			std::wstring_view(type) == L"#32770") {
			reinterpret_cast<std::vector<HWND>*>(list)->push_back(window);
		}
		return TRUE;
	}

	std::vector<HWND> ListDialogs() {
		std::vector<HWND> dialogs;
		::EnumWindows(&AddDialog, reinterpret_cast<LPARAM>(&dialogs));
		return dialogs;
	}

	template <typename TDone>
	bool RunFramesUntil(TDone&& done) {
		const auto start = std::chrono::steady_clock::now();
		while (std::chrono::steady_clock::now() - start < std::chrono::seconds(20)) {
			WindowSystem::PumpEvents();
			FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
			if (done()) {
				return true;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return false;
	}

	class DialogDriver {
	public:
		explicit DialogDriver(const fs::path& folder)
			: _folder(folder), _out(folder / "transcript.txt") {
			_desc.folder = folder.generic_string();
			_desc.title = "Choose Levels";
			_desc.filters.push_back({"Levels", {"lvl"}});
			OpenWindow();
		}

		void OpenWindow() {
			WindowDesc desc;
			desc.title = "ShalltearFileDialogHost";
			desc.clientSize = {320, 200};
			_window = WindowSystem::Create(desc);
		}

		void Press(const char* name, bool (*show)(const FileDialogDesc&, FileDialogClosed), const wchar_t* typed, WPARAM button) {
			Show(name, show);
			int frame = 0;
			RunFramesUntil([&] {
				const std::vector<HWND> dialogs = ListDialogs();
				if (!_answered && !dialogs.empty() && ++frame % FRAMES_BETWEEN_PRESSES == 0) {
					if (typed) {
						::SetDlgItemTextW(dialogs[0], FILE_NAME_CONTROL, typed);
					}
					::PostMessageW(dialogs[0], WM_COMMAND, button, 0);
				}
				return _answered;
			});
			_out << (_answered ? _paths : "no answer") << "\n";
		}

		void CloseWindowUnder(const char* name, size_t dialogs) {
			Show(name, dialogs > 1 ? &FileDialogs::ShowSave : &FileDialogs::ShowOpen);
			int frame = 0;
			const bool open = RunFramesUntil([&] {
				if (!ListDialogs().empty() && ++frame % FRAMES_BETWEEN_PRESSES == 0 && ListDialogs().size() < dialogs) {
					::PostMessageW(ListDialogs()[0], WM_COMMAND, IDOK, 0);
				}
				return ListDialogs().size() >= dialogs;
			});
			WindowSystem::RequestDestroy(_window);
			const bool closed = RunFramesUntil([] { return ListDialogs().empty(); });
			_out << (open && closed ? "closed" : "still open") << (_answered ? ", answered" : "") << "\n";
			OpenWindow();
		}

		void Write(const str& line) { _out << line << "\n"; }

		FileDialogDesc& Desc() { return _desc; }
	private:
		void Show(const char* name, bool (*show)(const FileDialogDesc&, FileDialogClosed)) {
			_answered = false;
			_paths.clear();
			_out << name << ": ";
			const bool shown = show(_desc, [this](std::span<const str> paths) {
				for (const str& path : paths) {
					const fs::path file(path);
					std::error_code error;
					const bool inside = path.find('\\') == str::npos && fs::equivalent(file.parent_path(), _folder, error);
					_paths += (_paths.empty() ? "" : "|") + (inside ? file.filename().string() : path);
				}
				_answered = true;
			});
			if (!shown || !RunFramesUntil([] { return !ListDialogs().empty(); })) {
				_out << "no dialog, ";
				return;
			}
			wchar_t title[64] = {};
			::GetWindowTextW(ListDialogs()[0], title, 64);
			_out << StringUtil::WideToUTF8(title) << (::IsWindowEnabled(static_cast<HWND>(_window->GetNativeHandle().window)) ? " (window enabled)" : "")
				 << " -> ";
		}

		fs::path _folder;
		std::ofstream _out;
		FileDialogDesc _desc;
		Handle<Window> _window;
		bool _answered = false;
		str _paths;
	};

	str RunHostOnItsDesktop(const fs::path& folder) {
		const std::wstring name = L"ShalltearFileDialogs" + std::to_wstring(::GetCurrentProcessId());
		HDESK desktop = ::CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
		if (!desktop) {
			return "no desktop";
		}
		std::wstring line = StringUtil::UTF8ToWide("\"" + FileSystem::GetExecutablePath().ToString() + "\" " + TestHelpers::FILE_DIALOG_FLAG + " \"" +
												   folder.generic_string() + "\"");
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		startup.lpDesktop = const_cast<wchar_t*>(name.c_str());
		PROCESS_INFORMATION info{};
		str outcome = "didn't start";
		if (::CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info)) {
			outcome.clear();
			if (::WaitForSingleObject(info.hProcess, 120000) != WAIT_OBJECT_0) {
				::TerminateProcess(info.hProcess, 1);
				::WaitForSingleObject(info.hProcess, 5000);
				outcome = "didn't end\n";
			}
			::CloseHandle(info.hThread);
			::CloseHandle(info.hProcess);
			std::ifstream file(folder / "transcript.txt");
			outcome += {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
		}
		::CloseDesktop(desktop);
		return outcome;
	}

} // anonymous namespace

namespace Shalltear::TestHelpers {

	int RunFileDialogHost(const char* folder) {
		DeviceLossTest::ScopedLog log;
		WindowSystem::Initialize();
		{
			DialogDriver driver{fs::path(folder)};
			driver.Desc().multiple = true;
			driver.Press("open", &FileDialogs::ShowOpen, L"\"a.lvl\" \"b.lvl\"", IDOK);
			driver.Desc().multiple = false;
			driver.Press("open 1", &FileDialogs::ShowOpen, L"b", IDOK);
			driver.Press("cancel", &FileDialogs::ShowOpen, L"a.lvl", IDCANCEL);
			driver.Desc().fileName = "new";
			driver.Press("save", &FileDialogs::ShowSave, nullptr, IDOK);
			driver.Press("folder", &FileDialogs::ShowFolder, nullptr, IDOK);
			driver.CloseWindowUnder("close", 1);
			driver.Desc().fileName = "a.lvl";
			driver.CloseWindowUnder("close with question", 2);
			driver.Write(std::to_string(log.Delivered().Count("file dialog")) + " warnings");
		}
		WindowSystem::Terminate();
		return 0;
	}

} // namespace Shalltear::TestHelpers

TEST(WindowsFileDialogTest, SystemDialogsAnswer) {
	if (!TestPlatform::ShowsErrorDialogs()) {
		GTEST_SKIP() << "no dialogs on this host";
	}
	const fs::path folder = fs::canonical(fs::temp_directory_path()) / ("shalltear_dialogs_" + std::to_string(::GetCurrentProcessId()));
	fs::create_directories(folder);
	std::ofstream(folder / "a.lvl") << "a";
	std::ofstream(folder / "b.lvl") << "b";
	EXPECT_EQ(RunHostOnItsDesktop(folder), "open: Choose Levels -> a.lvl|b.lvl\n"
										   "open 1: Choose Levels -> b.lvl\n"
										   "cancel: Choose Levels -> \n"
										   "save: Choose Levels -> new.lvl\n"
										   "folder: Choose Levels -> " +
											   folder.generic_string() +
											   "\n"
											   "close: Choose Levels -> closed\n"
											   "close with question: Choose Levels -> closed\n"
											   "0 warnings\n");
	EXPECT_EQ(FileSystem::ReadTextFile(Path((folder / "a.lvl").generic_string())), "a");
	EXPECT_FALSE(fs::exists(folder / "new.lvl"));
	std::error_code error;
	fs::remove_all(folder, error);
}

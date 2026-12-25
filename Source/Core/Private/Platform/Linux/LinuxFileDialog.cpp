#include "Platform/Desktop/DesktopFileDialog.h"
#include "Platform/Linux/LinuxDialogs.h"
#include "Platform/Process.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <format>
#include <string_view>
#include <utility>

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace Shalltear::Platform {

	namespace {

		bool IsInstalled(std::string_view tool) {
			const char* path = std::getenv("PATH");
			std::string_view folders = path ? path : "";
			while (!folders.empty()) {
				const size_t end = std::min(folders.find(':'), folders.size());
				if (::access((str(folders.substr(0, end)) + "/" + str(tool)).c_str(), X_OK) == 0) {
					return true;
				}
				folders.remove_prefix(std::min(end + 1, folders.size()));
			}
			return false;
		}

		int RunTool(FileDialogRun& run, std::vector<str> arguments, str& output) {
			std::vector<char*> argv;
			for (str& argument : arguments) {
				argv.push_back(argument.data());
			}
			argv.push_back(nullptr);
			int ends[2] = {};
			if (::pipe2(ends, O_CLOEXEC) != 0) {
				return -1;
			}
			posix_spawn_file_actions_t actions;
			::posix_spawn_file_actions_init(&actions);
			::posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
			pid_t child = 0;
			{
				std::lock_guard<std::mutex> lock(run.mutex);
				if (run.abandoned || ::posix_spawnp(&child, argv[0], &actions, nullptr, argv.data(), environ) != 0) {
					child = 0;
				}
				run.process = child;
			}
			::posix_spawn_file_actions_destroy(&actions);
			::close(ends[1]);
			char chunk[4096];
			ssize_t count = 0;
			while (child != 0 && ((count = ::read(ends[0], chunk, sizeof(chunk))) > 0 || (count < 0 && errno == EINTR))) {
				output.append(chunk, static_cast<size_t>(std::max<ssize_t>(count, 0)));
			}
			::close(ends[0]);
			if (child == 0) {
				return -1;
			}
			siginfo_t info{};
			while (::waitid(P_PID, static_cast<id_t>(child), &info, WEXITED | WNOWAIT) != 0 && errno == EINTR) {
			}
			// a reaped id may be another process's
			std::lock_guard<std::mutex> lock(run.mutex);
			run.process = 0;
			int status = 0;
			::waitpid(child, &status, 0);
			return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
		}

		// GTK patterns are case sensitive
		str AnyCase(std::string_view extension) {
			str pattern = "*.";
			for (const char c : extension) {
				const auto letter = static_cast<unsigned char>(c);
				if (std::isalpha(letter)) {
					pattern += {'[', static_cast<char>(std::tolower(letter)), static_cast<char>(std::toupper(letter)), ']'};
				} else {
					pattern += c;
				}
			}
			return pattern;
		}

		str Patterns(const FileDialogRequest::Filter& filter, bool anyCase) {
			str patterns;
			for (const str& extension : filter.extensions) {
				patterns += (patterns.empty() ? "" : " ") + (anyCase ? AnyCase(extension) : "*." + extension);
			}
			return patterns.empty() ? "*" : patterns;
		}

		std::vector<str> ZenityArguments(const FileDialogRequest& request, const str& start) {
			std::vector<str> arguments{"zenity", "--file-selection", "--filename=" + start};
			if (request.kind == FileDialogKind::Open) {
				// name needed by zenity 4.0.1 (parent folder shown otherwise)
				arguments.back() += "untitled";
			}
			if (!request.title.empty()) {
				arguments.push_back("--title=" + request.title);
			}
			if (request.kind == FileDialogKind::Folder) {
				arguments.push_back("--directory");
				return arguments;
			}
			if (request.kind == FileDialogKind::Save) {
				arguments.insert(arguments.end(), {"--save", "--confirm-overwrite"});
			} else if (request.multiple) {
				arguments.insert(arguments.end(), {"--multiple", "--separator=\n"});
			}
			for (const FileDialogRequest::Filter& filter : request.filters) {
				arguments.push_back("--file-filter=" + filter.name + " | " + Patterns(filter, true));
			}
			return arguments;
		}

		std::vector<str> KDialogArguments(const FileDialogRequest& request, const str& start) {
			std::vector<str> arguments{"kdialog"};
			if (request.owner.system == NativeWindowSystem::Xlib) {
				arguments.insert(arguments.end(), {"--attach", std::to_string(reinterpret_cast<std::uintptr_t>(request.owner.window))});
			}
			if (!request.title.empty()) {
				arguments.insert(arguments.end(), {"--title", request.title});
			}
			if (request.kind == FileDialogKind::Folder) {
				arguments.insert(arguments.end(), {"--getexistingdirectory", start});
				return arguments;
			}
			if (request.kind == FileDialogKind::Open && request.multiple) {
				arguments.insert(arguments.end(), {"--multiple", "--separate-output"});
			}
			arguments.insert(arguments.end(), {request.kind == FileDialogKind::Save ? "--getsavefilename" : "--getopenfilename", start});
			str filters;
			for (const FileDialogRequest::Filter& filter : request.filters) {
				filters += (filters.empty() ? "" : "|") + filter.name + " (" + Patterns(filter, false) + ")";
			}
			if (!filters.empty()) {
				arguments.push_back(filters);
			}
			return arguments;
		}

		void CollectPaths(std::string_view output, bool multiple, std::vector<str>& out) {
			while (!output.empty()) {
				const size_t end = std::min(multiple ? output.find('\n') : output.find_last_of('\n'), output.size());
				if (output.front() == '/') {
					out.emplace_back(output.substr(0, end));
				}
				output.remove_prefix(std::min(end + 1, output.size()));
			}
		}

		// tool asked about overwriting typed name only
		str WithFreeExtension(const FileDialogRequest& request, const str& path) {
			const str full = request.WithExtension(path);
			return ::access(full.c_str(), F_OK) != 0 ? full : path;
		}

		bool PrefersKDialog() {
			const char* desktop = std::getenv("XDG_CURRENT_DESKTOP");
			return desktop && std::string_view(desktop).find("KDE") != std::string_view::npos;
		}

	} // anonymous namespace

	bool CanRunFileDialog(str& outError) {
		if (!HasDisplay()) {
			outError = "no display";
			return false;
		}
		if (!IsInstalled("zenity") && !IsInstalled("kdialog")) {
			outError = "neither zenity nor kdialog is installed";
			return false;
		}
		return true;
	}

	void RunFileDialog(FileDialogRun& run, FileDialogResult& out) {
		const FileDialogRequest& request = run.request;
		str start = request.folder.empty() ? GetUserHomeDirectory() : request.folder;
		if (!start.ends_with('/')) {
			start += '/';
		}
		start += request.fileName;
		std::vector<str> tools[] = {ZenityArguments(request, start), KDialogArguments(request, start)};
		if (PrefersKDialog()) {
			std::swap(tools[0], tools[1]);
		}
		for (const std::vector<str>& arguments : tools) {
			str output;
			const int code = RunTool(run, arguments, output);
			if (code < 0) {
				continue;
			}
			// exit code 1 when closed without OK
			if (code <= 1) {
				out.error.clear();
				CollectPaths(output, request.multiple && request.kind == FileDialogKind::Open, out.paths);
				if (request.kind == FileDialogKind::Save && !out.paths.empty()) {
					out.paths[0] = WithFreeExtension(request, out.paths[0]);
				}
				return;
			}
			out.error = std::format("{} exited with code {}", arguments[0], code);
		}
	}

	void CloseFileDialog(FileDialogRun& run) {
		if (run.process != 0) {
			::kill(static_cast<pid_t>(run.process), SIGTERM);
		}
	}

} // namespace Shalltear::Platform

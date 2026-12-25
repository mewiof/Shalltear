#pragma once

#include "Platform/FileDialogBackend.h"

#include <mutex>

namespace Shalltear::Platform {

	struct FileDialogRun {
		FileDialogRequest request;
		std::mutex mutex;
		FileDialogResult result;
		bool closed = false;
		bool abandoned = false;
		i64 process = 0;
	};

	bool CanRunFileDialog(str& outError);

	// blocking until closed, never call from main thread
	void RunFileDialog(FileDialogRun& run, FileDialogResult& out);

	// call with run.mutex locked
	void CloseFileDialog(FileDialogRun& run);

} // namespace Shalltear::Platform

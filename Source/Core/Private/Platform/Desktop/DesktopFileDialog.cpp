#include "Platform/Desktop/DesktopFileDialog.h"

#include <memory>
#include <thread>

namespace Shalltear::Platform {

	namespace {

		std::shared_ptr<FileDialogRun> _run;

		bool Show(const FileDialogRequest& request, str& outError) {
			if (!CanRunFileDialog(outError)) {
				return false;
			}
			_run = std::make_shared<FileDialogRun>();
			_run->request = request;
			std::thread([run = _run] {
				FileDialogResult result;
				RunFileDialog(*run, result);
				std::lock_guard<std::mutex> lock(run->mutex);
				run->result = std::move(result);
				run->closed = true;
			}).detach();
			return true;
		}

		bool Poll(FileDialogResult& out) {
			{
				std::lock_guard<std::mutex> lock(_run->mutex);
				if (!_run->closed) {
					return false;
				}
				out = std::move(_run->result);
			}
			_run.reset();
			return true;
		}

		void Abandon() {
			{
				std::lock_guard<std::mutex> lock(_run->mutex);
				_run->abandoned = true;
				CloseFileDialog(*_run);
			}
			_run.reset();
		}

	} // anonymous namespace

	const FileDialogBackend& GetFileDialogBackend() {
		static constexpr FileDialogBackend Backend{&Show, &Poll, nullptr, &Abandon};
		return Backend;
	}

} // namespace Shalltear::Platform

#include "Platform/Android/AndroidFileDialog.h"
#include "Platform/Android/AndroidBridge.h"

#include <utility>

namespace Shalltear {

	namespace {

		i32 _dialog = 0;
		bool _answered = false;
		FileDialogResult _result;

		bool Show(const FileDialogRequest& request, str& outError) {
			if (request.kind == FileDialogKind::Folder) {
				outError = "no folder dialog on Android";
				return false;
			}
			const auto show = Android::GetBridge().GetHooks().showFileDialog;
			_answered = false;
			if (!show || !show(++_dialog, request.kind == FileDialogKind::Save, request.JoinExtensions(), request.fileName, request.multiple)) {
				outError = "no activity";
				return false;
			}
			return true;
		}

		bool Poll(FileDialogResult& out) {
			if (_answered) {
				out = std::move(_result);
			}
			return std::exchange(_answered, false);
		}

		void Deliver(const str& path) {
			if (const auto send = Android::GetBridge().GetHooks().sendSavedFile) {
				send(path);
			}
		}

		void Abandon() {
			++_dialog;
			_answered = false;
		}

	} // anonymous namespace

	void Android::AnswerFileDialog(i32 dialog, FileDialogResult&& result) {
		if (dialog == _dialog) {
			_result = std::move(result);
			_answered = true;
		}
	}

	const FileDialogBackend& Platform::GetFileDialogBackend() {
		static constexpr FileDialogBackend Backend{&Show, &Poll, &Deliver, &Abandon};
		return Backend;
	}

} // namespace Shalltear

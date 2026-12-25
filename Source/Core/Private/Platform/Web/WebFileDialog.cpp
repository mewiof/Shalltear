#include "Platform/FileDialogBackend.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/StringUtil.h"

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <utility>

extern "C" {
Shalltear::i32 ShalltearHostShowFileInput(const char* folder, const char* extensions, Shalltear::i32 multiple, void* answer);
void ShalltearHostForgetFileInput();
void ShalltearHostDownload(const char* path);
}

namespace Shalltear::Platform {

	namespace {

		// must match ShalltearHost.js's constants
		enum class AnswerState : i32 {
			None = 0,
			Chosen = 1,
			Failed = 2,
		};

		// must match ShalltearHostShowFileInput in ShalltearHost.js
		struct Answer {
			std::atomic<AnswerState> state{AnswerState::None};
			// malloc'd (a path per line, or an error)
			char* text = nullptr;
		};
		static_assert(offsetof(Answer, text) == 4 && sizeof(Answer) == 8);

		constinit Answer _answer;
		u32 _dialogs = 0;
		str _savePath;

		bool Show(const FileDialogRequest& request, str& outError) {
			if (request.kind == FileDialogKind::Folder) {
				outError = "no folder dialog on Web";
				return false;
			}
			const str folder = std::format("/tmp/FileDialogs/{}", ++_dialogs);
			if (request.kind == FileDialogKind::Save) {
				FileSystem::CreateDirectory(folder);
				_savePath = folder + "/" + request.fileName;
				return true;
			}
			_answer.state.store(AnswerState::None);
			if (ShalltearHostShowFileInput(folder.c_str(), request.JoinExtensions().c_str(), request.multiple ? 1 : 0, &_answer) == 0) {
				outError = "browsers open one only after a click or key press";
				return false;
			}
			return true;
		}

		bool Poll(FileDialogResult& out) {
			if (!_savePath.empty()) {
				out.paths.push_back(std::exchange(_savePath, {}));
				return true;
			}
			const AnswerState state = _answer.state.load();
			if (state == AnswerState::None) {
				return false;
			}
			const str text(_answer.text);
			std::free(std::exchange(_answer.text, nullptr));
			if (state == AnswerState::Failed) {
				out.error = text;
			} else if (!text.empty()) {
				out.paths = StringUtil::Split(text, "\n");
			}
			return true;
		}

		void Deliver(const str& path) {
			if (FileSystem::Exists(path)) {
				ShalltearHostDownload(path.c_str());
			}
		}

		void Abandon() {
			_savePath.clear();
			ShalltearHostForgetFileInput();
		}

	} // anonymous namespace

	const FileDialogBackend& GetFileDialogBackend() {
		static constexpr FileDialogBackend Backend{&Show, &Poll, &Deliver, &Abandon};
		return Backend;
	}

} // namespace Shalltear::Platform

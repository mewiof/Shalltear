#pragma once

#include "FileDialogsInternal.h"

#include "Shalltear/Core/Frame/FrameStages.h"

#include <utility>
#include <vector>

class FileDialogStandIn {
public:
	Shalltear::FileDialogRequest request;
	Shalltear::FileDialogResult result;
	std::vector<Shalltear::str> delivered;
	Shalltear::u32 shows = 0;
	Shalltear::u32 abandons = 0;
	bool refuses = false;
	bool closed = false;

	FileDialogStandIn() {
		_current = this;
		static constexpr Shalltear::FileDialogBackend Backend{&Show, &Poll, &Deliver, &Abandon};
		Shalltear::FileDialogsInternal::InstallBackend(&Backend);
	}
	~FileDialogStandIn() {
		Shalltear::FileDialogsInternal::InstallBackend(nullptr);
		_current = nullptr;
	}
	FileDialogStandIn(const FileDialogStandIn&) = delete;
	FileDialogStandIn& operator=(const FileDialogStandIn&) = delete;

	void Choose(std::vector<Shalltear::str> paths) {
		result.paths = std::move(paths);
		closed = true;
	}

	static void EndFrame() { Shalltear::FrameStages::Run(Shalltear::FrameStage::EndFrame, Shalltear::FrameStageArgs{}); }
private:
	static bool Show(const Shalltear::FileDialogRequest& request, Shalltear::str& outError) {
		++_current->shows;
		_current->request = request;
		_current->closed = false;
		if (_current->refuses) {
			outError = "stand-in refused";
		}
		return !_current->refuses;
	}

	static bool Poll(Shalltear::FileDialogResult& out) {
		if (_current->closed) {
			out = std::exchange(_current->result, {});
		}
		return std::exchange(_current->closed, false);
	}

	static void Deliver(const Shalltear::str& path) { _current->delivered.push_back(path); }

	static void Abandon() { ++_current->abandons; }

	static inline FileDialogStandIn* _current = nullptr;
};

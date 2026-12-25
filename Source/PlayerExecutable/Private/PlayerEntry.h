#pragma once

namespace Shalltear {

	int RunEntry(int argc, char* argv[]);

	// implemented by platform's entry
	void ShowLoadProgress(float progress);

} // namespace Shalltear

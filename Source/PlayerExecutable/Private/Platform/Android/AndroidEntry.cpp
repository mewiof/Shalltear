#include "PlayerEntry.h"

void Shalltear::ShowLoadProgress(float) {
}

extern "C" int ShalltearPlayerMain(int argc, char* argv[]) {
	return Shalltear::RunEntry(argc, argv);
}

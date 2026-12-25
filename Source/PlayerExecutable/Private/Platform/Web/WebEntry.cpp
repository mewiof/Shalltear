#include "PlayerEntry.h"

extern "C" void ShalltearHostShowEnded(int code);
extern "C" void ShalltearHostShowLoadProgress(int percent);

void Shalltear::ShowLoadProgress(float progress) {
	ShalltearHostShowLoadProgress(static_cast<int>(progress * 100.0f));
}

int main(int argc, char* argv[]) {
	const int code = Shalltear::RunEntry(argc, argv);
	ShalltearHostShowEnded(code);
	return code;
}

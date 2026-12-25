#include "Platform/AudioDevicePlatform.h"

#include <AAudio/AAudio.h>

namespace Shalltear::AudioImpl::DevicePlatform {

	namespace {
		constexpr ma_backend SYSTEM_BACKENDS[] = {ma_backend_aaudio};
	}

	std::span<const ma_backend> GetSystemBackends() {
		return SYSTEM_BACKENDS;
	}

	ma_backend GetNullBackend() {
		return ma_backend_null;
	}

	void ConfigureContext(ma_context_config&, AudioBackendKind) {
	}

	void ConfigureDevice(ma_device_config& config) {
		config.aaudio.usage = ma_aaudio_usage_game;
		config.aaudio.contentType = ma_aaudio_content_type_sonification;
	}

	void ReadPeriod(const ma_device& device, u32& periodFrames, u32& periods) {
		// asked no callback size, AAudio calls back once a burst
		const auto burstOf = reinterpret_cast<int32_t (*)(ma_ptr)>(device.pContext->aaudio.AAudioStream_getFramesPerBurst);
		if (device.pContext->backend != ma_backend_aaudio || !burstOf || !device.aaudio.pStreamPlayback || periods != 1) {
			return;
		}
		const int32_t burst = burstOf(device.aaudio.pStreamPlayback);
		if (burst > 0 && static_cast<u32>(burst) < periodFrames) {
			periods = periodFrames / static_cast<u32>(burst);
			periodFrames = static_cast<u32>(burst);
		}
	}

	OutputClock* OpenClock(const ma_device&) {
		return nullptr;
	}

	void CloseClock(OutputClock*) {
	}

	bool ReadHeardTicks(const ma_device& device, OutputClock*, u64, u64& outTicks) {
		auto* stream = static_cast<AAudioStream*>(device.aaudio.pStreamPlayback);
		int64_t position = 0;
		int64_t heardAt = 0;
		if (!stream || AAudioStream_getTimestamp(stream, CLOCK_MONOTONIC, &position, &heardAt) != AAUDIO_OK) {
			return false;
		}
		// engine ticks = CLOCK_MONOTONIC ns
		outTicks = static_cast<u64>(heardAt + (AAudioStream_getFramesWritten(stream) - position) * 1000000000 / device.playback.internalSampleRate);
		return true;
	}

	void LockFormat(ma_device&) {
	}

	void UnlockFormat(ma_device&) {
	}

} // namespace Shalltear::AudioImpl::DevicePlatform

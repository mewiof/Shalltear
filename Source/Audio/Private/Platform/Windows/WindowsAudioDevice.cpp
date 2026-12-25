#include "Platform/AudioDevicePlatform.h"

#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Time.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <audioclient.h>

namespace Shalltear::AudioImpl::DevicePlatform {

	struct OutputClock {
		IAudioClock* service = nullptr;
		UINT64 frequency = 0;
	};

	namespace {

		constexpr ma_backend SYSTEM_BACKENDS[] = {ma_backend_wasapi};

		void Release(OutputClock& clock) {
			if (clock.service) {
				clock.service->Release();
			}
			clock = {};
		}

	} // anonymous namespace

	std::span<const ma_backend> GetSystemBackends() {
		return SYSTEM_BACKENDS;
	}

	ma_backend GetNullBackend() {
		return ma_backend_null;
	}

	void ConfigureContext(ma_context_config&, AudioBackendKind) {
	}

	void ConfigureDevice(ma_device_config& config) {
		config.wasapi.usage = ma_wasapi_usage_pro_audio;
	}

	void ReadPeriod(const ma_device&, u32&, u32&) {
	}

	OutputClock* OpenClock(const ma_device&) {
		return New<OutputClock>(MemTag::Audio);
	}

	void CloseClock(OutputClock* clock) {
		if (clock) {
			Release(*clock);
			Delete(clock);
		}
	}

	bool ReadHeardTicks(const ma_device& device, OutputClock* clock, u64 streamFrames, u64& outTicks) {
		if (streamFrames == 0) {
			// new client after a device change
			Release(*clock);
			auto* client = static_cast<IAudioClient*>(device.wasapi.pAudioClientPlayback);
			if (SUCCEEDED(client->GetService(__uuidof(IAudioClock), reinterpret_cast<void**>(&clock->service)))) {
				clock->service->GetFrequency(&clock->frequency);
			}
		}
		UINT64 position = 0;
		UINT64 readAt = 0;
		// S_OK + position 0 until 1st frame is heard
		if (clock->frequency == 0 || clock->service->GetPosition(&position, &readAt) != S_OK || position == 0) {
			return false;
		}
		const f64 queued = static_cast<f64>(streamFrames) / device.sampleRate - static_cast<f64>(position) / static_cast<f64>(clock->frequency);
		// readAt in 100 ns units
		outTicks = static_cast<u64>((static_cast<f64>(readAt) * 1.0e-7 + queued) * static_cast<f64>(Time::GetTicksPerSecond()));
		return true;
	}

	// WASAPI notification thread writes these under this lock. crap API
	void LockFormat(ma_device& device) {
		ma_mutex_lock(&device.wasapi.rerouteLock);
	}

	void UnlockFormat(ma_device& device) {
		ma_mutex_unlock(&device.wasapi.rerouteLock);
	}

} // namespace Shalltear::AudioImpl::DevicePlatform

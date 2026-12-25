#include "Platform/AudioDevicePlatform.h"

#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Time.h"

#include <dlfcn.h>
#include <sys/time.h>

namespace Shalltear::AudioImpl::DevicePlatform {

	namespace {

		constexpr ma_backend SYSTEM_BACKENDS[] = {ma_backend_pulseaudio, ma_backend_alsa};

		// must match pa_timing_info in pulse/def.h
		struct TimingInfo {
			timeval timestamp;
			int synchronizedClocks;
			u64 sinkMicroseconds;
			u64 sourceMicroseconds;
			u64 transportMicroseconds;
			int playing;
			int writeIndexCorrupt;
			i64 writeIndex;
			int readIndexCorrupt;
			i64 readIndex;
			u64 configuredSinkMicroseconds;
			u64 configuredSourceMicroseconds;
			i64 sinceUnderrun;
		};

		constexpr int SND_PCM_STATE_RUNNING = 3;

	} // anonymous namespace

	struct OutputClock {
		const TimingInfo* (*getTimingInfo)(void* stream) = nullptr;
		void* (*updateTimingInfo)(void* stream, void (*done)(void*, int, void*), void* user) = nullptr;
		int (*getDelay)(void* pcm, long* frames) = nullptr;
		u64 infoTicks = 0;
	};

	namespace {

		void OnTimingInfo(void*, int success, void* user) {
			if (success) {
				static_cast<OutputClock*>(user)->infoTicks = Time::GetTicks();
			}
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

	void ConfigureDevice(ma_device_config&) {
	}

	void ReadPeriod(const ma_device&, u32&, u32&) {
	}

	OutputClock* OpenClock(const ma_device& device) {
		OutputClock* clock = New<OutputClock>(MemTag::Audio);
		const ma_context& context = *device.pContext;
		if (context.backend == ma_backend_pulseaudio) {
			clock->getTimingInfo = reinterpret_cast<decltype(clock->getTimingInfo)>(::dlsym(context.pulse.pulseSO, "pa_stream_get_timing_info"));
			clock->updateTimingInfo = reinterpret_cast<decltype(clock->updateTimingInfo)>(::dlsym(context.pulse.pulseSO, "pa_stream_update_timing_info"));
		} else {
			clock->getDelay = reinterpret_cast<decltype(clock->getDelay)>(::dlsym(context.alsa.asoundSO, "snd_pcm_delay"));
		}
		return clock;
	}

	void CloseClock(OutputClock* clock) {
		Delete(clock);
	}

	bool ReadHeardTicks(const ma_device& device, OutputClock* clock, u64 streamFrames, u64& outTicks) {
		const ma_uint32 rate = device.playback.internalSampleRate;
		if (clock->getDelay) {
			const auto getState = reinterpret_cast<int (*)(void*)>(device.pContext->alsa.snd_pcm_state);
			long frames = 0;
			if (getState(device.alsa.pPCMPlayback) != SND_PCM_STATE_RUNNING || clock->getDelay(device.alsa.pPCMPlayback, &frames) != 0) {
				return false;
			}
			outTicks = Time::GetTicks() + static_cast<u64>(frames) * Time::GetTicksPerSecond() / rate;
			return true;
		}
		if (!clock->getTimingInfo || !clock->updateTimingInfo) {
			return false;
		}
		if (streamFrames == 0) {
			clock->infoTicks = 0;
		}
		const TimingInfo* info = clock->infoTicks != 0 ? clock->getTimingInfo(device.pulse.pStreamPlayback) : nullptr;
		const bool known = info && info->playing && !info->writeIndexCorrupt && !info->readIndexCorrupt;
		if (known) {
			const f64 bytesPerSecond = static_cast<f64>(ma_get_bytes_per_frame(device.playback.internalFormat, device.playback.internalChannels)) * rate;
			const f64 queued = static_cast<f64>(info->writeIndex - info->readIndex) / bytesPerSecond;
			const f64 seconds = queued + (static_cast<f64>(info->sinkMicroseconds) - static_cast<f64>(info->transportMicroseconds)) * 1.0e-6;
			outTicks = static_cast<u64>(static_cast<f64>(clock->infoTicks) + seconds * static_cast<f64>(Time::GetTicksPerSecond()));
		}
		if (void* operation = clock->updateTimingInfo(device.pulse.pStreamPlayback, &OnTimingInfo, clock)) {
			reinterpret_cast<void (*)(void*)>(device.pContext->pulse.pa_operation_unref)(operation);
		}
		return known;
	}

	void LockFormat(ma_device&) {
	}

	void UnlockFormat(ma_device&) {
	}

} // namespace Shalltear::AudioImpl::DevicePlatform

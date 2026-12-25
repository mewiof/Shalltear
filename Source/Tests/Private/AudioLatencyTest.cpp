#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "AudioLiveFixture.h"
#include "AudioOfflineMixer.h"
#include "AudioProfilerOps.h"

#include "Shalltear/Audio/Audio.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <thread>

using namespace AudioTesting;

namespace {

	constexpr u32 BLOCK = OfflineMixer::BLOCK;

	class AudioLatencyTest : public LivePackageFixture {
	protected:
		void TearDown() override {
			GetAudioSystem().SetSuspended(false);
			LivePackageFixture::TearDown();
		}

		static f64 ToSeconds(u64 ticks) { return static_cast<f64>(ticks) / static_cast<f64>(Time::GetTicksPerSecond()); }
		static f64 ToSeconds(AudioTime time) { return static_cast<f64>(time.frames) / Audio::GetOutputSampleRate(); }

		static AudioClockStamp ReadStamp() {
			AudioClockStamp stamp;
			EXPECT_TRUE(GetAudioSystem().GetRenderer().ReadClock(stamp));
			return stamp;
		}

		static bool HoldGame() {
			RunFrame(1.0f, false);
			const bool held = WaitForBlocks(4);
			RunFrame();
			return held && WaitForBlocks(4);
		}

		static bool RestartHeardAfter(f64 seconds) {
			AudioSystem& audio = GetAudioSystem();
			audio.SetSuspended(true);
			audio.GetRenderer().SetHeardTicks(Time::GetTicks() + static_cast<u64>(seconds * static_cast<f64>(Time::GetTicksPerSecond())));
			audio.SetSuspended(false);
			return WaitForBlocks(4);
		}
	};

	class AudioSystemLatencyTest : public AudioLatencyTest {
	protected:
		str ProjectSettings() const override { return str("[Audio]\ndevice = Default\nperiodMilliseconds = 10\n"); }

		static f64 HeardAfterMixed(const AudioClockStamp& stamp) {
			return static_cast<f64>(static_cast<i64>(stamp.heardTicks - stamp.ticks)) / static_cast<f64>(Time::GetTicksPerSecond());
		}
	};

} // namespace

TEST_F(AudioLatencyTest, StampTellsWhenItsEndIsHeard) {
	OfflineMixer mixer(1);
	AudioRenderer& renderer = mixer.Get();
	AudioClockStamp first;
	ASSERT_TRUE(renderer.ReadClock(first));
	EXPECT_EQ(first.heardTicks, 0u);

	const u64 perSecond = Time::GetTicksPerSecond();
	const u64 heard = 100 * perSecond;
	renderer.SetHeardTicks(heard);
	AudioClockStamp stamp;
	mixer.Render(480);
	ASSERT_TRUE(renderer.ReadClock(stamp));
	EXPECT_EQ(stamp.frames - first.frames, 2 * BLOCK);
	EXPECT_EQ(stamp.heardTicks, heard + 2 * BLOCK * perSecond / 48000);
	mixer.Render(480);
	ASSERT_TRUE(renderer.ReadClock(stamp));
	EXPECT_EQ(stamp.frames - first.frames, 4 * BLOCK);
	EXPECT_EQ(stamp.heardTicks, heard + 4 * BLOCK * perSecond / 48000);

	const u64 later = 200 * perSecond;
	renderer.SetHeardTicks(later);
	mixer.Render(480);
	ASSERT_TRUE(renderer.ReadClock(stamp));
	EXPECT_EQ(stamp.frames - first.frames, 6 * BLOCK);
	EXPECT_EQ(stamp.heardTicks, later + (6 * BLOCK - 960) * perSecond / 48000);
}

TEST_F(AudioLatencyTest, NewDeviceStartsWithoutHeardTime) {
	OfflineMixer mixer(1);
	AudioRenderer& renderer = mixer.Get();
	renderer.SetHeardTicks(100 * Time::GetTicksPerSecond());
	mixer.Render(BLOCK);
	AudioClockStamp stamp;
	ASSERT_TRUE(renderer.ReadClock(stamp));
	EXPECT_NE(stamp.heardTicks, 0u);

	ASSERT_TRUE(renderer.Prepare(MakeStandardLayout(1), 44100));
	mixer.Render(BLOCK);
	ASSERT_TRUE(renderer.ReadClock(stamp));
	EXPECT_EQ(stamp.heardTicks, 0u);
}

TEST_F(AudioLatencyTest, NullDeviceIsHeardAtOnce) {
	ASSERT_TRUE(WaitForBlocks(4));
	for (u32 i = 0; i < 20; ++i) {
		const AudioTime before = Audio::GetTime();
		const AudioTime heard = Audio::GetHeardTime();
		EXPECT_GE(heard, before);
		EXPECT_LE(heard, Audio::GetTime());
		EXPECT_EQ(Audio::GetOutputLatency(), 0.0f);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

TEST_F(AudioLatencyTest, HeardTimeFollowsDeviceClock) {
	ASSERT_TRUE(HoldGame());
	ASSERT_TRUE(RestartHeardAfter(0.4));
	const AudioClockStamp stamp = ReadStamp();
	ASSERT_LT(stamp.time, stamp.frames);
	ASSERT_TRUE(WaitFor([&stamp]() { return Audio::GetHeardTime().frames > stamp.time; }));

	u32 compared = 0;
	f64 furthest = 0.0;
	const u64 start = Time::GetTicks();
	while (ToSeconds(Time::GetTicks() - start) < (compared < 100 ? 5.0 : 0.2)) {
		const u64 before = Time::GetTicks();
		const f64 heard = ToSeconds(Audio::GetHeardTime());
		const u64 after = Time::GetTicks();
		if (ToSeconds(after - before) < 0.0002) {
			const f64 since = ToSeconds(before) - ToSeconds(stamp.heardTicks);
			furthest = std::max(furthest, std::abs(heard - ToSeconds(AudioTime{stamp.time}) - since));
			++compared;
		}
		std::this_thread::yield();
	}
	EXPECT_GE(compared, 100u);
	EXPECT_LT(furthest, 0.0005);
}

TEST_F(AudioLatencyTest, LatencyIsTimeAheadOfHeardTime) {
	ASSERT_TRUE(HoldGame());
	ASSERT_TRUE(RestartHeardAfter(0.5));
	for (u32 i = 0; i < 50; ++i) {
		const f64 firstHeard = ToSeconds(Audio::GetHeardTime());
		const f64 firstTime = ToSeconds(Audio::GetTime());
		const f64 latency = Audio::GetOutputLatency();
		const f64 lastHeard = ToSeconds(Audio::GetHeardTime());
		const f64 lastTime = ToSeconds(Audio::GetTime());
		EXPECT_GE(latency, firstTime - lastHeard - 1.0e-6);
		EXPECT_LE(latency, lastTime - firstHeard + 1.0e-6);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}

	AudioProfilerOps::Counts counts;
	AudioProfilerOps::Summary summary;
	AudioProfilerOps::Summarize(counts, counts, summary);
	EXPECT_GT(summary.outputLatencyMs, 0.0);
}

TEST_F(AudioLatencyTest, HeardTimeNeverRunsBack) {
	ASSERT_TRUE(WaitForBlocks(20));
	ASSERT_TRUE(RestartHeardAfter(0.02));
	const AudioClockStamp stamp = ReadStamp();
	ASSERT_TRUE(WaitFor([&stamp]() { return Audio::GetHeardTime().frames > stamp.time; }));
	const AudioTime heard = Audio::GetHeardTime();
	ASSERT_TRUE(RestartHeardAfter(0.3));
	const AudioTime waiting = Audio::GetHeardTime();
	EXPECT_GE(waiting, heard);
	EXPECT_TRUE(WaitFor([waiting]() { return Audio::GetHeardTime() > waiting; }));
}

TEST_F(AudioLatencyTest, StoppedDeviceIsHeardToTheEnd) {
	ASSERT_TRUE(HoldGame());
	ASSERT_TRUE(RestartHeardAfter(0.05));
	GetAudioSystem().SetSuspended(true);
	const AudioClockStamp stamp = ReadStamp();
	ASSERT_TRUE(WaitFor([&stamp]() { return Time::GetTicks() > stamp.heardTicks; }));
	EXPECT_EQ(Audio::GetHeardTime().frames, stamp.time);
}

TEST_F(AudioSystemLatencyTest, ResumedDeviceStartsItsClockOver) {
	AudioSystem& audio = GetAudioSystem();
	if (audio.GetDevice().GetFormat().backend != AudioBackendKind::System) {
		GTEST_SKIP() << "no output device the system would open";
	}
	const std::chrono::milliseconds patience(10000);
	const u32 rate = Audio::GetOutputSampleRate();
	ASSERT_TRUE(WaitFor([]() { return BlocksRendered() > 0; }, patience));
	ASSERT_TRUE(WaitFor([rate]() { return ReadStamp().frames > rate * 3 / 2; }, patience));
	const f32 latency = Audio::GetOutputLatency();
	audio.SetSuspended(true);
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	const u64 resumed = ReadStamp().frames;
	audio.SetSuspended(false);

	f64 longest = -1.0;
	ASSERT_TRUE(WaitFor(
		[&longest, resumed, rate]() {
			const AudioClockStamp stamp = ReadStamp();
			if (stamp.frames > resumed) {
				longest = std::max(longest, HeardAfterMixed(stamp));
			}
			return stamp.frames > resumed + rate / 2;
		},
		patience));
	EXPECT_GT(longest, 0.0);
	EXPECT_LT(longest, 1.0);
	EXPECT_TRUE(WaitFor([]() { return HeardAfterMixed(ReadStamp()) > 0.0; }));

	std::cout << "[ audio    ] '" << audio.GetDevice().GetFormat().name << "': heard " << latency * 1000.0f << " ms after GetTime, "
			  << Audio::GetOutputLatency() * 1000.0f << " ms after a resume\n";
}

#endif

#include "TestsPCH.h"

#include "Platform/Windows/WindowsHeaders.h"

#include "Shalltear/Core/FileSystem.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <thread>
#include <vector>

using namespace Shalltear;

namespace {

	struct ThreadExit {
		std::atomic<u32>* pendingReads = nullptr;

		~ThreadExit() {
			BOOL pending = FALSE;
			if (pendingReads && (!::GetThreadIOPendingFlag(::GetCurrentThread(), &pending) || pending)) {
				++*pendingReads;
			}
		}
	};

	thread_local ThreadExit _threadExit;

	class WindowsFileWatcherTest : public ::testing::Test {
	protected:
		std::filesystem::path _folder;

		void SetUp() override {
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_folder = std::filesystem::temp_directory_path() / std::format("shalltear_watched_{}", stamp);
			std::filesystem::create_directories(_folder);
		}

		void TearDown() override {
			std::error_code ec;
			std::filesystem::remove_all(_folder, ec);
		}

		template <typename TDone>
		bool ChangeUntil(TDone&& done) {
			const auto start = std::chrono::steady_clock::now();
			while (std::chrono::steady_clock::now() - start < std::chrono::seconds(20)) {
				std::ofstream(_folder / "Change.txt") << "x";
				if (done()) {
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return false;
		}
	};

} // namespace

TEST_F(WindowsFileWatcherTest, StoppedWatchersLeaveNoReads) {
	constexpr u32 WATCHER_COUNT = 128;
	std::atomic<u32> started{0};
	std::atomic<u32> pendingReads{0};
	std::atomic<bool> stop{false};
	std::vector<std::thread> owners;
	for (u32 index = 0; index < WATCHER_COUNT; ++index) {
		owners.emplace_back([&]() {
			const FileWatcher watcher(Path(_folder.generic_string()), [&](const Path&, FileAction) {
				if (!_threadExit.pendingReads) {
					_threadExit.pendingReads = &pendingReads;
					++started;
				}
			});
			stop.wait(false);
			std::this_thread::sleep_for(std::chrono::milliseconds(95));
		});
	}
	const bool allStarted = ChangeUntil([&]() { return started == WATCHER_COUNT; });
	stop = true;
	stop.notify_all();
	for (std::thread& owner : owners) {
		owner.join();
	}
	EXPECT_TRUE(allStarted);
	EXPECT_EQ(pendingReads, 0u);
}

TEST_F(WindowsFileWatcherTest, IdleWatcherNeverWakes) {
	std::atomic<DWORD> worker{0};
	const FileWatcher watcher(Path(_folder.generic_string()), [&](const Path&, FileAction) { worker = ::GetCurrentThreadId(); });
	ASSERT_TRUE(ChangeUntil([&]() { return worker != 0; }));
	const HANDLE thread = ::OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, worker);
	ASSERT_NE(thread, nullptr);
	const auto sleeps = [thread]() {
		ULONG64 before = 0;
		ULONG64 after = 0;
		const bool read = ::QueryThreadCycleTime(thread, &before);
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		return ::QueryThreadCycleTime(thread, &after) && read && before == after;
	};
	EXPECT_TRUE(sleeps() || sleeps() || sleeps());
	::CloseHandle(thread);
}

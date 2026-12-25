#include "TestsPCH.h"

#include "DeviceLossHarness.h"

#include "Shalltear/Core/FileDialogs.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Window.h"

#include <chrono>
#include <optional>
#include <thread>

using namespace Shalltear;

extern "C" {
void ShalltearTestsInstallFileInput(i32 active);
void ShalltearTestsRemoveFileInput();
void ShalltearTestsReadFileInput(char* buffer, i32 size);
void ShalltearTestsChooseFiles(const char* names);
void ShalltearTestsReadDownload(char* buffer, i32 size);
}

namespace {

	using Paths = std::vector<str>;

	class WebFileDialogTest : public ::testing::Test {
	protected:
		Handle<Window> _window;
		std::optional<Paths> _answer;

		void SetUp() override {
			ShalltearTestsInstallFileInput(1);
			WindowSystem::Initialize();
			_window = WindowSystem::Create({});
			ASSERT_TRUE(_window.IsValid());
		}

		void TearDown() override {
			WindowSystem::Terminate();
			ShalltearTestsRemoveFileInput();
		}

		static str Read(void (*read)(char*, i32)) {
			char text[256] = {};
			read(text, static_cast<i32>(sizeof(text)));
			return text;
		}

		template <typename TDone>
		static bool RunFramesUntil(TDone&& done) {
			const auto start = std::chrono::steady_clock::now();
			while (std::chrono::steady_clock::now() - start < std::chrono::seconds(5)) {
				FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
				if (done()) {
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			return false;
		}

		FileDialogClosed Record() {
			return [this](std::span<const str> paths) { _answer.emplace(paths.begin(), paths.end()); };
		}

		static FileDialogDesc Pictures() {
			FileDialogDesc desc;
			desc.filters.push_back({"Pictures", {"png", "jpg"}});
			return desc;
		}
	};

} // anonymous namespace

TEST_F(WebFileDialogTest, ChosenFilesAreCopied) {
	FileDialogDesc desc = Pictures();
	desc.multiple = true;
	ASSERT_TRUE(FileDialogs::ShowOpen(desc, Record()));
	EXPECT_EQ(Read(&ShalltearTestsReadFileInput), ".png,.jpg multiple");
	ShalltearTestsChooseFiles("a.png,caf\xC3\xA9 1.png,a.png");
	ASSERT_TRUE(RunFramesUntil([this] { return _answer.has_value(); }));
	ASSERT_EQ(_answer->size(), 3u);
	EXPECT_TRUE((*_answer)[0].ends_with("/a.png")) << (*_answer)[0];
	EXPECT_TRUE((*_answer)[1].ends_with("/caf\xC3\xA9 1.png")) << (*_answer)[1];
	EXPECT_NE((*_answer)[0], (*_answer)[2]);
	EXPECT_EQ(FileSystem::ReadTextFile((*_answer)[0]), "0 a.png");
	EXPECT_EQ(FileSystem::ReadTextFile((*_answer)[1]), "1 caf\xC3\xA9 1.png");
	EXPECT_EQ(FileSystem::ReadTextFile((*_answer)[2]), "2 a.png");
	EXPECT_EQ(Read(&ShalltearTestsReadFileInput), "none");

	const str first = (*_answer)[0];
	_answer.reset();
	ASSERT_TRUE(FileDialogs::ShowOpen({}, Record()));
	EXPECT_EQ(Read(&ShalltearTestsReadFileInput), "");
	ShalltearTestsChooseFiles("a.png");
	ASSERT_TRUE(RunFramesUntil([this] { return _answer.has_value(); }));
	ASSERT_EQ(_answer->size(), 1u);
	EXPECT_NE((*_answer)[0], first);
	EXPECT_TRUE(FileSystem::Exists(first));
}

TEST_F(WebFileDialogTest, CancelAndUnreadableFilesAnswerNoPaths) {
	DeviceLossTest::ScopedLog log;
	ASSERT_TRUE(FileDialogs::ShowOpen(Pictures(), Record()));
	ShalltearTestsChooseFiles("");
	ASSERT_TRUE(RunFramesUntil([this] { return _answer.has_value(); }));
	EXPECT_EQ(_answer, Paths{});
	EXPECT_EQ(log.Delivered().Count("the file dialog failed"), 0u) << log.Delivered().Joined();

	_answer.reset();
	ASSERT_TRUE(FileDialogs::ShowOpen(Pictures(), Record()));
	ShalltearTestsChooseFiles("a.png,unreadable.png");
	ASSERT_TRUE(RunFramesUntil([this] { return _answer.has_value(); }));
	EXPECT_EQ(_answer, Paths{});
	EXPECT_EQ(log.Delivered().Count("the file dialog failed (NotReadableError: unreadable)"), 1u) << log.Delivered().Joined();
}

TEST_F(WebFileDialogTest, OpensAfterAClickOnly) {
	EXPECT_FALSE(FileDialogs::ShowFolder({}, Record()));
	ShalltearTestsRemoveFileInput();
	ShalltearTestsInstallFileInput(0);
	EXPECT_FALSE(FileDialogs::ShowOpen(Pictures(), Record()));
	EXPECT_EQ(Read(&ShalltearTestsReadFileInput), "none");
	EXPECT_TRUE(FileDialogs::ShowSave(Pictures(), Record()));
}

TEST_F(WebFileDialogTest, SavedFileIsDownloaded) {
	DeviceLossTest::ScopedLog log;
	FileDialogDesc desc = Pictures();
	desc.fileName = "photo";
	str path;
	ASSERT_TRUE(FileDialogs::ShowSave(desc, [&path](std::span<const str> paths) {
		path = paths[0];
		FileSystem::WriteTextFile(path, "pixels");
	}));
	ASSERT_TRUE(RunFramesUntil([&path] { return !path.empty(); }));
	EXPECT_TRUE(path.ends_with("/photo.png")) << path;
	EXPECT_TRUE(RunFramesUntil([] { return Read(&ShalltearTestsReadDownload) == "photo.png pixels"; })) << Read(&ShalltearTestsReadDownload);
	EXPECT_FALSE(FileSystem::Exists(path));

	ASSERT_TRUE(FileDialogs::ShowSave({}, Record()));
	ASSERT_TRUE(RunFramesUntil([this] { return _answer.has_value(); }));
	EXPECT_TRUE((*_answer)[0].ends_with("/untitled")) << (*_answer)[0];
	EXPECT_EQ(Read(&ShalltearTestsReadDownload), "photo.png pixels");
	EXPECT_EQ(log.Delivered().Count("nothing to save"), 1u) << log.Delivered().Joined();
}

TEST_F(WebFileDialogTest, ClosedWindowForgetsItsInput) {
	ASSERT_TRUE(FileDialogs::ShowOpen(Pictures(), Record()));
	ShalltearTestsChooseFiles("slow.png");
	WindowSystem::RequestDestroy(_window);
	WindowSystem::PumpEvents();
	EXPECT_EQ(Read(&ShalltearTestsReadFileInput), "none");

	_window = WindowSystem::Create({});
	ASSERT_TRUE(FileDialogs::ShowSave(Pictures(), Record()));
	WindowSystem::RequestDestroy(_window);
	WindowSystem::PumpEvents();
	_window = WindowSystem::Create({});
	ASSERT_TRUE(FileDialogs::ShowOpen(Pictures(), Record()));
	std::this_thread::sleep_for(std::chrono::milliseconds(400));
	FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
	EXPECT_FALSE(_answer.has_value());
}

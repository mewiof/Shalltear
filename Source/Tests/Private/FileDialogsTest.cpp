#include "TestsPCH.h"

#include "FileDialogStandIn.h"
#include "TestPlatform.h"

#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/FileDialogs.h"
#include "Shalltear/Core/Module/ModuleEvents.h"
#include "Shalltear/Core/Window.h"

#include <filesystem>
#include <string>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	class FileDialogsFixture : public ::testing::Test {
	protected:
		FileDialogStandIn _dialog;
		Handle<Window> _window;
		std::vector<std::vector<str>> _answers;

		void SetUp() override {
			WindowSystem::Initialize();
			_window = CreateHidden();
			ASSERT_TRUE(_window.IsValid());
		}

		void TearDown() override { WindowSystem::Terminate(); }

		static Handle<Window> CreateHidden() {
			WindowDesc desc;
			desc.title = "FileDialogsTest";
			desc.clientSize = {64, 64};
			desc.flags = WindowFlags::Hidden;
			return WindowSystem::Create(desc);
		}

		static void Destroy(Handle<Window> window) {
			WindowSystem::RequestDestroy(window);
			WindowSystem::PumpEvents();
		}

		static void Unload(const void* image) { ModuleEvents::ImageUnloading.Publish(EventBus::GetGlobal(), ImageUnloadingEvent{image}); }

		FileDialogClosed Record() {
			return [this](std::span<const str> paths) { _answers.emplace_back(paths.begin(), paths.end()); };
		}
	};

	using Paths = std::vector<str>;

} // anonymous namespace

TEST_F(FileDialogsFixture, AnswersOnceAtEndFrame) {
	FileDialogDesc desc;
	desc.multiple = true;
	ASSERT_TRUE(FileDialogs::ShowOpen(desc, Record()));
	FileDialogStandIn::EndFrame();
	EXPECT_TRUE(_answers.empty());

	_dialog.Choose({"C:/Art/a.png", "C:/Art/b.png"});
	EXPECT_TRUE(_answers.empty());
	FileDialogStandIn::EndFrame();
	ASSERT_EQ(_answers.size(), 1u);
	EXPECT_EQ(_answers[0], (Paths{"C:/Art/a.png", "C:/Art/b.png"}));

	_dialog.closed = true;
	FileDialogStandIn::EndFrame();
	EXPECT_EQ(_answers.size(), 1u);
	EXPECT_EQ(_dialog.abandons, 0u);
}

TEST_F(FileDialogsFixture, CancelledAndFailedDialogsAnswerNoPaths) {
	ASSERT_TRUE(FileDialogs::ShowOpen({}, Record()));
	_dialog.Choose({});
	FileDialogStandIn::EndFrame();
	ASSERT_EQ(_answers.size(), 1u);
	EXPECT_TRUE(_answers[0].empty());

	ASSERT_TRUE(FileDialogs::ShowSave({}, Record()));
	_dialog.result.error = "tool crashed";
	_dialog.Choose({});
	FileDialogStandIn::EndFrame();
	ASSERT_EQ(_answers.size(), 2u);
	EXPECT_TRUE(_answers[1].empty());
	EXPECT_TRUE(_dialog.delivered.empty());
}

TEST_F(FileDialogsFixture, OneDialogAtATime) {
	ASSERT_TRUE(FileDialogs::ShowOpen({}, Record()));
	EXPECT_FALSE(FileDialogs::ShowSave({}, Record()));
	EXPECT_FALSE(FileDialogs::ShowFolder({}, Record()));
	EXPECT_EQ(_dialog.shows, 1u);
	_dialog.Choose({"C:/a.png"});
	FileDialogStandIn::EndFrame();
	EXPECT_EQ(_answers.size(), 1u);
	EXPECT_TRUE(FileDialogs::ShowFolder({}, Record()));
	EXPECT_EQ(_dialog.request.kind, FileDialogKind::Folder);
}

TEST_F(FileDialogsFixture, CallbackCanShowAnother) {
	bool shown = false;
	ASSERT_TRUE(FileDialogs::ShowOpen({}, [&](std::span<const str>) { shown = FileDialogs::ShowSave({}, Record()); }));
	_dialog.Choose({"C:/a.png"});
	FileDialogStandIn::EndFrame();
	EXPECT_TRUE(shown);
	EXPECT_EQ(_dialog.request.kind, FileDialogKind::Save);
	EXPECT_TRUE(_dialog.delivered.empty());
	_dialog.Choose({"C:/b.png"});
	FileDialogStandIn::EndFrame();
	ASSERT_EQ(_answers.size(), 1u);
	EXPECT_EQ(_answers[0], Paths{"C:/b.png"});
}

TEST_F(FileDialogsFixture, DescReachesTheSystem) {
	const fs::path folder = fs::temp_directory_path() / "shalltear_file_dialogs";
	fs::create_directories(folder);
	const Handle<Window> other = TestPlatform::OpensMoreWindows() ? CreateHidden() : _window;
	FileDialogDesc desc;
	desc.title = "Choose Pictures";
	desc.filters.push_back({"Pictures", {"png", "*.jpg", ".tar.gz", "*"}});
	desc.filters.push_back({"All Files", {}});
	desc.folder = folder.generic_string();
	desc.fileName = "avatar.png";
	desc.multiple = true;
	desc.window = other;
	ASSERT_TRUE(FileDialogs::ShowOpen(desc, Record()));
	const FileDialogRequest& request = _dialog.request;
	EXPECT_EQ(request.kind, FileDialogKind::Open);
	EXPECT_EQ(request.title, "Choose Pictures");
	ASSERT_EQ(request.filters.size(), 2u);
	EXPECT_EQ(request.filters[0].name, "Pictures");
	EXPECT_EQ(request.filters[0].extensions, (Paths{"png", "jpg", "tar.gz"}));
	EXPECT_EQ(request.filters[1].name, "All Files");
	EXPECT_TRUE(request.filters[1].extensions.empty());
	EXPECT_TRUE(request.multiple);
	EXPECT_EQ(request.owner.window, other->GetNativeHandle().window);
	std::error_code error;
	EXPECT_TRUE(fs::equivalent(request.folder, folder, error)) << request.folder;
	_dialog.Choose({});
	FileDialogStandIn::EndFrame();

	desc.folder = (folder / "missing").generic_string();
	desc.window = {};
	ASSERT_TRUE(FileDialogs::ShowSave(desc, Record()));
	EXPECT_EQ(request.kind, FileDialogKind::Save);
	EXPECT_TRUE(request.folder.empty()) << request.folder;
	EXPECT_EQ(request.owner.window, WindowSystem::GetPrimaryWindow()->GetNativeHandle().window);
	_dialog.Choose({});
	FileDialogStandIn::EndFrame();

	desc.folder = ".";
	ASSERT_TRUE(FileDialogs::ShowFolder(desc, Record()));
	EXPECT_EQ(fs::path(request.folder), fs::current_path() / "") << request.folder;
	fs::remove_all(folder);
}

TEST_F(FileDialogsFixture, SaveSuggestsAName) {
	const auto suggested = [this](const char* fileName, const char* extension) {
		FileDialogDesc desc;
		desc.fileName = fileName;
		desc.filters.push_back({"Levels", {extension}});
		EXPECT_TRUE(FileDialogs::ShowSave(desc, Record()));
		_dialog.Choose({});
		FileDialogStandIn::EndFrame();
		return _dialog.request.fileName;
	};
	EXPECT_EQ(suggested("", "lvl"), "untitled.lvl");
	EXPECT_EQ(suggested("", "*"), "untitled");
	EXPECT_EQ(suggested("level", "lvl"), "level.lvl");
	EXPECT_EQ(suggested("C:\\Maps\\old.lvl", "lvl"), "old.lvl");
	EXPECT_EQ(suggested("/maps/", "lvl"), "untitled.lvl");
	ASSERT_TRUE(FileDialogs::ShowSave({}, Record()));
	EXPECT_EQ(_dialog.request.fileName, "untitled");
}

TEST_F(FileDialogsFixture, RefusalAnswersNothing) {
	_dialog.refuses = true;
	EXPECT_FALSE(FileDialogs::ShowOpen({}, Record()));
	_dialog.closed = true;
	FileDialogStandIn::EndFrame();
	EXPECT_TRUE(_answers.empty());
	_dialog.refuses = false;
	EXPECT_TRUE(FileDialogs::ShowOpen({}, Record()));
}

TEST_F(FileDialogsFixture, SavedFileIsSentAfterTheCallback) {
	size_t sentInside = 9;
	ASSERT_TRUE(FileDialogs::ShowSave({}, [&](std::span<const str>) { sentInside = _dialog.delivered.size(); }));
	_dialog.Choose({"C:/photo.png"});
	FileDialogStandIn::EndFrame();
	EXPECT_EQ(sentInside, 0u);
	EXPECT_EQ(_dialog.delivered, Paths{"C:/photo.png"});

	ASSERT_TRUE(FileDialogs::ShowOpen({}, Record()));
	_dialog.Choose({"C:/other.png"});
	FileDialogStandIn::EndFrame();
	EXPECT_EQ(_answers.size(), 1u);
	EXPECT_EQ(_dialog.delivered.size(), 1u);
}

TEST_F(FileDialogsFixture, ClosedWindowDropsItsDialog) {
	ASSERT_TRUE(FileDialogs::ShowOpen({}, Record()));
	if (TestPlatform::OpensMoreWindows()) {
		const Handle<Window> other = CreateHidden();
		Destroy(other);
		EXPECT_EQ(_dialog.abandons, 0u);
		EXPECT_FALSE(FileDialogs::ShowOpen({}, Record()));
	}
	Destroy(_window);
	EXPECT_EQ(_dialog.abandons, 1u);
	_dialog.closed = true;
	FileDialogStandIn::EndFrame();
	EXPECT_TRUE(_answers.empty());
	EXPECT_FALSE(FileDialogs::ShowOpen({}, Record()));
	EXPECT_EQ(_dialog.shows, 1u);

	_window = CreateHidden();
	EXPECT_TRUE(FileDialogs::ShowOpen({}, Record()));
}

TEST_F(FileDialogsFixture, ModuleUnloadDropsItsCallback) {
	const int elsewhere = 0;
	ASSERT_TRUE(FileDialogs::ShowOpen({}, Record()));
	Unload(&elsewhere);
	_dialog.Choose({"C:/a.png"});
	FileDialogStandIn::EndFrame();
	EXPECT_EQ(_answers.size(), 1u);

	ASSERT_TRUE(FileDialogs::ShowSave({}, Record()));
	Unload(TestPlatform::ImageOf(reinterpret_cast<const void*>(&FileDialogStandIn::EndFrame)));
	EXPECT_FALSE(FileDialogs::ShowOpen({}, Record()));
	_dialog.Choose({"C:/b.png"});
	FileDialogStandIn::EndFrame();
	EXPECT_EQ(_answers.size(), 1u);
	EXPECT_TRUE(FileDialogs::ShowOpen({}, Record()));
}

#ifndef SHALLTEAR_SHARED

TEST(FileDialogRequestTest, WithExtensionCompletesUnknownNames) {
	FileDialogRequest request;
	EXPECT_EQ(request.WithExtension("level"), "level");
	request.filters = {{"Levels", {"lvl"}}, {"Archives", {"tar.gz", "zip"}}};
	EXPECT_EQ(request.WithExtension("level"), "level.lvl");
	EXPECT_EQ(request.WithExtension("/maps.d/level"), "/maps.d/level.lvl");
	EXPECT_EQ(request.WithExtension("level v1.2"), "level v1.2.lvl");
	EXPECT_EQ(request.WithExtension("Level.LVL"), "Level.LVL");
	EXPECT_EQ(request.WithExtension("all.tar.gz"), "all.tar.gz");
	EXPECT_EQ(request.WithExtension("lvl"), "lvl.lvl");

	request.filters.push_back({"All Files", {}});
	EXPECT_EQ(request.WithExtension("level"), "level.lvl");
	EXPECT_EQ(request.WithExtension("level.txt"), "level.txt");
	EXPECT_EQ(request.WithExtension("/maps.d/level"), "/maps.d/level.lvl");
	request.filters = {{"All Files", {}}, {"Levels", {"lvl"}}};
	EXPECT_EQ(request.WithExtension("level"), "level");
}

TEST(FileDialogRequestTest, JoinExtensionsIsEmptyForAllFiles) {
	FileDialogRequest request;
	EXPECT_EQ(request.JoinExtensions(), "");
	request.filters = {{"Pictures", {"png", "jpg"}}, {"Archives", {"tar.gz"}}};
	EXPECT_EQ(request.JoinExtensions(), ".png,.jpg,.tar.gz");
	request.filters.push_back({"All Files", {}});
	EXPECT_EQ(request.JoinExtensions(), "");
}

#endif

#include "TestsPCH.h"

#include "Platform/Android/AndroidBridge.h"
#include "Platform/FileDialogBackend.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Core/Event.h"
#include "Shalltear/Core/FileDialogs.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Object.h"
#include "Shalltear/Core/Window.h"

#include <filesystem>
#include <initializer_list>
#include <optional>
#include <utility>

#include <jni.h>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	using Paths = std::vector<str>;

	class AndroidFileDialogFixture : public ::testing::Test {
	protected:
		Handle<Window> _window;
		std::optional<Paths> _answer;

		void SetUp() override {
			WindowSystem::Initialize();
			_window = WindowSystem::Create({});
			ASSERT_TRUE(_window.IsValid());
		}

		void TearDown() override { WindowSystem::Terminate(); }

		FileDialogClosed Record() {
			return [this](std::span<const str> paths) { _answer.emplace(paths.begin(), paths.end()); };
		}

		static FileDialogDesc Pictures() {
			FileDialogDesc desc;
			desc.filters.push_back({"Pictures", {"png", "jpg"}});
			return desc;
		}

		static void Frame() {
			WindowSystem::PumpEvents();
			FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
		}

		template <typename TDone>
		static bool RunFramesUntil(TDone&& done) {
			for (int poll = 0; poll < 400 && !done(); ++poll) {
				WindowSystem::WaitEvents(0.05);
				Frame();
			}
			return done();
		}
	};

	std::vector<str> _asked;
	i32 _dialog = 0;

	class AndroidFileDialogHookTest : public AndroidFileDialogFixture {
	protected:
		Android::JavaHooks _before;

		void SetUp() override {
			AndroidFileDialogFixture::SetUp();
			_asked.clear();
			_before = Android::GetBridge().GetHooks();
			Android::JavaHooks hooks = _before;
			hooks.showFileDialog = [](i32 dialog, bool save, std::string_view extensions, std::string_view fileName, bool multiple) {
				_dialog = dialog;
				_asked.push_back(str(save ? "save " : "open ") + str(extensions) + " " + str(fileName) + (multiple ? " multiple" : ""));
				return true;
			};
			hooks.sendSavedFile = [](std::string_view path) { _asked.push_back("send " + str(path)); };
			Android::GetBridge().SetHooks(hooks);
		}

		void TearDown() override {
			Android::GetBridge().SetHooks(_before);
			AndroidFileDialogFixture::TearDown();
		}

		static void PostChosen(i32 dialog, std::initializer_list<str> paths) {
			auto* payload = New<FileDialogResult>(MemTag::Platform);
			payload->paths = paths;
			Android::Record record;
			record.kind = Android::RecordKind::FilesChosen;
			record.value = dialog;
			record.pointer = payload;
			Android::GetBridge().GetQueue().Post(record);
		}
	};

	class ActivityWatch : public Object {
	public:
		bool resumed = true;

		void Listen() {
			ApplicationEvents::Suspending.Subscribe(EventBus::GetGlobal(), Handle<ActivityWatch>(this), &ActivityWatch::OnSuspending);
			ApplicationEvents::Resumed.Subscribe(EventBus::GetGlobal(), Handle<ActivityWatch>(this), &ActivityWatch::OnResumed);
		}
		void OnSuspending(const ApplicationSuspendingEvent&) { resumed = false; }
		void OnResumed(const ApplicationResumedEvent&) { resumed = true; }
	};

	class AndroidFileDialogTest : public AndroidFileDialogFixture {
	protected:
		JNIEnv* _env = nullptr;
		jobject _activity = nullptr;
		ActivityWatch* _watch = nullptr;
		fs::path _folder;

		void SetUp() override {
			const NativeApplicationHandle handle = Application::GetNativeHandle();
			if (!handle.javaVM) {
				GTEST_SKIP() << "no activity (run with android_run.py --package)";
			}
			AndroidFileDialogFixture::SetUp();
			ASSERT_EQ(static_cast<JavaVM*>(handle.javaVM)->GetEnv(reinterpret_cast<void**>(&_env), JNI_VERSION_1_6), JNI_OK);
			_activity = static_cast<jobject>(handle.activity);
			_watch = New<ActivityWatch>(MemTag::Debug);
			_watch->Listen();
			ASSERT_TRUE(RunFramesUntil([this] { return _window->IsVisible(); }));
			_folder = fs::temp_directory_path() / "shalltear_documents";
			fs::create_directories(_folder);
		}

		void TearDown() override {
			if (_watch) {
				EventBus::GetGlobal().UnsubscribeAll(_watch->GetInstanceId());
				Delete(_watch);
				AndroidFileDialogFixture::TearDown();
				fs::remove_all(_folder);
			}
		}

		jobject AddressOf(const fs::path& file) const {
			jclass fileClass = _env->FindClass("java/io/File");
			jclass uriClass = _env->FindClass("android/net/Uri");
			jobject path = _env->NewObject(fileClass, _env->GetMethodID(fileClass, "<init>", "(Ljava/lang/String;)V"), _env->NewStringUTF(file.c_str()));
			return _env->CallStaticObjectMethod(uriClass, _env->GetStaticMethodID(uriClass, "fromFile", "(Ljava/io/File;)Landroid/net/Uri;"), path);
		}

		void AnswerWith(std::initializer_list<fs::path> files) const {
			jclass intentClass = _env->FindClass("android/content/Intent");
			jobject intent = _env->NewObject(intentClass, _env->GetMethodID(intentClass, "<init>", "()V"));
			if (files.size() == 1) {
				_env->CallObjectMethod(intent, _env->GetMethodID(intentClass, "setData", "(Landroid/net/Uri;)Landroid/content/Intent;"),
									   AddressOf(*files.begin()));
			} else {
				jclass clipClass = _env->FindClass("android/content/ClipData");
				jclass itemClass = _env->FindClass("android/content/ClipData$Item");
				jobject clip = nullptr;
				for (const fs::path& file : files) {
					if (!clip) {
						clip = _env->CallStaticObjectMethod(
							clipClass,
							_env->GetStaticMethodID(clipClass, "newRawUri", "(Ljava/lang/CharSequence;Landroid/net/Uri;)Landroid/content/ClipData;"),
							nullptr, AddressOf(file));
						continue;
					}
					jobject item = _env->NewObject(itemClass, _env->GetMethodID(itemClass, "<init>", "(Landroid/net/Uri;)V"), AddressOf(file));
					_env->CallVoidMethod(clip, _env->GetMethodID(clipClass, "addItem", "(Landroid/content/ClipData$Item;)V"), item);
				}
				_env->CallVoidMethod(intent, _env->GetMethodID(intentClass, "setClipData", "(Landroid/content/ClipData;)V"), clip);
			}
			auto* loader = static_cast<jobject>(Application::GetNativeHandle().classLoader);
			jclass loaderClass = _env->GetObjectClass(loader);
			auto bridge = static_cast<jclass>(
				_env->CallObjectMethod(loader, _env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;"),
									   _env->NewStringUTF("dev.shalltear.player.PlayerBridge")));
			_env->CallStaticVoidMethod(
				bridge, _env->GetStaticMethodID(bridge, "answerFileDialog", "(Landroid/app/Activity;Landroid/content/Intent;)V"), _activity, intent);
			ASSERT_FALSE(_env->ExceptionCheck());
		}

		void ClosePicker() const {
			constexpr jint FILE_REQUEST = 0x534d;
			_env->CallVoidMethod(_activity, _env->GetMethodID(_env->GetObjectClass(_activity), "finishActivity", "(I)V"), FILE_REQUEST);
			ASSERT_FALSE(_env->ExceptionCheck());
			EXPECT_TRUE(RunFramesUntil([this] { return _watch->resumed && _window->IsVisible(); }));
		}
	};

} // anonymous namespace

TEST_F(AndroidFileDialogHookTest, AnswersMatchTheirDialog) {
	FileDialogDesc desc = Pictures();
	desc.multiple = true;
	desc.fileName = "ignored.png";
	ASSERT_TRUE(FileDialogs::ShowOpen(desc, Record()));
	PostChosen(_dialog - 1, {"/cache/old.png"});
	Frame();
	EXPECT_FALSE(_answer.has_value());
	PostChosen(_dialog, {"/cache/a.png", "/cache/b.png"});
	Frame();
	EXPECT_EQ(_answer, (Paths{"/cache/a.png", "/cache/b.png"}));

	desc.fileName = "photo";
	desc.multiple = false;
	ASSERT_TRUE(FileDialogs::ShowSave(desc, Record()));
	const str copy = (fs::temp_directory_path() / "photo (1).png").string();
	PostChosen(_dialog, {copy});
	Frame();
	EXPECT_EQ(_answer, Paths{copy});
	EXPECT_EQ(_asked, (Paths{"open .png,.jpg  multiple", "save .png,.jpg photo.png", "send " + copy}));
	EXPECT_FALSE(FileDialogs::ShowFolder({}, Record()));
}

TEST_F(AndroidFileDialogHookTest, AnswerOfAClosedWindowIsDropped) {
	ASSERT_TRUE(FileDialogs::ShowOpen(Pictures(), Record()));
	const i32 first = _dialog;
	WindowSystem::RequestDestroy(_window);
	WindowSystem::PumpEvents();
	PostChosen(first, {"/cache/a.png"});
	Frame();
	_window = WindowSystem::Create({});
	ASSERT_TRUE(FileDialogs::ShowOpen(Pictures(), Record()));
	PostChosen(first, {"/cache/a.png"});
	Frame();
	EXPECT_FALSE(_answer.has_value());
}

TEST_F(AndroidFileDialogTest, CopiesChosenDocuments) {
	const fs::path first = _folder / "first.png";
	const fs::path second = _folder / "second.png";
	FileSystem::WriteTextFile(first.string(), "one");
	FileSystem::WriteTextFile(second.string(), "two");
	FileDialogDesc desc = Pictures();
	desc.multiple = true;
	ASSERT_TRUE(FileDialogs::ShowOpen(desc, Record()));
	ASSERT_TRUE(RunFramesUntil([this] { return !_watch->resumed; }));
	AnswerWith({first, second});
	ASSERT_TRUE(RunFramesUntil([this] { return _answer.has_value(); }));
	ASSERT_EQ(_answer->size(), 2u);
	EXPECT_NE((*_answer)[0], (*_answer)[1]);
	EXPECT_EQ(FileSystem::ReadTextFile((*_answer)[0]), "one");
	EXPECT_EQ(FileSystem::ReadTextFile((*_answer)[1]), "two");
	EXPECT_NE((*_answer)[0], first.string());
	_answer.reset();
	ClosePicker();
	Frame();
	EXPECT_FALSE(_answer.has_value());

	ASSERT_TRUE(FileDialogs::ShowOpen({}, Record()));
	ASSERT_TRUE(RunFramesUntil([this] { return !_watch->resumed; }));
	AnswerWith({_folder / "missing.png"});
	ASSERT_TRUE(RunFramesUntil([this] { return _answer.has_value(); }));
	EXPECT_EQ(_answer, Paths{});
	ClosePicker();
}

TEST_F(AndroidFileDialogTest, ClosedPickerAnswersNoPaths) {
	ASSERT_TRUE(FileDialogs::ShowOpen({}, Record()));
	ASSERT_TRUE(RunFramesUntil([this] { return !_watch->resumed; }));
	EXPECT_FALSE(_answer.has_value());
	ClosePicker();
	EXPECT_TRUE(RunFramesUntil([this] { return _answer.has_value(); }));
	EXPECT_EQ(_answer, Paths{});
}

TEST_F(AndroidFileDialogTest, SavedFileReachesItsDocument) {
	const fs::path document = _folder / "document.png";
	FileSystem::WriteTextFile(document.string(), "an older and longer text");
	str path;
	ASSERT_TRUE(FileDialogs::ShowSave(Pictures(), [&path](std::span<const str> paths) {
		path = paths.empty() ? str("cancelled") : paths[0];
		FileSystem::WriteTextFile(path, "saved");
	}));
	ASSERT_TRUE(RunFramesUntil([this] { return !_watch->resumed; }));
	AnswerWith({document});
	EXPECT_TRUE(RunFramesUntil([&] { return FileSystem::ReadTextFile(document.string()) == "saved"; })) << FileSystem::ReadTextFile(document.string());
	EXPECT_NE(path, document.string());
	EXPECT_TRUE(RunFramesUntil([&path] { return !FileSystem::Exists(path); }));
	ClosePicker();
}

#include "TestsPCH.h"

#include "CSharpConformance.h"
#include "CSharpRuntimeFixture.h"
#include "CookHarness.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Serialization/JSON.h"
#include "Shalltear/Core/StringHash.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>

using namespace Shalltear;

namespace {

	std::vector<std::filesystem::path> FindSchemaFolders() {
		std::vector<std::filesystem::path> folders;
		const std::filesystem::path core = CookHarness::FindRepoDir("Source/CSharp/Bindings");
		if (core.empty()) {
			return folders;
		}
		for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(core.parent_path().parent_path())) {
			if (entry.path() != core.parent_path() && std::filesystem::is_directory(entry.path() / "Bindings")) {
				folders.push_back(entry.path() / "Bindings");
			}
		}
		std::sort(folders.begin(), folders.end(),
				  [](const std::filesystem::path& a, const std::filesystem::path& b) { return a.parent_path().filename() < b.parent_path().filename(); });
		folders.insert(folders.begin(), core);
		return folders;
	}

} // anonymous namespace

TEST(CSharpBindingsTest, GeneratedFilesMatchTheirInputs) {
	const std::filesystem::path script = CookHarness::FindRepoDir("Scripts/generate_csharp_bindings.py");
	ASSERT_FALSE(script.empty());
	const std::vector<std::filesystem::path> sets = FindSchemaFolders();
	ASSERT_GE(sets.size(), 2u);

	const auto byName = [](const std::filesystem::path& a, const std::filesystem::path& b) { return a.filename() < b.filename(); };
	std::vector<std::filesystem::path> files;
	for (const std::filesystem::path& set : sets) {
		const size_t first = files.size();
		for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(set)) {
			if (entry.path().extension() == ".json") {
				files.push_back(entry.path());
			}
		}
		std::sort(files.begin() + static_cast<std::ptrdiff_t>(first), files.end(), byName);
	}
	ASSERT_GE(files.size(), 2u);

	str inputs;
	for (const std::filesystem::path& file : files) {
		inputs += file.filename().generic_string();
		inputs += '\0';
		inputs += FileSystem::ReadTextFile(Path(file.generic_string()));
		inputs += '\0';
	}
	inputs += FileSystem::ReadTextFile(Path(script.generic_string()));
	EXPECT_EQ(StringHash(std::string_view(inputs)).GetValue(), SLT_BINDINGS_INPUT_DIGEST);
}

#ifdef SHALLTEAR_SHARED

using namespace Shalltear::CSharpTests;

namespace {

	class CSharpWrapperFixture : public CSharpRuntimeFixture {
	protected:
		std::optional<CSharpConformance::AudioStore> _store;

		void SetUp() override {
			_store.emplace();
			CSharpRuntimeFixture::SetUp();
		}

		void TearDown() override {
			CSharpRuntimeFixture::TearDown();
			_store.reset();
		}

		bool LoadPackages() override { return CSharpConformance::StandUpPackages(nullptr) && CSharpConformance::StandUpAudio(nullptr); }
	};

} // anonymous namespace

TEST_F(CSharpWrapperFixture, BasesMatchReflectedParents) {
	std::map<str, str> engineNames{{"Asset", "Asset"}, {"Component", "Component"}, {"EngineObject", "Object"}, {"Material", "MaterialAsset"}, {"Mesh", "MeshAsset"}, {"SceneObject", "SceneObject"}, {"Sprite", "SpriteAsset"}, {"Texture", "TextureAsset"}};
	std::map<str, str> bases;
	for (const std::filesystem::path& folder : FindSchemaFolders()) {
		for (const std::filesystem::directory_entry& schema : std::filesystem::directory_iterator(folder)) {
			const str text = FileSystem::ReadTextFile(Path(schema.path().generic_string()));
			LinearAllocator arena(text.size() + 64, MemTag::Core);
			const JSONValue root = JSONParse(text, arena);
			const JSONValue& types = root["types"];
			for (size_t index = 0; index < types.Size(); ++index) {
				if (types[index].HasKey("engine")) {
					const str name(types[index]["name"].AsString());
					engineNames[name] = str(types[index]["engine"].AsString());
					bases[name] = str(types[index]["base"].AsString());
				}
			}
		}
	}
	ASSERT_GT(bases.size(), 90u);

	std::map<u64, str> names;
	for (const auto& [name, engineName] : engineNames) {
		names[StringHash(engineName).GetValue()] = name;
	}
	for (const auto& [name, base] : bases) {
		const TypeInfo* type = TypeRegistry::FindType(StringHash(engineNames[name]));
		ASSERT_NE(type, nullptr) << name;
		const TypeInfo* parent = type->parent;
		while (parent && !names.contains(parent->name.GetValue())) {
			parent = parent->parent;
		}
		EXPECT_EQ(base, parent ? names[parent->name.GetValue()] : str("EngineObject")) << name;
	}
}

TEST_F(CSharpRuntimeFixture, EditorRuntimeChecksThreads) {
	ASSERT_TRUE(Attach()) << _error;
	ASSERT_TRUE(LoadConformance()) << _log.Delivered().Joined();

	str message;
	EXPECT_EQ(Run("FeatureProbe.ReportsThreadChecks", message), CASE_FAILED);
	EXPECT_EQ(message, "thread checks on");
}

TEST_F(CSharpRuntimeFixture, EditorDecodesPNG) {
	ASSERT_TRUE(Attach()) << _error;
	ASSERT_TRUE(LoadConformance()) << _log.Delivered().Joined();

	str message;
	EXPECT_EQ(Run("ImageProbe.DecodesEncodedPNG", message), CASE_FAILED);
	EXPECT_EQ(message, "3x2 same");
}

TEST_F(CSharpRuntimeFixture, LogReachesEngineLog) {
	ASSERT_TRUE(Attach()) << _error;
	ASSERT_TRUE(LoadConformance()) << _log.Delivered().Joined();
	const auto rows = std::make_shared<CSharpConformance::RowSink>();
	LogManager::AddSink(rows);

	str message;
	EXPECT_EQ(Run("LogProbe.WritesEachLevel", message), SLT_OK) << message;
	_log.Delivered();
	LogManager::RemoveSink(rows);

#ifdef NDEBUG
	const u32 debugRows = 0;
#else
	const u32 debugRows = 1;
#endif
	EXPECT_EQ(rows->Count(LogLevel::Trace, "Conformance", "trace from C#"), debugRows);
	EXPECT_EQ(rows->Count(LogLevel::Debug, "Conformance", "debug from C#"), debugRows);
	EXPECT_EQ(rows->Count(LogLevel::Info, "Conformance", "info from C#"), 1u);
	EXPECT_EQ(rows->Count(LogLevel::Warn, "Conformance", "warn from C#"), 1u);
	EXPECT_EQ(rows->Count(LogLevel::Error, "Conformance", "error from C#"), 1u);
	EXPECT_EQ(rows->CountFrom("Conformance"), 3u + 2u * debugRows);
}

TEST_F(CSharpRuntimeFixture, LogFollowsGlobalLevel) {
	ASSERT_TRUE(Attach()) << _error;
	ASSERT_TRUE(LoadConformance()) << _log.Delivered().Joined();
	const auto rows = std::make_shared<CSharpConformance::RowSink>();
	LogManager::AddSink(rows);
	LogManager::SetGlobalLevel(LogLevel::Warn);

	str message;
	EXPECT_EQ(Run("LogProbe.WritesEachLevel", message), SLT_OK) << message;
	LogManager::SetGlobalLevel(LogLevel::Trace);
	_log.Delivered();
	LogManager::RemoveSink(rows);

	EXPECT_EQ(rows->Count(LogLevel::Warn, "Conformance", "warn from C#"), 1u);
	EXPECT_EQ(rows->Count(LogLevel::Error, "Conformance", "error from C#"), 1u);
	EXPECT_EQ(rows->CountFrom("Conformance"), 2u);
}

TEST_F(CSharpRuntimeFixture, LogTakesOddText) {
	ASSERT_TRUE(Attach()) << _error;
	ASSERT_TRUE(LoadConformance()) << _log.Delivered().Joined();
	const auto rows = std::make_shared<CSharpConformance::RowSink>();
	LogManager::AddSink(rows);

	str message;
	EXPECT_EQ(Run("LogProbe.WritesOddText", message), SLT_OK) << message;
	_log.Delivered();
	LogManager::RemoveSink(rows);

	EXPECT_EQ(rows->Count(LogLevel::Info, "", ""), 2u);
	EXPECT_EQ(rows->Count(LogLevel::Info, "Conformance", str(5000, 'x') + " caf\xC3\xA9 end"), 1u);
	EXPECT_EQ(_log.Delivered().CountAtLeast(LogLevel::Warn), 0u) << _log.Delivered().Joined();
}

TEST_F(CSharpRuntimeFixture, LogWritesFromStartedThread) {
	ASSERT_TRUE(Attach()) << _error;
	ASSERT_TRUE(LoadConformance()) << _log.Delivered().Joined();
	const auto rows = std::make_shared<CSharpConformance::RowSink>();
	LogManager::AddSink(rows);

	str message;
	EXPECT_EQ(Run("LogProbe.WritesFromStartedThread", message), SLT_OK) << message;
	_log.Delivered();
	LogManager::RemoveSink(rows);

	EXPECT_EQ(rows->Count(LogLevel::Info, "Conformance", "info from a started thread"), 1u);
}

#endif

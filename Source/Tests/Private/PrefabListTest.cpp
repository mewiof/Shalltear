#include "TestsPCH.h"

#include "DeviceLossHarness.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Math.h"
#include "Shalltear/Core/Math/AnimationCurve.h"
#include "Shalltear/Core/Scene.h"

#include "Shalltear/Editor/EditTarget.h"
#include "Shalltear/Editor/EditorSceneOps.h"
#include "Shalltear/Editor/EditorSelection.h"
#include "Shalltear/Editor/UndoSystem.h"

#include <atomic>
#include <chrono>
#include <filesystem>

using namespace Shalltear;

namespace PlTestEnum {
	enum class Mood : u8 {
		Calm = 0,
		Angry,
		Tired
	};
} // namespace PlTestEnum

SLT_REFLECT_ENUM(::PlTestEnum::Mood)
SLT_ENUM_VALUE(Calm)
SLT_ENUM_VALUE(Angry)
SLT_ENUM_VALUE(Tired)
SLT_END_ENUM()

namespace {

	using PlTestEnum::Mood;

	struct PlWave {
		str name;
		f32 delay = 1.0f;
		Mood mood = Mood::Calm;
		Handle<SceneObject> spawn;
		Vector<i32> counts{GetMemoryResource(MemTag::Scene)};

		SLT_REFLECT_VALUE(PlWave)
		SLT_REFLECT_FIELD(name)
		SLT_REFLECT_FIELD(delay)
		SLT_REFLECT_FIELD(mood)
		SLT_REFLECT_FIELD(spawn)
		SLT_REFLECT_ARRAY(counts)
		SLT_END_REFLECT()
	};

	class PlListComponent : public Component {
	public:
		Vector<i32> numbers{GetMemoryResource(MemTag::Scene)};
		Vector<str> names{GetMemoryResource(MemTag::Scene)};
		Vector<Mood> moods{GetMemoryResource(MemTag::Scene)};
		Vector<Vec3> points{GetMemoryResource(MemTag::Scene)};
		Vector<Handle<SceneObject>> aims{GetMemoryResource(MemTag::Scene)};
		Vector<Handle<TextAsset>> texts{GetMemoryResource(MemTag::Scene)};
		Vector<PlWave> waves{GetMemoryResource(MemTag::Scene)};
		Vector<f32> weights{GetMemoryResource(MemTag::Scene)};
		AnimationCurve curve{GetMemoryResource(MemTag::Scene)};
		f32 power = 1.0f;

		SLT_REFLECT_COMPONENT(PlListComponent, Component)
		SLT_REFLECT_ARRAY(numbers)
		SLT_REFLECT_ARRAY(names)
		SLT_REFLECT_ARRAY(moods)
		SLT_REFLECT_ARRAY(points)
		SLT_REFLECT_ARRAY(aims)
		SLT_REFLECT_ARRAY(texts)
		SLT_REFLECT_ARRAY(waves)
		SLT_REFLECT_ARRAY(weights)
		SLT_REFLECT_SUBOBJECT(curve)
		SLT_REFLECT_FIELD(power)
		SLT_END_REFLECT()

		PlListComponent() = default;
	};

	SLT_REGISTER_TYPE(PlListComponent)

	using Lists = Handle<PlListComponent>;

	Lists ListsOf(Handle<SceneObject> unit) {
		return unit.IsValid() ? unit->GetComponent<PlListComponent>() : Lists();
	}

	u64 ChildId(Handle<SceneObject> unit, std::string_view name) {
		return unit->FindChildByName(name).GetInstanceId();
	}

	StringHash At(u64 index) {
		return StringHash(index);
	}

	const PrefabInstanceDiff::Property* Find(const PrefabInstanceDiff& diff, std::initializer_list<StringHash> path) {
		for (const PrefabInstanceDiff::Property& property : diff.properties) {
			if (std::equal(path.begin(), path.end(), property.fieldPath.begin(), property.fieldPath.end())) {
				return &property;
			}
		}
		return nullptr;
	}

	str Hex(StringHash hash) {
		return std::format("{:016x}", hash.GetValue());
	}

	constexpr u64 LIST_ROW = 2;

	str Op(const Guid& file, std::initializer_list<StringHash> path, const str& value) {
		str segments;
		for (StringHash segment : path) {
			segments += (segments.empty() ? "\"" : ", \"") + Hex(segment) + "\"";
		}
		return std::format(R"({{"target": {{"file": "{}", "id": {}}}, "path": [{}], {}}})", file.ToString(), LIST_ROW, segments, value);
	}

	str Value(const char* type, const str& value) {
		return std::format(R"("t": "{}", "v": {})", Hex(StringHash(type)), value);
	}

	class PrefabListFixture : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		size_t _sceneBytesBaseline = 0;
		Handle<Scene> _scene;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_prefablist_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root);
			FileSystem::Mount("project", Path(_root.generic_string()));
			AssetDatabase::Initialize();

			SceneSystem::Initialize();
			SceneSystem::Terminate();
			_sceneBytesBaseline = MemoryManager::GetBytesForTag(MemTag::Scene);
			SceneSystem::Initialize();
			_scene = SceneSystem::CreateScene("PrefabListTest");
		}

		void TearDown() override {
			SceneSystem::Terminate();
			AssetDatabase::CollectGarbage();
			EXPECT_EQ(MemoryManager::GetBytesForTag(MemTag::Scene), _sceneBytesBaseline);
			AssetDatabase::Terminate();
			FileSystem::Unmount("project");
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		Guid MakeText(const str& name) {
			const Path path("project://" + name + ".txt");
			FileSystem::WriteTextFile(FileSystem::Resolve(path), name);
			Asset* asset = AssetDatabase::LoadAsset(path);
			EXPECT_NE(asset, nullptr);
			const Guid guid = asset ? asset->assetId : Guid{};
			if (asset) {
				AssetDatabase::UnloadAsset(asset);
			}
			return guid;
		}

		static Handle<TextAsset> Text(const Guid& guid) {
			return Handle<TextAsset>(static_cast<TextAsset*>(AssetDatabase::LoadAssetByGuid(guid)));
		}

		Guid MakePrefab(const str& path = "project://unit.prefab") {
			_first = MakeText("first");
			_second = MakeText("second");
			_third = MakeText("third");

			Handle<SceneObject> unit = SceneSystem::CreateObject("Unit", _scene);
			Handle<SceneObject> body = SceneSystem::CreateObject("Body", _scene, unit);
			SceneSystem::CreateObject("Turret", _scene, unit);
			Lists lists = unit->AddComponent<PlListComponent>();
			lists->numbers = {1, 2, 3};
			lists->names = {"a", "b"};
			lists->moods = {Mood::Calm, Mood::Angry};
			lists->points = {Vec3(1.0f, 0.0f, 0.0f)};
			lists->aims = {body, {}};
			lists->texts = {Text(_first), Text(_second)};
			lists->waves.resize(2);
			lists->waves[0].name = "one";
			lists->waves[0].spawn = body;
			lists->waves[0].counts = {4, 5};
			lists->waves[1].name = "two";
			lists->waves[1].delay = 2.0f;
			lists->waves[1].mood = Mood::Angry;
			lists->curve.keys = {Keyframe{0.0f, 0.0f}, Keyframe{1.0f, 1.0f}};

			const Guid guid = SceneSystem::SavePrefab(unit, Path(path));
			EXPECT_TRUE(guid.IsValid());
			SceneSystem::Destroy(unit);
			SceneSystem::EndFrame();
			return guid;
		}

		void Change(Handle<SceneObject> unit) {
			Lists lists = ListsOf(unit);
			ASSERT_TRUE(lists.IsValid());
			lists->numbers[1] = 20;
			lists->names.push_back("c");
			lists->moods[0] = Mood::Tired;
			lists->points[0].y = 5.0f;
			lists->points.push_back(Vec3(7.0f, 8.0f, 9.0f));
			lists->aims[1] = unit->FindChildByName("Turret");
			lists->texts[0] = Text(_third);
			lists->waves[0].counts.push_back(6);
			lists->waves[1].delay = 9.0f;
			lists->waves.emplace_back();
			lists->waves[2].name = "three";
			lists->waves[2].spawn = unit->FindChildByName("Turret");
			lists->curve.keys[1].value = 4.0f;
			lists->curve.keys.push_back(Keyframe{2.0f, 3.0f});
			lists->power = 11.0f;
		}

		void ExpectChanged(Handle<SceneObject> unit) {
			Lists lists = ListsOf(unit);
			ASSERT_TRUE(lists.IsValid());
			EXPECT_FLOAT_EQ(lists->power, 11.0f);
			EXPECT_EQ(lists->numbers, (Vector<i32>{1, 20, 3}));
			EXPECT_EQ(lists->names, (Vector<str>{"a", "b", "c"}));
			EXPECT_EQ(lists->moods, (Vector<Mood>{Mood::Tired, Mood::Angry}));
			ASSERT_EQ(lists->points.size(), 2u);
			EXPECT_TRUE(lists->points[0] == Vec3(1.0f, 5.0f, 0.0f));
			EXPECT_TRUE(lists->points[1] == Vec3(7.0f, 8.0f, 9.0f));
			ASSERT_EQ(lists->aims.size(), 2u);
			EXPECT_EQ(lists->aims[0].GetInstanceId(), ChildId(unit, "Body"));
			EXPECT_EQ(lists->aims[1].GetInstanceId(), ChildId(unit, "Turret"));
			ASSERT_EQ(lists->texts.size(), 2u);
			ASSERT_TRUE(lists->texts[0].IsValid() && lists->texts[1].IsValid());
			EXPECT_EQ(lists->texts[0]->assetId, _third);
			EXPECT_EQ(lists->texts[1]->assetId, _second);
			ASSERT_EQ(lists->waves.size(), 3u);
			EXPECT_EQ(lists->waves[0].name, "one");
			EXPECT_EQ(lists->waves[0].spawn.GetInstanceId(), ChildId(unit, "Body"));
			EXPECT_EQ(lists->waves[0].counts, (Vector<i32>{4, 5, 6}));
			EXPECT_EQ(lists->waves[1].name, "two");
			EXPECT_FLOAT_EQ(lists->waves[1].delay, 9.0f);
			EXPECT_EQ(lists->waves[1].mood, Mood::Angry);
			EXPECT_EQ(lists->waves[2].name, "three");
			EXPECT_FLOAT_EQ(lists->waves[2].delay, 1.0f);
			EXPECT_EQ(lists->waves[2].spawn.GetInstanceId(), ChildId(unit, "Turret"));
			ASSERT_EQ(lists->curve.keys.size(), 3u);
			EXPECT_FLOAT_EQ(lists->curve.keys[1].value, 4.0f);
			EXPECT_FLOAT_EQ(lists->curve.keys[2].time, 2.0f);
			EXPECT_FLOAT_EQ(lists->curve.keys[2].value, 3.0f);
		}

		void ExpectOriginal(Handle<SceneObject> unit) {
			Lists lists = ListsOf(unit);
			ASSERT_TRUE(lists.IsValid());
			EXPECT_FLOAT_EQ(lists->power, 1.0f);
			EXPECT_EQ(lists->numbers, (Vector<i32>{1, 2, 3}));
			EXPECT_EQ(lists->names, (Vector<str>{"a", "b"}));
			EXPECT_EQ(lists->moods, (Vector<Mood>{Mood::Calm, Mood::Angry}));
			ASSERT_EQ(lists->points.size(), 1u);
			EXPECT_TRUE(lists->points[0] == Vec3(1.0f, 0.0f, 0.0f));
			ASSERT_EQ(lists->aims.size(), 2u);
			EXPECT_EQ(lists->aims[0].GetInstanceId(), ChildId(unit, "Body"));
			EXPECT_FALSE(lists->aims[1].IsValid());
			ASSERT_EQ(lists->texts.size(), 2u);
			ASSERT_TRUE(lists->texts[0].IsValid() && lists->texts[1].IsValid());
			EXPECT_EQ(lists->texts[0]->assetId, _first);
			ASSERT_EQ(lists->waves.size(), 2u);
			EXPECT_EQ(lists->waves[0].counts, (Vector<i32>{4, 5}));
			EXPECT_FLOAT_EQ(lists->waves[1].delay, 2.0f);
			ASSERT_EQ(lists->curve.keys.size(), 2u);
			EXPECT_FLOAT_EQ(lists->curve.keys[1].value, 1.0f);
		}

		Guid WritePrefab(const str& name, const Guid& base, const str& ops, const str& rows = "") {
			const Path path("project://" + name + ".prefab");
			FileSystem::WriteTextFile(FileSystem::Resolve(path), std::format(R"({{
	"_type": "Prefab", "formatVersion": 1, "engineHash": "0000000000000000", "name": "{}", "nextLocalId": 50,
	"prefab": {{"base": "{}", "overrides": {{"properties": [{}]}}}},
	"objects": [{}]
}})",
																			 name, base.ToString(), ops, rows));
			Asset* asset = AssetDatabase::LoadAsset(path);
			EXPECT_NE(asset, nullptr);
			const Guid guid = asset ? asset->assetId : Guid{};
			if (asset) {
				AssetDatabase::UnloadAsset(asset);
			}
			return guid;
		}

		size_t StoredOps(const Guid& prefab) {
			Asset* asset = AssetDatabase::LoadAssetByGuid(prefab);
			EXPECT_NE(asset, nullptr);
			const size_t count = asset ? static_cast<PrefabAsset*>(asset)->GetOverrides().properties.size() : 0;
			if (asset) {
				AssetDatabase::UnloadAsset(asset);
			}
			return count;
		}

		Handle<SceneObject> Reload(bool binary = false) {
			const Path path("project://lists.scene");
			EXPECT_TRUE(SceneSystem::SaveScene(_scene, path, binary));
			SceneSystem::UnloadScene(_scene);
			SceneSystem::EndFrame();
			_scene = SceneSystem::LoadScene(path);
			EXPECT_TRUE(_scene.IsValid());
			return _scene.IsValid() ? _scene->FindObjectByName("Unit") : Handle<SceneObject>();
		}

		Guid _first;
		Guid _second;
		Guid _third;
	};

	using Step = EditorSceneOps::ValueStep;

	class PrefabListRevertFixture : public PrefabListFixture {
	protected:
		Handle<SceneObject> _unit;
		Lists _lists;

		void SetUp() override {
			PrefabListFixture::SetUp();
			EditorSceneOps::Initialize();
			EditorSelection::Initialize();
			UndoSystem::Initialize();
			_unit = SceneSystem::Instantiate(MakePrefab(), _scene);
			_lists = ListsOf(_unit);
			ASSERT_TRUE(_lists.IsValid());
		}

		void TearDown() override {
			UndoSystem::Terminate();
			EditorSelection::Terminate();
			EditorSceneOps::Terminate();
			PrefabListFixture::TearDown();
		}

		bool Revert(const char* field, std::initializer_list<Step> steps = {}) {
			return EditorSceneOps::RevertToPrefab(EditTarget(_lists), StringHash(field), {steps.begin(), steps.size()}, "Revert");
		}
	};

} // namespace

TEST_F(PrefabListFixture, ListsSurviveSceneReload) {
	for (bool binary : {false, true}) {
		Handle<SceneObject> unit = SceneSystem::Instantiate(MakePrefab(binary ? "project://b.prefab" : "project://t.prefab"), _scene);
		Change(unit);
		unit = Reload(binary);
		ASSERT_TRUE(unit.IsValid());
		ExpectChanged(unit);
		unit = Reload(binary);
		ASSERT_TRUE(unit.IsValid());
		ExpectChanged(unit);
		SceneSystem::Destroy(unit);
		SceneSystem::EndFrame();
	}
}

TEST_F(PrefabListFixture, ListsSurvivePlaySnapshot) {
	Handle<SceneObject> unit = SceneSystem::Instantiate(MakePrefab(), _scene);
	Change(unit);
	Buffer snapshot;
	ASSERT_TRUE(SceneSystem::SaveSceneToMemory(_scene, snapshot));
	SceneSystem::UnloadScene(_scene);
	SceneSystem::EndFrame();
	_scene = SceneSystem::LoadSceneFromMemory(snapshot);
	ASSERT_TRUE(_scene.IsValid());
	ExpectChanged(_scene->FindObjectByName("Unit"));
}

TEST_F(PrefabListFixture, CloneKeepsLists) {
	Handle<SceneObject> unit = SceneSystem::Instantiate(MakePrefab(), _scene);
	Change(unit);
	Handle<SceneObject> clone = SceneSystem::Instantiate(unit);
	ASSERT_TRUE(clone.IsValid());
	ExpectChanged(clone);
	ExpectChanged(unit);
	EXPECT_NE(ListsOf(clone)->aims[1].GetInstanceId(), ListsOf(unit)->aims[1].GetInstanceId());

	ASSERT_TRUE(SceneSystem::RevertInstanceOverrides(clone));
	SceneSystem::EndFrame();
	ExpectOriginal(clone);
	ExpectChanged(unit);
}

TEST_F(PrefabListFixture, PrefabChangeKeepsInstanceLists) {
	const Guid prefab = MakePrefab();
	Handle<SceneObject> unit = SceneSystem::Instantiate(prefab, _scene);
	Handle<SceneObject> other = SceneSystem::Instantiate(prefab, _scene);
	ListsOf(unit)->numbers[1] = 20;
	ListsOf(unit)->names.push_back("c");

	ListsOf(other)->numbers[0] = 100;
	ListsOf(other)->names[0] = "A";
	ListsOf(other)->power = 5.0f;
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(other));
	SceneSystem::EndFrame();

	EXPECT_FLOAT_EQ(ListsOf(unit)->power, 5.0f);
	EXPECT_EQ(ListsOf(unit)->numbers, (Vector<i32>{100, 20, 3}));
	EXPECT_EQ(ListsOf(unit)->names, (Vector<str>{"A", "b", "c"}));
	EXPECT_EQ(ListsOf(other)->numbers, (Vector<i32>{100, 2, 3}));
}

TEST_F(PrefabListFixture, ApplyWritesLists) {
	const Guid prefab = MakePrefab();
	Handle<SceneObject> unit = SceneSystem::Instantiate(prefab, _scene);
	Handle<SceneObject> sibling = SceneSystem::Instantiate(prefab, _scene);
	Change(unit);
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(unit));
	SceneSystem::EndFrame();
	ExpectChanged(unit);
	ExpectChanged(sibling);
	PrefabInstanceDiff diff;
	ASSERT_TRUE(SceneSystem::DiffPrefabInstance(unit, diff));
	EXPECT_TRUE(diff.IsEmpty());
	ExpectChanged(SceneSystem::Instantiate(prefab, _scene));
}

TEST_F(PrefabListFixture, DetachedApplyWritesLists) {
	const Guid prefab = MakePrefab();
	Handle<SceneObject> detached = SceneSystem::InstantiateDetached(prefab);
	Change(detached);
	ASSERT_TRUE(SceneSystem::ApplyDetachedToPrefab(detached, prefab));
	SceneSystem::DestroyDetached(detached);
	ExpectChanged(SceneSystem::Instantiate(prefab, _scene));
}

TEST_F(PrefabListFixture, VariantKeepsLists) {
	const Guid prefab = MakePrefab();
	Handle<SceneObject> unit = SceneSystem::Instantiate(prefab, _scene);
	Change(unit);
	const Guid variant = SceneSystem::SavePrefabVariant(unit, Path("project://variant.prefab"));
	ASSERT_TRUE(variant.IsValid());
	ExpectChanged(unit);
	ExpectChanged(SceneSystem::Instantiate(variant, _scene));
	ExpectOriginal(SceneSystem::Instantiate(prefab, _scene));
}

TEST_F(PrefabListFixture, FreshInstanceHasNoOverrides) {
	const Guid prefab = MakePrefab();
	Handle<SceneObject> unit = SceneSystem::Instantiate(prefab, _scene);
	ExpectOriginal(unit);
	PrefabInstanceDiff diff;
	ASSERT_TRUE(SceneSystem::DiffPrefabInstance(unit, diff));
	EXPECT_TRUE(diff.IsEmpty());
	unit = Reload();
	ExpectOriginal(unit);
	ASSERT_TRUE(SceneSystem::DiffPrefabInstance(unit, diff));
	EXPECT_TRUE(diff.IsEmpty());
}

TEST_F(PrefabListFixture, LengthsSurviveReload) {
	for (bool binary : {false, true}) {
		Handle<SceneObject> unit = SceneSystem::Instantiate(MakePrefab(binary ? "project://b.prefab" : "project://t.prefab"), _scene);
		ListsOf(unit)->numbers.resize(1);
		ListsOf(unit)->names.clear();
		ListsOf(unit)->weights = {0.5f, 0.0f};
		ListsOf(unit)->waves.erase(ListsOf(unit)->waves.begin());
		ListsOf(unit)->curve.keys.clear();
		unit = Reload(binary);
		ASSERT_TRUE(unit.IsValid());
		EXPECT_EQ(ListsOf(unit)->numbers, (Vector<i32>{1}));
		EXPECT_TRUE(ListsOf(unit)->names.empty());
		EXPECT_EQ(ListsOf(unit)->weights, (Vector<f32>{0.5f, 0.0f}));
		ASSERT_EQ(ListsOf(unit)->waves.size(), 1u);
		EXPECT_EQ(ListsOf(unit)->waves[0].name, "two");
		EXPECT_FALSE(ListsOf(unit)->waves[0].spawn.IsValid());
		EXPECT_TRUE(ListsOf(unit)->waves[0].counts.empty());
		EXPECT_TRUE(ListsOf(unit)->curve.keys.empty());
		EXPECT_EQ(ListsOf(unit)->moods.size(), 2u);
		SceneSystem::Destroy(unit);
		SceneSystem::EndFrame();
	}
}

TEST_F(PrefabListFixture, VariantChainCombinesLists) {
	const Guid base = MakePrefab();
	Handle<SceneObject> variantUnit = SceneSystem::Instantiate(base, _scene);
	ListsOf(variantUnit)->numbers[0] = 10;
	ListsOf(variantUnit)->waves[1].delay = 8.0f;
	const Guid variant = SceneSystem::SavePrefabVariant(variantUnit, Path("project://variant.prefab"));
	ASSERT_TRUE(variant.IsValid());

	Handle<SceneObject> unit = SceneSystem::Instantiate(variant, _scene);
	ListsOf(unit)->numbers[2] = 30;
	ListsOf(unit)->numbers.push_back(40);
	ListsOf(unit)->waves[1].name = "mine";

	Handle<SceneObject> baseUnit = SceneSystem::Instantiate(base, _scene);
	ListsOf(baseUnit)->numbers[1] = 200;
	ListsOf(baseUnit)->waves[1].mood = Mood::Tired;
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(baseUnit));
	SceneSystem::EndFrame();

	EXPECT_EQ(ListsOf(unit)->numbers, (Vector<i32>{10, 200, 30, 40}));
	EXPECT_EQ(ListsOf(unit)->waves[1].name, "mine");
	EXPECT_FLOAT_EQ(ListsOf(unit)->waves[1].delay, 8.0f);
	EXPECT_EQ(ListsOf(unit)->waves[1].mood, Mood::Tired);
	EXPECT_EQ(ListsOf(variantUnit)->numbers, (Vector<i32>{10, 200, 3}));
	EXPECT_EQ(ListsOf(SceneSystem::Instantiate(variant, _scene))->numbers, (Vector<i32>{10, 200, 3}));
}

TEST_F(PrefabListFixture, ShorterPrefabListDropsElementOverride) {
	const Guid prefab = MakePrefab();
	Handle<SceneObject> unit = SceneSystem::Instantiate(prefab, _scene);
	Handle<SceneObject> other = SceneSystem::Instantiate(prefab, _scene);
	ListsOf(unit)->numbers[0] = 10;
	ListsOf(unit)->numbers[2] = 30;
	ListsOf(other)->numbers.resize(1);
	DeviceLossTest::ScopedLog log;
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(other));
	SceneSystem::EndFrame();
	EXPECT_EQ(ListsOf(unit)->numbers, (Vector<i32>{10}));
	EXPECT_EQ(log.Delivered().Count("property op"), 0u);

	ListsOf(other)->numbers = {1, 5, 6};
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(other));
	SceneSystem::EndFrame();
	EXPECT_EQ(ListsOf(unit)->numbers, (Vector<i32>{10, 5, 6}));
}

TEST_F(PrefabListFixture, ApplyDropsCutElements) {
	const Guid prefab = MakePrefab();
	Handle<SceneObject> unit = SceneSystem::Instantiate(prefab, _scene);
	Lists lists = ListsOf(unit);
	lists->numbers = {1, 2, 3, 40, 50};
	lists->waves.resize(3);
	lists->waves[2].counts = {7, 8};
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(unit));
	const size_t grown = StoredOps(prefab);
	EXPECT_EQ(grown, 3u + 1u + 4u + 3u);

	lists->waves[2].counts.resize(1);
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(unit));
	EXPECT_EQ(StoredOps(prefab), grown - 1);
	lists->numbers.resize(2);
	lists->waves.resize(2);
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(unit));
	EXPECT_EQ(StoredOps(prefab), 2u);

	lists->numbers.resize(4);
	lists->waves.resize(3);
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(unit));
	Lists fresh = ListsOf(SceneSystem::Instantiate(prefab, _scene));
	EXPECT_EQ(fresh->numbers, (Vector<i32>{1, 2, 0, 0}));
	ASSERT_EQ(fresh->waves.size(), 3u);
	EXPECT_TRUE(fresh->waves[2].counts.empty());
}

TEST_F(PrefabListFixture, LengthAppliesBeforeElements) {
	const Guid base = MakePrefab();
	const StringHash waves("waves");
	const StringHash counts("counts");
	const Guid variant = WritePrefab("Variant", base,
									 Op(base, {waves, At(2), counts, At(1)}, Value("i32", "9")) + ", " +
										 Op(base, {waves, At(2), counts}, Value("u32", "2")) + ", " +
										 Op(base, {StringHash("numbers"), At(3)}, Value("i32", "40")) + ", " +
										 Op(base, {StringHash("numbers")}, Value("u32", "4")) + ", " +
										 Op(base, {waves}, Value("u32", "3")));
	Lists lists = ListsOf(SceneSystem::Instantiate(variant, _scene));
	ASSERT_TRUE(lists.IsValid());
	EXPECT_EQ(lists->numbers, (Vector<i32>{1, 2, 3, 40}));
	ASSERT_EQ(lists->waves.size(), 3u);
	EXPECT_EQ(lists->waves[2].counts, (Vector<i32>{0, 9}));
}

TEST_F(PrefabListFixture, BrokenListOpsSkipped) {
	const Guid base = MakePrefab();
	const StringHash numbers("numbers");
	const str handle = std::format(R"("handle": {{"guid": "{}", "pointee": "{}"}})", _third.ToString(), Hex(StringHash("TextAsset")));
	const Guid variant = WritePrefab("Variant", base,
									 Op(base, {StringHash("names")}, Value("u32", "4000000000")) + ", " +
										 Op(base, {StringHash("moods")}, Value("f32", "1")) + ", " +
										 Op(base, {StringHash("points")}, handle) + ", " +
										 Op(base, {numbers, At(0)}, handle) + ", " +
										 Op(base, {numbers, At(1)}, Value("f32", "7")) + ", " +
										 Op(base, {numbers, At(99)}, Value("i32", "7")) + ", " +
										 Op(base, {numbers, At(1), At(0)}, Value("i32", "7")) + ", " +
										 Op(base, {StringHash("power"), At(0)}, Value("i32", "7")) + ", " +
										 Op(base, {StringHash("waves"), At(0), StringHash("gone")}, Value("i32", "7")) + ", " +
										 Op(base, {numbers, At(2)}, Value("i32", "30")));
	DeviceLossTest::ScopedLog log;
	Handle<SceneObject> unit = SceneSystem::Instantiate(variant, _scene);
	EXPECT_EQ(log.Delivered().Count("value doesn't fit its field"), 4u);
	EXPECT_EQ(log.Delivered().Count("field path unresolved"), 3u);
	ASSERT_TRUE(ListsOf(unit).IsValid());
	EXPECT_EQ(ListsOf(unit)->numbers, (Vector<i32>{1, 2, 30}));
	ListsOf(unit)->numbers[2] = 3;
	ExpectOriginal(unit);
}

TEST_F(PrefabListFixture, LongListSurvivesReload) {
	Handle<SceneObject> unit = SceneSystem::Instantiate(MakePrefab(), _scene);
	constexpr u32 COUNT = 70000;
	ListsOf(unit)->weights.resize(COUNT);
	ListsOf(unit)->weights[COUNT - 1] = 3.0f;
	unit = Reload(true);
	ASSERT_TRUE(unit.IsValid());
	ASSERT_EQ(ListsOf(unit)->weights.size(), COUNT);
	EXPECT_FLOAT_EQ(ListsOf(unit)->weights[COUNT - 1], 3.0f);
}

TEST_F(PrefabListFixture, ElementNamesSceneRow) {
	const Guid prefab = MakePrefab();
	Handle<SceneObject> camera = SceneSystem::CreateObject("Camera", _scene);
	Handle<SceneObject> unit = SceneSystem::Instantiate(prefab, _scene);
	ListsOf(unit)->aims.push_back(camera);
	ListsOf(unit)->waves[1].spawn = camera;

	Handle<SceneObject> clone = SceneSystem::Instantiate(unit);
	EXPECT_EQ(ListsOf(clone)->aims[2].GetInstanceId(), camera.GetInstanceId());
	EXPECT_EQ(ListsOf(clone)->waves[1].spawn.GetInstanceId(), camera.GetInstanceId());
	SceneSystem::Destroy(clone);
	SceneSystem::EndFrame();

	unit = Reload();
	const u64 loaded = _scene->FindObjectByName("Camera").GetInstanceId();
	ASSERT_EQ(ListsOf(unit)->aims.size(), 3u);
	EXPECT_EQ(ListsOf(unit)->aims[2].GetInstanceId(), loaded);
	EXPECT_EQ(ListsOf(unit)->waves[1].spawn.GetInstanceId(), loaded);

	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(unit));
	Lists fresh = ListsOf(SceneSystem::Instantiate(prefab, _scene));
	ASSERT_EQ(fresh->aims.size(), 3u);
	EXPECT_FALSE(fresh->aims[2].IsValid());
	EXPECT_FALSE(fresh->waves[1].spawn.IsValid());
}

TEST_F(PrefabListFixture, NestedInstanceKeepsLists) {
	const Guid inner = MakePrefab();
	const str rows = std::format(R"({{"id": 1, "parent": 0, "type": "{}", "fields": {{"name": "Outer"}}, "components": []}},
		{{"id": 2, "kind": "instance", "parent": 1, "prefab": "{}", "overrides": {{}}}})",
								 Hex(SceneObject::GetReflectType()->name), inner.ToString());
	const Guid outer = WritePrefab("Outer", Guid{}, "", rows);
	Handle<SceneObject> instance = SceneSystem::Instantiate(outer, _scene);
	ASSERT_TRUE(instance.IsValid());
	Change(instance->FindChildByName("Unit"));

	const Path path("project://nested.scene");
	ASSERT_TRUE(SceneSystem::SaveScene(_scene, path));
	SceneSystem::UnloadScene(_scene);
	SceneSystem::EndFrame();
	_scene = SceneSystem::LoadScene(path);
	ASSERT_TRUE(_scene.IsValid());
	instance = _scene->FindObjectByName("Outer");
	ASSERT_TRUE(instance.IsValid());
	ExpectChanged(instance->FindChildByName("Unit"));
}

TEST_F(PrefabListFixture, DiffReportsListPlaces) {
	Handle<SceneObject> unit = SceneSystem::Instantiate(MakePrefab(), _scene);
	Lists lists = ListsOf(unit);
	const StringHash numbers("numbers");
	const StringHash names("names");
	const StringHash aims("aims");
	const StringHash waves("waves");
	lists->numbers[1] = 20;
	lists->names.push_back("c");
	lists->aims[0] = {};
	lists->waves.resize(1);

	PrefabInstanceDiff diff;
	ASSERT_TRUE(SceneSystem::DiffPrefabInstance(unit, diff));
	for (const PrefabInstanceDiff::Property& property : diff.properties) {
		EXPECT_EQ(property.target.GetInstanceId(), lists.GetInstanceId());
	}
	EXPECT_EQ(Find(diff, {numbers}), nullptr);
	EXPECT_EQ(Find(diff, {numbers, At(0)}), nullptr);
	const PrefabInstanceDiff::Property* number = Find(diff, {numbers, At(1)});
	ASSERT_NE(number, nullptr);
	ASSERT_TRUE(number->base.Is<i32>());
	EXPECT_EQ(number->base.As<i32>(), 2);

	const PrefabInstanceDiff::Property* length = Find(diff, {names});
	ASSERT_NE(length, nullptr);
	ASSERT_TRUE(length->base.Is<u32>());
	EXPECT_EQ(length->base.As<u32>(), 2u);
	const PrefabInstanceDiff::Property* added = Find(diff, {names, At(2)});
	ASSERT_NE(added, nullptr);
	EXPECT_TRUE(added->base.IsEmpty());

	const PrefabInstanceDiff::Property* aim = Find(diff, {aims, At(0)});
	ASSERT_NE(aim, nullptr);
	EXPECT_TRUE(aim->isHandle);
	EXPECT_EQ(aim->baseHandleId, ChildId(unit, "Body"));

	length = Find(diff, {waves});
	ASSERT_NE(length, nullptr);
	EXPECT_EQ(length->base.As<u32>(), 2u);
	const PrefabInstanceDiff::Property* gone = Find(diff, {waves, At(1), StringHash("name")});
	ASSERT_NE(gone, nullptr);
	EXPECT_EQ(gone->base.As<str>(), "two");
	EXPECT_EQ(diff.properties.size(), 1u + 2u + 1u + 1u + 5u);
}

TEST_F(PrefabListFixture, RevertRestoresLists) {
	Handle<SceneObject> unit = SceneSystem::Instantiate(MakePrefab(), _scene);
	Change(unit);
	ASSERT_TRUE(SceneSystem::RevertInstanceOverrides(unit));
	SceneSystem::EndFrame();
	ExpectOriginal(unit);

	Change(unit);
	PrefabInstanceDiff diff;
	ASSERT_TRUE(SceneSystem::DiffPrefabInstance(unit, diff));
	ASSERT_FALSE(diff.properties.empty());
	const PrefabTargetPath rows[] = {diff.properties[0].row};
	ASSERT_TRUE(SceneSystem::RevertInstanceOverrides(unit, rows));
	SceneSystem::EndFrame();
	ExpectOriginal(unit);
}

TEST_F(PrefabListRevertFixture, ElementRevertKeepsNeighbors) {
	_lists->numbers = {10, 20, 3};
	EXPECT_TRUE(Revert("numbers", {{1, {}}}));
	EXPECT_EQ(_lists->numbers, (Vector<i32>{10, 2, 3}));
	EXPECT_FALSE(Revert("numbers", {{1, {}}}));
	EXPECT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(_lists->numbers, (Vector<i32>{10, 20, 3}));
	EXPECT_TRUE(UndoSystem::Redo());
	EXPECT_EQ(_lists->numbers, (Vector<i32>{10, 2, 3}));
	EXPECT_TRUE(UndoSystem::Undo());
	EXPECT_FALSE(UndoSystem::CanUndo());
}

TEST_F(PrefabListRevertFixture, StructElementRevert) {
	_lists->waves[0].delay = 5.0f;
	_lists->waves[1].name = "changed";
	_lists->waves[1].mood = Mood::Tired;
	_lists->waves[1].spawn = _unit->FindChildByName("Turret");
	_lists->waves[1].counts = {1, 2};
	EXPECT_TRUE(Revert("waves", {{1, {}}, {-1, "mood"}}));
	EXPECT_EQ(_lists->waves[1].mood, Mood::Angry);
	EXPECT_EQ(_lists->waves[1].name, "changed");
	EXPECT_TRUE(Revert("waves", {{1, {}}}));
	EXPECT_EQ(_lists->waves[1].name, "two");
	EXPECT_FALSE(_lists->waves[1].spawn.IsValid());
	EXPECT_TRUE(_lists->waves[1].counts.empty());
	EXPECT_FLOAT_EQ(_lists->waves[0].delay, 5.0f);
	EXPECT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(_lists->waves[1].spawn.GetInstanceId(), ChildId(_unit, "Turret"));
	EXPECT_EQ(_lists->waves[1].counts, (Vector<i32>{1, 2}));
}

TEST_F(PrefabListRevertFixture, WholeListReverts) {
	_lists->waves.erase(_lists->waves.begin());
	_lists->waves[0].delay = 9.0f;
	_lists->aims.clear();
	EXPECT_TRUE(Revert("waves"));
	ASSERT_EQ(_lists->waves.size(), 2u);
	EXPECT_EQ(_lists->waves[0].name, "one");
	EXPECT_EQ(_lists->waves[0].spawn.GetInstanceId(), ChildId(_unit, "Body"));
	EXPECT_EQ(_lists->waves[0].counts, (Vector<i32>{4, 5}));
	EXPECT_EQ(_lists->waves[1].name, "two");
	EXPECT_FLOAT_EQ(_lists->waves[1].delay, 2.0f);
	EXPECT_TRUE(Revert("aims"));
	ExpectOriginal(_unit);
	EXPECT_TRUE(UndoSystem::Undo());
	EXPECT_TRUE(UndoSystem::Undo());
	EXPECT_TRUE(_lists->aims.empty());
	ASSERT_EQ(_lists->waves.size(), 1u);
	EXPECT_FLOAT_EQ(_lists->waves[0].delay, 9.0f);
}

TEST_F(PrefabListRevertFixture, AddedElementReverts) {
	_lists->numbers = {1, 2, 3, 40, 50};
	EXPECT_TRUE(Revert("numbers", {{3, {}}}));
	EXPECT_EQ(_lists->numbers, (Vector<i32>{1, 2, 3, 0, 50}));
	EXPECT_TRUE(Revert("numbers", {{4, {}}}));
	EXPECT_EQ(_lists->numbers, (Vector<i32>{1, 2, 3, 0}));
	EXPECT_TRUE(Revert("numbers", {{3, {}}}));
	EXPECT_EQ(_lists->numbers, (Vector<i32>{1, 2, 3}));
	EXPECT_TRUE(UndoSystem::Undo());
	EXPECT_TRUE(UndoSystem::Undo());
	EXPECT_TRUE(UndoSystem::Undo());
	EXPECT_EQ(_lists->numbers, (Vector<i32>{1, 2, 3, 40, 50}));
}

TEST_F(PrefabListRevertFixture, AddedElementFieldsHaveNoPrefabValue) {
	_lists->waves.resize(3);
	_lists->waves[2].name = "added";
	_lists->waves[2].spawn = _unit->FindChildByName("Body");
	_lists->waves[2].counts = {1};
	EXPECT_FALSE(Revert("waves", {{2, {}}, {-1, "name"}}));
	EXPECT_FALSE(Revert("waves", {{2, {}}, {-1, "spawn"}}));
	EXPECT_FALSE(Revert("waves", {{2, {}}, {-1, "counts"}}));
	EXPECT_FALSE(Revert("waves", {{2, {}}, {-1, "counts"}, {0, {}}}));
	EXPECT_FALSE(Revert("waves", {{7, {}}}));
	EXPECT_FALSE(Revert("gone"));
	EXPECT_FALSE(Revert("numbers"));
	EXPECT_FALSE(UndoSystem::CanUndo());
	EXPECT_EQ(_lists->waves[2].name, "added");
	EXPECT_TRUE(_lists->waves[2].spawn.IsValid());
	EXPECT_TRUE(Revert("waves", {{2, {}}}));
	EXPECT_EQ(_lists->waves.size(), 2u);
}

TEST_F(PrefabListRevertFixture, CurveReverts) {
	const Vector<Keyframe> original = _lists->curve.keys;
	_lists->curve.keys[0].time = 0.25f;
	_lists->curve.keys[1].value = 4.0f;
	EXPECT_TRUE(Revert("curve", {{-1, "keys"}, {1, {}}, {-1, "value"}}));
	EXPECT_FLOAT_EQ(_lists->curve.keys[1].value, 1.0f);
	EXPECT_FLOAT_EQ(_lists->curve.keys[0].time, 0.25f);
	_lists->curve.keys.push_back(Keyframe{2.0f, 3.0f});
	EXPECT_TRUE(Revert("curve"));
	EXPECT_EQ(_lists->curve.keys, original);
}

TEST_F(PrefabListRevertFixture, ComponentRevertCoversLists) {
	Change(_unit);
	EXPECT_EQ(EditorSceneOps::RevertComponentToPrefab(EditTarget(_lists)), 9u);
	ExpectOriginal(_unit);
	EXPECT_TRUE(UndoSystem::Undo());
	ExpectChanged(_unit);
	EXPECT_FALSE(UndoSystem::CanUndo());
	EXPECT_TRUE(UndoSystem::Redo());
	EXPECT_EQ(EditorSceneOps::RevertComponentToPrefab(EditTarget(_lists)), 0u);
}

TEST_F(PrefabListRevertFixture, VariantAssetListReverts) {
	Change(_unit);
	const Guid variant = SceneSystem::SavePrefabVariant(_unit, Path("project://variant.prefab"));
	ASSERT_TRUE(variant.IsValid());
	Lists shown = ListsOf(EditorSceneOps::GetPrefabPreviewRoot(variant));
	ASSERT_TRUE(shown.IsValid());
	const EditTarget target = EditTarget::PrefabRow(variant, shown->GetPrefabKey());
	EXPECT_TRUE(EditorSceneOps::RevertToPrefab(target, StringHash("numbers"), {}, "Revert"));
	EXPECT_TRUE(EditorSceneOps::RevertToPrefab(target, StringHash("waves"), std::initializer_list<Step>{{2, {}}}, "Revert"));
	EditorSceneOps::FlushPrefabPreview();
	EditorSceneOps::ReleasePrefabPreview();
	Lists fresh = ListsOf(SceneSystem::Instantiate(variant, _scene));
	EXPECT_EQ(fresh->numbers, (Vector<i32>{1, 2, 3}));
	EXPECT_EQ(fresh->waves.size(), 2u);
	EXPECT_EQ(fresh->names, (Vector<str>{"a", "b", "c"}));
}

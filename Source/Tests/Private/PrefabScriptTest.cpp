#include "TestsPCH.h"

#include "DeviceLossHarness.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Asset/TextAsset.h"
#include "Shalltear/Core/Math.h"
#include "Shalltear/Core/Module/TypeReplacement.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Scene/UnresolvedComponent.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace Shalltear;

namespace PsTestEnum {
	enum class Stance : u8 {
		Idle = 0,
		Guard,
		Charge
	};
} // namespace PsTestEnum

SLT_REFLECT_ENUM(::PsTestEnum::Stance)
SLT_ENUM_VALUE(Idle)
SLT_ENUM_VALUE(Guard)
SLT_ENUM_VALUE(Charge)
SLT_END_ENUM()

namespace {

	using PsTestEnum::Stance;

	char _scriptToken = 0;
	const StringHash ScriptName{"PsScript"};

	struct PsWheel {
		f32 radius = 1.0f;
		Vector<i32> spokes{GetMemoryResource(MemTag::Scene)};

		SLT_REFLECT_VALUE(PsWheel)
		SLT_REFLECT_FIELD(radius)
		SLT_REFLECT_ARRAY(spokes)
		SLT_END_REFLECT()
	};

	class PsScript final : public Behavior {
	public:
		using Self = PsScript;

		const TypeInfo* GetType() const override { return type; }

		static Object* Create(const TypeInfo* type, MemTag tag) {
			PsScript* script = New<PsScript>(tag);
			script->type = type;
			return script;
		}

		static const TypeInfo* Register() {
			ReflectBuilder builder(ScriptName, sizeof(PsScript), alignof(PsScript));
			builder.SetDisplayName("PsScript");
			builder.SetParent(Behavior::GetReflectType());
			builder.SetFlags(TypeFlagComponent);
			builder.SetCreateTypedFn(&Create);
			SLT_REFLECT_FIELD(speed)
			SLT_REFLECT_FIELD(label)
			SLT_REFLECT_FIELD(stance)
			SLT_REFLECT_SUBOBJECT(wheel)
			SLT_REFLECT_ARRAY(steps)
			SLT_REFLECT_FIELD(target)
			SLT_REFLECT_FIELD(partner)
			SLT_REFLECT_FIELD(text)
			return builder.FinalizeOwned(&_scriptToken);
		}

		const TypeInfo* type = nullptr;
		f32 speed = 0.5f;
		str label;
		Stance stance = Stance::Idle;
		PsWheel wheel;
		Vector<i32> steps{GetMemoryResource(MemTag::Scene)};
		Handle<SceneObject> target;
		Handle<Component> partner;
		Handle<TextAsset> text;
	};

	class PsWatcher : public Component {
	public:
		Handle<SceneObject> object;
		Handle<Component> script;

		SLT_REFLECT_COMPONENT(PsWatcher, Component)
		SLT_REFLECT_FIELD(object)
		SLT_REFLECT_FIELD(script)
		SLT_END_REFLECT()

		PsWatcher() = default;
	};

	SLT_REGISTER_TYPE(PsWatcher)

	bool SwapScripts(void* user) {
		TypeRegistry::UnregisterOwnedBy(&_scriptToken);
		return !*static_cast<const bool*>(user) || PsScript::Register() != nullptr;
	}

	void LoadScripts(bool loaded = true) {
		ASSERT_TRUE(TypeReplacement::Replace(&_scriptToken, &SwapScripts, &loaded));
	}

	Handle<SceneObject> At(Handle<SceneObject> root, std::string_view path) {
		while (root.IsValid() && !path.empty()) {
			const size_t slash = path.find('/');
			root = root->FindChildByName(path.substr(0, slash));
			path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
		}
		return root;
	}

	Handle<Component> RowOf(Handle<SceneObject> object) {
		for (u32 i = 0; object.IsValid() && i < object->GetComponentCount(); ++i) {
			Handle<Component> component = object->GetComponentAt(i);
			const TypeInfo* type = component->GetType();
			if (type->name == ScriptName || type == UnresolvedComponent::GetReflectType()) {
				return component;
			}
		}
		return {};
	}

	PsScript* ScriptOf(Handle<SceneObject> object) {
		Component* component = RowOf(object).Get();
		return component && component->GetType()->name == ScriptName ? static_cast<PsScript*>(component) : nullptr;
	}

	size_t Overrides(Handle<SceneObject> instance) {
		PrefabInstanceDiff diff;
		EXPECT_TRUE(SceneSystem::DiffPrefabInstance(instance, diff));
		return diff.properties.size() + diff.addedObjects.size() + diff.addedComponents.size() +
			   diff.removedObjects.size() + diff.removedComponents.size();
	}

	class PrefabScriptFixture : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		size_t _sceneBytes = 0;
		Handle<Scene> _scene;
		Guid _unit;
		Guid _box;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() / std::format("shalltear_scripts_{}_{}", stamp, counter.fetch_add(1));
			std::filesystem::create_directories(_root);
			FileSystem::Mount("project", Path(_root.generic_string()));
			AssetDatabase::Initialize();
			SceneSystem::Initialize();
			SceneSystem::Terminate();
			_sceneBytes = MemoryManager::GetBytesForTag(MemTag::Scene);
			SceneSystem::Initialize();
			TypeRegistry::InitializePrimitives();
			FileSystem::WriteTextFile(FileSystem::Resolve(Path("project://note.txt")), "note");
			LoadScripts();

			_scene = SceneSystem::CreateScene("Scripts");
			Handle<SceneObject> unit = Make("Unit", 1.0f);
			Handle<SceneObject> hand = Make("Hand", 2.0f, unit);
			ScriptOf(unit)->steps = {1, 2, 3};
			ScriptOf(unit)->target = hand;
			ScriptOf(unit)->partner = RowOf(hand);
			ScriptOf(hand)->target = unit;
			_unit = SceneSystem::SavePrefab(unit, Path("project://Unit.prefab"));
			ASSERT_TRUE(_unit.IsValid());
			Handle<SceneObject> box = SceneSystem::CreateObject("Box", _scene);
			_box = SceneSystem::SavePrefab(box, Path("project://Box.prefab"));
			ASSERT_TRUE(_box.IsValid());
			SceneSystem::Destroy(unit);
			SceneSystem::Destroy(box);
			SceneSystem::EndFrame();
		}

		void TearDown() override {
			SceneSystem::Terminate();
			TypeRegistry::UnregisterOwnedBy(&_scriptToken);
			AssetDatabase::CollectGarbage();
			EXPECT_EQ(MemoryManager::GetBytesForTag(MemTag::Scene), _sceneBytes);
			AssetDatabase::Terminate();
			FileSystem::Unmount("project");
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		Handle<SceneObject> Make(const str& name, f32 speed, Handle<SceneObject> parent = {}) {
			Handle<SceneObject> object = SceneSystem::CreateObject(name, _scene, parent);
			object->AddComponent(TypeRegistry::FindType(ScriptName));
			ScriptOf(object)->speed = speed;
			return object;
		}

		Handle<SceneObject> Place(const Guid& prefab, const char* name, Handle<SceneObject> parent = {}) {
			Handle<SceneObject> object = SceneSystem::Instantiate(prefab, _scene, parent);
			object->name = name;
			return object;
		}

		Guid NoteId() { return AssetDatabase::LookupGuid(Path("project://note.txt")); }

		void Change(Handle<SceneObject> object, Handle<SceneObject> target, Handle<SceneObject> partner) {
			PsScript* script = ScriptOf(object);
			ASSERT_NE(script, nullptr);
			script->speed = 42.0f;
			script->label = "changed";
			script->stance = Stance::Charge;
			script->wheel.radius = 3.0f;
			script->wheel.spokes = {7, 8};
			script->steps = {1, 20, 3, 4};
			script->target = target;
			script->partner = RowOf(partner);
			script->SetEnabled(false);
			script->text = Handle<TextAsset>(static_cast<TextAsset*>(AssetDatabase::LoadAsset(Path("project://note.txt"))));
		}

		void ExpectChanged(Handle<SceneObject> object, Handle<SceneObject> target, Handle<SceneObject> partner) {
			const PsScript* script = ScriptOf(object);
			ASSERT_NE(script, nullptr);
			EXPECT_FLOAT_EQ(script->speed, 42.0f);
			EXPECT_EQ(script->label, "changed");
			EXPECT_EQ(script->stance, Stance::Charge);
			EXPECT_FLOAT_EQ(script->wheel.radius, 3.0f);
			EXPECT_EQ(script->wheel.spokes, (Vector<i32>{7, 8}));
			EXPECT_EQ(script->steps, (Vector<i32>{1, 20, 3, 4}));
			EXPECT_EQ(script->target.GetInstanceId(), target.GetInstanceId());
			EXPECT_EQ(script->partner.GetInstanceId(), RowOf(partner).GetInstanceId());
			EXPECT_FALSE(script->IsEnabledSelf());
			const TextAsset* text = script->text.Get();
			ASSERT_NE(text, nullptr);
			EXPECT_EQ(text->assetId, NoteId());
		}

		void ExpectOriginal(Handle<SceneObject> object) {
			const PsScript* script = ScriptOf(object);
			ASSERT_NE(script, nullptr);
			EXPECT_FLOAT_EQ(script->speed, 1.0f);
			EXPECT_EQ(script->label, "");
			EXPECT_EQ(script->steps, (Vector<i32>{1, 2, 3}));
			EXPECT_EQ(script->target.GetInstanceId(), At(object, "Hand").GetInstanceId());
			EXPECT_EQ(script->partner.GetInstanceId(), RowOf(At(object, "Hand")).GetInstanceId());
			ASSERT_NE(ScriptOf(At(object, "Hand")), nullptr);
			EXPECT_EQ(ScriptOf(At(object, "Hand"))->target.GetInstanceId(), object.GetInstanceId());
			EXPECT_TRUE(script->IsEnabledSelf());
		}

		void Save(bool binary = false) {
			ASSERT_TRUE(SceneSystem::SaveScene(_scene, Path("project://scripts.scene"), binary));
		}

		void Close() {
			SceneSystem::UnloadScene(_scene);
			SceneSystem::EndFrame();
			AssetDatabase::CollectGarbage();
		}

		void Load() {
			_scene = SceneSystem::LoadScene(Path("project://scripts.scene"));
			ASSERT_TRUE(_scene.IsValid());
		}

		void Reload() {
			Save();
			Close();
			Load();
		}

		void OpenWithoutScripts(bool binary = false) {
			Save(binary);
			Close();
			LoadScripts(false);
			Load();
		}

		str Bytes(const char* file) {
			std::ifstream in(_root / file, std::ios::binary);
			return str(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
		}

		std::vector<str> OverridesInFile() {
			const str text = Bytes("scripts.scene");
			std::vector<str> overrides;
			u32 depth = 0;
			for (size_t at = text.find('[', text.find("\"properties\"")) + 1; depth > 0 || text[at] != ']'; ++at) {
				if (text[at] == '{' && depth++ == 0) {
					overrides.emplace_back();
				}
				if (depth > 0) {
					overrides.back() += text[at];
				}
				depth -= text[at] == '}' ? 1 : 0;
			}
			return overrides;
		}

		void MixOverridesInFile() {
			const std::vector<str> overrides = OverridesInFile();
			str text = Bytes("scripts.scene");
			str mixed;
			for (size_t first : {size_t(0), size_t(1)}) {
				for (size_t i = first; i < overrides.size(); i += 2) {
					mixed += (mixed.empty() ? "" : ",") + overrides[i];
				}
			}
			const size_t start = text.find(overrides.front());
			const size_t end = text.find(overrides.back(), start) + overrides.back().size();
			FileSystem::WriteTextFile(FileSystem::Resolve(Path("project://scripts.scene")), text.replace(start, end - start, mixed));
		}

		void HidePrefab(const char* from, const char* to) {
			for (const char* kind : {"", ".meta"}) {
				std::filesystem::rename(_root / (str(from) + kind), _root / (str(to) + kind));
			}
			AssetDatabase::Terminate();
			AssetDatabase::Initialize();
		}

		Handle<SceneObject> Find(std::string_view path) {
			const size_t slash = path.find('/');
			Handle<SceneObject> root = _scene->FindObjectByName(path.substr(0, slash));
			return slash == std::string_view::npos ? root : At(root, path.substr(slash + 1));
		}
	};

} // namespace

TEST_F(PrefabScriptFixture, ValuesSurviveLateScripts) {
	for (bool binary : {false, true}) {
		Handle<SceneObject> plain = Make("Plain", 5.0f);
		Handle<SceneObject> rival = Place(_unit, "Rival");
		Change(Place(_unit, "Hero"), plain, rival);
		Change(At(rival, "Hand"), Find("Hero"), plain);
		const size_t hero = Overrides(Find("Hero"));
		OpenWithoutScripts(binary);
		ASSERT_EQ(RowOf(Find("Hero"))->GetType(), UnresolvedComponent::GetReflectType());
		const u64 row = RowOf(Find("Hero")).GetInstanceId();

		LoadScripts();
		for (u32 pass = 0; pass < 2; ++pass) {
			ExpectChanged(Find("Hero"), Find("Plain"), Find("Rival"));
			ExpectChanged(Find("Rival/Hand"), Find("Hero"), Find("Plain"));
			EXPECT_FLOAT_EQ(ScriptOf(Find("Hero/Hand"))->speed, 2.0f);
			EXPECT_FLOAT_EQ(ScriptOf(Find("Rival"))->speed, 1.0f);
			EXPECT_EQ(Overrides(Find("Hero")), hero);
			if (pass == 0) {
				EXPECT_EQ(RowOf(Find("Hero")).GetInstanceId(), row);
				Reload();
			}
		}
		Close();
		_scene = SceneSystem::CreateScene("Scripts");
	}
}

TEST_F(PrefabScriptFixture, SaveWithoutScriptsChangesNothing) {
	Handle<SceneObject> plain = SceneSystem::CreateObject("Plain", _scene);
	Handle<SceneObject> rival = Place(_unit, "Rival");
	Change(Place(_unit, "Hero"), plain, rival);
	Change(At(rival, "Hand"), Find("Hero"), Find("Hero"));
	rival->SetLocalPosition(Vec3(1.0f, 2.0f, 3.0f));
	for (bool binary : {false, true}) {
		LoadScripts();
		Save(binary);
		const str before = Bytes("scripts.scene");
		DeviceLossTest::ScopedLog log;
		OpenWithoutScripts(binary);
		EXPECT_EQ(log.Delivered().Count("Skipped"), 0u) << log.Delivered().Joined();
		for (u32 pass = 0; pass < 2; ++pass) {
			Save(binary);
			EXPECT_EQ(Bytes("scripts.scene"), before);
			Close();
			Load();
		}
		LoadScripts();
		ExpectChanged(Find("Hero"), Find("Plain"), Find("Rival"));
		ExpectChanged(Find("Rival/Hand"), Find("Hero"), Find("Hero"));
	}
}

TEST_F(PrefabScriptFixture, PrefabLinksSurviveLateScripts) {
	for (const char* name : {"A", "B", "C", "D", "E", "F", "G", "H"}) {
		SceneSystem::CreateObject(name, _scene);
	}
	Place(_unit, "Unit");
	OpenWithoutScripts();
	LoadScripts();
	ExpectOriginal(Find("Unit"));
	EXPECT_EQ(Overrides(Find("Unit")), 0u);
}

TEST_F(PrefabScriptFixture, VariantValuesSurviveLateScripts) {
	Handle<SceneObject> source = Place(_unit, "Source");
	Change(source, At(source, "Hand"), source);
	const Guid variant = SceneSystem::SavePrefabVariant(source, Path("project://Variant.prefab"));
	ASSERT_TRUE(variant.IsValid());
	SceneSystem::Destroy(source);
	SceneSystem::EndFrame();
	Handle<SceneObject> unit = SceneSystem::Instantiate(variant, _scene);
	unit->name = "Unit";
	const size_t before = Overrides(unit);

	OpenWithoutScripts();
	Save();
	LoadScripts();
	unit = Find("Unit");
	ExpectChanged(unit, At(unit, "Hand"), unit);
	EXPECT_EQ(Overrides(unit), before);
}

TEST_F(PrefabScriptFixture, NestedValuesSurviveLateScripts) {
	Handle<SceneObject> group = Make("Group", 6.0f);
	Handle<SceneObject> left = Place(_unit, "Left", group);
	Place(_unit, "Right", group);
	Change(left, group, At(group, "Right"));
	ASSERT_TRUE(SceneSystem::SavePrefab(group, Path("project://Group.prefab")).IsValid());
	Change(At(group, "Right/Hand"), At(group, "Left/Hand"), group);

	OpenWithoutScripts();
	Save();
	LoadScripts();
	for (u32 pass = 0; pass < 2; ++pass) {
		group = Find("Group");
		ExpectChanged(At(group, "Left"), group, At(group, "Right"));
		ExpectChanged(At(group, "Right/Hand"), At(group, "Left/Hand"), group);
		EXPECT_FLOAT_EQ(ScriptOf(group)->speed, 6.0f);
		EXPECT_EQ(ScriptOf(At(group, "Right"))->target.GetInstanceId(), At(group, "Right/Hand").GetInstanceId());
		Reload();
	}
}

TEST_F(PrefabScriptFixture, CloneWithoutScripts) {
	Handle<SceneObject> plain = Make("Plain", 5.0f);
	Handle<SceneObject> hero = Place(_unit, "Hero");
	Change(hero, plain, plain);
	Change(At(hero, "Hand"), hero, hero);
	OpenWithoutScripts();
	Handle<SceneObject> clone = SceneSystem::Instantiate(Find("Hero"));
	ASSERT_TRUE(clone.IsValid());
	clone->name = "Clone";
	LoadScripts();
	for (const char* name : {"Hero", "Clone"}) {
		ExpectChanged(Find(name), Find("Plain"), Find("Plain"));
		ExpectChanged(At(Find(name), "Hand"), Find(name), Find(name));
	}
}

TEST_F(PrefabScriptFixture, PlayWithoutScripts) {
	Handle<SceneObject> plain = Make("Plain", 5.0f);
	Change(Place(_unit, "Hero"), plain, plain);
	OpenWithoutScripts();
	Buffer snapshot;
	ASSERT_TRUE(SceneSystem::SaveSceneToMemory(_scene, snapshot));
	Close();
	_scene = SceneSystem::LoadSceneFromMemory(snapshot);
	ASSERT_TRUE(_scene.IsValid());
	LoadScripts();
	ExpectChanged(Find("Hero"), Find("Plain"), Find("Plain"));
}

TEST_F(PrefabScriptFixture, PrefabChangeWithoutScripts) {
	Handle<SceneObject> plain = Make("Plain", 5.0f);
	Change(Place(_unit, "Hero"), plain, plain);
	OpenWithoutScripts();
	Handle<SceneObject> editor = Place(_unit, "Editor");
	At(editor, "Hand")->SetLocalPosition(Vec3(4.0f, 5.0f, 6.0f));
	SceneSystem::CreateObject("Extra", _scene, editor);
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(editor));
	SceneSystem::EndFrame();
	EXPECT_EQ(Find("Hero")->GetComponentCount(), 1u);
	Save();
	LoadScripts();
	ExpectChanged(Find("Hero"), Find("Plain"), Find("Plain"));
	EXPECT_TRUE(Vec3::Approximately(Find("Hero/Hand")->GetLocalPosition(), Vec3(4.0f, 5.0f, 6.0f)));
	EXPECT_TRUE(Find("Hero/Extra").IsValid());
	ExpectOriginal(Find("Editor"));
}

TEST_F(PrefabScriptFixture, ApplyWithoutScripts) {
	Handle<SceneObject> hero = Place(_unit, "Unit");
	Handle<SceneObject> extra = Make("Extra", 5.0f, hero);
	Change(hero, extra, extra);
	ScriptOf(At(hero, "Hand"))->target = Make("Plain", 5.0f);
	OpenWithoutScripts();
	hero = Find("Unit");
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(hero));
	SceneSystem::EndFrame();
	PrefabInstanceDiff diff;
	Save();
	LoadScripts();
	ExpectChanged(hero, At(hero, "Extra"), At(hero, "Extra"));
	EXPECT_EQ(ScriptOf(At(hero, "Hand"))->target.GetInstanceId(), Find("Plain").GetInstanceId());
	ASSERT_TRUE(SceneSystem::DiffPrefabInstance(hero, diff));
	EXPECT_EQ(diff.properties.size(), 1u);

	Handle<SceneObject> fresh = Place(_unit, "Fresh");
	ExpectChanged(fresh, At(fresh, "Extra"), At(fresh, "Extra"));
	EXPECT_EQ(ScriptOf(At(fresh, "Hand"))->target.GetInstanceId(), 0u);
}

TEST_F(PrefabScriptFixture, AppliedValuesLeaveInstance) {
	Handle<SceneObject> plain = Make("Plain", 5.0f);
	Change(Place(_unit, "Unit"), {}, plain);
	OpenWithoutScripts();
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(Find("Unit")));
	Save();
	EXPECT_EQ(Bytes("scripts.scene").find(std::format("{:016x}", StringHash("speed").GetValue())), str::npos);
	EXPECT_NE(Bytes("Unit.prefab").find(std::format("{:016x}", StringHash("speed").GetValue())), str::npos);
	LoadScripts();
	Handle<SceneObject> unit = Find("Unit");
	Handle<SceneObject> editor = SceneSystem::Instantiate(_unit, _scene);
	ScriptOf(editor)->speed = 50.0f;
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(editor));
	EXPECT_FLOAT_EQ(ScriptOf(unit)->speed, 50.0f);
	EXPECT_EQ(ScriptOf(unit)->partner.GetInstanceId(), RowOf(Find("Plain")).GetInstanceId());
}

TEST_F(PrefabScriptFixture, NewVariantWithoutScripts) {
	Handle<SceneObject> hero = Place(_unit, "Unit");
	Change(hero, At(hero, "Hand"), hero);
	OpenWithoutScripts();
	hero = Find("Unit");
	const Guid variant = SceneSystem::SavePrefabVariant(hero, Path("project://Variant.prefab"));
	ASSERT_TRUE(variant.IsValid());
	LoadScripts();
	Handle<SceneObject> fresh = SceneSystem::Instantiate(variant, _scene);
	for (Handle<SceneObject> unit : {hero, fresh}) {
		ExpectChanged(unit, At(unit, "Hand"), unit);
		EXPECT_EQ(Overrides(unit), 0u);
	}
	ExpectOriginal(Place(_unit, "Other"));
}

TEST_F(PrefabScriptFixture, NewPrefabWithoutScripts) {
	Handle<SceneObject> group = Make("Group", 6.0f);
	Handle<SceneObject> unit = Place(_unit, "Unit", group);
	Change(unit, group, group);
	ScriptOf(At(unit, "Hand"))->target = Make("Plain", 5.0f);
	OpenWithoutScripts();
	group = Find("Group");
	const Guid outer = SceneSystem::SavePrefab(group, Path("project://Group.prefab"));
	ASSERT_TRUE(outer.IsValid());
	Save();
	LoadScripts();
	ExpectChanged(At(group, "Unit"), group, group);
	EXPECT_EQ(ScriptOf(At(group, "Unit/Hand"))->target.GetInstanceId(), Find("Plain").GetInstanceId());
	Handle<SceneObject> fresh = SceneSystem::Instantiate(outer, _scene);
	ExpectChanged(At(fresh, "Unit"), fresh, fresh);
	EXPECT_EQ(Overrides(fresh), 0u);
	EXPECT_EQ(Overrides(group), 1u);
}

TEST_F(PrefabScriptFixture, RevertWithoutScripts) {
	Handle<SceneObject> plain = Make("Plain", 5.0f);
	PrefabInstanceDiff diff;
	for (const char* name : {"All", "Row"}) {
		Change(Place(_unit, name), plain, plain);
		At(Find(name), "Hand")->name = "Claw";
	}
	ASSERT_TRUE(SceneSystem::DiffPrefabInstance(Find("Row"), diff));
	Vector<PrefabTargetPath> rows;
	for (const PrefabInstanceDiff::Property& property : diff.properties) {
		if (property.target.GetInstanceId() == RowOf(Find("Row")).GetInstanceId()) {
			rows.push_back(property.row);
			break;
		}
	}
	ASSERT_EQ(rows.size(), 1u);
	OpenWithoutScripts();
	Handle<SceneObject> all = Find("All");
	Handle<SceneObject> row = Find("Row");
	ASSERT_TRUE(SceneSystem::RevertInstanceOverrides(all));
	ASSERT_TRUE(SceneSystem::RevertInstanceOverrides(row, rows));
	LoadScripts();
	ExpectOriginal(all);
	EXPECT_FLOAT_EQ(ScriptOf(row)->speed, 1.0f);
	EXPECT_TRUE(At(row, "Claw").IsValid());
}

TEST_F(PrefabScriptFixture, AddedScriptSurvivesSave) {
	for (bool binary : {false, true}) {
		Handle<SceneObject> plain = Make("Plain", 5.0f);
		Handle<SceneObject> box = Place(_box, "Box");
		box->AddComponent(TypeRegistry::FindType(ScriptName));
		Change(box, plain, plain);
		OpenWithoutScripts(binary);
		for (u32 pass = 0; pass < 2; ++pass) {
			Save(binary);
			Close();
			Load();
		}
		LoadScripts();
		ExpectChanged(Find("Box"), Find("Plain"), Find("Plain"));
		Close();
		_scene = SceneSystem::CreateScene("Scripts");
	}
}

TEST_F(PrefabScriptFixture, AddedScriptReachesPrefab) {
	Handle<SceneObject> box = Place(_box, "Box");
	box->AddComponent(TypeRegistry::FindType(ScriptName));
	Change(box, {}, {});
	OpenWithoutScripts();
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(Find("Box")));
	Close();
	LoadScripts();
	_scene = SceneSystem::CreateScene("Scripts");
	ExpectChanged(Place(_box, "Fresh"), {}, {});
}

TEST_F(PrefabScriptFixture, RemovedScriptStaysRemoved) {
	Handle<SceneObject> unit = Place(_unit, "Unit");
	SceneSystem::Destroy(RowOf(At(unit, "Hand")));
	SceneSystem::EndFrame();
	OpenWithoutScripts();
	SceneSystem::Destroy(RowOf(Find("Unit")));
	SceneSystem::EndFrame();
	Save();
	LoadScripts();
	for (u32 pass = 0; pass < 2; ++pass) {
		EXPECT_EQ(Find("Unit")->GetComponentCount(), 0u);
		EXPECT_EQ(Find("Unit/Hand")->GetComponentCount(), 0u);
		Reload();
	}
}

TEST_F(PrefabScriptFixture, UnsavedValuesSurviveLostScripts) {
	Handle<SceneObject> plain = Make("Plain", 5.0f);
	Handle<SceneObject> hero = Place(_unit, "Hero");
	Save();
	Change(hero, plain, plain);
	const u64 row = RowOf(hero).GetInstanceId();
	LoadScripts(false);
	ASSERT_EQ(RowOf(hero)->GetType(), UnresolvedComponent::GetReflectType());
	LoadScripts();
	ExpectChanged(hero, plain, plain);
	EXPECT_EQ(RowOf(hero).GetInstanceId(), row);

	LoadScripts(false);
	Reload();
	LoadScripts();
	ExpectChanged(Find("Hero"), Find("Plain"), Find("Plain"));
}

TEST_F(PrefabScriptFixture, LinksFindLateScripts) {
	Handle<SceneObject> unit = Place(_unit, "Unit");
	PsWatcher* watcher = SceneSystem::CreateObject("Watcher", _scene)->AddComponent<PsWatcher>().Get();
	watcher->object = At(unit, "Hand");
	watcher->script = RowOf(At(unit, "Hand"));
	OpenWithoutScripts();
	Save();
	Close();
	Load();
	LoadScripts();
	for (u32 pass = 0; pass < 2; ++pass) {
		watcher = Find("Watcher")->GetComponent<PsWatcher>().Get();
		EXPECT_EQ(watcher->object.GetInstanceId(), Find("Unit/Hand").GetInstanceId());
		EXPECT_EQ(watcher->script.GetInstanceId(), RowOf(Find("Unit/Hand")).GetInstanceId());
		ASSERT_NE(ScriptOf(Find("Unit/Hand")), nullptr);
		Reload();
	}
}

TEST_F(PrefabScriptFixture, ValuesWaitForMissingPrefab) {
	Handle<SceneObject> group = SceneSystem::CreateObject("Group", _scene);
	Handle<SceneObject> unit = Place(_unit, "Unit", group);
	ASSERT_TRUE(SceneSystem::SavePrefab(group, Path("project://Group.prefab")).IsValid());
	Handle<SceneObject> plain = Make("Plain", 5.0f);
	Change(unit, plain, plain);
	SceneSystem::Destroy(At(unit, "Hand"));
	SceneSystem::EndFrame();
	Save();
	Close();

	HidePrefab("Unit.prefab", "Unit.away");
	Load();
	ASSERT_FALSE(Find("Group/Unit").IsValid());
	Save();
	Close();

	HidePrefab("Unit.away", "Unit.prefab");
	Load();
	ExpectChanged(Find("Group/Unit"), Find("Plain"), Find("Plain"));
	EXPECT_FALSE(Find("Group/Unit/Hand").IsValid());
}

TEST_F(PrefabScriptFixture, MixedOverridesAreWritten1Time) {
	Handle<SceneObject> group = SceneSystem::CreateObject("Group", _scene);
	Handle<SceneObject> unit = Place(_unit, "Unit", group);
	ASSERT_TRUE(SceneSystem::SavePrefab(group, Path("project://Group.prefab")).IsValid());
	Change(unit, group, unit);
	Change(At(unit, "Hand"), unit, unit);
	Save();
	std::vector<str> before = OverridesInFile();
	MixOverridesInFile();
	EXPECT_NE(OverridesInFile(), before);
	Close();

	HidePrefab("Unit.prefab", "Unit.away");
	for (u32 pass = 0; pass < 2; ++pass) {
		Load();
		Save();
		Close();
		std::vector<str> after = OverridesInFile();
		EXPECT_EQ(after.size(), before.size());
	}
	HidePrefab("Unit.away", "Unit.prefab");
	Load();
	ExpectChanged(Find("Group/Unit"), Find("Group"), Find("Group/Unit"));
	ExpectChanged(Find("Group/Unit/Hand"), Find("Group/Unit"), Find("Group/Unit"));
	Save();
	EXPECT_EQ(OverridesInFile(), before);
}

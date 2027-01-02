#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Scene/SceneLoadOperation.h"
#include "Shalltear/Core/Serialization/HandleResolver.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <set>
#include <thread>

using namespace Shalltear;

namespace {

	class NestingPart : public Component {
	public:
		f32 power = 0.0f;
		Handle<SceneObject> target;
		Handle<Component> part;
		u64 syncedTarget = 0;

		SLT_REFLECT_COMPONENT(NestingPart, Component)
		SLT_REFLECT_FIELD(power)
		SLT_REFLECT_FIELD(target)
		SLT_REFLECT_FIELD(part)
		builder.SetFieldSyncFn(+[](void* instance, FieldSync phase) {
			if (phase == FieldSync::AfterWrite) {
				auto* nesting = static_cast<NestingPart*>(instance);
				nesting->syncedTarget = nesting->target.GetInstanceId();
			}
		});
		SLT_END_REFLECT()

		NestingPart() = default;
	};

	SLT_REGISTER_TYPE(NestingPart)

	Handle<SceneObject> At(Handle<SceneObject> root, std::string_view path) {
		while (root.IsValid() && !path.empty()) {
			const size_t slash = path.find('/');
			root = root->FindChildByName(path.substr(0, slash));
			path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
		}
		return root;
	}

	Handle<NestingPart> PartAt(Handle<SceneObject> root, std::string_view path = {}) {
		Handle<SceneObject> object = At(root, path);
		return object.IsValid() ? object->GetComponent<NestingPart>() : Handle<NestingPart>();
	}

	f32 PowerAt(Handle<SceneObject> root, std::string_view path = {}) {
		Handle<NestingPart> part = PartAt(root, path);
		return part.IsValid() ? part->power : -1.0f;
	}

	str Tree(Handle<SceneObject> root) {
		if (!root.IsValid()) {
			return "gone";
		}
		str text = root->name;
		if (root->GetChildCount() > 0) {
			text += "(";
			for (u32 i = 0; i < root->GetChildCount(); ++i) {
				text += (i > 0 ? " " : "") + Tree(root->GetChild(i));
			}
			text += ")";
		}
		return text;
	}

	class PrefabNestingFixture : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		size_t _sceneBytes = 0;
		Handle<Scene> _scene;
		Guid _unit;
		Guid _gear;
		Guid _gem;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() / std::format("shalltear_nesting_{}_{}", stamp, counter.fetch_add(1));
			std::filesystem::create_directories(_root);
			FileSystem::Mount("project", Path(_root.generic_string()));
			AssetDatabase::Initialize();
			SceneSystem::Initialize();
			SceneSystem::Terminate();
			_sceneBytes = MemoryManager::GetBytesForTag(MemTag::Scene);
			SceneSystem::Initialize();
			_scene = SceneSystem::CreateScene("Nesting");
			_unit = MakePrefab("Unit", {"Body", "Turret"});
			_gear = MakePrefab("Gear", {"Grip"});
			_gem = MakePrefab("Gem", {"Shine"});
		}

		void TearDown() override {
			SceneSystem::Terminate();
			AssetDatabase::CollectGarbage();
			EXPECT_EQ(MemoryManager::GetBytesForTag(MemTag::Scene), _sceneBytes);
			AssetDatabase::Terminate();
			FileSystem::Unmount("project");
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		Handle<SceneObject> Make(const str& name, Handle<SceneObject> parent = {}, f32 power = 1.0f) {
			Handle<SceneObject> object = SceneSystem::CreateObject(name, _scene, parent);
			object->AddComponent<NestingPart>()->power = power;
			return object;
		}

		Guid MakePrefab(const str& name, std::initializer_list<const char*> parts) {
			Handle<SceneObject> object = Make(name);
			for (const char* part : parts) {
				Make(part, object);
			}
			const Guid guid = SceneSystem::SavePrefab(object, Path("project://" + name + ".prefab"));
			EXPECT_TRUE(guid.IsValid());
			SceneSystem::Destroy(object);
			SceneSystem::EndFrame();
			return guid;
		}

		Handle<SceneObject> Place(const Guid& prefab, Handle<SceneObject> parent = {}) {
			return SceneSystem::Instantiate(prefab, _scene, parent);
		}

		void ChangePrefab(const Guid& prefab, const char* part, f32 power) {
			Handle<SceneObject> instance = Place(prefab);
			PartAt(instance, part)->power = power;
			ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(instance));
			SceneSystem::Destroy(instance);
			SceneSystem::EndFrame();
		}

		void Save(bool binary = false) {
			ASSERT_TRUE(SceneSystem::SaveScene(_scene, Path("project://nesting.scene"), binary));
		}

		void Load() {
			SceneSystem::UnloadScene(_scene);
			SceneSystem::EndFrame();
			_scene = SceneSystem::LoadScene(Path("project://nesting.scene"));
			ASSERT_TRUE(_scene.IsValid());
		}

		void Reload(bool binary = false) {
			Save(binary);
			Load();
		}

		void SaveNestedScene() {
			Place(_gear, Make("Holder", At(Place(_unit), "Body")));
			Save();
			SceneSystem::UnloadScene(_scene);
			SceneSystem::EndFrame();
		}

		Handle<SceneLoadOperation> BeginLoad() {
			SceneSystem::SetAsyncLoadBudget(0.0);
			Handle<SceneLoadOperation> load = SceneSystem::LoadSceneAsync(Path("project://nesting.scene"));
			const auto start = std::chrono::steady_clock::now();
			while (!load->IsDone() && load->GetState() != SceneLoadState::Integrating &&
				   std::chrono::steady_clock::now() - start < std::chrono::seconds(30)) {
				SceneSystem::BeginFrame();
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			EXPECT_EQ(load->GetState(), SceneLoadState::Integrating);
			return load;
		}

		Handle<SceneObject> Find(const char* name) { return _scene->FindObjectByName(name); }

		str Text(const char* path) { return FileSystem::ReadTextFile(FileSystem::Resolve(Path(path)), MemTag::Scene); }

		void WriteText(const char* path, const str& text) {
			FileSystem::WriteTextFile(FileSystem::Resolve(Path(path)), text);
		}

		size_t Overrides(Handle<SceneObject> instance) {
			PrefabInstanceDiff diff;
			EXPECT_TRUE(SceneSystem::DiffPrefabInstance(instance, diff));
			return diff.properties.size() + diff.addedObjects.size() + diff.addedComponents.size() +
				   diff.removedObjects.size() + diff.removedComponents.size();
		}
	};

} // namespace

TEST_F(PrefabNestingFixture, InstanceBelowInstanceSurvivesReload) {
	for (bool binary : {false, true}) {
		Handle<SceneObject> unit = Place(_unit);
		Handle<SceneObject> gear = Place(_gear, At(unit, "Body"));
		gear->name = "Sword";
		PartAt(gear, "Grip")->power = 7.0f;
		for (u32 save = 0; save < 2; ++save) {
			Reload(binary);
			unit = Find("Unit");
			EXPECT_EQ(Tree(unit), "Unit(Body(Sword(Grip)) Turret)");
			gear = At(unit, "Body/Sword");
			ASSERT_TRUE(gear.IsValid());
			EXPECT_TRUE(SceneSystem::IsPrefabInstanceRoot(gear));
			EXPECT_FLOAT_EQ(PowerAt(gear, "Grip"), 7.0f);
		}
		ASSERT_TRUE(SceneSystem::RevertInstanceOverrides(gear));
		EXPECT_EQ(gear->name, "Gear");
		EXPECT_FLOAT_EQ(PowerAt(gear, "Grip"), 1.0f);
		SceneSystem::Destroy(unit);
		SceneSystem::EndFrame();
	}
}

TEST_F(PrefabNestingFixture, NestedInstanceFollowsItsPrefab) {
	Place(_gear, At(Place(_unit), "Body"));
	Reload();
	ChangePrefab(_gear, "Grip", 50.0f);
	EXPECT_FLOAT_EQ(PowerAt(Find("Unit"), "Body/Gear/Grip"), 50.0f);
	ChangePrefab(_unit, "Body", 60.0f);
	EXPECT_FLOAT_EQ(PowerAt(Find("Unit"), "Body"), 60.0f);
	EXPECT_EQ(Tree(Find("Unit")), "Unit(Body(Gear(Grip)) Turret)");
}

TEST_F(PrefabNestingFixture, DeepNestingSurvivesReload) {
	Make("Before");
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> holder = Make("Holder", At(unit, "Body"), 2.0f);
	Handle<SceneObject> gear = Place(_gear, holder);
	Handle<SceneObject> gem = Place(_gem, At(gear, "Grip"));
	Make("Dust", At(gem, "Shine"), 3.0f);
	Place(_gem, At(unit, "Body"))->SetSiblingIndex(0);
	Make("After");
	const str expected = "Unit(Body(Gem(Shine) Holder(Gear(Grip(Gem(Shine(Dust)))))) Turret)";
	ASSERT_EQ(Tree(unit), expected);
	for (bool binary : {false, true, false}) {
		Reload(binary);
		ASSERT_EQ(_scene->GetRootCount(), 3u);
		EXPECT_EQ(_scene->GetRoot(0)->name, "Before");
		EXPECT_EQ(_scene->GetRoot(2)->name, "After");
		unit = _scene->GetRoot(1);
		EXPECT_EQ(Tree(unit), expected);
		EXPECT_TRUE(SceneSystem::IsPrefabInstanceRoot(At(unit, "Body/Holder/Gear/Grip/Gem")));
		EXPECT_FLOAT_EQ(PowerAt(unit, "Body/Holder"), 2.0f);
		EXPECT_FLOAT_EQ(PowerAt(unit, "Body/Holder/Gear/Grip/Gem/Shine/Dust"), 3.0f);
	}
}

TEST_F(PrefabNestingFixture, PlaySnapshotKeepsNestedInstance) {
	Place(_gear, Place(_unit));
	Buffer snapshot;
	ASSERT_TRUE(SceneSystem::SaveSceneToMemory(_scene, snapshot));
	SceneSystem::UnloadScene(_scene);
	SceneSystem::EndFrame();
	_scene = SceneSystem::LoadSceneFromMemory(snapshot);
	ASSERT_TRUE(_scene.IsValid());
	EXPECT_EQ(Tree(Find("Unit")), "Unit(Body Turret Gear(Grip))");
	EXPECT_TRUE(SceneSystem::IsPrefabInstanceRoot(Find("Gear")));
}

TEST_F(PrefabNestingFixture, AsyncLoadKeepsNestedInstance) {
	JobSystem::Initialize();
	SaveNestedScene();
	Handle<SceneLoadOperation> load = BeginLoad();
	f32 progress = load->GetProgress();
	for (u32 frame = 0; frame < 1000 && !load->IsDone(); ++frame) {
		SceneSystem::BeginFrame();
		EXPECT_GE(load->GetProgress(), progress);
		progress = load->GetProgress();
	}
	ASSERT_EQ(load->GetState(), SceneLoadState::Done);
	EXPECT_FLOAT_EQ(progress, 1.0f);
	_scene = load->GetScene();
	EXPECT_EQ(Tree(Find("Unit")), "Unit(Body(Holder(Gear(Grip))) Turret)");
	SceneSystem::CancelAsyncLoads();
	JobSystem::Terminate();
}

TEST_F(PrefabNestingFixture, CancelledLoadFreesRows) {
	JobSystem::Initialize();
	SaveNestedScene();
	u32 cancelled = 0;
	for (u32 steps = 0; steps < 1000; ++steps) {
		Handle<SceneLoadOperation> load = BeginLoad();
		for (u32 step = 0; step < steps; ++step) {
			SceneSystem::BeginFrame();
		}
		const bool done = load->IsDone();
		if (done) {
			SceneSystem::UnloadScene(load->GetScene());
			SceneSystem::EndFrame();
		}
		SceneSystem::CancelAsyncLoads();
		if (done) {
			break;
		}
		++cancelled;
	}
	EXPECT_GT(cancelled, 6u);
	JobSystem::Terminate();
}

TEST_F(PrefabNestingFixture, SecondSaveOfAdditionsIsIdentical) {
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> holder = Make("Holder", At(unit, "Body"));
	Place(_gear, holder);
	At(unit, "Turret")->AddComponent<NestingPart>()->power = 9.0f;
	Save();
	const u64 holderId = holder->GetLocalId();
	const str first = Text("project://nesting.scene");
	const size_t nextId = first.find("\"nextLocalId\": ");
	ASSERT_NE(nextId, str::npos);
	WriteText("project://nesting.scene", first.substr(0, nextId + 15) + "1" + first.substr(first.find(',', nextId)));
	Load();
	EXPECT_EQ(Find("Holder")->GetLocalId(), holderId);
	Save();
	EXPECT_EQ(Text("project://nesting.scene"), first);
}

TEST_F(PrefabNestingFixture, AdditionsKeepTheirOrder) {
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> holder = Make("Holder", unit);
	for (const char* name : {"A", "B", "C"}) {
		Make(name, holder);
	}
	Place(_gear, holder)->SetSiblingIndex(1);
	holder->SetSiblingIndex(1);
	Place(_gem, unit)->SetSiblingIndex(0);
	const str tree = "Unit(Gem(Shine) Body Holder(A Gear(Grip) B C) Turret)";
	ASSERT_EQ(Tree(unit), tree);
	for (bool binary : {false, true}) {
		Reload(binary);
		EXPECT_EQ(Tree(Find("Unit")), tree);
	}
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(Find("Unit")));
	EXPECT_EQ(Tree(Place(_unit)), tree);
}

TEST_F(PrefabNestingFixture, PrefabBelowItselfSurvivesReload) {
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> inner = Place(_unit, unit);
	PartAt(inner, "Body")->power = 5.0f;
	EXPECT_EQ(Overrides(unit), 1u);
	Reload();
	unit = _scene->GetRoot(0);
	EXPECT_EQ(Tree(unit), "Unit(Body Turret Unit(Body Turret))");
	EXPECT_FLOAT_EQ(PowerAt(unit, "Body"), 1.0f);
	EXPECT_FLOAT_EQ(PowerAt(unit, "Unit/Body"), 5.0f);

	SceneSystem::Destroy(At(unit, "Unit/Body")->GetComponentAt(0));
	SceneSystem::EndFrame();
	EXPECT_EQ(Overrides(unit), 1u);
	EXPECT_EQ(Overrides(At(unit, "Unit")), 1u);
	ASSERT_TRUE(SceneSystem::RevertInstanceOverrides(At(unit, "Unit")));
	EXPECT_FLOAT_EQ(PowerAt(unit, "Unit/Body"), 1.0f);
	SceneSystem::Destroy(At(unit, "Unit"));
	SceneSystem::EndFrame();
	EXPECT_EQ(Overrides(unit), 0u);
	Reload();
	EXPECT_EQ(Tree(_scene->GetRoot(0)), "Unit(Body Turret)");
	EXPECT_FLOAT_EQ(PowerAt(_scene->GetRoot(0), "Body"), 1.0f);
}

TEST_F(PrefabNestingFixture, RemovedRootInFileIsIgnored) {
	PartAt(Place(_unit), "Body")->power = 4.0f;
	Save();
	str text = Text("project://nesting.scene");
	const size_t at = text.find("\"overrides\": {");
	ASSERT_NE(at, str::npos);
	text.insert(at + 14, std::format("\"removedObjects\": [{{\"target\": {{\"file\": \"{}\", \"id\": 1}}}}],", _unit.ToString()));
	WriteText("project://nesting.scene", text);
	Load();
	EXPECT_EQ(Tree(Find("Unit")), "Unit(Body Turret)");
	EXPECT_FLOAT_EQ(PowerAt(Find("Unit"), "Body"), 4.0f);
}

TEST_F(PrefabNestingFixture, SceneRowWithAddedIdStaysRoot) {
	Handle<SceneObject> other = Make("Other");
	Handle<SceneObject> holder = Make("Holder", At(Place(_unit), "Body"));
	Handle<SceneObject> child = Make("Child", holder);
	Save();
	str text = Text("project://nesting.scene");
	const str from = std::format("\"id\": {},\n\t\t\t\"parent\": 0", other->GetLocalId());
	const size_t at = text.find(from);
	ASSERT_NE(at, str::npos);
	text.replace(at, from.size(), std::format("\"id\": {},\n\t\t\t\"parent\": 0", child->GetLocalId()));
	WriteText("project://nesting.scene", text);
	Load();
	ASSERT_EQ(_scene->GetRootCount(), 2u);
	EXPECT_EQ(_scene->GetRoot(0)->name, "Other");
	EXPECT_EQ(Tree(Find("Unit")), "Unit(Body(Holder(Child)) Turret)");
	Save();
	std::set<u64> ids;
	for (const char* name : {"Other", "Holder", "Child"}) {
		EXPECT_TRUE(ids.insert(Find(name)->GetLocalId()).second) << name;
	}
}

TEST_F(PrefabNestingFixture, LinksToAddedObjectsSurviveReload) {
	Handle<SceneObject> plain = Make("Plain");
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> holder = Make("Holder", At(unit, "Body"));
	Handle<SceneObject> second = Make("Second", At(unit, "Turret"));
	Handle<NestingPart> extra = At(unit, "Turret")->AddComponent<NestingPart>();
	PartAt(plain)->target = holder;
	PartAt(plain)->part = Handle<Component>(extra.Get());
	PartAt(holder)->target = plain;
	PartAt(holder)->part = Handle<Component>(PartAt(second).Get());
	PartAt(unit, "Body")->target = second;
	PartAt(unit, "Body")->part = Handle<Component>(extra.Get());
	extra->target = plain;
	for (bool binary : {false, true}) {
		Reload(binary);
		plain = Find("Plain");
		unit = Find("Unit");
		holder = At(unit, "Body/Holder");
		second = At(unit, "Turret/Second");
		ASSERT_TRUE(holder.IsValid() && second.IsValid());
		const u64 extraId = At(unit, "Turret")->GetComponentAt(1).GetInstanceId();
		EXPECT_EQ(PartAt(plain)->target.GetInstanceId(), holder.GetInstanceId());
		EXPECT_EQ(PartAt(plain)->part.GetInstanceId(), extraId);
		EXPECT_EQ(PartAt(holder)->target.GetInstanceId(), plain.GetInstanceId());
		EXPECT_EQ(PartAt(holder)->part.GetInstanceId(), PartAt(second).GetInstanceId());
		EXPECT_EQ(PartAt(unit, "Body")->target.GetInstanceId(), second.GetInstanceId());
		EXPECT_EQ(PartAt(unit, "Body")->syncedTarget, second.GetInstanceId());
		EXPECT_EQ(PartAt(unit, "Body")->part.GetInstanceId(), extraId);
	}
}

TEST_F(PrefabNestingFixture, LoadedLinksSurvivePrefabChange) {
	Handle<SceneObject> plain = Make("Plain");
	Handle<SceneObject> unit = Place(_unit);
	PartAt(unit)->target = plain;
	PartAt(unit, "Body")->part = Handle<Component>(PartAt(plain).Get());
	for (bool binary : {false, true}) {
		Reload(binary);
		SceneSystem::NotifyPrefabChanged(_unit);
		EXPECT_EQ(PartAt(Find("Unit"))->target.GetInstanceId(), Find("Plain").GetInstanceId());
		EXPECT_EQ(PartAt(Find("Unit"), "Body")->part.GetInstanceId(), PartAt(Find("Plain")).GetInstanceId());
	}
}

TEST_F(PrefabNestingFixture, AdditionsGoWithTheirPlace) {
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> holder = Make("Holder", At(unit, "Turret"));
	Place(_gear, holder);
	Place(_gem, At(unit, "Turret"));
	PartAt(Make("Plain"))->target = holder;
	Save();
	SceneSystem::UnloadScene(_scene);
	SceneSystem::EndFrame();

	_scene = SceneSystem::CreateScene("Edit");
	Handle<SceneObject> edited = Place(_unit);
	SceneSystem::Destroy(At(edited, "Turret"));
	SceneSystem::EndFrame();
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(edited));
	Load();
	EXPECT_EQ(Tree(Find("Unit")), "Unit(Body)");
	EXPECT_FALSE(Find("Holder").IsValid());
	EXPECT_FALSE(Find("Gear").IsValid());
	EXPECT_FALSE(PartAt(Find("Plain"))->target.IsValid());
}

TEST_F(PrefabNestingFixture, AdditionsStayWithMovedPart) {
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> body = At(unit, "Body");
	Place(_gear, body);
	Make("Holder", body);
	body->AddComponent<NestingPart>()->power = 8.0f;
	body->SetParent(Make("Shelf"));
	Reload();
	body = Find("Body");
	EXPECT_EQ(Tree(body), "Body(Gear(Grip) Holder)");
	ASSERT_EQ(body->GetComponentCount(), 2u);
}

TEST_F(PrefabNestingFixture, PartOutlivesItsInstance) {
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> body = At(unit, "Body");
	PartAt(body)->power = 6.0f;
	body->SetParent({});
	constexpr const char* PLAIN[] = {"Plain 0", "Plain 1", "Plain 2"};
	for (const char* name : PLAIN) {
		Make(name);
	}
	for (u32 i = 0; i < 3; ++i) {
		PartAt(Find(PLAIN[i]))->target = Find(i == 0 ? "Body" : PLAIN[i - 1]);
		PartAt(Find(PLAIN[i]))->part = Handle<Component>(PartAt(Find(PLAIN[(i + 1) % 3])).Get());
	}
	Save();
	SceneSystem::Destroy(unit);
	SceneSystem::EndFrame();
	EXPECT_FALSE(SceneSystem::IsPrefabLinked(body));
	Reload();
	EXPECT_FLOAT_EQ(PowerAt(Find("Body")), 6.0f);
	for (u32 i = 0; i < 3; ++i) {
		EXPECT_EQ(PartAt(Find(PLAIN[i]))->target.GetInstanceId(), Find(i == 0 ? "Body" : PLAIN[i - 1]).GetInstanceId());
		EXPECT_EQ(PartAt(Find(PLAIN[i]))->part.GetInstanceId(), PartAt(Find(PLAIN[(i + 1) % 3])).GetInstanceId());
	}
}

TEST_F(PrefabNestingFixture, DestroyedPartCountsAsRemoved) {
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> body = At(unit, "Body");
	body->SetParent(Place(_unit));
	SceneSystem::Destroy(body);
	SceneSystem::EndFrame();
	PrefabInstanceDiff diff;
	ASSERT_TRUE(SceneSystem::DiffPrefabInstance(unit, diff));
	EXPECT_EQ(diff.removedObjects.size(), 1u);
	EXPECT_EQ(Overrides(_scene->GetRoot(1)), 0u);
	ASSERT_TRUE(SceneSystem::RevertInstanceOverrides(unit));
	EXPECT_EQ(Overrides(unit), 0u);
	EXPECT_FLOAT_EQ(PowerAt(unit, "Body"), 1.0f);
}

TEST_F(PrefabNestingFixture, VariantKeepsNestedInstance) {
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> gear = Place(_gear, Make("Holder", At(unit, "Body"), 2.0f));
	PartAt(gear, "Grip")->power = 7.0f;
	Make("Dust", At(gear, "Grip"), 3.0f);
	const u64 gripId = At(gear, "Grip").GetInstanceId();
	const Guid variant = SceneSystem::SavePrefabVariant(unit, Path("project://UnitV.prefab"));
	ASSERT_TRUE(variant.IsValid());
	SceneSystem::EndFrame();

	const str expected = "Unit(Body(Holder(Gear(Grip(Dust)))) Turret)";
	EXPECT_EQ(Tree(unit), expected);
	EXPECT_EQ(At(unit, "Body/Holder/Gear/Grip").GetInstanceId(), gripId);
	EXPECT_EQ(Overrides(unit), 0u);
	EXPECT_FALSE(SceneSystem::IsPrefabInstanceRoot(gear));
	EXPECT_TRUE(SceneSystem::IsPrefabLinked(gear));

	Handle<SceneObject> fresh = Place(variant);
	EXPECT_EQ(Tree(fresh), expected);
	EXPECT_FLOAT_EQ(PowerAt(fresh, "Body/Holder"), 2.0f);
	EXPECT_FLOAT_EQ(PowerAt(fresh, "Body/Holder/Gear/Grip"), 7.0f);
	EXPECT_FLOAT_EQ(PowerAt(fresh, "Body/Holder/Gear/Grip/Dust"), 3.0f);
	EXPECT_EQ(Tree(Place(_unit)), "Unit(Body Turret)");

	ChangePrefab(_gear, "", 30.0f);
	EXPECT_FLOAT_EQ(PowerAt(unit, "Body/Holder/Gear"), 30.0f);
	EXPECT_FLOAT_EQ(PowerAt(fresh, "Body/Holder/Gear"), 30.0f);
	EXPECT_EQ(Overrides(fresh), 0u);
	Reload();
	EXPECT_EQ(Tree(_scene->GetRoot(0)), expected);
	EXPECT_EQ(Tree(_scene->GetRoot(1)), expected);
}

TEST_F(PrefabNestingFixture, ApplyKeepsNestedInstance) {
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> sibling = Place(_unit);
	Handle<SceneObject> gear = Place(_gear, At(unit, "Body"));
	Handle<SceneObject> gem = Place(_gem, At(gear, "Grip"));
	PartAt(gem, "Shine")->power = 4.0f;
	gear->AddComponent<NestingPart>()->power = 12.0f;
	for (u32 save = 0; save < 2; ++save) {
		ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(unit));
		SceneSystem::EndFrame();
		for (Handle<SceneObject> instance : {unit, sibling, Place(_unit)}) {
			EXPECT_EQ(Tree(instance), "Unit(Body(Gear(Grip(Gem(Shine)))) Turret)");
			EXPECT_FLOAT_EQ(PowerAt(instance, "Body/Gear/Grip/Gem/Shine"), 4.0f);
			ASSERT_EQ(At(instance, "Body/Gear")->GetComponentCount(), 2u);
			EXPECT_EQ(Overrides(instance), 0u);
		}
	}
	ChangePrefab(_gem, "", 21.0f);
	EXPECT_FLOAT_EQ(PowerAt(sibling, "Body/Gear/Grip/Gem"), 21.0f);
	EXPECT_EQ(Overrides(sibling), 0u);
}

TEST_F(PrefabNestingFixture, NewPrefabKeepsNestedInstance) {
	Handle<SceneObject> group = Make("Group");
	Handle<SceneObject> gear = Place(_gear, Make("Holder", group));
	PartAt(gear, "Grip")->power = 7.0f;
	const Guid guid = SceneSystem::SavePrefab(group, Path("project://Group.prefab"));
	ASSERT_TRUE(guid.IsValid());
	EXPECT_NE(Text("project://Group.prefab").find(_gear.ToString()), str::npos);
	EXPECT_EQ(Overrides(group), 0u);
	EXPECT_FALSE(SceneSystem::IsPrefabInstanceRoot(gear));

	Handle<SceneObject> fresh = Place(guid);
	EXPECT_EQ(Tree(fresh), "Group(Holder(Gear(Grip)))");
	EXPECT_FLOAT_EQ(PowerAt(fresh, "Holder/Gear/Grip"), 7.0f);
	ChangePrefab(_gear, "", 30.0f);
	EXPECT_FLOAT_EQ(PowerAt(group, "Holder/Gear"), 30.0f);
	EXPECT_FLOAT_EQ(PowerAt(fresh, "Holder/Gear"), 30.0f);
	Reload();
	EXPECT_EQ(Tree(_scene->GetRoot(0)), "Group(Holder(Gear(Grip)))");
}

TEST_F(PrefabNestingFixture, NewRowsOfPrefabKeepLinks) {
	Handle<SceneObject> plain = Make("Plain");
	Handle<SceneObject> unit = Place(_unit);
	Handle<SceneObject> door = Make("Door", unit);
	Handle<SceneObject> knob = Make("Knob", door);
	Handle<SceneObject> gear = Place(_gear, At(unit, "Body"));
	PartAt(door)->target = knob;
	PartAt(door)->part = Handle<Component>(PartAt(gear, "Grip").Get());
	PartAt(knob)->target = At(unit, "Turret");
	PartAt(gear, "Grip")->target = door;
	PartAt(gear, "Grip")->part = Handle<Component>(PartAt(unit, "Body").Get());
	PartAt(unit, "Turret")->target = plain;
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(unit));
	SceneSystem::EndFrame();

	for (Handle<SceneObject> instance : {unit, Place(_unit)}) {
		EXPECT_EQ(PartAt(instance, "Door")->target.GetInstanceId(), At(instance, "Door/Knob").GetInstanceId());
		EXPECT_EQ(PartAt(instance, "Door")->part.GetInstanceId(), PartAt(instance, "Body/Gear/Grip").GetInstanceId());
		EXPECT_EQ(PartAt(instance, "Door/Knob")->target.GetInstanceId(), At(instance, "Turret").GetInstanceId());
		EXPECT_EQ(PartAt(instance, "Body/Gear/Grip")->target.GetInstanceId(), At(instance, "Door").GetInstanceId());
		EXPECT_EQ(PartAt(instance, "Body/Gear/Grip")->part.GetInstanceId(), PartAt(instance, "Body").GetInstanceId());
	}
	EXPECT_EQ(PartAt(unit, "Turret")->target.GetInstanceId(), plain.GetInstanceId());
}

TEST_F(PrefabNestingFixture, NewPrefabKeepsLinksToNestedParts) {
	Handle<SceneObject> group = Make("Group");
	Handle<SceneObject> gear = Place(_gear, group);
	PartAt(group)->target = At(gear, "Grip");
	PartAt(gear, "Grip")->target = group;
	DeviceLossTest::ScopedLog log;
	const Guid guid = SceneSystem::SavePrefab(group, Path("project://Group.prefab"));
	ASSERT_TRUE(guid.IsValid());
	EXPECT_EQ(log.Delivered().CountAtLeast(LogLevel::Warn), 0u) << log.Delivered().Joined();
	EXPECT_EQ(Overrides(group), 0u);
	EXPECT_EQ(Text("project://Group.prefab").find(std::format("{:016x}", SLT_LOCAL_SENTINEL)), str::npos);
	Place(guid);
	Reload();
	ASSERT_EQ(_scene->GetRootCount(), 2u);
	for (u32 i = 0; i < 2; ++i) {
		group = _scene->GetRoot(i);
		EXPECT_EQ(PartAt(group)->target.GetInstanceId(), At(group, "Gear/Grip").GetInstanceId());
		EXPECT_EQ(PartAt(group, "Gear/Grip")->target.GetInstanceId(), group.GetInstanceId());
	}
}

TEST_F(PrefabNestingFixture, PrefabCannotContainItself) {
	Handle<SceneObject> group = Make("Group");
	Place(_gear, group);
	const Guid outer = SceneSystem::SavePrefab(group, Path("project://Group.prefab"));
	ASSERT_TRUE(outer.IsValid());

	const str before = Text("project://Gear.prefab");
	for (const Guid& inside : {_gear, outer}) {
		Handle<SceneObject> gear = Place(_gear);
		Place(inside, Make("Holder", gear));
		EXPECT_FALSE(SceneSystem::ApplyInstanceOverridesToBase(gear));
		SceneSystem::Destroy(gear);

		Handle<SceneObject> plain = Make("Plain");
		Place(inside, plain);
		EXPECT_FALSE(SceneSystem::SavePrefab(plain, Path("project://Gear.prefab")).IsValid());
		EXPECT_FALSE(SceneSystem::IsPrefabLinked(plain));

		Handle<SceneObject> unit = Place(_unit);
		Place(inside, unit);
		EXPECT_FALSE(SceneSystem::SavePrefabVariant(unit, Path("project://Gear.prefab")).IsValid());
		EXPECT_FALSE(SceneSystem::CreatePrefabVariant(inside, Path("project://Gear.prefab")).IsValid());
	}
	EXPECT_EQ(Text("project://Gear.prefab"), before);
	EXPECT_EQ(Tree(Place(_gear)), "Gear(Grip)");
}

TEST_F(PrefabNestingFixture, UnknownComponentsSurviveApply) {
	Make("Holder", At(Place(_unit), "Body"), 42.0f);
	Save();
	const StringHash gone("NestingGone");
	const str from = std::format("{:016x}", StringHash("NestingPart").GetValue());
	const str to = std::format("{:016x}", gone.GetValue());
	str text = Text("project://nesting.scene");
	const size_t at = text.find(from);
	ASSERT_NE(at, str::npos);
	text.replace(at, from.size(), to);
	WriteText("project://nesting.scene", text);
	Load();

	auto expectUnknown = [gone](Handle<SceneObject> unit) {
		Handle<SceneObject> holder = At(unit, "Body/Holder");
		ASSERT_TRUE(holder.IsValid());
		ASSERT_EQ(holder->GetComponentCount(), 1u);
		Component* component = holder->GetComponentAt(0).Get();
		ASSERT_EQ(component->GetType(), UnresolvedComponent::GetReflectType());
		EXPECT_EQ(static_cast<UnresolvedComponent*>(component)->GetUnresolvedType(), gone);
	};
	Handle<SceneObject> unit = Find("Unit");
	expectUnknown(unit);
	ASSERT_TRUE(SceneSystem::ApplyInstanceOverridesToBase(unit));
	EXPECT_EQ(Overrides(unit), 0u);
	expectUnknown(unit);
	expectUnknown(Place(_unit));

	text = Text("project://Unit.prefab");
	const size_t applied = text.find(to);
	ASSERT_NE(applied, str::npos);
	text.replace(applied, to.size(), from);
	SceneSystem::UnloadScene(_scene);
	SceneSystem::EndFrame();
	AssetDatabase::CollectGarbage();
	WriteText("project://Unit.prefab", text);
	_scene = SceneSystem::CreateScene("Nesting");
	EXPECT_FLOAT_EQ(PowerAt(Place(_unit), "Body/Holder"), 42.0f);
}

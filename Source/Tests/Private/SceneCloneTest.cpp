#include "TestsPCH.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Scene.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <set>

using namespace Shalltear;

namespace {

	class ClonePart : public Behavior {
	public:
		static i32 attaches;
		static i32 enables;
		static i32 updates;

		f32 power = 0.0f;
		u64 token = 0;
		Handle<SceneObject> target;
		Handle<Component> part;
		Handle<TextAsset> text;
		Vector<Handle<SceneObject>> others;

		SLT_REFLECT_COMPONENT(ClonePart, Behavior)
		SLT_REFLECT_FIELD(power)
		SLT_REFLECT_FIELD(token)
		SLT_REFLECT_FIELD(target)
		SLT_REFLECT_FIELD(part)
		SLT_REFLECT_FIELD(text)
		SLT_REFLECT_ARRAY(others)
		SLT_END_REFLECT()

		ClonePart() = default;

		void OnAttach() override { ++attaches; }
		void OnEnable() override { ++enables; }
		void OnUpdate() override { ++updates; }
	};

	i32 ClonePart::attaches = 0;
	i32 ClonePart::enables = 0;
	i32 ClonePart::updates = 0;

	SLT_REGISTER_TYPE(ClonePart)

	class SceneCloneFixture : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		size_t _sceneBytes = 0;
		Handle<Scene> _scene;
		Guid _unit;
		Guid _gear;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() / std::format("shalltear_clone_{}_{}", stamp, counter.fetch_add(1));
			std::filesystem::create_directories(_root);
			FileSystem::Mount("project", Path(_root.generic_string()));
			AssetDatabase::Initialize();
			SceneSystem::Initialize();
			SceneSystem::Terminate();
			_sceneBytes = MemoryManager::GetBytesForTag(MemTag::Scene);
			SceneSystem::Initialize();
			_scene = SceneSystem::CreateScene("Clone");
			_unit = MakePrefab("Unit", "Body");
			_gear = MakePrefab("Gear", "Grip");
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

		Handle<SceneObject> Make(const char* name, Handle<SceneObject> parent = {}) {
			Handle<SceneObject> object = SceneSystem::CreateObject(name, _scene, parent);
			object->AddComponent<ClonePart>()->power = 1.0f;
			return object;
		}

		Guid MakePrefab(const char* name, const char* part) {
			Handle<SceneObject> object = Make(name);
			Make(part, object);
			const Guid guid = SceneSystem::SavePrefab(object, Path(std::format("project://{}.prefab", name)));
			EXPECT_TRUE(guid.IsValid());
			SceneSystem::Destroy(object);
			SceneSystem::EndFrame();
			return guid;
		}

		static Handle<ClonePart> PartOf(Handle<SceneObject> object) { return object->GetComponent<ClonePart>(); }
	};

} // namespace

TEST_F(SceneCloneFixture, CloneKeepsNestedInstances) {
	Handle<SceneObject> unit = SceneSystem::Instantiate(_unit, _scene);
	Handle<SceneObject> body = unit->FindChildByName("Body");
	Handle<SceneObject> gear = SceneSystem::Instantiate(_gear, _scene, Make("Holder", body));
	PartOf(gear->FindChildByName("Grip"))->power = 7.0f;
	SceneSystem::Instantiate(_gear, _scene, body)->name = "Spare";
	Handle<SceneObject> group = Make("Group");
	unit->SetParent(group);

	for (Handle<SceneObject> source : {unit, group}) {
		Handle<SceneObject> clone = SceneSystem::Instantiate(source);
		ASSERT_TRUE(clone.IsValid());
		Handle<SceneObject> cloned = source == group ? clone->FindChildByName("Unit") : clone;
		ASSERT_TRUE(cloned.IsValid());
		EXPECT_TRUE(SceneSystem::IsPrefabInstanceRoot(cloned));
		Handle<SceneObject> clonedBody = cloned->FindChildByName("Body");
		ASSERT_EQ(clonedBody->GetChildCount(), 2u);
		EXPECT_EQ(clonedBody->GetChild(1)->name, "Spare");
		Handle<SceneObject> clonedGear = clonedBody->GetChild(0)->FindChildByName("Gear");
		ASSERT_TRUE(clonedGear.IsValid());
		EXPECT_TRUE(SceneSystem::IsPrefabInstanceRoot(clonedGear));
		EXPECT_FLOAT_EQ(PartOf(clonedGear->FindChildByName("Grip"))->power, 7.0f);

		ASSERT_TRUE(SceneSystem::RevertInstanceOverrides(clonedGear));
		EXPECT_FLOAT_EQ(PartOf(clonedGear->FindChildByName("Grip"))->power, 1.0f);
		EXPECT_FLOAT_EQ(PartOf(gear->FindChildByName("Grip"))->power, 7.0f);
		SceneSystem::Destroy(clone);
		SceneSystem::EndFrame();
	}
	EXPECT_TRUE(SceneSystem::IsPrefabInstanceRoot(gear));
}

TEST_F(SceneCloneFixture, CloneKeepsInstanceChanges) {
	Handle<SceneObject> unit = SceneSystem::Instantiate(_unit, _scene);
	Handle<SceneObject> body = unit->FindChildByName("Body");
	PartOf(body)->power = 5.0f;
	PartOf(body)->others.push_back(unit);
	body->AddComponent<ClonePart>()->power = 9.0f;
	SceneSystem::Destroy(Handle<Component>(PartOf(unit).Get()));
	Make("Antenna", body);
	SceneSystem::EndFrame();

	Handle<SceneObject> clone = SceneSystem::Instantiate(unit);
	ASSERT_TRUE(clone.IsValid());
	EXPECT_EQ(clone->GetComponentCount(), 0u);
	Handle<SceneObject> clonedBody = clone->FindChildByName("Body");
	ASSERT_EQ(clonedBody->GetComponentCount(), 2u);
	EXPECT_FLOAT_EQ(PartOf(clonedBody)->power, 5.0f);
	ASSERT_EQ(PartOf(clonedBody)->others.size(), 1u);
	EXPECT_EQ(PartOf(clonedBody)->others[0].GetInstanceId(), clone.GetInstanceId());
	EXPECT_FLOAT_EQ(static_cast<ClonePart*>(clonedBody->GetComponentAt(1).Get())->power, 9.0f);
	EXPECT_TRUE(clonedBody->FindChildByName("Antenna").IsValid());
}

TEST_F(SceneCloneFixture, CloneRunsEachHook1Time) {
	Handle<SceneObject> unit = SceneSystem::Instantiate(_unit, _scene);
	Handle<SceneObject> body = unit->FindChildByName("Body");
	Make("Antenna", body);
	body->AddComponent<ClonePart>();
	SceneSystem::Instantiate(_gear, _scene, body);
	Handle<SceneObject> group = Make("Group");
	unit->SetParent(group);
	group->SetActive(false);
	constexpr i32 PARTS = 7;
	for (bool active : {true, false}) {
		ClonePart::attaches = ClonePart::enables = ClonePart::updates = 0;
		Handle<SceneObject> clone = SceneSystem::Instantiate(active ? unit : group, {});
		EXPECT_EQ(ClonePart::attaches, active ? PARTS - 1 : PARTS);
		EXPECT_EQ(ClonePart::enables, active ? PARTS - 1 : 0);
		SceneSystem::UpdateAll();
		EXPECT_EQ(ClonePart::updates, active ? PARTS - 1 : 0);
		SceneSystem::Destroy(clone);
		SceneSystem::EndFrame();
	}
}

TEST_F(SceneCloneFixture, CloneLinksToItsParts) {
	Handle<SceneObject> group = Make("Group");
	Handle<SceneObject> unit = SceneSystem::Instantiate(_unit, _scene, group);
	Handle<SceneObject> body = unit->FindChildByName("Body");
	Handle<SceneObject> antenna = Make("Antenna", body);
	Handle<SceneObject> gear = SceneSystem::Instantiate(_gear, _scene, body);
	Handle<SceneObject> grip = gear->FindChildByName("Grip");
	PartOf(group)->target = grip;
	PartOf(group)->part = Handle<Component>(PartOf(body).Get());
	PartOf(group)->others = {unit, antenna, group};
	PartOf(body)->target = antenna;
	PartOf(body)->part = Handle<Component>(PartOf(grip).Get());
	PartOf(antenna)->target = gear;
	PartOf(grip)->target = group;
	PartOf(grip)->part = Handle<Component>(PartOf(antenna).Get());

	Handle<SceneObject> clone = SceneSystem::Instantiate(group);
	Handle<SceneObject> clonedUnit = clone->FindChildByName("Unit");
	Handle<SceneObject> clonedBody = clonedUnit->FindChildByName("Body");
	Handle<SceneObject> clonedAntenna = clonedBody->FindChildByName("Antenna");
	Handle<SceneObject> clonedGear = clonedBody->FindChildByName("Gear");
	Handle<SceneObject> clonedGrip = clonedGear->FindChildByName("Grip");
	EXPECT_EQ(PartOf(clone)->target.GetInstanceId(), clonedGrip.GetInstanceId());
	EXPECT_EQ(PartOf(clone)->part.GetInstanceId(), PartOf(clonedBody).GetInstanceId());
	ASSERT_EQ(PartOf(clone)->others.size(), 3u);
	EXPECT_EQ(PartOf(clone)->others[0].GetInstanceId(), clonedUnit.GetInstanceId());
	EXPECT_EQ(PartOf(clone)->others[1].GetInstanceId(), clonedAntenna.GetInstanceId());
	EXPECT_EQ(PartOf(clone)->others[2].GetInstanceId(), clone.GetInstanceId());
	EXPECT_EQ(PartOf(clonedBody)->target.GetInstanceId(), clonedAntenna.GetInstanceId());
	EXPECT_EQ(PartOf(clonedBody)->part.GetInstanceId(), PartOf(clonedGrip).GetInstanceId());
	EXPECT_EQ(PartOf(clonedAntenna)->target.GetInstanceId(), clonedGear.GetInstanceId());
	EXPECT_EQ(PartOf(clonedGrip)->target.GetInstanceId(), clone.GetInstanceId());
	EXPECT_EQ(PartOf(clonedGrip)->part.GetInstanceId(), PartOf(clonedAntenna).GetInstanceId());
	EXPECT_EQ(PartOf(grip)->target.GetInstanceId(), group.GetInstanceId());

	clonedUnit = SceneSystem::Instantiate(unit);
	clonedBody = clonedUnit->FindChildByName("Body");
	clonedGear = clonedBody->FindChildByName("Gear");
	EXPECT_EQ(PartOf(clonedBody)->target.GetInstanceId(), clonedBody->FindChildByName("Antenna").GetInstanceId());
	EXPECT_EQ(PartOf(clonedBody)->part.GetInstanceId(), PartOf(clonedGear->FindChildByName("Grip")).GetInstanceId());
	EXPECT_EQ(PartOf(clonedGear->FindChildByName("Grip"))->target.GetInstanceId(), group.GetInstanceId());
}

TEST_F(SceneCloneFixture, CloneKeepsOutsideLinks) {
	FileSystem::WriteTextFile(FileSystem::Resolve(Path("project://note.txt")), "note");
	Asset* text = AssetDatabase::LoadAsset(Path("project://note.txt"));
	ASSERT_NE(text, nullptr);
	Handle<SceneObject> outside = SceneSystem::Instantiate(_gear, _scene);
	Handle<SceneObject> plain = Make("Plain");
	Handle<SceneObject> unit = SceneSystem::Instantiate(_unit, _scene);
	for (Handle<SceneObject> source : {plain, unit}) {
		PartOf(source)->target = outside;
		PartOf(source)->part = Handle<Component>(PartOf(outside->FindChildByName("Grip")).Get());
		PartOf(source)->text = Handle<TextAsset>(static_cast<TextAsset*>(text));
		PartOf(source)->token = 0xFEDCBA9876543211ull;
		Handle<SceneObject> clone = SceneSystem::Instantiate(source);
		EXPECT_EQ(PartOf(clone)->target.GetInstanceId(), outside.GetInstanceId());
		EXPECT_EQ(PartOf(clone)->part.GetInstanceId(), PartOf(source)->part.GetInstanceId());
		EXPECT_EQ(PartOf(clone)->text.GetInstanceId(), text->GetInstanceId());
		EXPECT_EQ(PartOf(clone)->token, 0xFEDCBA9876543211ull);
	}
	AssetDatabase::UnloadAsset(text);
}

TEST_F(SceneCloneFixture, CloneLinksSurvivePrefabChange) {
	Handle<SceneObject> plain = Make("Plain");
	Handle<SceneObject> unit = SceneSystem::Instantiate(_unit, _scene);
	PartOf(unit)->target = plain;
	Handle<SceneObject> clone = SceneSystem::Instantiate(unit);
	SceneSystem::NotifyPrefabChanged(_unit);
	EXPECT_EQ(PartOf(clone)->target.GetInstanceId(), plain.GetInstanceId());
}

TEST_F(SceneCloneFixture, CloneKeepsUnknownComponents) {
	Make("Holder", SceneSystem::Instantiate(_unit, _scene));
	Make("Plain");
	const Path path("project://clone.scene");
	ASSERT_TRUE(SceneSystem::SaveScene(_scene, path));
	const StringHash gone("CloneGone");
	const str known = std::format("{:016x}", StringHash("ClonePart").GetValue());
	str text = FileSystem::ReadTextFile(FileSystem::Resolve(path), MemTag::Scene);
	for (size_t at = text.find(known); at != str::npos; at = text.find(known)) {
		text.replace(at, known.size(), std::format("{:016x}", gone.GetValue()));
	}
	FileSystem::WriteTextFile(FileSystem::Resolve(path), text);
	SceneSystem::UnloadScene(_scene);
	SceneSystem::EndFrame();
	_scene = SceneSystem::LoadScene(path);
	ASSERT_TRUE(_scene.IsValid());

	Handle<SceneObject> plain = SceneSystem::Instantiate(_scene->FindObjectByName("Plain"));
	Handle<SceneObject> unit = SceneSystem::Instantiate(_scene->FindObjectByName("Unit"));
	for (Handle<SceneObject> owner : {plain, unit->FindChildByName("Holder")}) {
		ASSERT_TRUE(owner.IsValid());
		ASSERT_EQ(owner->GetComponentCount(), 1u);
		Component* component = owner->GetComponentAt(0).Get();
		ASSERT_EQ(component->GetType(), UnresolvedComponent::GetReflectType());
		EXPECT_EQ(static_cast<UnresolvedComponent*>(component)->GetUnresolvedType(), gone);
	}
}

TEST_F(SceneCloneFixture, CloneGetsNewRowIds) {
	Handle<SceneObject> group = Make("Group");
	Make("Antenna", SceneSystem::Instantiate(_unit, _scene, group));
	SceneSystem::Instantiate(_gear, _scene, group);
	const Path path("project://clone.scene");
	ASSERT_TRUE(SceneSystem::SaveScene(_scene, path));
	const u64 groupId = group->GetLocalId();
	Handle<SceneObject> clone = SceneSystem::Instantiate(group);
	EXPECT_EQ(group->GetLocalId(), groupId);
	EXPECT_EQ(clone->GetLocalId(), 0u);
	ASSERT_TRUE(SceneSystem::SaveScene(_scene, path));
	EXPECT_EQ(group->GetLocalId(), groupId);

	const str saved = FileSystem::ReadTextFile(FileSystem::Resolve(path), MemTag::Scene);
	std::set<str> ids;
	u32 rows = 0;
	const str key = "\n\t\t\t\"id\": ";
	for (size_t at = saved.find(key); at != str::npos; at = saved.find(key, at + 1)) {
		ids.insert(saved.substr(at + key.size(), saved.find(',', at) - at - key.size()));
		++rows;
	}
	EXPECT_EQ(rows, 8u);
	EXPECT_EQ(ids.size(), rows);
}

TEST_F(SceneCloneFixture, ClonedPartOfInstanceIsPlain) {
	Handle<SceneObject> unit = SceneSystem::Instantiate(_unit, _scene);
	Handle<SceneObject> body = unit->FindChildByName("Body");
	SceneSystem::Instantiate(_gear, _scene, body);
	PartOf(body)->target = body;
	Handle<SceneObject> clone = SceneSystem::Instantiate(body, unit);
	ASSERT_TRUE(clone.IsValid());
	EXPECT_EQ(clone->GetParent().GetInstanceId(), unit.GetInstanceId());
	EXPECT_EQ(unit->GetChildCount(), 2u);
	EXPECT_FALSE(SceneSystem::IsPrefabLinked(clone));
	EXPECT_EQ(PartOf(clone)->target.GetInstanceId(), clone.GetInstanceId());
	EXPECT_TRUE(SceneSystem::IsPrefabInstanceRoot(clone->FindChildByName("Gear")));

	Handle<SceneObject> detached = SceneSystem::InstantiateDetached(_gear);
	Handle<SceneObject> placed = SceneSystem::Instantiate(detached, clone);
	ASSERT_TRUE(placed.IsValid());
	EXPECT_FALSE(SceneSystem::IsPrefabLinked(placed));
	EXPECT_TRUE(placed->FindChildByName("Grip").IsValid());
	SceneSystem::DestroyDetached(detached);
}

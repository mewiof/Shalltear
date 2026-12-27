#include "TestsPCH.h"

#include "Graphics/RendererSet.h"
#include "Scene/ObjectMoves.h"

#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Reflection/Walk.h"
#include "Shalltear/Core/Scene.h"

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <utility>
#include <vector>

using namespace Shalltear;
using GraphicsInternal::LODChoices;
using GraphicsInternal::LODMember;
using GraphicsInternal::LODViewpoint;
using GraphicsInternal::RendererSet;

namespace {

	class SetProbeRenderer : public ProceduralRenderer {
	public:
		SLT_REFLECT_COMPONENT(SetProbeRenderer, ProceduralRenderer)
		SLT_END_REFLECT()

		void Declare(ProceduralPlan&) override {}
		void Record(ProceduralContext&) override {}
	};

	LODViewpoint ViewAt(f32 x, u64 view = 0, f64 now = 0.0) {
		LODViewpoint from;
		from.origin = Vec3(x, 0.0f, 0.0f);
		from.view = view;
		from.now = now;
		return from;
	}

	bool Same(const LODChoice& a, const LODChoice& b) {
		return a.level == b.level && a.next == b.next && a.keep == b.keep;
	}

	class RendererSetFixture : public ::testing::Test {
	protected:
		struct Tracked {
			Handle<Component> component;
			std::function<void(bool)> change;
			const LODGroup* group = nullptr;
			bool sized = false;
			bool enabled = false;
		};

		size_t _graphicsBytes = 0;
		Handle<Scene> _scene;
		MeshAsset* _cube = nullptr;
		std::optional<RendererSet> _set;
		std::vector<Tracked> _tracked;
		std::map<std::pair<u64, u64>, LODFadeState> _fades;

		void SetUp() override {
			SceneSystem::Initialize();
			_scene = SceneSystem::CreateScene("World");
			_cube = New<MeshAsset>(MemTag::Asset);
			_cube->bounds = AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
			_graphicsBytes = MemoryManager::GetBytesForTag(MemTag::Graphics);
			_set.emplace();
		}

		void TearDown() override {
			_set.reset();
			EXPECT_EQ(MemoryManager::GetBytesForTag(MemTag::Graphics), _graphicsBytes);
			SceneSystem::Terminate();
			Delete(_cube);
		}

		Handle<SceneObject> Make(const char* name, Handle<SceneObject> parent = {}, const Vec3& position = Vec3()) {
			Handle<SceneObject> object = SceneSystem::CreateObject(name, _scene);
			if (parent.IsValid()) {
				object->SetParent(parent, false);
			}
			object->SetLocalPosition(position);
			return object;
		}

		void Change(LODGroup& group, bool enabled) {
			if (enabled) {
				_set->AddGroup(group);
				return;
			}
			_set->RemoveGroup(group);
			std::erase_if(_fades, [&](const auto& fade) { return fade.first.second == group.GetInstanceId(); });
		}

		template <typename T>
		void Change(T& renderer, bool enabled) {
			const Handle<std::conditional_t<std::is_same_v<T, SetProbeRenderer>, ProceduralRenderer, T>> handle(&renderer);
			if (enabled) {
				_set->Add(handle);
			} else {
				_set->Remove(handle);
			}
		}

		template <typename T>
		Handle<T> AddTo(Handle<SceneObject> object) {
			const Handle<T> added = object->AddComponent<T>();
			Tracked& tracked = _tracked.emplace_back();
			tracked.component = Handle<Component>(added.Get());
			tracked.change = [this, added](bool enabled) { Change(*added, enabled); };
			if constexpr (std::is_same_v<T, LODGroup>) {
				tracked.group = added.Get();
			} else if constexpr (!std::is_same_v<T, SetProbeRenderer>) {
				added->SetMesh(Handle<MeshAsset>(_cube));
				tracked.sized = true;
			}
			Sync();
			return added;
		}

		void AddIdleGroups(u32 count) {
			for (u32 i = 0; i < count; ++i) {
				AddTo<LODGroup>(Make("Idle"));
			}
		}

		void Sync() {
			for (Tracked& tracked : _tracked) {
				const Component* component = tracked.component.Get();
				const bool enabled = component && component->IsEffectivelyEnabled();
				if (enabled != tracked.enabled) {
					tracked.enabled = enabled;
					tracked.change(enabled);
				}
			}
		}

		void NextFrame() {
			std::erase_if(_tracked, [](const Tracked& tracked) { return !tracked.component.IsValid() || tracked.component->IsPendingDestroy(); });
			SceneSystem::EndFrame();
			_set->UpdateLODs(SceneInternal::GetMovedObjects());
			SceneInternal::ClearMovedObjects();
		}

		LODMember MemberOf(const Handle<Component>& renderer) const {
			LODMember member;
			u32 lists = 0;
			const auto look = [&](const auto& list) {
				const u32 slot = list.Find(renderer.GetInstanceId());
				if (slot < list.Count()) {
					member = list.Member(slot);
					++lists;
				}
			};
			look(_set->Meshes());
			look(_set->Skinned());
			look(_set->Procedural());
			EXPECT_EQ(lists, 1u);
			return member;
		}

		template <typename T>
		LODChoice ChoiceOf(const Handle<T>& renderer, const LODViewpoint& from) {
			const LODMember member = MemberOf(Handle<Component>(renderer.Get()));
			const LODChoices lods = _set->ChooseLODs(from);
			return member.group < lods.choices.size() ? lods.choices[member.group] : LODChoice{LODChoice::NONE, LODChoice::NONE, 0};
		}

		template <typename T>
		bool Draws(const Handle<T>& renderer, const LODViewpoint& from) {
			const LODMember member = MemberOf(Handle<Component>(renderer.Get()));
			if (member.group == LODMember::NO_GROUP) {
				return true;
			}
			const LODChoice choice = ChoiceOf(renderer, from);
			return choice.level < LODChoice::MAX_LEVELS && ((member.levels >> choice.level) & 1u) != 0;
		}

		LODChoice Expected(const LODGroup& group, const LODViewpoint& from) {
			const SceneObject& owner = *group.GetOwner();
			const Mat4& world = owner.GetWorldMatrix();
			const Mat4 toLocal = world.Inverse();
			AABB bounds = AABB::Empty();
			for (const Tracked& tracked : _tracked) {
				if (tracked.sized && tracked.enabled && LevelsOf(group, tracked.component->GetOwner()) != 0) {
					bounds.Encapsulate(_cube->bounds.Transformed(toLocal * tracked.component->GetOwner()->GetWorldMatrix()));
				}
			}
			Vec3 center = owner.GetWorldPosition();
			f32 size = 1.0f;
			if (bounds.IsValid()) {
				const Vec3 extent = bounds.max - bounds.min;
				const f32 scale = std::max({Vec3(world(0, 0), world(1, 0), world(2, 0)).Length(), Vec3(world(0, 1), world(1, 1), world(2, 1)).Length(),
											Vec3(world(0, 2), world(1, 2), world(2, 2)).Length()});
				center = world.TransformPoint(bounds.Center());
				size = std::max({extent.x, extent.y, extent.z}) * scale;
			}
			const f32 height = size * from.scale / (from.perspective ? std::max(Vec3::Distance(from.origin, center), 1e-4f) : 1.0f);
			const bool animated = from.view != 0 && from.crossFade && group.GetFadeMode() == LODFadeMode::AnimatedCrossFade;
			LODChoice choice = animated ? group.Choose(height, _fades[{from.view, group.GetInstanceId()}], from.now) : group.Choose(height);
			if (!from.crossFade) {
				choice.next = LODChoice::NONE;
				choice.keep = 255;
			}
			if (group.GetLevelCount() == 0) {
				return choice;
			}
			const u8 finest = static_cast<u8>(std::min(from.finestLevel, group.GetLevelCount() - 1));
			for (u8* level : {&choice.level, &choice.next}) {
				*level = *level == LODChoice::NONE ? *level : std::max(*level, finest);
			}
			return choice.level == choice.next ? LODChoice{choice.level, LODChoice::NONE, 255} : choice;
		}

		static u64 LevelsOf(const LODGroup& group, Handle<SceneObject> object) {
			u64 levels = 0;
			for (u32 level = 0; level < group.GetLevelCount(); ++level) {
				const auto& objects = group.GetLevel(level).objects;
				levels |= std::find(objects.begin(), objects.end(), object) != objects.end() ? 1ull << level : 0ull;
			}
			return levels;
		}

		void CheckAll(const LODViewpoint& from) {
			const LODChoices lods = _set->ChooseLODs(from);
			std::map<const LODGroup*, LODChoice> expected;
			for (const Tracked& tracked : _tracked) {
				if (tracked.group && tracked.enabled) {
					expected[tracked.group] = Expected(*tracked.group, from);
				}
			}
			u32 culled = 0;
			for (const Tracked& tracked : _tracked) {
				if (tracked.group || !tracked.enabled) {
					continue;
				}
				const LODMember member = MemberOf(tracked.component);
				const auto lister = std::find_if(expected.begin(), expected.end(),
												 [&](const auto& entry) { return LevelsOf(*entry.first, tracked.component->GetOwner()) != 0; });
				if (lister == expected.end()) {
					ASSERT_EQ(member.group, LODMember::NO_GROUP);
					continue;
				}
				ASSERT_LT(member.group, lods.choices.size());
				ASSERT_EQ(member.levels, LevelsOf(*lister->first, tracked.component->GetOwner()));
				ASSERT_TRUE(Same(lods.choices[member.group], lister->second));
				ASSERT_TRUE(Same(_set->ChooseLOD(member.group, from), lister->second));
				culled += tracked.sized && lister->second.level == LODChoice::NONE && lister->second.next == LODChoice::NONE ? 1u : 0u;
			}
			ASSERT_EQ(lods.culled, culled);
		}
	};

	struct Prop {
		Handle<SceneObject> root;
		Handle<LODGroup> group;
		std::vector<Handle<SceneObject>> parts;
	};

} // anonymous namespace

TEST_F(RendererSetFixture, WatchedObjectListsItsNextMove) {
	Handle<SceneObject> parent = Make("Parent");
	Handle<SceneObject> watched = Make("Watched", parent);
	Handle<SceneObject> other = Make("Other", parent);
	SceneInternal::ClearMovedObjects();
	const auto moved = [] {
		const std::span<const u64> ids = SceneInternal::GetMovedObjects();
		std::vector<u64> copy(ids.begin(), ids.end());
		SceneInternal::ClearMovedObjects();
		return copy;
	};
	const std::vector<u64> listed{watched.GetInstanceId()};

	SceneInternal::WatchMove(*watched);
	EXPECT_TRUE(moved().empty());
	other->SetLocalPosition(Vec3(1.0f, 0.0f, 0.0f));
	EXPECT_TRUE(moved().empty());
	watched->SetLocalPosition(Vec3(1.0f, 0.0f, 0.0f));
	watched->GetWorldMatrix();
	watched->SetLocalScale(Vec3(2.0f, 2.0f, 2.0f));
	EXPECT_EQ(moved(), listed);

	SceneInternal::WatchMove(*watched);
	parent->SetLocalRotation(Quat::AngleAxis(90.0f, Vec3::Up()));
	EXPECT_EQ(moved(), listed);
	SceneInternal::WatchMove(*watched);
	watched->SetParent({}, false);
	EXPECT_EQ(moved(), listed);
	parent->SetLocalPosition(Vec3(0.0f, 3.0f, 0.0f));
	EXPECT_TRUE(moved().empty());

	watched->SetLocalPosition(Vec3(5.0f, 0.0f, 0.0f));
	EXPECT_TRUE(moved().empty());
	SceneInternal::WatchMove(*watched);
	watched->SetLocalPosition(Vec3(6.0f, 0.0f, 0.0f));
	EXPECT_EQ(moved(), listed);
}

TEST_F(RendererSetFixture, LastRendererTakesTheFreeSlot) {
	Handle<LODGroup> group = AddTo<LODGroup>(Make("Group"));
	Handle<MeshRenderer> renderers[3];
	for (u32 i = 0; i < 3; ++i) {
		Handle<SceneObject> part = Make("Part");
		renderers[i] = AddTo<MeshRenderer>(part);
		group->AddLevel(0.5f - 0.1f * static_cast<f32>(i)).objects.push_back(part);
	}
	NextFrame();
	for (u32 i = 0; i < 3; ++i) {
		EXPECT_EQ(_set->Meshes().Find(renderers[i].GetInstanceId()), i);
		EXPECT_EQ(_set->Meshes().Member(i).levels, 1ull << i);
	}

	renderers[0]->SetEnabled(false);
	Sync();
	ASSERT_EQ(_set->Meshes().Count(), 2u);
	EXPECT_EQ(_set->Meshes().Entries()[0], renderers[2]);
	EXPECT_EQ(_set->Meshes().Find(renderers[2].GetInstanceId()), 0u);
	EXPECT_EQ(_set->Meshes().Member(0).levels, 4u);
	EXPECT_EQ(_set->Meshes().Member(1).levels, 2u);

	_set->Add(renderers[1]);
	EXPECT_EQ(_set->Meshes().Count(), 2u);
	_set->Remove(renderers[0]);
	EXPECT_EQ(_set->Meshes().Count(), 2u);
}

TEST_F(RendererSetFixture, LevelEditsShowInTheNextFrame) {
	Handle<SceneObject> part = Make("Part");
	Handle<SceneObject> second = Make("Second");
	Handle<MeshRenderer> renderer = AddTo<MeshRenderer>(part);
	Handle<MeshRenderer> late = AddTo<MeshRenderer>(second);
	Handle<LODGroup> group = AddTo<LODGroup>(Make("Group"));
	AddIdleGroups(63);
	NextFrame();
	EXPECT_TRUE(Draws(renderer, ViewAt(10.0f)));

	group->AddLevel(0.2f).objects.push_back(part);
	NextFrame();
	EXPECT_TRUE(Draws(renderer, ViewAt(4.0f)));
	EXPECT_FALSE(Draws(renderer, ViewAt(10.0f)));

	group->EditLevel(0).screenRelativeHeight = 0.05f;
	NextFrame();
	EXPECT_TRUE(Draws(renderer, ViewAt(10.0f)));
	EXPECT_TRUE(Draws(late, ViewAt(50.0f)));
	group->EditLevel(0).objects.push_back(second);
	NextFrame();
	EXPECT_FALSE(Draws(late, ViewAt(50.0f)));

	Vector<LODLevel> levels{GetMemoryResource(MemTag::Scene)};
	levels.emplace_back().screenRelativeHeight = 0.5f;
	levels.back().objects.push_back(second);
	group->SetLevels(std::move(levels));
	NextFrame();
	EXPECT_TRUE(Draws(renderer, ViewAt(50.0f)));
	EXPECT_FALSE(Draws(late, ViewAt(10.0f)));
	group->EditLevel(0).objects[0] = part;
	NextFrame();
	EXPECT_FALSE(Draws(renderer, ViewAt(10.0f)));
	EXPECT_TRUE(Draws(late, ViewAt(50.0f)));
	group->EditLevel(0).objects[0] = second;

	group->EditLevel(0).fadeTransitionWidth = 1.0f;
	NextFrame();
	EXPECT_EQ(ChoiceOf(late, ViewAt(1.5f)).keep, 255u);
	group->SetFadeMode(LODFadeMode::CrossFade);
	NextFrame();
	EXPECT_NEAR(ChoiceOf(late, ViewAt(1.5f)).keep, 85, 1);
	group->EditLevel(0).fadeTransitionWidth = 0.5f;
	NextFrame();
	EXPECT_NEAR(ChoiceOf(late, ViewAt(1.5f)).keep, 170, 1);

	const FieldInfo* mode = FindField(LODGroup::GetReflectType(), StringHash("_fadeMode"));
	ASSERT_NE(mode, nullptr);
	SyncFieldsBeforeRead(group.Get(), group->GetType());
	*static_cast<LODFadeMode*>(mode->addrFn(group.Get())) = LODFadeMode::None;
	SyncFieldsAfterWrite(group.Get(), group->GetType());
	NextFrame();
	EXPECT_EQ(ChoiceOf(late, ViewAt(1.5f)).keep, 255u);
}

TEST_F(RendererSetFixture, KeptLevelIsReadWithinARound) {
	Handle<SceneObject> parts[100];
	Handle<MeshRenderer> renderers[100];
	LODLevel* kept[100] = {};
	for (u32 i = 0; i < 100; ++i) {
		parts[i] = Make("Part");
		renderers[i] = AddTo<MeshRenderer>(parts[i]);
		Handle<LODGroup> group = AddTo<LODGroup>(parts[i]);
		kept[i] = &group->AddLevel(0.2f);
		kept[i]->objects.push_back(parts[i]);
	}
	const auto drawn = [&] {
		u32 count = 0;
		for (const Handle<MeshRenderer>& renderer : renderers) {
			count += Draws(renderer, ViewAt(10.0f)) ? 1u : 0u;
		}
		return count;
	};
	NextFrame();
	EXPECT_EQ(drawn(), 0u);
	for (LODLevel* level : kept) {
		level->screenRelativeHeight = 0.05f;
	}
	NextFrame();
	EXPECT_EQ(drawn(), 2u);
	for (u32 frame = 1; frame < 64; ++frame) {
		NextFrame();
	}
	EXPECT_EQ(drawn(), 100u);
}

TEST_F(RendererSetFixture, LaterRenderersJoinTheirLevel) {
	Handle<SceneObject> root = Make("Root");
	Handle<SceneObject> part = Make("Part", root);
	Handle<LODGroup> group = AddTo<LODGroup>(root);
	group->AddLevel(0.2f).objects.push_back(part);
	NextFrame();

	Handle<MeshRenderer> renderer = AddTo<MeshRenderer>(part);
	Handle<MeshRenderer> twin = AddTo<MeshRenderer>(part);
	Handle<SkinnedMeshRenderer> skinned = AddTo<SkinnedMeshRenderer>(part);
	Handle<SetProbeRenderer> procedural = AddTo<SetProbeRenderer>(part);
	NextFrame();
	for (f32 x : {4.0f, 10.0f}) {
		EXPECT_EQ(Draws(renderer, ViewAt(x)), x < 5.0f);
		EXPECT_EQ(Draws(twin, ViewAt(x)), x < 5.0f);
		EXPECT_EQ(Draws(skinned, ViewAt(x)), x < 5.0f);
		EXPECT_EQ(Draws(procedural, ViewAt(x)), x < 5.0f);
	}

	Handle<SceneObject> wide = Make("Wide", root);
	wide->SetLocalScale(Vec3(8.0f, 1.0f, 1.0f));
	group->EditLevel(0).objects.push_back(wide);
	Handle<MeshRenderer> size = AddTo<MeshRenderer>(wide);
	NextFrame();
	EXPECT_TRUE(Draws(renderer, ViewAt(30.0f)));
	size->SetEnabled(false);
	Sync();
	NextFrame();
	EXPECT_FALSE(Draws(renderer, ViewAt(30.0f)));
	wide->SetActive(false);
	size->SetEnabled(true);
	Sync();
	NextFrame();
	EXPECT_FALSE(Draws(renderer, ViewAt(30.0f)));
	wide->SetActive(true);
	Sync();
	NextFrame();
	EXPECT_TRUE(Draws(renderer, ViewAt(30.0f)));
	SceneSystem::Destroy(wide);
	Sync();
	NextFrame();
	EXPECT_FALSE(Draws(renderer, ViewAt(30.0f)));
}

TEST_F(RendererSetFixture, GroupsMoveWithTheirObjects) {
	Handle<SceneObject> parent = Make("Parent");
	Handle<SceneObject> elsewhere = Make("Elsewhere", {}, Vec3(100.0f, 0.0f, 0.0f));
	Handle<SceneObject> root = Make("Root", parent);
	Handle<MeshRenderer> renderers[3];
	Handle<LODGroup> groups[3];
	for (u32 i = 0; i < 3; ++i) {
		Handle<SceneObject> part = Make("Part", root);
		renderers[i] = AddTo<MeshRenderer>(part);
		groups[i] = AddTo<LODGroup>(root);
		groups[i]->AddLevel(0.2f).objects.push_back(part);
	}
	NextFrame();
	const auto drawn = [&](f32 x) {
		const bool first = Draws(renderers[0], ViewAt(x));
		EXPECT_EQ(Draws(renderers[1], ViewAt(x)), first);
		EXPECT_EQ(Draws(renderers[2], ViewAt(x)), first);
		return first;
	};
	EXPECT_TRUE(drawn(0.0f));

	root->SetLocalPosition(Vec3(20.0f, 0.0f, 0.0f));
	NextFrame();
	EXPECT_FALSE(drawn(0.0f));
	EXPECT_TRUE(drawn(20.0f));
	parent->SetLocalPosition(Vec3(20.0f, 0.0f, 0.0f));
	NextFrame();
	EXPECT_FALSE(drawn(20.0f));
	EXPECT_TRUE(drawn(40.0f));
	root->SetParent(elsewhere, false);
	NextFrame();
	EXPECT_FALSE(drawn(40.0f));
	EXPECT_TRUE(drawn(120.0f));
	EXPECT_FALSE(drawn(130.0f));
	root->SetLocalScale(Vec3(4.0f, 4.0f, 4.0f));
	NextFrame();
	EXPECT_TRUE(drawn(130.0f));

	SceneSystem::Destroy(Handle<Component>(groups[1].Get()));
	Sync();
	NextFrame();
	EXPECT_FALSE(Draws(renderers[0], ViewAt(0.0f)));
	EXPECT_TRUE(Draws(renderers[1], ViewAt(0.0f)));
	EXPECT_FALSE(Draws(renderers[2], ViewAt(0.0f)));
	root->SetLocalPosition(Vec3(-100.0f, 0.0f, 0.0f));
	NextFrame();
	EXPECT_TRUE(drawn(0.0f));
}

TEST_F(RendererSetFixture, ObjectsChangeGroupsInEitherOrder) {
	Handle<SceneObject> part = Make("Part");
	Handle<MeshRenderer> renderer = AddTo<MeshRenderer>(part);
	Handle<LODGroup> near = AddTo<LODGroup>(Make("Near"));
	Handle<LODGroup> far = AddTo<LODGroup>(Make("Far"));
	near->AddLevel(0.5f).objects.push_back(part);
	far->AddLevel(0.05f);
	NextFrame();
	EXPECT_FALSE(Draws(renderer, ViewAt(10.0f)));

	near->EditLevel(0).objects.clear();
	far->EditLevel(0).objects.push_back(part);
	NextFrame();
	EXPECT_TRUE(Draws(renderer, ViewAt(10.0f)));
	near->EditLevel(0).objects.push_back(part);
	far->EditLevel(0).objects.clear();
	NextFrame();
	EXPECT_FALSE(Draws(renderer, ViewAt(10.0f)));
	Handle<MeshRenderer> second = AddTo<MeshRenderer>(part);
	NextFrame();
	EXPECT_FALSE(Draws(second, ViewAt(10.0f)));
	near->SetEnabled(false);
	Sync();
	NextFrame();
	EXPECT_EQ(MemberOf(Handle<Component>(renderer.Get())).group, LODMember::NO_GROUP);
	EXPECT_EQ(_set->ChooseLODs(ViewAt(10.0f)).culled, 0u);
}

TEST_F(RendererSetFixture, AnimatedFadesRunPerView) {
	Handle<SceneObject> fine = Make("Fine");
	Handle<SceneObject> coarse = Make("Coarse");
	Handle<MeshRenderer> renderer = AddTo<MeshRenderer>(fine);
	AddTo<MeshRenderer>(coarse);
	Handle<LODGroup> group = AddTo<LODGroup>(Make("Group"));
	group->AddLevel(0.5f).objects.push_back(fine);
	group->AddLevel(0.1f).objects.push_back(coarse);
	group->SetFadeMode(LODFadeMode::AnimatedCrossFade);
	group->SetCrossFadeDuration(1.0f);
	NextFrame();
	EXPECT_EQ(ChoiceOf(renderer, ViewAt(1.0f, 7, 10.0)).level, 0u);
	EXPECT_EQ(ChoiceOf(renderer, ViewAt(4.0f, 8, 10.0)).level, 1u);

	NextFrame();
	EXPECT_EQ(ChoiceOf(renderer, ViewAt(4.0f, 7, 10.0)).next, 1u);
	NextFrame();
	const LODChoice half = ChoiceOf(renderer, ViewAt(4.0f, 7, 10.5));
	EXPECT_EQ(half.level, 0u);
	EXPECT_EQ(half.next, 1u);
	EXPECT_NEAR(half.keep, 128, 1);
	EXPECT_TRUE(Same(ChoiceOf(renderer, ViewAt(1.0f, 7, 10.9)), half));
	EXPECT_TRUE(Same(ChoiceOf(renderer, ViewAt(4.0f, 8, 10.5)), LODChoice{1, LODChoice::NONE, 255}));
	EXPECT_TRUE(Same(ChoiceOf(renderer, ViewAt(4.0f)), LODChoice{1, LODChoice::NONE, 255}));

	group->SetEnabled(false);
	Sync();
	group->SetEnabled(true);
	Sync();
	NextFrame();
	EXPECT_TRUE(Same(ChoiceOf(renderer, ViewAt(4.0f, 7, 10.6)), LODChoice{1, LODChoice::NONE, 255}));
	NextFrame();
	EXPECT_EQ(ChoiceOf(renderer, ViewAt(20.0f, 7, 11.0)).level, 1u);
	NextFrame();
	EXPECT_NEAR(ChoiceOf(renderer, ViewAt(20.0f, 7, 11.25)).keep, 191, 1);
	for (u32 frame = 0; frame < 200; ++frame) {
		NextFrame();
	}
	EXPECT_EQ(ChoiceOf(renderer, ViewAt(20.0f, 7, 11.5)).level, LODChoice::NONE);

	AddIdleGroups(1);
	group->SetEnabled(false);
	Sync();
	const size_t bytes = MemoryManager::GetBytesForTag(MemTag::Graphics);
	for (u32 frame = 0; frame < 200; ++frame) {
		NextFrame();
		_set->ChooseLODs(ViewAt(20.0f, 7, 12.0));
	}
	EXPECT_LT(MemoryManager::GetBytesForTag(MemTag::Graphics), bytes);
}

TEST_F(RendererSetFixture, SetAndGroupsEndInEitherOrder) {
	Handle<SceneObject> part = Make("Part");
	Handle<MeshRenderer> renderer = AddTo<MeshRenderer>(part);
	Handle<LODGroup> loose = Make("Loose")->AddComponent<LODGroup>();
	loose->AddLevel(0.5f).objects.push_back(part);
	_set->AddGroup(*loose);
	NextFrame();
	EXPECT_FALSE(Draws(renderer, ViewAt(100.0f)));
	SceneSystem::Destroy(loose->GetOwner());
	NextFrame();
	EXPECT_TRUE(Draws(renderer, ViewAt(100.0f)));

	Handle<LODGroup> group = AddTo<LODGroup>(part);
	group->AddLevel(0.5f).objects.push_back(part);
	NextFrame();
	EXPECT_FALSE(Draws(renderer, ViewAt(100.0f)));
	_tracked.clear();
	_set.reset();
	_set.emplace();
	group->EditLevel(0).screenRelativeHeight = 0.1f;
	part->SetLocalPosition(Vec3(1.0f, 0.0f, 0.0f));
	_set->AddGroup(*group);
	_set->Add(renderer);
	NextFrame();
	EXPECT_TRUE(Draws(renderer, ViewAt(10.0f)));
	EXPECT_FALSE(Draws(renderer, ViewAt(100.0f)));
}

TEST_F(RendererSetFixture, TogglesAndSpawnsTakeNoMemory) {
	Handle<SceneObject> part = Make("Part");
	Handle<MeshRenderer> renderer = AddTo<MeshRenderer>(part);
	Handle<LODGroup> group = AddTo<LODGroup>(part);
	group->AddLevel(0.5f).objects.push_back(part);
	const auto toggle = [&](u32 times) {
		for (u32 i = 0; i < times; ++i) {
			group->SetEnabled(i % 2 != 0);
			renderer->SetEnabled(i % 3 != 0);
			group->EditLevel(0);
			part->SetLocalPosition(Vec3(static_cast<f32>(i), 0.0f, 0.0f));
			Sync();
		}
	};
	const auto spawn = [&](u32 times) {
		for (u32 i = 0; i < times; ++i) {
			Handle<SceneObject> passing = Make("Passing");
			AddTo<LODGroup>(passing)->AddLevel(0.5f).objects.push_back(passing);
			AddTo<MeshRenderer>(passing);
			NextFrame();
			SceneSystem::Destroy(passing);
			Sync();
			NextFrame();
		}
	};
	spawn(10);
	toggle(100);
	const size_t bytes = MemoryManager::GetBytesForTag(MemTag::Graphics);
	toggle(10000);
	EXPECT_LE(SceneInternal::GetMovedObjects().size(), 1u);
	EXPECT_EQ(MemoryManager::GetBytesForTag(MemTag::Graphics), bytes);
	spawn(500);
	toggle(100);
	EXPECT_EQ(MemoryManager::GetBytesForTag(MemTag::Graphics), bytes);
}

TEST_F(RendererSetFixture, RandomScenesMatchTheDefinition) {
	std::mt19937 random(20261227u);
	const auto pick = [&](u32 count) { return static_cast<u32>(random() % count); };
	const auto place = [&] { return Vec3(static_cast<f32>(pick(65)) - 32.0f, static_cast<f32>(pick(9)), static_cast<f32>(pick(65)) - 32.0f); };
	const auto scale = [&] {
		const f32 size = std::ldexp(1.0f, static_cast<i32>(pick(4)) - 1);
		return Vec3(size, size, size);
	};
	Handle<SceneObject> districts[3];
	for (Handle<SceneObject>& district : districts) {
		district = Make("District", {}, place());
	}
	std::vector<Prop> props;

	const auto addPart = [&](Prop& prop) {
		Handle<SceneObject> part = Make("Part", prop.root, Vec3(static_cast<f32>(pick(5)) - 2.0f, 0.0f, 0.5f * static_cast<f32>(pick(3))));
		part->SetLocalScale(scale());
		prop.parts.push_back(part);
		for (u32 count = pick(3); count > 0; --count) {
			switch (pick(4)) {
			case 0:
				AddTo<SkinnedMeshRenderer>(part);
				break;
			case 1:
				AddTo<SetProbeRenderer>(part);
				break;
			default:
				AddTo<MeshRenderer>(part);
				break;
			}
		}
	};
	const auto randomLevels = [&](const Prop& prop) {
		Vector<LODLevel> levels{GetMemoryResource(MemTag::Scene)};
		levels.resize(pick(7));
		for (LODLevel& level : levels) {
			level.screenRelativeHeight = static_cast<f32>(pick(64)) / 64.0f;
			level.fadeTransitionWidth = 0.5f * static_cast<f32>(pick(3));
		}
		for (const Handle<SceneObject>& part : prop.parts) {
			for (u32 lists = pick(3); lists > 0 && !levels.empty(); --lists) {
				levels[pick(static_cast<u32>(levels.size()))].objects.push_back(part);
			}
		}
		return levels;
	};
	const auto addProp = [&] {
		Prop& prop = props.emplace_back();
		prop.root = Make("Prop", districts[pick(3)], place());
		prop.root->SetLocalScale(scale());
		for (u32 count = pick(4); count > 0; --count) {
			addPart(prop);
		}
		prop.group = AddTo<LODGroup>(prop.root);
		prop.group->SetFadeMode(static_cast<LODFadeMode>(pick(3)));
		prop.group->SetLevels(randomLevels(prop));
	};
	const auto toggleRenderer = [&](const Prop& prop) {
		std::vector<Component*> on;
		for (const Tracked& tracked : _tracked) {
			if (!tracked.group && tracked.component->GetOwner()->GetParent() == prop.root) {
				on.push_back(tracked.component.Get());
			}
		}
		if (!on.empty()) {
			Component* chosen = on[pick(static_cast<u32>(on.size()))];
			chosen->SetEnabled(!chosen->IsEnabledSelf());
		}
	};
	const auto change = [&] {
		if (props.size() < 6 || pick(12) == 0) {
			addProp();
			return;
		}
		const u32 at = pick(static_cast<u32>(props.size()));
		Prop& prop = props[at];
		const u32 levels = prop.group->GetLevelCount();
		switch (pick(14)) {
		case 0:
			prop.root->SetLocalPosition(place());
			break;
		case 1:
			prop.root->SetLocalScale(scale());
			break;
		case 2:
			districts[pick(3)]->SetLocalPosition(place());
			break;
		case 3:
			prop.root->SetParent(districts[pick(3)], false);
			break;
		case 4:
			toggleRenderer(prop);
			break;
		case 5:
			if (!prop.parts.empty()) {
				Handle<SceneObject> part = prop.parts[pick(static_cast<u32>(prop.parts.size()))];
				part->SetActive(!part->IsActiveSelf());
			}
			break;
		case 6:
			prop.group->SetEnabled(!prop.group->IsEnabledSelf());
			break;
		case 7:
			prop.root->SetActive(!prop.root->IsActiveSelf());
			break;
		case 8:
			if (levels > 0) {
				prop.group->EditLevel(pick(levels)).screenRelativeHeight = static_cast<f32>(pick(64)) / 64.0f;
			}
			break;
		case 9:
			prop.group->SetLevels(randomLevels(prop));
			break;
		case 10:
			prop.group->SetFadeMode(static_cast<LODFadeMode>(pick(3)));
			break;
		case 11:
			addPart(prop);
			prop.group->AddLevel(static_cast<f32>(pick(64)) / 64.0f).objects.push_back(prop.parts.back());
			break;
		case 12:
			if (!prop.parts.empty()) {
				SceneSystem::Destroy(prop.parts.back());
				prop.parts.pop_back();
			}
			break;
		default:
			SceneSystem::Destroy(prop.root);
			props.erase(props.begin() + at);
			break;
		}
	};

	u32 shown = 0;
	u32 mixed = 0;
	for (u32 frame = 0; frame < 1500; ++frame) {
		for (u32 changes = pick(4); changes > 0; --changes) {
			change();
			Sync();
		}
		NextFrame();
		for (u64 view = 0; view < 3; ++view) {
			LODViewpoint from;
			from.origin = place();
			from.perspective = pick(4) != 0;
			from.scale = std::ldexp(1.0f, static_cast<i32>(pick(4)) - 1);
			from.view = view;
			from.now = 0.1 * static_cast<f64>(frame);
			from.finestLevel = pick(8) == 0 ? 1 + pick(2) : 0;
			from.crossFade = pick(16) != 0;
			ASSERT_NO_FATAL_FAILURE(CheckAll(from));
			for (const LODChoice& choice : _set->ChooseLODs(from).choices) {
				shown += choice.level != LODChoice::NONE ? 1u : 0u;
				mixed += choice.keep != 255 ? 1u : 0u;
			}
		}
	}
	EXPECT_GT(shown, 1000u);
	EXPECT_GT(mixed, 100u);
}

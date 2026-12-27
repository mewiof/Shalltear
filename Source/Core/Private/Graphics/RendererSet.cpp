#include "Graphics/RendererSet.h"

#include "Graphics/ShadowReuse.h"
#include "Graphics/Skinning.h"
#include "Scene/ObjectMoves.h"
#include "Scene/SceneInternal.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Matrix.h"

#include <algorithm>
#include <bit>
#include <utility>

namespace Shalltear::GraphicsInternal {

	namespace {

		constexpr u32 CHECK_ROUND_FRAMES = 64;
		constexpr u64 IDLE_VIEW_FRAMES = 120;

		constexpr u8 WORK_CHECK = 1u << 0;
		constexpr u8 WORK_MEASURE = 1u << 1;
		constexpr u8 WORK_PLACE = 1u << 2;
		constexpr u8 WORK_QUEUED = 1u << 3;

		u32& InsertOrGet(HashMap<u64, u32>& map, u64 key, u32 value) {
			return map.try_emplace(key, value).first->second;
		}

		u64 LevelsKeyOf(const LODGroup& group) {
			KeyMixer key;
			key.Add((static_cast<u64>(group.GetFadeMode()) << 32) | group.GetLevelCount());
			for (u32 i = 0; i < group.GetLevelCount(); ++i) {
				const LODLevel& level = group.GetLevel(i);
				key.Add((static_cast<u64>(std::bit_cast<u32>(level.screenRelativeHeight)) << 32) | std::bit_cast<u32>(level.fadeTransitionWidth));
				key.Add(level.objects.size());
				for (const Handle<SceneObject>& object : level.objects) {
					key.Add(object.GetInstanceId());
				}
			}
			return key.Get();
		}

		LODChoice FloorLOD(LODChoice choice, u32 levels, u32 finest) {
			if (finest == 0 || levels == 0) {
				return choice;
			}
			const u8 floor = static_cast<u8>(Math::Min(finest, levels - 1));
			auto lift = [floor](u8 level) { return level != LODChoice::NONE && level < floor ? floor : level; };
			choice.level = lift(choice.level);
			choice.next = lift(choice.next);
			if (choice.level == choice.next) {
				choice.next = LODChoice::NONE;
				choice.keep = 255;
			}
			return choice;
		}

	} // anonymous namespace

	LODStep LODStepOf(const LODGroup& group, u32 level) {
		const LODLevel& at = group.GetLevel(level);
		LODStep step;
		step.height = at.screenRelativeHeight;
		if (group.GetFadeMode() == LODFadeMode::CrossFade && at.fadeTransitionWidth > 0.0f) {
			const f32 above = level > 0 ? group.GetLevel(level - 1).screenRelativeHeight : 1.0f;
			step.band = Math::Clamp01(at.fadeTransitionWidth) * Math::Max(above - at.screenRelativeHeight, 0.0f);
		}
		return step;
	}

	u32 RendererSlots::Find(u64 key) const {
		const auto found = _slots.find(key);
		return found != _slots.end() ? found->second : NONE;
	}

	bool RendererSlots::AddKey(u64 key) {
		const u32 slot = Count();
		const bool added = InsertOrGet(_slots, key, slot) == slot;
		if (added) {
			_members.emplace_back();
		}
		return added;
	}

	u32 RendererSlots::RemoveKey(u64 key, u64 lastKey, LODMember& outMember) {
		const u32 slot = Find(key);
		if (slot == NONE) {
			return NONE;
		}
		outMember = _members[slot];
		_members[slot] = _members.back();
		_members.pop_back();
		_slots.find(lastKey)->second = slot;
		_slots.erase(key);
		return slot;
	}

	RendererSet::~RendererSet() {
		for (const LODRecord& record : _records) {
			if (LODGroup* group = record.group.Get()) {
				group->_renderers = nullptr;
			}
		}
	}

	void RendererSet::RendererAdded(bool added, u64 object) {
		const auto lister = added ? _groupListing.find(object) : _groupListing.end();
		if (lister != _groupListing.end()) {
			Queue(lister->second, WORK_MEASURE);
		}
	}

	void RendererSet::RendererRemoved(const LODMember& member) {
		if (member.group != LODMember::NO_GROUP) {
			Queue(member.group, WORK_MEASURE);
		}
	}

	void RendererSet::Add(Handle<MeshRenderer> renderer) {
		RendererAdded(_meshes.Add(renderer), renderer->GetOwner().GetInstanceId());
	}

	void RendererSet::Add(Handle<SkinnedMeshRenderer> renderer) {
		RendererAdded(_skinned.Add(renderer), renderer->GetOwner().GetInstanceId());
	}

	void RendererSet::Add(Handle<ProceduralRenderer> renderer) {
		RendererAdded(_procedural.Add(renderer), renderer->GetOwner().GetInstanceId());
	}

	void RendererSet::Add(InstanceBatch& batch) {
		RendererAdded(_batches.Add(&batch), batch.GetOwner().GetInstanceId());
	}

	void RendererSet::Remove(Handle<MeshRenderer> renderer) {
		RendererRemoved(_meshes.Remove(renderer));
	}

	void RendererSet::Remove(Handle<SkinnedMeshRenderer> renderer) {
		RendererRemoved(_skinned.Remove(renderer));
	}

	void RendererSet::Remove(Handle<ProceduralRenderer> renderer) {
		RendererRemoved(_procedural.Remove(renderer));
	}

	void RendererSet::Remove(InstanceBatch& batch) {
		RendererRemoved(_batches.Remove(&batch));
	}

	void RendererSet::AddGroup(LODGroup& group) {
		if (group._renderers) {
			return;
		}
		u32 index = static_cast<u32>(_records.size());
		if (_free.empty()) {
			_records.emplace_back();
			_places.emplace_back();
			_steps.emplace_back();
		} else {
			index = _free.back();
			_free.pop_back();
		}
		group._renderers = this;
		group._record = index;
		LODRecord& record = _records[index];
		record.group = Handle<LODGroup>(&group);
		record.owner = group.GetOwner().GetInstanceId();
		u32& first = InsertOrGet(_groupOn, record.owner, index);
		record.nextOnOwner = first == index ? NONE : std::exchange(first, index);
		for (FadingView& view : _fadingViews) {
			if (index < view.slots.size()) {
				view.slots[index] = {};
			}
		}
		Queue(index, WORK_MEASURE);
	}

	void RendererSet::RemoveGroup(LODGroup& group) {
		if (group._renderers != this) {
			return;
		}
		const u32 index = group._record;
		group._renderers = nullptr;
		Forget(index);
		LODRecord& record = _records[index];
		const auto first = _groupOn.find(record.owner);
		u32* at = &first->second;
		while (*at != index) {
			at = &_records[*at].nextOnOwner;
		}
		*at = record.nextOnOwner;
		if (first->second == NONE) {
			_groupOn.erase(first);
		}
		_animated -= _steps[index].animated ? 1u : 0u;
		record.group = {};
		record.work &= WORK_QUEUED;
		_places[index] = {};
		_steps[index] = {};
		_free.push_back(index);
	}

	void RendererSet::LevelsWritten(const LODGroup& group) {
		Queue(group._record, WORK_CHECK);
	}

	void RendererSet::Queue(u32 index, u8 work) {
		u8& queued = _records[index].work;
		if ((queued & WORK_QUEUED) == 0) {
			_queue.push_back(index);
		}
		queued |= work | WORK_QUEUED;
	}

	void RendererSet::UpdateLODs(std::span<const u64> movedObjects) {
		++_frame;
		if (_frame % CHECK_ROUND_FRAMES == 0) {
			std::erase_if(_fadingViews, [&](const FadingView& view) { return view.frame + IDLE_VIEW_FRAMES < _frame; });
		}
		for (u64 object : movedObjects) {
			const auto first = _groupOn.find(object);
			for (u32 index = first != _groupOn.end() ? first->second : NONE; index != NONE; index = _records[index].nextOnOwner) {
				Queue(index, WORK_PLACE);
			}
		}
		// damn LODLevel& may be written long after EditLevel
		const u32 count = static_cast<u32>(_records.size());
		for (u32 checked = 0; checked * CHECK_ROUND_FRAMES < count; ++checked) {
			_nextChecked = _nextChecked + 1 < count ? _nextChecked + 1 : 0;
			Queue(_nextChecked, WORK_CHECK);
		}
		for (u32 index : _queue) {
			Refresh(index);
		}
		_queue.clear();
	}

	void RendererSet::Refresh(u32 index) {
		const u8 work = std::exchange(_records[index].work, u8{0});
		const LODGroup* group = _records[index].group.Get();
		const SceneObject* owner = group ? group->GetOwner().Get() : nullptr;
		if (!owner) {
			return;
		}
		const bool measure = (work & WORK_MEASURE) != 0 || ((work & WORK_CHECK) != 0 && LevelsKeyOf(*group) != _records[index].levelsKey);
		if (measure) {
			Measure(index, *group, *owner);
		}
		if (measure || (work & WORK_PLACE) != 0) {
			Place(index, *owner);
		}
	}

	void RendererSet::Forget(u32 index) {
		LODRecord& record = _records[index];
		RendererSlots* const lists[] = {&_meshes, &_skinned, &_procedural, &_batches};
		for (u64 renderer : record.renderers) {
			for (RendererSlots* list : lists) {
				const u32 slot = list->Find(renderer);
				if (slot != NONE && list->Member(slot).group == index) {
					list->Member(slot) = {};
				}
			}
		}
		record.renderers.clear();
		for (u64 object : record.objects) {
			const auto lister = _groupListing.find(object);
			if (lister != _groupListing.end() && lister->second == index) {
				_groupListing.erase(lister);
			}
		}
		record.objects.clear();
	}

	void RendererSet::Measure(u32 index, const LODGroup& group, const SceneObject& owner) {
		Forget(index);
		LODRecord& record = _records[index];
		const Mat4 toLocal = owner.GetWorldMatrix().Inverse();
		AABB bounds = AABB::Empty();
		auto include = [&](const AABB& local, const SceneObject& space) __attribute__((noinline)) {
			if (local.IsValid()) {
				bounds.Encapsulate(local.Transformed(toLocal * space.GetWorldMatrix()));
			}
		};
		auto join = [&](RendererSlots& list, u64 renderer, u32 level) __attribute__((noinline)) {
			const u32 slot = list.Find(renderer);
			if (slot == NONE) {
				return false;
			}
			LODMember& member = list.Member(slot);
			if (member.group != index) {
				member = {0, index};
				record.renderers.push_back(renderer);
			}
			member.levels |= 1ull << level;
			return true;
		};

		LODSteps& steps = _steps[index];
		_animated -= steps.animated ? 1u : 0u;
		steps.count = group.GetLevelCount();
		steps.animated = group.GetFadeMode() == LODFadeMode::AnimatedCrossFade;
		_animated += steps.animated ? 1u : 0u;
		f32 lowest = std::numeric_limits<f32>::infinity();
		for (u32 level = 0; level < Math::Min(steps.count, LODChoice::MAX_LEVELS); ++level) {
			const LODStep step = LODStepOf(group, level);
			lowest = Math::Min(lowest, step.height);
			if (level < QUICK_LEVELS) {
				steps.steps[level] = step;
			}
			for (const Handle<SceneObject>& listed : group.GetLevel(level).objects) {
				if (listed.GetInstanceId() == 0) {
					continue;
				}
				if (u32& lister = InsertOrGet(_groupListing, listed.GetInstanceId(), NONE); lister != index) {
					lister = index;
					record.objects.push_back(listed.GetInstanceId());
				}
				SceneObject* object = listed.Get();
				if (!object) {
					continue;
				}
				for (const SceneInternalAccess::Slot& slot : SceneInternalAccess::ComponentsOf(*object)) {
					const u64 component = slot.ptr->GetInstanceId();
					if (join(_meshes, component, level)) {
						const MeshAsset* mesh = static_cast<const MeshRenderer*>(slot.ptr)->GetMesh().Get();
						include(mesh ? mesh->bounds : AABB::Empty(), *object);
					} else if (join(_skinned, component, level)) {
						const SkinnedMeshRenderer& skinned = *static_cast<const SkinnedMeshRenderer*>(slot.ptr);
						include(RestBounds(skinned), *PlacementOf(skinned));
					} else if (join(_batches, component, level)) {
						include(static_cast<const InstancedMeshRenderer*>(slot.ptr)->GetBounds(), *object);
					} else {
						join(_procedural, component, level);
					}
				}
			}
		}

		record.levelsKey = LevelsKeyOf(group);
		record.localSize = 0.0f;
		if (bounds.IsValid()) {
			const Vec3 extent = bounds.max - bounds.min;
			record.localCenter = bounds.Center();
			record.localSize = Math::Max(extent.x, Math::Max(extent.y, extent.z));
		}
		LODPlace& place = _places[index];
		place.lowest = steps.animated ? -std::numeric_limits<f32>::infinity() : lowest;
		place.renderers = 0;
		for (u64 renderer : record.renderers) {
			place.renderers += _procedural.Find(renderer) == NONE ? 1u : 0u;
		}
	}

	void RendererSet::Place(u32 index, const SceneObject& owner) {
		const LODRecord& record = _records[index];
		LODPlace& place = _places[index];
		const Mat4& world = owner.GetWorldMatrix();
		if (record.localSize > 0.0f) {
			const f32 scale = Math::Max(Vec3(world(0, 0), world(1, 0), world(2, 0)).Length(),
										Math::Max(Vec3(world(0, 1), world(1, 1), world(2, 1)).Length(),
												  Vec3(world(0, 2), world(1, 2), world(2, 2)).Length()));
			place.center = world.TransformPoint(record.localCenter);
			place.size = record.localSize * scale;
		} else {
			place.center = owner.GetWorldPosition();
			place.size = 1.0f;
		}
		SceneInternal::WatchMove(owner);
	}

	f32 RendererSet::HeightOf(const LODPlace& place, const LODViewpoint& from) {
		const f32 reach = from.perspective ? Math::Max(Vec3::Distance(from.origin, place.center), 1e-4f) : 1.0f;
		return place.size * from.scale / reach;
	}

	RendererSet::FadingView* RendererSet::FadesOf(const LODViewpoint& from) {
		if (_animated == 0 || from.view == 0 || !from.crossFade) {
			return nullptr;
		}
		auto view = std::find_if(_fadingViews.begin(), _fadingViews.end(), [&](const FadingView& entry) { return entry.view == from.view; });
		if (view == _fadingViews.end()) {
			_fadingViews.emplace_back();
			view = _fadingViews.end() - 1;
			view->view = from.view;
		}
		view->frame = _frame;
		if (view->slots.size() < _records.size()) {
			view->slots.resize(_records.size());
		}
		return &*view;
	}

	LODChoices RendererSet::ChooseLODs(const LODViewpoint& from) {
		if (_records.size() == _free.size()) {
			return {};
		}
		if (_chosenFrame != _frame || _chosenFrom != from) {
			_chosenFrame = _frame;
			_chosenFrom = from;
			_culled = 0;
			_choices.resize(_records.size());
			FadingView* fades = FadesOf(from);
			for (u32 i = 0; i < static_cast<u32>(_choices.size()); ++i) {
				const LODPlace& place = _places[i];
				const f32 height = HeightOf(place, from);
				const LODChoice choice = height < place.lowest ? LODChoice{} : Choose(i, height, from, fades);
				_choices[i] = choice;
				_culled += choice.level == LODChoice::NONE && choice.next == LODChoice::NONE ? place.renderers : 0u;
			}
		}
		return {{_choices.data(), _choices.size()}, _culled};
	}

	LODChoice RendererSet::ChooseLOD(u32 group, const LODViewpoint& from) {
		return Choose(group, HeightOf(_places[group], from), from, FadesOf(from));
	}

	LODChoice RendererSet::Choose(u32 index, f32 height, const LODViewpoint& from, FadingView* fades) {
		const LODSteps& steps = _steps[index];
		const bool quick = steps.count <= QUICK_LEVELS;
		LODChoice choice;
		if (quick) {
			choice = ChooseLODStep(height, steps.count, [&steps](u32 level) { return steps.steps[level]; });
		}
		if (fades && steps.animated) {
			FadeSlot& slot = fades->slots[index];
			const LODFadeState& fade = slot.fade;
			const bool steady = quick && fade.started && fade.from == fade.to && fade.to == choice.level;
			if (slot.frame != _frame) {
				const LODGroup* group = steady ? nullptr : _records[index].group.Get();
				slot.choice = group ? group->Choose(height, slot.fade, from.now) : choice;
				slot.frame = _frame;
			}
			choice = slot.choice;
		} else if (!quick) {
			const LODGroup* group = _records[index].group.Get();
			choice = group ? group->Choose(height) : choice;
		}
		if (!from.crossFade) {
			choice.next = LODChoice::NONE;
			choice.keep = 255;
		}
		return FloorLOD(choice, steps.count, from.finestLevel);
	}

} // namespace Shalltear::GraphicsInternal

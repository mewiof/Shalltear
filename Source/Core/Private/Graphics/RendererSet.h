#pragma once

#include "Graphics/InstanceBatchCache.h"
#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Graphics/LODGroup.h"
#include "Shalltear/Core/Graphics/MeshRenderer.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/SkinnedMeshRenderer.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <span>

namespace Shalltear::GraphicsInternal {

	struct LODStep {
		f32 height = 0.0f;
		f32 band = 0.0f;
	};

	LODStep LODStepOf(const LODGroup& group, u32 level);

	template <typename StepAt>
	LODChoice ChooseLODStep(f32 height, u32 count, StepAt&& stepAt) {
		count = Math::Min(count, LODChoice::MAX_LEVELS);
		u32 level = count;
		for (u32 at = count; at > 0; --at) {
			level = height < stepAt(at - 1).height ? level : at - 1;
		}
		LODChoice choice;
		if (level == count) {
			return choice;
		}
		choice.level = static_cast<u8>(level);
		const LODStep step = stepAt(level);
		if (step.band > 0.0f && height < step.height + step.band) {
			choice.keep = static_cast<u8>(std::lround(Math::Clamp01((height - step.height) / step.band) * 255.0f));
			choice.next = level + 1 < count ? static_cast<u8>(level + 1) : LODChoice::NONE;
		}
		return choice;
	}

	struct LODMember {
		static constexpr u32 NO_GROUP = ~0u;

		// 1 bit per level
		u64 levels = 0;
		u32 group = NO_GROUP;
	};

	struct LODViewpoint {
		Vec3 origin{};
		bool perspective = true;
		f32 scale = 1.0f;
		u64 view = 0;
		f64 now = 0.0;
		u32 finestLevel = 0;
		bool crossFade = true;

		bool operator==(const LODViewpoint&) const = default;
	};

	struct LODChoices {
		std::span<const LODChoice> choices;
		// renderers (not groups)
		u32 culled = 0;
	};

	template <typename T>
	u64 RendererKey(Handle<T> renderer) {
		return renderer.GetInstanceId();
	}

	// top bit = address
	inline u64 RendererKey(const InstanceBatch* batch) {
		const u64 renderer = InstanceBatchAccess::RendererOf(*batch);
		return renderer != 0 ? renderer : reinterpret_cast<uintptr_t>(batch) | (1ull << 63);
	}

	class SHALLTEAR_CORE_API RendererSlots {
	public:
		static constexpr u32 NONE = ~0u;

		u32 Find(u64 key) const;
		u32 Count() const { return static_cast<u32>(_members.size()); }
		std::span<const LODMember> Members() const { return {_members.data(), _members.size()}; }
		const LODMember& Member(u32 slot) const { return _members[slot]; }
		LODMember& Member(u32 slot) { return _members[slot]; }
	protected:
		bool AddKey(u64 key);
		// caller moves last entry into returned slot
		u32 RemoveKey(u64 key, u64 lastKey, LODMember& outMember);
	private:
		Vector<LODMember> _members{GetMemoryResource(MemTag::Graphics)};
		HashMap<u64, u32> _slots{GetMemoryResource(MemTag::Graphics)};
	};

	template <typename Entry>
	class RendererList : public RendererSlots {
	public:
		bool Add(Entry entry) {
			const bool added = AddKey(RendererKey(entry));
			if (added) {
				_entries.push_back(entry);
			}
			return added;
		}

		LODMember Remove(Entry entry) {
			LODMember member;
			const u32 slot = _entries.empty() ? NONE : RemoveKey(RendererKey(entry), RendererKey(_entries.back()), member);
			if (slot != NONE) {
				_entries[slot] = _entries.back();
				_entries.pop_back();
			}
			return member;
		}

		const Vector<Entry>& Entries() const { return _entries; }
	private:
		Vector<Entry> _entries{GetMemoryResource(MemTag::Graphics)};
	};

	class SHALLTEAR_CORE_API RendererSet {
	public:
		RendererSet() = default;
		~RendererSet();
		RendererSet(const RendererSet&) = delete;
		RendererSet& operator=(const RendererSet&) = delete;

		void Add(Handle<MeshRenderer> renderer);
		void Add(Handle<SkinnedMeshRenderer> renderer);
		void Add(Handle<ProceduralRenderer> renderer);
		void Add(InstanceBatch& batch);
		void Remove(Handle<MeshRenderer> renderer);
		void Remove(Handle<SkinnedMeshRenderer> renderer);
		void Remove(Handle<ProceduralRenderer> renderer);
		void Remove(InstanceBatch& batch);

		const RendererList<Handle<MeshRenderer>>& Meshes() const { return _meshes; }
		const RendererList<Handle<SkinnedMeshRenderer>>& Skinned() const { return _skinned; }
		const RendererList<Handle<ProceduralRenderer>>& Procedural() const { return _procedural; }
		const RendererList<InstanceBatch*>& Batches() const { return _batches; }

		void AddGroup(LODGroup& group);
		void RemoveGroup(LODGroup& group);
		void LevelsWritten(const LODGroup& group);

		void UpdateLODs(std::span<const u64> movedObjects);

		// valid until next call
		LODChoices ChooseLODs(const LODViewpoint& from);
		LODChoice ChooseLOD(u32 group, const LODViewpoint& from);
	private:
		static constexpr u32 NONE = RendererSlots::NONE;
		static constexpr u32 QUICK_LEVELS = 4;

		struct LODRecord {
			Handle<LODGroup> group;
			u64 owner = 0;
			u32 nextOnOwner = NONE;
			u8 work = 0;
			f32 localSize = 0.0f;
			Vec3 localCenter{};
			u64 levelsKey = 0;
			Vector<u64> objects{GetMemoryResource(MemTag::Graphics)};
			Vector<u64> renderers{GetMemoryResource(MemTag::Graphics)};
		};

		struct LODPlace {
			Vec3 center{};
			f32 size = 1.0f;
			f32 lowest = std::numeric_limits<f32>::infinity();
			u32 renderers = 0;
		};

		struct LODSteps {
			LODStep steps[QUICK_LEVELS];
			u32 count = 0;
			bool animated = false;
		};

		struct FadeSlot {
			LODFadeState fade;
			LODChoice choice;
			u64 frame = 0;
		};

		struct FadingView {
			u64 view = 0;
			u64 frame = 0;
			Vector<FadeSlot> slots{GetMemoryResource(MemTag::Graphics)};
		};

		void RendererAdded(bool added, u64 object);
		void RendererRemoved(const LODMember& member);

		[[gnu::noinline]] void Queue(u32 index, u8 work);
		void Forget(u32 index);
		void Refresh(u32 index);
		void Measure(u32 index, const LODGroup& group, const SceneObject& owner);
		void Place(u32 index, const SceneObject& owner);

		static f32 HeightOf(const LODPlace& place, const LODViewpoint& from);
		FadingView* FadesOf(const LODViewpoint& from);
		LODChoice Choose(u32 index, f32 height, const LODViewpoint& from, FadingView* fades);

		RendererList<Handle<MeshRenderer>> _meshes;
		RendererList<Handle<SkinnedMeshRenderer>> _skinned;
		RendererList<Handle<ProceduralRenderer>> _procedural;
		RendererList<InstanceBatch*> _batches;

		Vector<LODRecord> _records{GetMemoryResource(MemTag::Graphics)};
		Vector<LODPlace> _places{GetMemoryResource(MemTag::Graphics)};
		Vector<LODSteps> _steps{GetMemoryResource(MemTag::Graphics)};
		Vector<u32> _queue{GetMemoryResource(MemTag::Graphics)};
		Vector<u32> _free{GetMemoryResource(MemTag::Graphics)};
		HashMap<u64, u32> _groupOn{GetMemoryResource(MemTag::Graphics)};
		HashMap<u64, u32> _groupListing{GetMemoryResource(MemTag::Graphics)};
		Vector<FadingView> _fadingViews{GetMemoryResource(MemTag::Graphics)};
		u32 _animated = 0;
		u64 _frame = 0;
		u32 _nextChecked = 0;

		Vector<LODChoice> _choices{GetMemoryResource(MemTag::Graphics)};
		LODViewpoint _chosenFrom;
		u64 _chosenFrame = 0;
		u32 _culled = 0;
	};

} // namespace Shalltear::GraphicsInternal

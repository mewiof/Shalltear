#include "Shalltear/Core/Graphics/LODGroup.h"

#include "Graphics/RendererSet.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Math/MathUtil.h"

#include <cmath>

namespace Shalltear {

	LODGroup::~LODGroup() {
		if (_renderers) {
			_renderers->RemoveGroup(*this);
		}
	}

	void LODGroup::SyncFields(void* group, FieldSync phase) {
		if (phase == FieldSync::AfterWrite) {
			static_cast<const LODGroup*>(group)->LevelsWritten();
		}
	}

	void LODGroup::LevelsWritten() const {
		if (_renderers) {
			_renderers->LevelsWritten(*this);
		}
	}

	LODLevel& LODGroup::EditLevel(u32 index) {
		LevelsWritten();
		return _levels[index];
	}

	void LODGroup::SetLevels(Vector<LODLevel> levels) {
		LevelsWritten();
		_levels = std::move(levels);
	}

	LODLevel& LODGroup::AddLevel(f32 screenRelativeHeight) {
		LevelsWritten();
		LODLevel& level = _levels.emplace_back();
		level.screenRelativeHeight = screenRelativeHeight;
		return level;
	}

	void LODGroup::SetFadeMode(LODFadeMode mode) {
		LevelsWritten();
		_fadeMode = mode;
	}

	LODChoice LODGroup::Choose(f32 screenRelativeHeight) const {
		return GraphicsInternal::ChooseLODStep(screenRelativeHeight, GetLevelCount(),
											   [&](u32 level) { return GraphicsInternal::LODStepOf(*this, level); });
	}

	LODChoice LODGroup::Choose(f32 screenRelativeHeight, LODFadeState& state, f64 now) const {
		LODChoice choice = Choose(screenRelativeHeight);
		if (_fadeMode != LODFadeMode::AnimatedCrossFade) {
			return choice;
		}
		const u8 target = choice.level;
		const f64 duration = Math::Max(_crossFadeDuration, 0.001f);
		if (!state.started) {
			state = {target, target, true, now - duration};
			return choice;
		}
		f64 progress = Math::Clamp((now - state.start) / duration, 0.0, 1.0);
		if (target != state.to) {
			if (target == state.from && progress < 1.0) {
				state.from = state.to;
				progress = 1.0 - progress;
				state.start = now - progress * duration;
			} else {
				state.from = progress >= 0.5 ? state.to : state.from;
				state.start = now;
				progress = 0.0;
			}
			state.to = target;
		}
		if (progress >= 1.0 || state.from == state.to) {
			state.from = state.to;
			return {state.to, LODChoice::NONE, 255};
		}
		choice.level = state.from;
		choice.next = state.to;
		choice.keep = static_cast<u8>(std::lround((1.0 - progress) * 255.0));
		return choice;
	}

	void LODGroup::OnEnable() {
		RenderSystem::RegisterLODGroup(Handle<LODGroup>(this));
	}

	void LODGroup::OnDisable() {
		RenderSystem::UnregisterLODGroup(Handle<LODGroup>(this));
	}

} // namespace Shalltear

SLT_REGISTER_TYPE(Shalltear::LODGroup)

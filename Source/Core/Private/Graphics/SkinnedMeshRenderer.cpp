#include "Shalltear/Core/Graphics/SkinnedMeshRenderer.h"

#include "Shalltear/Core/Graphics/RenderSystem.h"

#include "Graphics/Skinning.h"

namespace Shalltear {

	SkinnedMeshRenderer::~SkinnedMeshRenderer() = default;

	AABB SkinnedMeshRenderer::GetWorldBounds() const {
		const AABB rest = GraphicsInternal::RestBounds(*this);
		const SceneObject* placement = GraphicsInternal::PlacementOf(*this);
		return rest.IsValid() && placement ? rest.Transformed(placement->GetWorldMatrix()) : AABB::Empty();
	}

	void SkinnedMeshRenderer::OnEnable() {
		RenderSystem::RegisterSkinnedMeshRenderer(Handle<SkinnedMeshRenderer>(this));
	}

	void SkinnedMeshRenderer::OnDisable() {
		RenderSystem::UnregisterSkinnedMeshRenderer(Handle<SkinnedMeshRenderer>(this));
	}

} // namespace Shalltear

SLT_REGISTER_TYPE(Shalltear::SkinnedMeshRenderer)

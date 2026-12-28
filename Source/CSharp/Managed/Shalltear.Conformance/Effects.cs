using System.Collections.Generic;

using Shalltear.Interop;

namespace Shalltear.Conformance;

static class EffectTests {
	static void Retire(SceneObject used) {
		used.SetActive(false);
		used.Destroy();
	}

	static void FoundByBase<T>()
		where T : ProceduralRenderer {
		SceneObject owner = SceneSystem.CreateObject("Drawn");
		T renderer = owner.AddComponent<T>();
		Check.Same<ProceduralRenderer>(renderer, owner.GetComponent<ProceduralRenderer>());
		renderer.RenderingLayerMask = 6u;
		Check.Equal(6u, renderer.RenderingLayerMask);
		Retire(owner);
	}

	[ConformanceTest]
	internal static void EffectRenderersShareBase() {
		FoundByBase<LineRenderer>();
		FoundByBase<TrailRenderer>();
		FoundByBase<VisualEffect>();
	}

	[ConformanceTest]
	internal static void EffectBindersShareBase() {
		SceneObject owner = SceneSystem.CreateObject("Bound");
		VisualEffectBinder[] made = [
			owner.AddComponent<VisualEffectPositionBinder>(),
			owner.AddComponent<VisualEffectPreviousPositionBinder>(),
			owner.AddComponent<VisualEffectVelocityBinder>(),
			owner.AddComponent<VisualEffectTransformBinder>(),
			owner.AddComponent<VisualEffectEnabledBinder>(),
		];
		List<VisualEffectBinder> found = new();
		owner.GetComponents(found);
		Check.Equal(made.Length, found.Count);
		for (int index = 0; index < made.Length; ++index) {
			Check.Same(made[index], found[index]);
		}
		Retire(owner);
	}
}

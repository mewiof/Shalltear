using System.Collections.Generic;

using Shalltear.Interop;

namespace Shalltear.Conformance;

sealed class PassHolder : Behavior {
	public RenderPass? pass;
	public List<RenderPass> passes = new();
}

static class PassTests {
	static readonly string[] _kinds = ["FullScreenPass", "ObjectPass", "PostProcessPass", "AmbientOcclusionPass", "LensFlarePass"];

	static bool Gone(EngineObject? value) {
		return value == null;
	}

	static RenderPass[] MakeEach() {
		RenderPass[] made = new RenderPass[_kinds.Length];
		for (int index = 0; index < made.Length; ++index) {
			RenderPass? pass = ObjectCache.Find<RenderPass>(BindingProbe.MakeAsset(_kinds[index]));
			Check.True(!Gone(pass), _kinds[index] + " is a RenderPass");
			made[index] = pass!;
		}
		return made;
	}

	static void Free(RenderPass[] made) {
		foreach (RenderPass pass in made) {
			BindingProbe.FreeAsset(pass._id);
		}
	}

	static void Retire(SceneObject used) {
		used.SetActive(false);
		used.Destroy();
	}

	[ConformanceTest]
	internal static void CameraTakesEnginePasses() {
		SceneObject eye = SceneSystem.CreateObject("PassEye");
		Camera camera = eye.AddComponent<Camera>();
		RenderPass[] made = MakeEach();
		for (int slot = 0; slot < made.Length; ++slot) {
			camera.SetPass(slot, made[slot]);
		}
		Check.Equal((uint)made.Length, camera.PassCount);
		for (int slot = 0; slot < made.Length; ++slot) {
			Check.Same(made[slot], camera.GetPass(slot));
		}

		camera.SetPass(2, null);
		Check.True(Gone(camera.GetPass(2)), "slot cleared");
		camera.SetPass(2, (PostProcessPass)made[2]);
		Check.Same(made[2], camera.GetPass(2));
		Check.True(made[0] is FullScreenPass && made[1] is ObjectPass && made[3] is AmbientOcclusionPass && made[4] is LensFlarePass, "engine classes");
		Retire(eye);
		Free(made);
	}

	[ConformanceTest]
	internal static void ViewTakesEnginePasses() {
		RenderPass[] made = MakeEach();
		using ViewDesc view = new();
		view.Passes = made;
		RenderPass[] read = view.Passes;
		Check.Equal(made.Length, read.Length);
		for (int index = 0; index < made.Length; ++index) {
			Check.Same(made[index], read[index]);
		}
		view.Passes = new PostProcessPass[] { (PostProcessPass)made[2] };
		Check.Same(made[2], view.Passes[0]);
		Free(made);
	}

	[ConformanceTest]
	internal static void EnginePassHasBaseMembers() {
		RenderPass[] made = MakeEach();
		PostProcessPass post = (PostProcessPass)made[2];
		Check.Equal(PassPoint.Post, post.Point);
		Check.Equal(PassRequests.SceneColor, post.Requests);
		post.Point = PassPoint.BeforePost;
		post.Position = FrameStagePosition.Late;
		Check.Equal(PassPoint.BeforePost, post.Point);
		Check.Equal(FrameStagePosition.Late, post.Position);
		Free(made);
	}

	[ConformanceTest]
	internal static void ScriptPassSkipsView() {
		TypeInfo type = RenderPassProxy.Register(
			"Conformance.SkippingPass",
			static pass => pass.SetDeclarePlan(static plan => {
				if (plan.CameraPosition.y > 10.0f) {
					plan.Skip();
				}
			}),
			null)!;
		EngineObject? made = TypeRegistry.CreateObjectInstance(type, MemTag.Scripting);
		RenderPass pass = (RenderPass)made!;
		using PassPlan low = PassPlan.Create(new Vec2I(64, 64), new Vec3(0.0f, 1.0f, 0.0f));
		using PassPlan high = PassPlan.Create(new Vec2I(64, 64), new Vec3(0.0f, 20.0f, 0.0f));
		pass.DeclarePlan(low);
		pass.DeclarePlan(high);
		Check.True(!low.IsSkipped, "drawn from below");
		Check.True(high.IsSkipped, "skipped from above");
		TypeRegistry.DestroyObjectInstance(made);
	}

	[ConformanceTest]
	internal static void PassFieldTakesEnginePass() {
		RenderPass grade = AssetDatabase.Load<RenderPass>("project://Assets/Grade.slpass")!;
		Check.True(grade is PostProcessPass, "loaded by the base class");
		SceneObject source = SceneSystem.CreateObject("Holder");
		PassHolder holder = source.AddComponent<PassHolder>();
		holder.pass = grade;
		holder.passes.Add(grade);

		SceneObject copy = SceneSystem.Instantiate(source);
		PassHolder copied = copy.GetComponent<PassHolder>()!;
		Check.Same(grade, copied.pass);
		Check.Equal(1, copied.passes.Count);
		Check.Same(grade, copied.passes[0]);
		Retire(source);
		Retire(copy);
		AssetDatabase.Unload(grade);
	}
}

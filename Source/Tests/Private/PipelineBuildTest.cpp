#include "TestsPCH.h"

#include "Graphics/GraphicsSettings.h"
#include "Graphics/PipelineBuilds.h"

#include "ShadingHarness.h"

#include "Shalltear/Core/Graphics/LODGroup.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Scene/SceneLoadOperation.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

using namespace Shalltear;
using ShadingTest::MaterialReadbackFixture;

namespace {

	constexpr Vec2I ViewSize{128, 96};
	constexpr i32 BUILD_FRAMES = 4;
	constexpr u32 SEEN_PIXELS = 200;

	struct Shot {
		Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
		Vec2I size{};
	};

	u32 Differing(const Shot& a, const Shot& b, i32 tolerance = 3) {
		if (a.pixels.size() != b.pixels.size() || a.pixels.empty()) {
			return ~0u;
		}
		u32 count = 0;
		for (size_t at = 0; at + 3 < a.pixels.size(); at += 4) {
			i32 worst = 0;
			for (size_t channel = 0; channel < 3; ++channel) {
				worst = std::max(worst, std::abs(static_cast<i32>(a.pixels[at + channel]) - static_cast<i32>(b.pixels[at + channel])));
			}
			count += worst > tolerance ? 1u : 0u;
		}
		return count;
	}

	class PipelineBuildFixture : public MaterialReadbackFixture {
	protected:
		Handle<Scene> _scene;
		Handle<MeshAsset> _cube;
		Guid _unlit;
		Guid _lit;
		std::vector<ViewTargetId> _targets;
		std::vector<Handle<MaterialAsset>> _instances;
		Vec3 _eye{0.0f, 3.0f, -7.0f};
		Vec3 _at{0.0f, 0.0f, 0.0f};

		str ProjectSettingsDocument() const override { return "[Graphics]\n"; }

		void TearDown() override {
			for (const ViewTargetId target : _targets) {
				RenderSystem::DestroyViewTarget(target);
			}
			if (_scene.IsValid()) {
				SceneSystem::UnloadScene(_scene);
				SceneSystem::EndFrame();
			}
			for (const Handle<MaterialAsset>& instance : _instances) {
				MaterialAsset::DestroyInstance(instance);
			}
			_instances.clear();
			MaterialReadbackFixture::TearDown();
			GraphicsInternal::SetPipelineBuildFrames(0);
		}

		void Open() {
			if (!RenderSystem::IsRenderingAvailable()) {
				GTEST_SKIP() << "no Vulkan device available";
			}
			_cube = Handle<MeshAsset>(static_cast<MeshAsset*>(AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Cube)))));
			Asset* unlit = AssetDatabase::LoadAsset(Path("engine://Shaders/Unlit.hlsl"));
			Asset* lit = AssetDatabase::LoadAsset(Path("engine://Shaders/Lit.hlsl"));
			ASSERT_TRUE(_cube && unlit && lit);
			_unlit = unlit->assetId;
			_lit = lit->assetId;
			_scene = SceneSystem::CreateScene("Builds");
			MakeTarget();
		}

		ViewTargetId MakeTarget() {
			_targets.push_back(RenderSystem::CreateViewTarget(ViewSize));
			return _targets.back();
		}

		Handle<MaterialAsset> Material(const char* name, const Guid& shader, const Color& color) {
			MaterialAsset* material = LoadMaterial(name, shader, "");
			if (material) {
				material->SetColor("baseColor", color);
			}
			return Handle<MaterialAsset>(material);
		}

		Handle<MaterialAsset> Instance(const Handle<MaterialAsset>& source, RHI::CullMode cull) {
			_instances.push_back(MaterialAsset::CreateInstance(source));
			_instances.back()->cull = cull;
			return _instances.back();
		}

		Handle<MeshRenderer> AddBox(const Vec3& position, const Vec3& scale, const Handle<MaterialAsset>& material) {
			Handle<SceneObject> object = SceneSystem::CreateObject("Box", _scene);
			object->SetLocalPosition(position);
			object->SetLocalScale(scale);
			Handle<MeshRenderer> renderer = object->AddComponent<MeshRenderer>();
			renderer->SetMesh(_cube);
			renderer->SetMaterial(0, material);
			return renderer;
		}

		void AddSun() {
			Handle<SceneObject> object = SceneSystem::CreateObject("Sun", _scene);
			object->SetLocalRotation(Quat::FromEuler(Vec3(40.0f, 60.0f, 0.0f)));
			Handle<Light> sun = object->AddComponent<Light>();
			sun->SetLightType(LightType::Directional);
			sun->SetIntensity(1.0f);
			sun->SetCastShadows(true);
		}

		void AddLamp() {
			Handle<SceneObject> object = SceneSystem::CreateObject("Lamp", _scene);
			object->SetLocalPosition(Vec3(0.0f, 6.0f, 0.0f));
			object->SetLocalRotation(Quat::FromEuler(Vec3(90.0f, 0.0f, 0.0f)));
			Handle<Light> lamp = object->AddComponent<Light>();
			lamp->SetLightType(LightType::Spot);
			lamp->SetSpotAngleDeg(80.0f);
			lamp->SetRange(20.0f);
			lamp->SetIntensity(40.0f);
			lamp->SetCastShadows(true);
		}

		GraphicsProfile* UseProfile() {
			const Guid id = AssetDatabase::CreateAsset(Path("project://Quality.slprofile"), StringHash("GraphicsProfile"));
			GraphicsSettings* settings = Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
			if (!settings) {
				return nullptr;
			}
			settings->qualityProfiles = id.ToString();
			settings->qualityLevel = 0;
			Settings::NotifyChanged("Graphics", "qualityLevel");
			return static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(id));
		}

		Handle<Environment> AddSky(const Handle<MaterialAsset>& material) {
			const Handle<Environment> environment = SceneSystem::CreateObject("Environment", _scene)->AddComponent<Environment>();
			environment->SetSkyMode(SkyMode::Material);
			environment->SetSkyMaterial(material);
			return environment;
		}

		ShaderAsset* ColorSky() {
			WriteProjectFile("ColorSky.hlsl",
							 "#pragma shalltear_template sky\n"
							 "#pragma shalltear_keyword GREEN\n"
							 "#pragma shalltear_keyword BLUE\n"
							 "void ShalltearSkyFunction(ShalltearSkyInput input, inout ShalltearSkyOutput sky) {\n"
							 "#if defined(BLUE)\n"
							 "\tsky.color = float3(0, 0, 1);\n"
							 "#elif defined(GREEN)\n"
							 "\tsky.color = float3(0, 1, 0);\n"
							 "#else\n"
							 "\tsky.color = float3(1, 0, 0);\n"
							 "#endif\n"
							 "}\n");
			return static_cast<ShaderAsset*>(AssetDatabase::LoadAsset(Path("project://ColorSky.hlsl")));
		}

		void Frame(bool capture = false) {
			SceneSystem::EndFrame();
			ViewDesc desc;
			desc.radianceCapture = capture;
			desc.view = Mat4::LookAt(_eye, _at);
			desc.projection = Mat4::PerspectiveReverseZ(55.0f, static_cast<f32>(ViewSize.x) / static_cast<f32>(ViewSize.y), 0.1f, 100.0f);
			desc.cameraPosition = _eye;
			desc.clearColor = Color(0.2f, 0.3f, 0.5f, 1.0f);
			RenderSystem::SubmitView(_targets.back(), desc);
			RenderSystem::RenderAll();
		}

		Shot Read() {
			Shot shot;
			EXPECT_TRUE(RenderSystem::ReadbackViewTarget(_targets.back(), shot.pixels, shot.size));
			return shot;
		}

		Shot Draw(bool capture = false) {
			Frame(capture);
			return Read();
		}

		void SettleLooks() {
			Settle();
			for (u32 frame = 0; frame < 16; ++frame) {
				Frame();
			}
		}

		u32 Settle() {
			const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(30);
			u32 frames = 0;
			while (RenderSystem::GetPendingPipelineCount() > 0 && std::chrono::steady_clock::now() < limit) {
				Frame();
				++frames;
			}
			EXPECT_EQ(RenderSystem::GetPendingPipelineCount(), 0u) << "after " << frames << " frames";
			return frames;
		}

		static void BuildInBackground(i32 frames = BUILD_FRAMES) { GraphicsInternal::SetPipelineBuildFrames(frames); }
	};

	class PipelineLoadFixture : public PipelineBuildFixture {
	protected:
		void SetUp() override {
			BuildInBackground();
			PipelineBuildFixture::SetUp();
			JobSystem::Initialize();
		}

		void TearDown() override {
			PipelineBuildFixture::TearDown();
			JobSystem::Terminate();
		}

		void SaveWorld() {
			const Handle<MaterialAsset> material = Material("World.mat", _unlit, Color::White());
			AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), material);
			ASSERT_TRUE(SceneSystem::SaveScene(_scene, Path("project://World.scene")));
			SceneSystem::UnloadScene(_scene);
			SceneSystem::EndFrame();
			AssetDatabase::UnloadAsset(material.Get());
			AssetDatabase::CollectGarbage();
			_scene = SceneSystem::CreateScene("Empty");
		}
	};

} // namespace

TEST_F(PipelineBuildFixture, FramesGoOnWhileDrawsWait) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	const Shot empty = Draw();
	EXPECT_EQ(RenderSystem::GetPendingPipelineCount(), 0u);
	BuildInBackground();
	AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), Material("Red.mat", _unlit, Color(0.9f, 0.1f, 0.1f, 1.0f)));
	for (i32 frame = 0; frame < BUILD_FRAMES; ++frame) {
		EXPECT_EQ(Differing(Draw(), empty), 0u) << "frame " << frame;
		EXPECT_GT(RenderSystem::GetPendingPipelineCount(), 0u) << "frame " << frame;
	}
	Settle();
	const Shot built = Draw();
	EXPECT_GT(Differing(built, empty), SEEN_PIXELS);
	MakeTarget();
	BuildInBackground(0);
	EXPECT_EQ(Differing(Draw(), built, 0), 0u);
}

TEST_F(PipelineBuildFixture, LastLookDrawsUntilNextIsBuilt) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	const Handle<MaterialAsset> material = Instance(Material("Red.mat", _unlit, Color(0.9f, 0.1f, 0.1f, 1.0f)), RHI::CullMode::Back);
	const Shot empty = Draw();
	BuildInBackground();
	AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), material);
	Frame();
	SettleLooks();
	const Shot built = Draw();
	ASSERT_GT(Differing(built, empty), SEEN_PIXELS);
	material->cull = RHI::CullMode::Off;
	EXPECT_EQ(Differing(Draw(), built), 0u);
	EXPECT_GT(RenderSystem::GetPendingPipelineCount(), 0u);
	Settle();
	EXPECT_EQ(Differing(Draw(), built), 0u);
}

TEST_F(PipelineBuildFixture, ChangedSkyDrawsItsLastLook) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "no shader compiler";
	}
	ShaderAsset* shader = ColorSky();
	ASSERT_TRUE(shader);
	const Handle<MaterialAsset> material(LoadMaterial("Sky.mat", shader->assetId, ""));
	ASSERT_TRUE(material.IsValid());
	const Shot empty = Draw();
	AddSky(material);
	BuildInBackground();
	Frame();
	SettleLooks();
	Shot built = Draw();
	ASSERT_GT(Differing(built, empty), SEEN_PIXELS);
	for (const str& color : {str("GREEN"), str("BLUE")}) {
		shader->GetOrCompileVariant({&color, 1});
		material->SetKeywords({&color, 1});
		EXPECT_EQ(Differing(Draw(), built), 0u) << color;
		EXPECT_GT(RenderSystem::GetPendingPipelineCount(), 0u) << color;
		SettleLooks();
		const Shot changed = Draw();
		EXPECT_GT(Differing(changed, built), SEEN_PIXELS) << color;
		built = changed;
	}
}

TEST_F(PipelineBuildFixture, BlendedSkyWaitsForItsBlend) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "no shader compiler";
	}
	ShaderAsset* shader = ColorSky();
	ASSERT_TRUE(shader);
	const str green = "GREEN";
	shader->GetOrCompileVariant({&green, 1});
	BuildInBackground();
	const Handle<MaterialAsset> below(LoadMaterial("Red.mat", shader->assetId, ""));
	const Handle<MaterialAsset> above(LoadMaterial("Green.mat", shader->assetId, "\t\"keywords\": [\"GREEN\"]"));
	ASSERT_TRUE(below.IsValid() && above.IsValid());
	AddSky(below);
	Frame();
	SettleLooks();
	const Shot alone = Draw();
	const Handle<Environment> blended = AddSky(above);
	blended->SetPriority(1.0f);
	blended->SetWeight(0.5f);
	EXPECT_EQ(Differing(Draw(), alone), 0u);
	EXPECT_GT(RenderSystem::GetPendingPipelineCount(), 0u);
	Settle();
	EXPECT_GT(Differing(Draw(), alone), SEEN_PIXELS);
}

TEST_F(PipelineBuildFixture, ReloadDropsQueuedPipelines) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "no shader compiler";
	}
	const auto write = [this](const char* color) {
		WriteProjectFile("Flat.hlsl",
						 str("#pragma shalltear_template unlit\n"
							 "void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
							 "\tsurface.baseColor = float3(") +
							 color + ");\n}\n");
	};
	write("1, 0, 0");
	Asset* shader = AssetDatabase::LoadAsset(Path("project://Flat.hlsl"));
	ASSERT_TRUE(shader);
	const Shot empty = Draw();
	BuildInBackground();
	AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), Handle<MaterialAsset>(LoadMaterial("Flat.mat", shader->assetId, "")));
	for (const char* color : {"0, 1, 0", "0, 0, 1"}) {
		Frame();
		EXPECT_GT(RenderSystem::GetPendingPipelineCount(), 0u) << color;
		write(color);
		RenderSystem::NotifyShaderFileChanged(str((_root / "Flat.hlsl").generic_string()));
		Frame();
	}
	Settle();
	const Shot built = Draw();
	EXPECT_GT(Differing(built, empty), SEEN_PIXELS);
	MakeTarget();
	BuildInBackground(0);
	EXPECT_EQ(Differing(Draw(), built, 0), 0u);
}

TEST_F(PipelineBuildFixture, FadingLevelDrawsWithoutItsFade) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	BuildInBackground();
	AddBox(Vec3(-3.0f, 0.5f, 0.0f), Vec3(1.0f, 1.0f, 1.0f), Material("Red.mat", _unlit, Color(0.9f, 0.1f, 0.1f, 1.0f)));
	Frame();
	Settle();
	const Handle<MaterialAsset> blue = Material("Blue.mat", _unlit, Color(0.1f, 0.1f, 0.9f, 1.0f));
	Settle();
	const Shot alone = Draw();
	const Handle<MeshRenderer> box = AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), blue);
	const Handle<LODGroup> group = SceneSystem::CreateObject("Group", _scene)->AddComponent<LODGroup>();
	group->SetFadeMode(LODFadeMode::CrossFade);
	LODLevel& level = group->AddLevel(0.05f);
	level.fadeTransitionWidth = 1.0f;
	level.objects.push_back(box->GetOwner());
	const Shot whole = Draw();
	EXPECT_GT(RenderSystem::GetPendingPipelineCount(), 0u);
	EXPECT_GT(Differing(whole, alone), SEEN_PIXELS);
	Settle();
	const Shot faded = Draw();
	EXPECT_GT(Differing(faded, whole), 20u);
	EXPECT_GT(Differing(faded, alone), 20u);
}

TEST_F(PipelineBuildFixture, ShadowArrivesWithItsCaster) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	const Handle<MaterialAsset> white = Material("White.mat", _lit, Color::White());
	AddSun();
	AddBox(Vec3(0.0f, -0.25f, 0.0f), Vec3(40.0f, 0.5f, 40.0f), white);
	for (u32 frame = 0; frame < 12; ++frame) {
		Frame();
	}
	const Shot bare = Draw();
	EXPECT_GT(RenderSystem::GetStats().shadowMapsReused, 0u);
	BuildInBackground();
	const Handle<MeshRenderer> caster = AddBox(Vec3(0.0f, 1.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f), Instance(white, RHI::CullMode::Off));
	caster->SetCastShadows(ShadowCasting::ShadowsOnly);
	EXPECT_EQ(Differing(Draw(), bare), 0u);
	Settle();
	const Shot shadowed = Draw();
	EXPECT_GT(Differing(shadowed, bare), SEEN_PIXELS);
	MakeTarget();
	BuildInBackground(0);
	EXPECT_LE(Differing(Draw(), shadowed), 8u);
}

TEST_F(PipelineBuildFixture, ShadowOfLastLookIsRedrawn) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "no shader compiler";
	}
	BuildInBackground();
	AddLamp();
	AddBox(Vec3(0.0f, -0.25f, 0.0f), Vec3(40.0f, 0.5f, 40.0f), Material("White.mat", _lit, Color::White()));
	const Handle<MaterialAsset> glass = Material("Glass.mat", _lit, Color(1.0f, 1.0f, 1.0f, 0.0f));
	AddBox(Vec3(0.0f, 1.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f), glass)->SetCastShadows(ShadowCasting::ShadowsOnly);
	const str clips(ShaderAlphaClipKeyword);
	glass->shader->GetOrCompileVariant({&clips, 1});
	Frame();
	SettleLooks();
	const Shot solid = Draw();
	EXPECT_GT(RenderSystem::GetStats().shadowMapsReused, 0u);
	glass->SetAlphaClipThreshold(0.5f);
	SettleLooks();
	const Shot clear = Draw();
	EXPECT_GT(Differing(clear, solid), SEEN_PIXELS);
	MakeTarget();
	BuildInBackground(0);
	EXPECT_LE(Differing(Draw(), clear), 8u);
}

TEST_F(PipelineBuildFixture, LoadedMaterialIsReadyForItsDraw) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	AddSun();
	AddBox(Vec3(0.0f, -0.25f, 0.0f), Vec3(40.0f, 0.5f, 40.0f), Material("Floor.mat", _unlit, Color(0.1f, 0.2f, 0.1f, 1.0f)));
	const Shot empty = Draw();
	BuildInBackground();
	Frame();
	Settle();
	const Handle<MaterialAsset> material = Material("Red.mat", _lit, Color(0.9f, 0.1f, 0.1f, 1.0f));
	EXPECT_GT(RenderSystem::GetPendingPipelineCount(), 0u);
	EXPECT_GE(Settle(), static_cast<u32>(BUILD_FRAMES));
	AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), material);
	const Shot first = Draw();
	EXPECT_EQ(RenderSystem::GetPendingPipelineCount(), 0u);
	EXPECT_GT(Differing(first, empty), SEEN_PIXELS);
}

TEST_F(PipelineBuildFixture, ShadowProgramIsReadyForItsDraw) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	if (!CompilerAvailable()) {
		GTEST_SKIP() << "no shader compiler";
	}
	AddSun();
	AddBox(Vec3(0.0f, -0.25f, 0.0f), Vec3(40.0f, 0.5f, 40.0f), Material("White.mat", _lit, Color::White()));
	const Shot bare = Draw();
	BuildInBackground();
	Frame();
	Settle();
	WriteProjectFile("Raised.hlsl", "#define SHALLTEAR_VERTEX_FUNCTION\n"
									"#pragma shalltear_template lit\n"
									"[[vk::binding(0, 1)]] cbuffer ShalltearMaterial { float4 baseColor; };\n"
									"void ShalltearVertexFunction(ShalltearVertexInput input, inout ShalltearVertexOutput vertex) {\n"
									"#ifdef SHALLTEAR_SHADOW_PROGRAM\n"
									"\tvertex.positionOS *= 1.5;\n"
									"#endif\n"
									"}\n"
									"void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {}\n");
	const Asset* raised = AssetDatabase::LoadAsset(Path("project://Raised.hlsl"));
	ASSERT_NE(raised, nullptr);
	const Handle<MaterialAsset> material = Material("Raised.mat", raised->assetId, Color::White());
	EXPECT_GE(Settle(), static_cast<u32>(BUILD_FRAMES));
	AddBox(Vec3(0.0f, 1.0f, 0.0f), Vec3(1.0f, 1.0f, 1.0f), material)->SetCastShadows(ShadowCasting::ShadowsOnly);
	const Shot first = Draw();
	EXPECT_EQ(RenderSystem::GetPendingPipelineCount(), 0u);
	EXPECT_GT(Differing(first, bare), 40u);
}

TEST_F(PipelineBuildFixture, NewTargetIsWholeInOneFrame) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	const Shot empty = Draw();
	BuildInBackground();
	AddSun();
	AddBox(Vec3(0.0f, -0.25f, 0.0f), Vec3(40.0f, 0.5f, 40.0f), Material("White.mat", _lit, Color::White()));
	AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), Material("Red.mat", _unlit, Color(0.9f, 0.1f, 0.1f, 1.0f)));
	MakeTarget();
	const Shot first = Draw();
	EXPECT_GT(Differing(first, empty), SEEN_PIXELS);
	Settle();
	EXPECT_LE(Differing(Draw(), first), 8u);
}

TEST_F(PipelineBuildFixture, CaptureOfDrawnTargetIsWhole) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	const Shot empty = Draw(true);
	BuildInBackground();
	AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), Material("Red.mat", _unlit, Color(0.9f, 0.1f, 0.1f, 1.0f)));
	EXPECT_GT(Differing(Draw(true), empty), SEEN_PIXELS);
}

TEST_F(PipelineBuildFixture, SubmittedCameraFillsItsNewTarget) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	const Handle<SceneObject> object = SceneSystem::CreateObject("Eye", _scene);
	object->SetLocalPosition(_eye);
	object->SetLocalRotation(Quat::FromEuler(Vec3(23.0f, 0.0f, 0.0f)));
	const Handle<Camera> camera = object->AddComponent<Camera>();
	const auto shoot = [&] {
		SceneSystem::EndFrame();
		RenderSystem::SubmitCameras(_targets.back(), {&camera, 1});
		RenderSystem::RenderAll();
		return Read();
	};
	const Shot empty = shoot();
	BuildInBackground();
	AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), Material("Red.mat", _unlit, Color(0.9f, 0.1f, 0.1f, 1.0f)));
	MakeTarget();
	EXPECT_GT(Differing(shoot(), empty), SEEN_PIXELS);
}

TEST_F(PipelineBuildFixture, SampleCountChangeDrawsEachFrame) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	const Shot empty = Draw();
	AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), Material("Red.mat", _unlit, Color(0.9f, 0.1f, 0.1f, 1.0f)));
	const Shot single = Draw();
	ASSERT_GT(Differing(single, empty), SEEN_PIXELS);
	BuildInBackground();
	GraphicsProfile* profile = UseProfile();
	ASSERT_TRUE(profile);
	profile->msaa = 4;
	const Shot changed = Draw();
	EXPECT_EQ(RenderSystem::GetSampleCount(), 4u);
	EXPECT_GT(Differing(changed, empty), SEEN_PIXELS);
	EXPECT_LT(Differing(changed, single), SEEN_PIXELS);
}

TEST_F(PipelineBuildFixture, AnimatedSettingStopsNoFrame) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	GraphicsProfile* profile = UseProfile();
	ASSERT_TRUE(profile);
	const Shot empty = Draw();
	BuildInBackground();
	AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), Material("Red.mat", _unlit, Color(0.9f, 0.1f, 0.1f, 1.0f)));
	for (i32 frame = 0; frame < BUILD_FRAMES; ++frame) {
		profile->shadowDistance += 5.0f;
		EXPECT_EQ(Differing(Draw(), empty), 0u) << "frame " << frame;
		EXPECT_GT(RenderSystem::GetPendingPipelineCount(), 0u) << "frame " << frame;
	}
	Settle();
	EXPECT_GT(Differing(Draw(), empty), SEEN_PIXELS);
}

TEST_F(PipelineBuildFixture, KernelIsBuiltAfterItsLoad) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	BuildInBackground();
	Frame();
	Settle();
	EXPECT_EQ(RenderSystem::GetPendingPipelineCount(), 0u);
	Asset* kernel = AssetDatabase::LoadAsset(Path("engine://Shaders/VisualEffects/ParticleReset.hlsl"));
	ASSERT_TRUE(kernel);
	Frame();
	EXPECT_EQ(RenderSystem::GetPendingPipelineCount(), 1u);
	EXPECT_GE(Settle(), 1u);
	AssetDatabase::UnloadAsset(kernel);
}

TEST_F(PipelineBuildFixture, SkyCaptureStopsNoFrame) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	AddBox(Vec3(0.0f, 0.5f, 0.0f), Vec3(2.0f, 1.0f, 2.0f), Material("White.mat", _lit, Color::White()));
	Asset* sky = AssetDatabase::LoadAsset(Path("engine://Shaders/GradientSky.hlsl"));
	ASSERT_TRUE(sky);
	Frame();
	BuildInBackground();
	const Handle<MaterialAsset> material(LoadMaterial("Sky.mat", sky->assetId, ""));
	ASSERT_TRUE(material.IsValid());
	Frame();
	EXPECT_EQ(RenderSystem::GetPendingPipelineCount(), 2u);
	Settle();
	AddSky(material);
	for (i32 frame = 0; frame < BUILD_FRAMES; ++frame) {
		Frame();
		EXPECT_GT(RenderSystem::GetPendingPipelineCount(), 0u) << "frame " << frame;
	}
	Settle();
	for (u32 frame = 0; frame < 8; ++frame) {
		Frame();
	}
	const Shot built = Draw();
	EXPECT_GT(Differing(built, Shot{}), SEEN_PIXELS);
	MakeTarget();
	BuildInBackground(0);
	EXPECT_LE(Differing(Draw(), built), 8u);
}

TEST_F(PipelineLoadFixture, FirstFrameCountsAsPending) {
	if (!RenderSystem::IsRenderingAvailable()) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	EXPECT_EQ(RenderSystem::GetPendingPipelineCount(), 1u);
	RenderSystem::RenderAll();
	EXPECT_EQ(RenderSystem::GetPendingPipelineCount(), 0u);
}

TEST_F(PipelineLoadFixture, AsyncLoadEndsWithItsPipelinesBuilt) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	ASSERT_NO_FATAL_FAILURE(SaveWorld());
	Frame();
	Settle();
	const Shot empty = Draw();
	const Handle<SceneLoadOperation> load = SceneSystem::LoadSceneAsync(Path("project://World.scene"));
	ASSERT_TRUE(load.IsValid());
	const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(30);
	u32 held = 0;
	f32 progress = 0.0f;
	while (!load->IsDone() && std::chrono::steady_clock::now() < limit) {
		SceneSystem::BeginFrame();
		EXPECT_GE(load->GetProgress(), progress);
		progress = load->GetProgress();
		if (!load->IsDone() && RenderSystem::GetPendingPipelineCount() > 0) {
			++held;
			EXPECT_EQ(load->GetState(), SceneLoadState::Integrating);
			EXPECT_LT(progress, 0.9f);
			EXPECT_EQ(Differing(Draw(), empty), 0u);
		} else {
			Frame();
		}
	}
	ASSERT_EQ(load->GetState(), SceneLoadState::Done) << load->GetError();
	EXPECT_GE(held, static_cast<u32>(BUILD_FRAMES));
	EXPECT_GT(Differing(Draw(), empty), SEEN_PIXELS);
	SceneSystem::UnloadScene(load->GetScene());
}

TEST_F(PipelineLoadFixture, BlockingLoadWaitsForNoPipeline) {
	ASSERT_NO_FATAL_FAILURE(Open());
	if (IsSkipped()) {
		return;
	}
	ASSERT_NO_FATAL_FAILURE(SaveWorld());
	const Handle<SceneLoadOperation> load = SceneSystem::LoadSceneAsync(Path("project://World.scene"));
	ASSERT_TRUE(load.IsValid());
	load->WaitForCompletion();
	EXPECT_EQ(load->GetState(), SceneLoadState::Done) << load->GetError();
	EXPECT_GT(RenderSystem::GetPendingPipelineCount(), 0u);
	SceneSystem::UnloadScene(load->GetScene());
}

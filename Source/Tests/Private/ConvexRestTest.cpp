#include "TestsPCH.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Scene.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <vector>

#ifndef SHALLTEAR_SHARED

#include "Shalltear/Physics3D/Colliders.h"
#include "Shalltear/Physics3D/HeightFieldCollider.h"
#include "Shalltear/Physics3D/Rigidbody.h"
SLT_DECLARE_LINKED_PACKAGE(Physics3D)

using namespace Shalltear;

namespace {

	constexpr f32 FIXED_STEP = 1.0f / 60.0f;
	constexpr f32 GROUND_SIZE = 10.0f;
	constexpr f32 GROUND_SPACING = 20.0f;
	constexpr f32 ROUGHNESS = 5e-5f;
	constexpr f32 DEEPEST_REST = -0.01f;
	constexpr u32 AWAKE_LIMIT = 4;

	enum class Ground : u8 {
		Box,
		Mesh,
		Field,
		Hull,
	};
	constexpr const char* GROUND_NAMES[] = {"box", "mesh", "field", "hull"};

	using Points = std::vector<Vec3>;

	Points Disc(f32 radius, f32 height, u32 sides) {
		Points points;
		for (u32 index = 0; index < sides * 2; ++index) {
			const f32 angle = Math::TAU * static_cast<f32>(index / 2) / static_cast<f32>(sides);
			points.push_back(Vec3{radius * std::cos(angle), index % 2 == 0 ? 0.5f * height : -0.5f * height, radius * std::sin(angle)});
		}
		return points;
	}

	Points Lens(f32 radius, f32 height, f32 bulge) {
		Points points;
		for (u32 index = 0; index < 50; ++index) {
			const u32 ring = (index / 2 + 11) / 12;
			const f32 angle = Math::TAU * (static_cast<f32>(index / 2) + 0.5f * static_cast<f32>(ring)) / 12.0f;
			const f32 reach = 0.5f * static_cast<f32>(ring);
			const f32 top = 0.5f * height - bulge * reach * reach;
			points.push_back(Vec3{radius * reach * std::cos(angle), index % 2 == 0 ? top : -top, radius * reach * std::sin(angle)});
		}
		return points;
	}

	Points RidgedPlate(f32 width, f32 height, f32 ridge) {
		Points points;
		for (const f32 x : {-0.5f * width, 0.0f, 0.5f * width}) {
			for (const f32 z : {-0.5f * width, 0.5f * width}) {
				points.push_back(Vec3{x, 0.5f * height, z});
				points.push_back(Vec3{x, x == 0.0f ? -0.5f * height : ridge - 0.5f * height, z});
			}
		}
		return points;
	}

	Points Crate(const Vec3& size, u32 side) {
		Points points;
		const f32 last = static_cast<f32>(side - 1);
		for (u32 index = 0; index < side * side * side; ++index) {
			const Vec3 at{static_cast<f32>(index % side), static_cast<f32>(index / side % side), static_cast<f32>(index / side / side)};
			if (at.x == 0.0f || at.x == last || at.y == 0.0f || at.y == last || at.z == 0.0f || at.z == last) {
				points.push_back(size * (at / last - Vec3{0.5f, 0.5f, 0.5f}));
			}
		}
		return points;
	}

	class ConvexRestFixture : public ::testing::Test {
	protected:
		struct Landing {
			f32 mean = 0.0f;
			f32 deepest = 0.0f;
		};

		struct Body {
			Handle<SceneObject> object;
			Points points;
			f32 radius = 0.0f;
			f32 deepest = 0.0f;
		};

		std::filesystem::path _root;
		SettingsPaths _paths;
		Handle<Scene> _scene;
		std::vector<std::unique_ptr<MeshAsset>> _meshes;
		std::vector<Body> _bodies;
		std::mt19937 _random{7};
		char _token = 0;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 unique = counter.fetch_add(1);
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_convex_rest_" + std::to_string(stamp) + "_" + std::to_string(unique));
			std::filesystem::create_directories(_root);
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());

			TypeRegistry::InitializePrimitives();
			Settings::Initialize(_paths);
			SceneSystem::Initialize();
			ModuleSystem::Initialize();

			SLT_CALL_LINKED_PACKAGE(Physics3D, &_token);
			_scene = SceneSystem::CreateScene("convex-rest");
			ASSERT_TRUE(_scene.IsValid());
#ifdef SHALLTEAR_PHYSICS_BACKEND_STUB
			GTEST_SKIP();
#endif
		}

		void TearDown() override {
			SceneSystem::Terminate();
			FrameStages::UnregisterOwnedBy(&_token);
			ModuleSystem::Terminate();
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		f32 Random(f32 limit) {
			return limit * (static_cast<f32>(_random() >> 8u) / 8388607.5f - 1.0f);
		}

		Quat RandomRotation() {
			const f32 pitch = Random(180.0f);
			const f32 yaw = Random(180.0f);
			return Quat::FromEuler(pitch, yaw, Random(180.0f));
		}

		Points Rough(Points points, f32 roughness = ROUGHNESS) {
			for (Vec3& point : points) {
				point.x += Random(roughness);
				point.y += Random(roughness);
				point.z += Random(roughness);
			}
			return points;
		}

		Handle<SceneObject> MakeObject(const std::string& name, const Vec3& position, const Quat& rotation = Quat{}) {
			Handle<SceneObject> object = SceneSystem::CreateObject(name.c_str(), _scene);
			object->SetWorldPosition(position);
			object->SetWorldRotation(rotation);
			return object;
		}

		void AddMesh(Handle<SceneObject> object, const Points& points, const std::vector<u32>& indices = {}) {
			_meshes.push_back(std::make_unique<MeshAsset>());
			for (const Vec3& point : points) {
				MeshVertex vertex;
				vertex.position = point;
				_meshes.back()->vertices.push_back(vertex);
			}
			for (const u32 index : indices) {
				_meshes.back()->indices.push_back(index);
			}
			Handle<MeshCollider> collider = object->AddComponent<MeshCollider>();
			collider->SetConvex(indices.empty());
			collider->SetMesh(Handle<MeshAsset>(_meshes.back().get()));
			collider->SetEnabled(false);
			collider->SetEnabled(true);
		}

		void AddBox(Handle<SceneObject> object, const Vec3& size) {
			object->AddComponent<BoxCollider>()->SetSize(size);
		}

		void AddBody(Handle<SceneObject> object, const Points& points, f32 radius = 0.0f) {
			object->AddComponent<Rigidbody>()->SetMass(0.7f);
			_bodies.push_back({object, points, radius});
		}

		Vec3 MakeGround(Ground ground) {
			constexpr u32 CELLS = 16;
			constexpr u32 SAMPLES = CELLS + 1;
			constexpr f32 CELL = GROUND_SIZE / static_cast<f32>(CELLS);
			const Vec3 size{GROUND_SIZE, 1.0f, GROUND_SIZE};
			const Vec3 corner{-0.5f * GROUND_SIZE, 0.0f, -0.5f * GROUND_SIZE};
			const Vec3 center{GROUND_SPACING * static_cast<f32>(ground), 0.0f, 0.0f};
			Handle<SceneObject> object = MakeObject(GROUND_NAMES[static_cast<u32>(ground)], center);

			switch (ground) {
			case Ground::Box:
				object->SetWorldPosition(center - Vec3{0.0f, 0.5f, 0.0f});
				AddBox(object, size);
				break;
			case Ground::Mesh: {
				Points points;
				for (u32 index = 0; index < SAMPLES * SAMPLES; ++index) {
					points.push_back(corner + Vec3{static_cast<f32>(index % SAMPLES), 0.0f, static_cast<f32>(index / SAMPLES)} * CELL);
				}
				std::vector<u32> indices;
				for (u32 cell = 0; cell < CELLS * CELLS; ++cell) {
					for (const u32 offset : {0u, SAMPLES + 1, 1u, 0u, SAMPLES, SAMPLES + 1}) {
						indices.push_back(cell / CELLS * SAMPLES + cell % CELLS + offset);
					}
				}
				AddMesh(object, points, indices);
				break;
			}
			case Ground::Field: {
				HeightFieldLayout layout;
				layout.position = corner;
				layout.samplesX = SAMPLES;
				layout.samplesZ = SAMPLES;
				layout.spacing = CELL;
				const std::vector<u16> heights(SAMPLES * SAMPLES, 0);
				EXPECT_NE(object->AddComponent<HeightFieldCollider>()->AddField(layout, heights), 0u);
				break;
			}
			case Ground::Hull:
				object->SetWorldPosition(center - Vec3{0.0f, 0.5f, 0.0f});
				AddMesh(object, Rough(Crate(size, 4)));
				break;
			}
			return center;
		}

		Vec3 MakeDome(u32 index) {
			const Vec3 center{5.0f * static_cast<f32>(index), 0.0f, 0.0f};
			AddMesh(MakeObject("dome", center - Vec3{0.0f, 0.2f, 0.0f}), Lens(2.0f, 0.4f, 0.02f));
			return center;
		}

		template <typename T>
		void DropOnEachGround(const T& makePoints) {
			for (const Ground ground : {Ground::Box, Ground::Mesh, Ground::Field, Ground::Hull}) {
				const Vec3 center = MakeGround(ground);
				const std::string name = GROUND_NAMES[static_cast<u32>(ground)];
				for (u32 index = 0; index < 16; ++index) {
					const Vec3 offset{static_cast<f32>(index % 4) * 2.0f - 3.0f, 0.5f, static_cast<f32>(index / 4) * 2.0f - 3.0f};
					const Points points = makePoints();
					Handle<SceneObject> object = MakeObject(name + " " + std::to_string(index), center + offset, RandomRotation());
					AddMesh(object, points);
					AddBody(object, points);
				}
			}
		}

		static f32 LowestPoint(const Body& body) {
			f32 lowest = body.object->GetWorldPosition().y - body.radius;
			for (const Vec3& point : body.points) {
				lowest = std::min(lowest, (body.object->GetWorldPosition() + body.object->GetWorldRotation() * point).y);
			}
			return lowest;
		}

		Landing RunToRest() {
			for (u32 step = 0; step < 360; ++step) {
				RunFixedSteps(1);
				for (Body& body : _bodies) {
					body.deepest = std::min(body.deepest, LowestPoint(body));
				}
			}
			Landing landing;
			u32 awake = 0;
			for (const Body& body : _bodies) {
				SCOPED_TRACE(body.object->name);
				EXPECT_GT(LowestPoint(body), DEEPEST_REST);
				awake += body.object->GetComponent<Rigidbody>()->IsSleeping() ? 0 : 1;
				landing.mean += body.deepest / static_cast<f32>(_bodies.size());
				landing.deepest = std::min(landing.deepest, body.deepest);
			}
			EXPECT_LE(awake, AWAKE_LIMIT);
			return landing;
		}

		static void RunFixedSteps(u32 count) {
			FrameTime clockState;
			clockState.fixedDeltaTime = FIXED_STEP;
			clockState.maximumDeltaTime = 1000.0f;
			Time::FrameScope clock{clockState};
			Time::BeginFrame(FIXED_STEP);

			FrameStageArgs args;
			for (u32 index = 0; index < count; ++index) {
				FrameStages::Run(FrameStage::FixedUpdate, args);
			}
		}
	};

} // anonymous namespace

TEST_F(ConvexRestFixture, UnevenLidsRest) {
	const Points lid = {
		{0.04290f, 0.11290f, 0.11740f},
		{0.04710f, 0.12920f, 0.09760f},
		{0.05510f, 0.15990f, 0.00000f},
		{0.04290f, 0.11290f, -0.11740f},
		{0.01330f, -0.00080f, -0.16600f},
		{-0.01620f, -0.11440f, -0.11740f},
		{-0.02390f, -0.14390f, 0.07540f},
		{0.00680f, -0.02590f, 0.16400f},
		{0.01910f, 0.02470f, 0.16480f},
		{0.01260f, -0.00060f, 0.16690f},
		{0.03160f, 0.07280f, 0.14870f},
		{0.04650f, 0.13010f, 0.09810f},
		{0.05400f, 0.15900f, 0.02610f},
		{0.05400f, 0.15900f, -0.02610f},
		{0.05000f, 0.14340f, -0.07580f},
		{0.03720f, 0.09440f, -0.13500f},
		{0.01910f, 0.02470f, -0.16480f},
		{0.01260f, -0.00060f, -0.16690f},
		{-0.01210f, -0.09550f, -0.13500f},
		{-0.02480f, -0.14450f, -0.07580f},
		{-0.02740f, -0.15420f, -0.05160f},
		{-0.02940f, -0.16210f, 0.00000f},
		{-0.02890f, -0.16010f, 0.02610f},
		{-0.02480f, -0.14450f, 0.07580f},
		{-0.02140f, -0.13120f, 0.09810f},
		{-0.00650f, -0.07390f, 0.14870f},
		{0.05250f, 0.15940f, -0.02610f},
		{0.03570f, 0.09480f, -0.13500f},
		{-0.00190f, -0.05010f, -0.15870f},
		{-0.02290f, -0.13080f, -0.09810f},
		{0.00450f, -0.02540f, 0.16480f},
		{-0.00200f, 0.02950f, 0.16040f},
		{0.02470f, 0.13210f, 0.09550f},
		{0.03200f, 0.16010f, 0.02540f},
		{0.03250f, 0.16210f, 0.00000f},
		{0.02470f, 0.13210f, -0.09550f},
		{-0.00200f, 0.02950f, -0.16040f},
		{-0.02100f, -0.04370f, -0.15450f},
		{-0.04870f, -0.15040f, -0.02540f},
		{-0.04720f, -0.14460f, 0.05020f},
		{-0.03240f, -0.08750f, 0.13140f},
		{0.01460f, 0.09710f, 0.13080f},
		{0.03080f, 0.15970f, -0.02530f},
		{0.00910f, 0.07620f, -0.14410f},
		{-0.02190f, -0.04320f, -0.15380f},
		{-0.04220f, -0.12150f, -0.09500f},
		{-0.05000f, -0.15140f, 0.00000f},
		{-0.02190f, -0.04320f, 0.15380f},
		{-0.05510f, 0.00680f, -0.00200f},
		{-0.05000f, 0.02630f, 0.00200f},
	};
	DropOnEachGround([&] { return lid; });
	EXPECT_GT(RunToRest().mean, -0.015f);
}

TEST_F(ConvexRestFixture, RoughDiscsRest) {
	DropOnEachGround([&] { return Rough(Disc(0.165f, 0.11f, 24)); });
	EXPECT_GT(RunToRest().mean, -0.015f);
}

TEST_F(ConvexRestFixture, RoughCratesRest) {
	DropOnEachGround([&] { return Rough(Crate(Vec3{0.4f, 0.1f, 0.4f}, 4)); });
	EXPECT_GT(RunToRest().mean, -0.015f);
}

TEST_F(ConvexRestFixture, LensesRest) {
	DropOnEachGround([&] { return Lens(0.165f, 0.06f, 0.003f); });
	EXPECT_GT(RunToRest().mean, -0.015f);
}

TEST_F(ConvexRestFixture, RidgedPlatesRest) {
	DropOnEachGround([&] { return RidgedPlate(0.4f, 0.02f, 0.005f); });
	EXPECT_GT(RunToRest().mean, -0.015f);
}

TEST_F(ConvexRestFixture, ThinDiscsLeanOnAWall) {
	const Points disc = Disc(0.3f, 0.04f, 48);
	for (const Ground ground : {Ground::Box, Ground::Mesh}) {
		const Vec3 center = MakeGround(ground);
		const std::string name = GROUND_NAMES[static_cast<u32>(ground)];
		AddBox(MakeObject("wall", center + Vec3{-0.5f, 1.0f, 0.0f}), Vec3{1.0f, 2.0f, GROUND_SIZE});
		for (u32 index = 0; index < 12; ++index) {
			const f32 tilt = 30.0f + 1.5f * static_cast<f32>(index);
			const f32 radians = Math::DegToRad(tilt);
			const Vec3 offset{0.3f * std::cos(radians) + 0.04f, 0.3f * std::sin(radians) + 0.03f, 0.8f * static_cast<f32>(index) - 4.4f};
			const Quat rotation = Quat::AngleAxis(-tilt, Vec3{0.0f, 0.0f, 1.0f}) * Quat::AngleAxis(Random(180.0f), Vec3{0.0f, 1.0f, 0.0f});
			Handle<SceneObject> object = MakeObject(name + " " + std::to_string(index), center + offset, rotation);
			AddMesh(object, disc);
			AddBody(object, disc);
		}
	}
	EXPECT_GT(RunToRest().mean, -0.005f);
}

TEST_F(ConvexRestFixture, BoxesRestOnADome) {
	const Points box = Crate(Vec3{0.3f, 0.3f, 0.3f}, 2);
	for (u32 index = 0; index < 48; ++index) {
		const Vec3 position = MakeDome(index) + Vec3{Random(0.3f), 0.4f, Random(0.3f)};
		Handle<SceneObject> object = MakeObject(std::to_string(index), position, RandomRotation());
		AddMesh(object, box);
		AddBody(object, box);
	}
	EXPECT_GT(RunToRest().mean, -0.011f);
}

TEST_F(ConvexRestFixture, TiltedBoxesRestOnADome) {
	const Points box = Crate(Vec3{0.3f, 0.3f, 0.3f}, 2);
	for (u32 index = 0; index < 64; ++index) {
		const f32 direction = Random(Math::PI);
		const Quat tilt = Quat::AngleAxis(8.0f, Vec3{std::cos(direction), 0.0f, std::sin(direction)});
		const Vec3 position = MakeDome(index) + tilt * Vec3{0.0f, 0.15f, 0.0f} + Vec3{Random(0.02f), 0.002f, Random(0.02f)};
		Handle<SceneObject> object = MakeObject(std::to_string(index), position, tilt * Quat::FromEuler(0.0f, Random(180.0f), 0.0f));
		AddMesh(object, box);
		AddBody(object, box);
	}
	EXPECT_GT(RunToRest().deepest, -0.05f);
}

TEST_F(ConvexRestFixture, LensesRestOnADome) {
	const Points lens = Lens(0.165f, 0.06f, 0.01f);
	for (u32 index = 0; index < 48; ++index) {
		const Vec3 position = MakeDome(index) + Vec3{Random(0.3f), 0.4f, Random(0.3f)};
		Handle<SceneObject> object = MakeObject(std::to_string(index), position, RandomRotation());
		AddMesh(object, lens);
		AddBody(object, lens);
	}
	EXPECT_GT(RunToRest().mean, -0.025f);
}

TEST_F(ConvexRestFixture, CapsulesRestOnBumpyPlates) {
	for (u32 index = 0; index < 64; ++index) {
		const Vec3 center{3.0f * static_cast<f32>(index), 0.0f, 0.0f};
		AddMesh(MakeObject("plate", center - Vec3{0.0f, 0.2f, 0.0f}), Rough(Crate(Vec3{2.0f, 0.4f, 2.0f}, 5), 0.001f));
		const Vec3 offset{Random(0.3f), 0.2f, Random(0.3f)};
		Handle<SceneObject> object = MakeObject(std::to_string(index), center + offset, Quat::FromEuler(90.0f, Random(180.0f), 0.0f));
		Handle<CapsuleCollider> capsule = object->AddComponent<CapsuleCollider>();
		capsule->SetRadius(0.06f);
		capsule->SetHeight(0.5f);
		AddBody(object, {}, 0.06f);
	}
	EXPECT_GT(RunToRest().mean, -0.005f);
}

TEST_F(ConvexRestFixture, RoughCratePileFallsAsleep) {
	const Vec3 center = MakeGround(Ground::Box);
	for (u32 index = 0; index < 64; ++index) {
		const Vec3 offset{static_cast<f32>(index % 4) * 0.6f - 0.9f, static_cast<f32>(index / 16) * 0.5f + 0.25f, static_cast<f32>(index / 4 % 4) * 0.6f - 0.9f};
		const Points points = Rough(Crate(Vec3{0.5f, 0.4f, 0.5f}, 4));
		Handle<SceneObject> object = MakeObject("crate " + std::to_string(index), center + offset, Quat::FromEuler(0.0f, Random(180.0f), 0.0f));
		AddMesh(object, points);
		AddBody(object, points);
	}
	EXPECT_GT(RunToRest().mean, -0.005f);
}

#endif

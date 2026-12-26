#include "TestsPCH.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Behavior.h"
#include "Shalltear/Core/Scene/Scene.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <random>
#include <string>
#include <vector>

#ifndef SHALLTEAR_SHARED

#include "PhysicsWorld.h"

#include "Shalltear/Physics3D/Colliders.h"
#include "Shalltear/Physics3D/HeightFieldCollider.h"
#include "Shalltear/Physics3D/Physics.h"
#include "Shalltear/Physics3D/PhysicsListener.h"
#include "Shalltear/Physics3D/PhysicsMaterial.h"
#include "Shalltear/Physics3D/Rigidbody.h"
SLT_DECLARE_LINKED_PACKAGE(Physics3D)

using namespace Shalltear;

#ifdef SHALLTEAR_PHYSICS_BACKEND_STUB
#define SLT_SKIP_WITHOUT_FIELDS() GTEST_SKIP() << "stub backend has no height fields"
#else
#define SLT_SKIP_WITHOUT_FIELDS() ((void)0)
#endif

namespace {

	constexpr f32 FIXED_STEP = 1.0f / 60.0f;
	constexpr f32 STEP = 1.0f / 128.0f;

	class TouchCounter : public Behavior, public PhysicsListener {
	public:
		SLT_REFLECT_COMPONENT(TouchCounter, Behavior)
		SLT_END_REFLECT()

		i32 enters = 0;
		i32 exits = 0;

		void OnCollisionEnter(const Collision&) override {
			++enters;
		}

		void OnCollisionExit(const Collision&) override {
			++exits;
		}
	};

	SLT_REGISTER_TYPE(TouchCounter)

	class WarningSink : public ILogSink {
	public:
		void ReceiveLog(const LogEvent& event) override {
			std::lock_guard<std::mutex> lock(_mutex);
			_messages.push_back(str(event.message));
		}
		void Flush() override {}

		u32 CountMatching(std::string_view needle) const {
			std::lock_guard<std::mutex> lock(_mutex);
			u32 count = 0;
			for (const str& message : _messages) {
				if (message.find(needle) != str::npos) {
					++count;
				}
			}
			return count;
		}
	private:
		mutable std::mutex _mutex;
		std::vector<str> _messages;
	};

	struct Field {
		HeightFieldLayout layout;
		std::vector<u16> heights;
		std::vector<u8> cells;
	};

	Field FlatField(const Vec3& position, u32 samplesX, u32 samplesZ, f32 height) {
		Field field;
		field.layout.position = position;
		field.layout.samplesX = samplesX;
		field.layout.samplesZ = samplesZ;
		field.layout.spacing = 1.0f;
		field.layout.heightBase = 0.0f;
		field.layout.heightStep = STEP;
		field.heights.assign(static_cast<size_t>(samplesX) * samplesZ, static_cast<u16>(height / STEP));
		return field;
	}

	f32 Flat(f32, f32) {
		return 0.0f;
	}

	f32 Hills(f32 x, f32 z) {
		return 0.6f * std::sin(x * 0.3f) + 0.4f * std::cos(z * 0.4f + x * 0.15f);
	}

	Field TileField(const Vec3& position, u32 cells, f32 (*heightAt)(f32, f32)) {
		Field field = FlatField(position, cells + 1, cells + 1, 0.0f);
		for (u32 index = 0; index < field.heights.size(); ++index) {
			const f32 x = position.x + static_cast<f32>(index % (cells + 1));
			const f32 z = position.z + static_cast<f32>(index / (cells + 1));
			field.heights[index] = static_cast<u16>(std::lround((heightAt(x, z) - position.y) / STEP));
		}
		return field;
	}

	class HeightFieldColliderTest : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		SettingsPaths _paths;
		Handle<Scene> _scene;
		char _token = 0;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 unique = counter.fetch_add(1);
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_height_field_" + std::to_string(stamp) + "_" + std::to_string(unique));
			std::filesystem::create_directories(_root);
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());

			TypeRegistry::InitializePrimitives();
			Settings::Initialize(_paths);
			SceneSystem::Initialize();
			ModuleSystem::Initialize();

			SLT_CALL_LINKED_PACKAGE(Physics3D, &_token);
			ASSERT_TRUE(GetPhysicsWorld().IsUp());

			_scene = SceneSystem::CreateScene("height-fields");
			ASSERT_TRUE(_scene.IsValid());
		}

		void TearDown() override {
			SceneSystem::Terminate();
			FrameStages::UnregisterOwnedBy(&_token);
			ModuleSystem::Terminate();
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		Handle<SceneObject> MakeObject(const char* name, const Vec3& position) {
			Handle<SceneObject> object = SceneSystem::CreateObject(name, _scene);
			if (object.IsValid()) {
				object->SetWorldPosition(position);
			}
			return object;
		}

		Handle<HeightFieldCollider> MakeGround(const Vec3& position = Vec3{}) {
			Handle<SceneObject> object = MakeObject("ground", position);
			return object.IsValid() ? object->AddComponent<HeightFieldCollider>() : Handle<HeightFieldCollider>{};
		}

		static u32 Add(Handle<HeightFieldCollider> ground, const Field& field) {
			return ground->AddField(field.layout, field.heights, field.cells);
		}

		Handle<SceneObject> MakeBall(const char* name, const Vec3& position, f32 radius = 0.5f) {
			Handle<SceneObject> object = MakeObject(name, position);
			object->AddComponent<Rigidbody>();
			Handle<SphereCollider> sphere = object->AddComponent<SphereCollider>();
			sphere->SetRadius(radius);
			return object;
		}

		Handle<SceneObject> MakeBox(const char* name, const Vec3& position, const Vec3& size) {
			Handle<SceneObject> object = MakeObject(name, position);
			object->AddComponent<Rigidbody>();
			Handle<BoxCollider> box = object->AddComponent<BoxCollider>();
			box->SetSize(size);
			return object;
		}

		Handle<HeightFieldCollider> MakeTiles(u32 tiles, u32 cells, f32 (*heightAt)(f32, f32) = &Flat, f32 unevenness = 0.0f) {
			Handle<HeightFieldCollider> ground = MakeGround();
			const f32 first = -0.5f * static_cast<f32>(tiles * cells);
			for (u32 tile = 0; tile < tiles * tiles; ++tile) {
				const f32 base = (tile % tiles + tile / tiles) % 2 == 0 ? -8.0f : unevenness - 8.0f;
				const Vec3 corner{first + static_cast<f32>(tile % tiles * cells), base, first + static_cast<f32>(tile / tiles * cells)};
				EXPECT_NE(Add(ground, TileField(corner, cells, heightAt)), 0u);
			}
			return ground;
		}

		Handle<SceneObject> MakeCapsule(const char* name, const Vec3& position, f32 radius, f32 height) {
			Handle<SceneObject> object = MakeObject(name, position);
			object->AddComponent<Rigidbody>();
			Handle<CapsuleCollider> capsule = object->AddComponent<CapsuleCollider>();
			capsule->SetRadius(radius);
			capsule->SetHeight(height);
			return object;
		}

		f32 SlideAlongBorders(u32 rounds, Handle<PhysicsMaterial> smooth) {
			f32 highest = 0.0f;
			for (u32 round = 0; round < rounds; ++round) {
				const Vec3 ahead = round % 2 == 0 ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
				std::vector<Handle<SceneObject>> bodies;
				for (u32 line = 0; line < 3; ++line) {
					const u32 index = round * 3 + line;
					const f32 across = static_cast<f32>(line) * 8.0f - 8.0f + (static_cast<f32>(index % 7) - 3.0f) * 1e-6f;
					const Vec3 start = ahead * -13.0f + Vec3{ahead.z, 0.0f, ahead.x} * across + Vec3{0.0f, 0.9f, 0.0f};
					bodies.push_back(MakeCapsule("capsule", start, 0.25f + 0.02f * static_cast<f32>(index % 13), 1.8f));
					bodies.back()->SetWorldRotation(Quat::AngleAxis(37.0f * static_cast<f32>(index), Vec3{0.0f, 1.0f, 0.0f}));
					bodies.back()->GetComponent<Collider>()->SetMaterial(smooth);
					Handle<Rigidbody> body = bodies.back()->GetComponent<Rigidbody>();
					body->SetFreezeRotationX(true);
					body->SetFreezeRotationZ(true);
					body->SetLinearVelocity(ahead * (8.0f + 0.3f * static_cast<f32>(index)));
				}
				for (u32 step = 0; step < 75; ++step) {
					RunFixedSteps(1);
					for (const Handle<SceneObject>& body : bodies) {
						highest = std::max(highest, body->GetWorldPosition().y);
					}
				}
				for (const Handle<SceneObject>& body : bodies) {
					SceneSystem::Destroy(body);
				}
				SceneSystem::EndFrame();
			}
			return highest;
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

TEST_F(HeightFieldColliderTest, BodyRestsOnAField) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	ASSERT_TRUE(ground.IsValid());
	const u32 field = Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 2.0f));
	ASSERT_NE(field, 0u);
	EXPECT_EQ(ground->GetFieldCount(), 1u);

	Handle<SceneObject> ball = MakeBall("ball", Vec3{0.0f, 6.0f, 0.0f});
	RunFixedSteps(180);
	EXPECT_TRUE(ground->IsInSimulation());
	EXPECT_NEAR(ball->GetWorldPosition().y, 2.5f, 0.02f);
}

TEST_F(HeightFieldColliderTest, OpenCellLetsABodyThrough) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	Field field = FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 2.0f);
	field.cells.assign(32u * 32u, 0);
	for (u32 z = 13; z < 19; ++z) {
		for (u32 x = 13; x < 19; ++x) {
			field.cells[z * 32u + x] = HEIGHT_FIELD_OPEN_CELL;
		}
	}
	ASSERT_NE(Add(ground, field), 0u);

	Handle<SceneObject> through = MakeBall("through", Vec3{0.0f, 6.0f, 0.0f}, 0.4f);
	Handle<SceneObject> resting = MakeBall("resting", Vec3{10.0f, 6.0f, 10.0f}, 0.4f);
	RunFixedSteps(150);
	EXPECT_LT(through->GetWorldPosition().y, 0.0f);
	EXPECT_NEAR(resting->GetWorldPosition().y, 2.4f, 0.02f);
}

TEST_F(HeightFieldColliderTest, ReplacingAFieldKeepsTheOthers) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	const u32 west = Add(ground, FlatField(Vec3{-16.0f, 0.0f, -8.0f}, 17, 17, 2.0f));
	const u32 east = Add(ground, FlatField(Vec3{0.0f, 0.0f, -8.0f}, 17, 17, 2.0f));
	ASSERT_NE(west, 0u);
	ASSERT_NE(east, 0u);

	Handle<SceneObject> westBall = MakeBall("west", Vec3{-8.0f, 6.0f, 0.0f});
	Handle<SceneObject> eastBall = MakeBall("east", Vec3{8.0f, 6.0f, 0.0f});
	RunFixedSteps(150);
	ASSERT_NEAR(westBall->GetWorldPosition().y, 2.5f, 0.02f);
	ASSERT_NEAR(eastBall->GetWorldPosition().y, 2.5f, 0.02f);

	const Field lower = FlatField(Vec3{-16.0f, 0.0f, -8.0f}, 17, 17, 1.0f);
	ASSERT_TRUE(ground->ReplaceField(west, lower.layout, lower.heights, lower.cells));
	EXPECT_EQ(ground->GetFieldCount(), 2u);
	EXPECT_TRUE(ground->HasField(west));
	RunFixedSteps(90);
	EXPECT_NEAR(westBall->GetWorldPosition().y, 1.5f, 0.02f);
	EXPECT_NEAR(eastBall->GetWorldPosition().y, 2.5f, 0.02f);

	EXPECT_TRUE(ground->RemoveField(west));
	EXPECT_FALSE(ground->HasField(west));
	EXPECT_EQ(ground->GetFieldCount(), 1u);
	RunFixedSteps(90);
	EXPECT_LT(westBall->GetWorldPosition().y, 0.0f);
	EXPECT_NEAR(eastBall->GetWorldPosition().y, 2.5f, 0.02f);
}

TEST_F(HeightFieldColliderTest, CellMaterialSetsFriction) {
	SLT_SKIP_WITHOUT_FIELDS();
	PhysicsMaterial grippy;
	grippy.friction = 1.0f;
	PhysicsMaterial slippery;
	slippery.friction = 0.0f;

	Handle<HeightFieldCollider> ground = MakeGround();
	ground->SetMaterial(Handle<PhysicsMaterial>(&grippy));
	const Handle<PhysicsMaterial> cellMaterials[2] = {{}, Handle<PhysicsMaterial>(&slippery)};
	ground->SetCellMaterials(cellMaterials);
	Field field = FlatField(Vec3{-8.0f, 0.0f, -16.0f}, 129, 33, 0.0f);
	field.cells.assign(128u * 32u, 0);
	for (u32 z = 16; z < 32; ++z) {
		for (u32 x = 0; x < 128; ++x) {
			field.cells[z * 128u + x] = 1;
		}
	}
	ASSERT_NE(Add(ground, field), 0u);

	auto slide = [&](const char* name, f32 z) {
		Handle<SceneObject> box = MakeBox(name, Vec3{0.0f, 0.55f, z}, Vec3{1.0f, 1.0f, 1.0f});
		RunFixedSteps(30);
		box->GetComponent<Rigidbody>()->SetLinearVelocity(Vec3{20.0f, 0.0f, 0.0f});
		RunFixedSteps(240);
		return box->GetWorldPosition().x;
	};
	const f32 grippyX = slide("grippy", -8.0f);
	const f32 slipperyX = slide("slippery", 8.0f);
	ASSERT_GT(grippyX, 1.0f);
	EXPECT_GT(slipperyX, grippyX * 1.5f);
}

TEST_F(HeightFieldColliderTest, RigidbodyObjectIsRefused) {
	SLT_SKIP_WITHOUT_FIELDS();
	JobSystem::Initialize();
	LogManager::Initialize({false, false});
	auto sink = std::make_shared<WarningSink>();
	LogManager::AddSink(sink);

	Handle<SceneObject> object = MakeObject("moving ground", Vec3{});
	Handle<Rigidbody> body = object->AddComponent<Rigidbody>();
	body->SetKinematic(true);
	Handle<HeightFieldCollider> ground = object->AddComponent<HeightFieldCollider>();
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 2.0f)), 0u);

	Handle<SceneObject> ball = MakeBall("ball", Vec3{0.0f, 6.0f, 0.0f});
	RunFixedSteps(150);
	LogManager::Terminate();
	JobSystem::Terminate();

	EXPECT_EQ(sink->CountMatching("'moving ground' has a HeightFieldCollider under a Rigidbody (height fields are static only). Remove the Rigidbody"), 1u);
	EXPECT_FALSE(ground->IsInSimulation());
	EXPECT_EQ(ground->GetFieldCount(), 1u);
	EXPECT_LT(ball->GetWorldPosition().y, 0.0f);
}

TEST_F(HeightFieldColliderTest, FieldKeepsEachHeight) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround(Vec3{3.0f, 7.0f, -2.0f});
	Field field;
	field.layout.position = Vec3{1.0f, 0.5f, 1.0f};
	field.layout.samplesX = 17;
	field.layout.samplesZ = 13;
	field.layout.spacing = 0.75f;
	field.layout.heightBase = -3.0f;
	field.layout.heightStep = 0.01f;
	std::mt19937 random(7);
	std::uniform_int_distribution<u32> units(0, 65535);
	for (u32 index = 0; index < 17u * 13u; ++index) {
		field.heights.push_back(static_cast<u16>(units(random)));
	}
	const u32 id = Add(ground, field);
	ASSERT_NE(id, 0u);

	for (u32 z = 0; z < 13; ++z) {
		for (u32 x = 0; x < 17; ++x) {
			f32 height = 0.0f;
			ASSERT_TRUE(ground->GetFieldHeight(id, x, z, height));
			const f32 expected = 0.5f - 3.0f + 0.01f * static_cast<f32>(field.heights[z * 17u + x]);
			EXPECT_NEAR(height, expected, 0.0025f) << x << ", " << z;
		}
	}
	f32 height = 0.0f;
	EXPECT_FALSE(ground->GetFieldHeight(id, 17, 0, height));
	EXPECT_FALSE(ground->GetFieldHeight(id + 1, 0, 0, height));
}

TEST_F(HeightFieldColliderTest, RayHitsAFieldBeforeAStep) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround(Vec3{100.0f, 0.0f, 0.0f});
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 3.0f)), 0u);

	RaycastHit hit;
	ASSERT_TRUE(Physics::Raycast(Ray{Vec3{100.0f, 20.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}}, hit, 50.0f));
	EXPECT_NEAR(hit.point.y, 3.0f, 1e-3f);
	EXPECT_EQ(hit.collider.Get(), static_cast<Collider*>(ground.Get()));
	EXPECT_FALSE(Physics::Raycast(Ray{Vec3{0.0f, 20.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}}, hit, 50.0f));
}

TEST_F(HeightFieldColliderTest, FieldsFollowTheirObject) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 2.0f)), 0u);
	RunFixedSteps(1);

	ground->GetOwner()->SetWorldPosition(Vec3{200.0f, 1.0f, 0.0f});
	Handle<SceneObject> ball = MakeBall("ball", Vec3{200.0f, 8.0f, 0.0f});
	RunFixedSteps(180);
	EXPECT_NEAR(ball->GetWorldPosition().y, 3.5f, 0.02f);

	RaycastHit hit;
	EXPECT_FALSE(Physics::Raycast(Ray{Vec3{0.0f, 20.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}}, hit, 50.0f));
}

TEST_F(HeightFieldColliderTest, ContactSpansFields) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	const u32 west = Add(ground, FlatField(Vec3{-16.0f, 0.0f, -8.0f}, 17, 17, 2.0f));
	const u32 east = Add(ground, FlatField(Vec3{0.0f, 0.0f, -8.0f}, 17, 17, 2.0f));

	Handle<SceneObject> box = MakeBox("box", Vec3{0.0f, 2.6f, 0.0f}, Vec3{2.0f, 1.0f, 2.0f});
	Handle<TouchCounter> counter = box->AddComponent<TouchCounter>();
	RunFixedSteps(90);
	EXPECT_EQ(counter->enters, 1);
	EXPECT_EQ(counter->exits, 0);

	ASSERT_TRUE(ground->RemoveField(west));
	RunFixedSteps(30);
	EXPECT_EQ(counter->exits, 0);
	EXPECT_NEAR(box->GetWorldPosition().y, 2.5f, 0.05f);

	ASSERT_TRUE(ground->RemoveField(east));
	RunFixedSteps(30);
	EXPECT_EQ(counter->enters, 1);
	EXPECT_EQ(counter->exits, 1);
}

TEST_F(HeightFieldColliderTest, BodyMovesAcrossFields) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -8.0f}, 17, 17, 2.0f)), 0u);
	ASSERT_NE(Add(ground, FlatField(Vec3{0.0f, 0.0f, -8.0f}, 17, 17, 2.0f)), 0u);

	Handle<SceneObject> box = MakeBox("box", Vec3{-8.0f, 2.6f, 0.0f}, Vec3{2.0f, 1.0f, 2.0f});
	Handle<TouchCounter> counter = box->AddComponent<TouchCounter>();
	RunFixedSteps(60);
	ASSERT_EQ(counter->enters, 1);

	box->SetWorldPosition(Vec3{8.0f, 2.5f, 0.0f});
	RunFixedSteps(30);
	EXPECT_EQ(counter->enters, 1);
	EXPECT_EQ(counter->exits, 0);
	EXPECT_NEAR(box->GetWorldPosition().y, 2.5f, 0.05f);
}

TEST_F(HeightFieldColliderTest, BodiesCrossBordersLevel) {
	SLT_SKIP_WITHOUT_FIELDS();
	PhysicsMaterial slippery;
	slippery.friction = 0.2f;
	MakeTiles(4, 8)->SetMaterial(Handle<PhysicsMaterial>(&slippery));

	auto cross = [&](Handle<SceneObject> mover, const Vec3& velocity, const Vec3& spin) {
		mover->GetComponent<Collider>()->SetMaterial(Handle<PhysicsMaterial>(&slippery));
		RunFixedSteps(5);
		const f32 rest = mover->GetWorldPosition().y;
		mover->GetComponent<Rigidbody>()->SetLinearVelocity(velocity);
		mover->GetComponent<Rigidbody>()->SetAngularVelocity(spin);
		f32 lift = 0.0f;
		for (u32 step = 0; step < 100; ++step) {
			RunFixedSteps(1);
			lift = std::max(lift, std::abs(mover->GetWorldPosition().y - rest));
		}
		SceneSystem::Destroy(mover);
		SceneSystem::EndFrame();
		return lift;
	};

	const f32 diagonal = std::sqrt(0.5f);
	const Vec3 routes[] = {
		{1.0f, 3.3f, 0.0f},
		{-1.0f, 3.3f, 0.0f},
		{0.0f, 3.3f, 1.0f},
		{0.0f, 3.3f, -1.0f},
		{diagonal, 0.0f, diagonal},
		{1.0f, 0.0f, 0.0f},
		{1.0f, 1e-6f, 0.0f},
		{1.0f, -2e-6f, 0.0f},
		{0.0f, -1e-6f, 1.0f},
		{0.0f, 2e-6f, -1.0f},
	};
	for (const Vec3& route : routes) {
		SCOPED_TRACE(::testing::Message() << route.x << ", " << route.z << " at " << route.y);
		const Vec3 ahead{route.x, 0.0f, route.z};
		const Vec3 start = ahead * -10.0f + Vec3{route.z, 0.0f, route.x} * route.y;
		Handle<SceneObject> ball = MakeBall("ball", start + Vec3{0.0f, 0.1f, 0.0f}, 0.1f);
		EXPECT_LT(cross(ball, ahead * 8.0f, Vec3{route.z, 0.0f, -route.x} * 80.0f), 0.01f);
		Handle<SceneObject> crate = MakeBox("crate", start + Vec3{0.0f, 0.5f, 0.0f}, Vec3{1.0f, 1.0f, 1.0f});
		EXPECT_LT(cross(crate, ahead * 10.0f, Vec3{}), 0.01f);
		Handle<SceneObject> capsule = MakeCapsule("capsule", start + Vec3{0.0f, 0.9f, 0.0f}, 0.4f, 1.8f);
		capsule->SetWorldRotation(Quat::AngleAxis(37.0f, Vec3{0.0f, 1.0f, 0.0f}));
		capsule->GetComponent<Rigidbody>()->SetFreezeRotationX(true);
		capsule->GetComponent<Rigidbody>()->SetFreezeRotationZ(true);
		EXPECT_LT(cross(capsule, ahead * 10.0f, Vec3{}), 0.01f);
	}
}

TEST_F(HeightFieldColliderTest, CapsulesSlideLevelAlongBorders) {
	SLT_SKIP_WITHOUT_FIELDS();
	PhysicsMaterial smooth;
	smooth.friction = 0.0f;
	MakeTiles(4, 8)->SetMaterial(Handle<PhysicsMaterial>(&smooth));
	EXPECT_LT(SlideAlongBorders(12, Handle<PhysicsMaterial>(&smooth)), 0.91f);
}

TEST_F(HeightFieldColliderTest, UnevenBordersLiftNoBody) {
	SLT_SKIP_WITHOUT_FIELDS();
	PhysicsMaterial smooth;
	smooth.friction = 0.0f;
	MakeTiles(4, 8, &Flat, 0.004f)->SetMaterial(Handle<PhysicsMaterial>(&smooth));
	EXPECT_LT(SlideAlongBorders(12, Handle<PhysicsMaterial>(&smooth)), 0.914f);
}

TEST_F(HeightFieldColliderTest, SplitGroundMovesBallsLikeOne) {
	SLT_SKIP_WITHOUT_FIELDS();
	std::vector<Vec3> paths[2];
	for (u32 split = 0; split < 2; ++split) {
		MakeTiles(split == 0 ? 1 : 4, split == 0 ? 32 : 8, &Hills);
		std::vector<Handle<SceneObject>> balls;
		for (i32 lane = 0; lane < 12; ++lane) {
			const f32 radius = 0.2f + 0.05f * static_cast<f32>(lane);
			const f32 z = 2.0f * static_cast<f32>(lane) - 11.0f;
			balls.push_back(MakeBall("ball", Vec3{-10.0f, Hills(-10.0f, z) + radius, z}, radius));
			balls.back()->GetComponent<Rigidbody>()->SetLinearVelocity(Vec3{6.0f, 0.0f, 0.0f});
		}
		for (u32 sample = 0; sample < 24; ++sample) {
			RunFixedSteps(5);
			for (const Handle<SceneObject>& ball : balls) {
				paths[split].push_back(ball->GetWorldPosition());
			}
		}
		SceneSystem::UnloadScene(_scene);
		SceneSystem::EndFrame();
		_scene = SceneSystem::CreateScene("height-fields");
	}
	ASSERT_EQ(paths[0].size(), paths[1].size());
	f32 apart = 0.0f;
	for (size_t index = 0; index < paths[0].size(); ++index) {
		apart = std::max(apart, (paths[0][index] - paths[1][index]).Length());
	}
	EXPECT_LT(apart, 0.01f);
}

TEST_F(HeightFieldColliderTest, BordersCarryBodiesLaidOnThem) {
	SLT_SKIP_WITHOUT_FIELDS();
	MakeTiles(4, 8);
	for (u32 round = 0; round < 10; ++round) {
		const bool upright = round % 2 == 1;
		std::vector<Handle<SceneObject>> bodies;
		std::vector<f32> starts;
		for (u32 index = 0; index < 45; ++index) {
			const f32 nudge = (static_cast<f32>((index / 3 + round) % 9) - 4.0f) * 1e-6f;
			const f32 radius = 0.18f + 0.03f * static_cast<f32>((index + round) % 10);
			starts.push_back(upright ? 0.7f : radius);
			const Vec3 spot{static_cast<f32>(index % 3) * 8.0f - 8.0f + nudge, starts.back(), static_cast<f32>(index / 3) * 2.0f - 14.0f};
			bodies.push_back(upright ? MakeCapsule("capsule", spot, radius, 1.4f) : MakeBall("ball", spot, radius));
			bodies.back()->SetWorldRotation(Quat::AngleAxis(37.0f * static_cast<f32>(index + round), Vec3{0.0f, 1.0f, 0.0f}));
			bodies.back()->GetComponent<Rigidbody>()->SetFreezeRotationX(upright);
			bodies.back()->GetComponent<Rigidbody>()->SetFreezeRotationZ(upright);
		}
		RunFixedSteps(40);
		for (size_t index = 0; index < bodies.size(); ++index) {
			const Vec3 spot = bodies[index]->GetWorldPosition();
			EXPECT_NEAR(spot.y, starts[index], 0.01f) << bodies[index]->name << " at " << spot.x << ", " << spot.z;
			SceneSystem::Destroy(bodies[index]);
		}
		SceneSystem::EndFrame();
	}
}

TEST_F(HeightFieldColliderTest, SlowBodiesStayLevelAtABorder) {
	SLT_SKIP_WITHOUT_FIELDS();
	PhysicsMaterial smooth;
	smooth.friction = 0.0f;
	MakeTiles(2, 16)->SetMaterial(Handle<PhysicsMaterial>(&smooth));
	std::vector<Handle<SceneObject>> bodies;
	for (u32 index = 0; index < 30; ++index) {
		const f32 speed = 0.194f + 0.0002f * static_cast<f32>(index);
		const Vec3 spot{-0.06f - speed * 0.4f, 0.8f, static_cast<f32>(index) - 14.63f};
		bodies.push_back(MakeCapsule("capsule", spot, 0.25f, 1.6f));
		bodies.back()->SetWorldRotation(Quat::AngleAxis(37.0f * static_cast<f32>(index), Vec3{0.0f, 1.0f, 0.0f}));
		bodies.back()->GetComponent<Collider>()->SetMaterial(Handle<PhysicsMaterial>(&smooth));
		Handle<Rigidbody> body = bodies.back()->GetComponent<Rigidbody>();
		body->SetFreezeRotationX(true);
		body->SetFreezeRotationY(true);
		body->SetFreezeRotationZ(true);
		body->SetSleepThreshold(0.0f);
		body->SetLinearVelocity(Vec3{speed, 0.0f, 0.03f});
	}
	f32 lowest = 0.8f;
	f32 highest = 0.8f;
	for (u32 step = 0; step < 120; ++step) {
		RunFixedSteps(1);
		for (const Handle<SceneObject>& body : bodies) {
			lowest = std::min(lowest, body->GetWorldPosition().y);
			highest = std::max(highest, body->GetWorldPosition().y);
		}
	}
	EXPECT_GT(bodies.front()->GetWorldPosition().x, 0.1f);
	EXPECT_GT(lowest, 0.798f);
	EXPECT_LT(highest, 0.81f);
}

TEST_F(HeightFieldColliderTest, CurbBetweenFieldsStopsABall) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	Field raised = FlatField(Vec3{0.0f, 0.0f, -8.0f}, 17, 17, 0.125f);
	raised.heights.back() = 0;
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -8.0f}, 17, 17, 0.0f)), 0u);
	ASSERT_NE(Add(ground, raised), 0u);
	Handle<SceneObject> balls[2] = {MakeBall("ball", Vec3{-1.0f, 0.5f, 0.2f}), MakeBall("ball", Vec3{-1.0f, 0.5f, 2.8f})};
	RunFixedSteps(1);
	for (const Handle<SceneObject>& ball : balls) {
		ball->GetComponent<Rigidbody>()->SetLinearVelocity(Vec3{1.0f, 0.0f, 0.0f});
		ball->GetComponent<Rigidbody>()->SetAngularVelocity(Vec3{0.0f, 0.0f, -2.0f});
	}
	RunFixedSteps(120);
	EXPECT_LT(balls[0]->GetWorldPosition().x, -0.3f);
	EXPECT_LT(balls[1]->GetWorldPosition().x, -0.3f);
}

TEST_F(HeightFieldColliderTest, BallRestsOverABorderSlot) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	Field east = FlatField(Vec3{0.0f, 0.0f, -8.0f}, 17, 17, 0.0f);
	east.cells.assign(16u * 16u, 0);
	for (u32 z = 0; z < 16; ++z) {
		east.cells[z * 16u] = HEIGHT_FIELD_OPEN_CELL;
	}
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -8.0f}, 17, 17, 0.0f)), 0u);
	ASSERT_NE(Add(ground, east), 0u);
	Handle<SceneObject> ball = MakeBall("ball", Vec3{0.5f, 0.8f, 0.9f}, 0.75f);
	RunFixedSteps(120);
	EXPECT_NEAR(ball->GetWorldPosition().y, std::sqrt(0.75f * 0.75f - 0.25f), 0.02f);
}

TEST_F(HeightFieldColliderTest, IgnoredGroundFillsNoSlot) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -8.0f}, 17, 17, 0.0f)), 0u);
	ASSERT_NE(Add(ground, FlatField(Vec3{1.0f, 0.0f, -8.0f}, 17, 17, 0.0f)), 0u);
	Handle<HeightFieldCollider> ignored = MakeGround();
	ignored->SetCollidesWithMode(PhysicsCategoryMatch::Only);
	ASSERT_NE(Add(ignored, FlatField(Vec3{0.0f, 0.0f, -8.0f}, 17, 17, 0.0f)), 0u);
	Handle<SceneObject> ball = MakeBall("ball", Vec3{0.5f, 0.8f, 0.9f}, 0.75f);
	RunFixedSteps(120);
	EXPECT_NEAR(ball->GetWorldPosition().y, std::sqrt(0.75f * 0.75f - 0.25f), 0.02f);
}

TEST_F(HeightFieldColliderTest, UnusableLayoutIsRefused) {
	Handle<HeightFieldCollider> ground = MakeGround();
	Field field = FlatField(Vec3{}, 9, 9, 1.0f);
	field.heights.pop_back();
	EXPECT_EQ(Add(ground, field), 0u);
	field = FlatField(Vec3{}, 9, 9, 1.0f);
	field.cells.assign(7, 0);
	EXPECT_EQ(Add(ground, field), 0u);
	field = FlatField(Vec3{}, 1, 9, 1.0f);
	EXPECT_EQ(Add(ground, field), 0u);
	field = FlatField(Vec3{}, 9, 9, 1.0f);
	field.layout.spacing = 0.0f;
	EXPECT_EQ(Add(ground, field), 0u);
	EXPECT_EQ(ground->GetFieldCount(), 0u);
}

TEST_F(HeightFieldColliderTest, PrototypeShapesStopABall) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 0.0f)), 0u);
	Handle<SceneObject> post = MakeObject("post", Vec3{0.0f, -500.0f, 0.0f});
	Handle<BoxCollider> box = post->AddComponent<BoxCollider>();
	box->SetSize(Vec3{1.0f, 1.0f, 1.0f});
	box->SetCenter(Vec3{0.0f, 0.5f, 0.0f});
	const u32 shapes = ground->AddPrototypeShapes(post, Vec3{5.0f, 0.0f, 5.0f}, Quat::Identity(), Vec3{1.0f, 2.0f, 1.0f});
	ASSERT_NE(shapes, 0u);
	EXPECT_EQ(ground->GetPrototypeShapesCount(), 1u);
	EXPECT_EQ(ground->GetFieldCount(), 1u);
	EXPECT_FALSE(ground->HasField(shapes));
	Handle<SceneObject> resting = MakeBall("resting", Vec3{5.0f, 6.0f, 5.0f});
	Handle<SceneObject> open = MakeBall("open", Vec3{-5.0f, 6.0f, 5.0f});
	RunFixedSteps(180);
	EXPECT_NEAR(resting->GetWorldPosition().y, 2.5f, 0.03f);
	EXPECT_NEAR(open->GetWorldPosition().y, 0.5f, 0.03f);

	EXPECT_TRUE(ground->RemovePrototypeShapes(shapes));
	EXPECT_FALSE(ground->RemovePrototypeShapes(shapes));
	EXPECT_EQ(ground->GetPrototypeShapesCount(), 0u);
	EXPECT_EQ(ground->GetFieldCount(), 1u);
	RunFixedSteps(120);
	EXPECT_NEAR(resting->GetWorldPosition().y, 0.5f, 0.03f);
}

TEST_F(HeightFieldColliderTest, PrototypeFollowsItsTurnAndScale) {
	SLT_SKIP_WITHOUT_FIELDS();
	Handle<HeightFieldCollider> ground = MakeGround();
	ASSERT_NE(Add(ground, FlatField(Vec3{-16.0f, 0.0f, -16.0f}, 33, 33, 0.0f)), 0u);
	Handle<SceneObject> post = MakeObject("post", Vec3{0.0f, -500.0f, 0.0f});
	Handle<SceneObject> branch = MakeObject("branch", Vec3{0.0f, -500.0f, 0.0f});
	branch->SetParent(post);
	branch->SetLocalPosition(Vec3{2.0f, 0.0f, 0.0f});
	Handle<BoxCollider> box = branch->AddComponent<BoxCollider>();
	box->SetSize(Vec3{1.0f, 1.0f, 1.0f});
	box->SetCenter(Vec3{0.0f, 0.5f, 0.0f});
	ASSERT_NE(ground->AddPrototypeShapes(post, Vec3{0.0f, 0.0f, 0.0f}, Quat::AngleAxis(90.0f, Vec3{0.0f, 1.0f, 0.0f}), Vec3{2.0f, 2.0f, 2.0f}), 0u);
	const Vec3 arm = Quat::AngleAxis(90.0f, Vec3{0.0f, 1.0f, 0.0f}) * Vec3{4.0f, 0.0f, 0.0f};
	RaycastHit hit;
	ASSERT_TRUE(Physics::Raycast(Ray{Vec3{arm.x, 10.0f, arm.z}, Vec3{0.0f, -1.0f, 0.0f}}, hit));
	EXPECT_NEAR(hit.point.y, 2.0f, 0.02f);
	ASSERT_TRUE(Physics::Raycast(Ray{Vec3{4.0f, 10.0f, 0.0f}, Vec3{0.0f, -1.0f, 0.0f}}, hit));
	EXPECT_NEAR(hit.point.y, 0.0f, 0.02f);
}

TEST_F(HeightFieldColliderTest, PrototypeWithoutCollidersAddsNothing) {
	Handle<HeightFieldCollider> ground = MakeGround();
	Handle<SceneObject> bare = MakeObject("bare", Vec3{0.0f, -500.0f, 0.0f});
	EXPECT_EQ(ground->AddPrototypeShapes(bare, Vec3{}, Quat::Identity(), Vec3{1.0f, 1.0f, 1.0f}), 0u);
	EXPECT_EQ(ground->AddPrototypeShapes(Handle<SceneObject>{}, Vec3{}, Quat::Identity(), Vec3{1.0f, 1.0f, 1.0f}), 0u);
	EXPECT_EQ(ground->GetPrototypeShapesCount(), 0u);
}

#endif

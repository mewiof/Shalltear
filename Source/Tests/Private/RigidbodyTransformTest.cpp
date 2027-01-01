#include "TestsPCH.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Scene.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/Window/FrameLoop.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#ifndef SHALLTEAR_SHARED

#include "Shalltear/Physics3D/Rigidbody.h"
SLT_DECLARE_LINKED_PACKAGE(Physics3D)

using namespace Shalltear;

namespace {

	constexpr f64 FIXED_STEP = 1.0 / 60.0;

	enum class Moment : u8 {
		EarlyFixedUpdate,
		FixedUpdate,
		AfterStep,
		EarlyUpdate,
		Update,
		UIUpdate,
		LateUpdate,
		Count,
	};
	constexpr RigidbodyInterpolation MODES[] = {RigidbodyInterpolation::None, RigidbodyInterpolation::Interpolate, RigidbodyInterpolation::Extrapolate};
	constexpr RigidbodyInterpolation DRAWN_MODES[] = {RigidbodyInterpolation::Interpolate, RigidbodyInterpolation::Extrapolate};

	class RigidbodyTransformFixture : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		SettingsPaths _paths;
		Handle<Scene> _scene;
		char _packageToken = 0;
		char _scriptToken = 0;
		std::function<void()> _scripts[static_cast<size_t>(Moment::Count)];
		std::unique_ptr<Time::FrameScope> _clock;
		FixedTimestep _steps{FIXED_STEP, 0.1};
		f64 _frameSeconds = FIXED_STEP;
		u32 _stepCount = 0;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 unique = counter.fetch_add(1);
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_rigidbody_transform_" + std::to_string(stamp) + "_" + std::to_string(unique));
			std::filesystem::create_directories(_root);
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());

			TypeRegistry::InitializePrimitives();
			Settings::Initialize(_paths);
			SceneSystem::Initialize();
			ModuleSystem::Initialize();

			RegisterScript(FrameStage::FixedUpdate, FrameStagePosition::Early, Moment::EarlyFixedUpdate);
			RegisterScript(FrameStage::Update, FrameStagePosition::Early, Moment::EarlyUpdate);
			SLT_CALL_LINKED_PACKAGE(Physics3D, &_packageToken);
			RegisterScript(FrameStage::FixedUpdate, FrameStagePosition::Normal, Moment::FixedUpdate);
			RegisterScript(FrameStage::FixedUpdate, FrameStagePosition::Late, Moment::AfterStep);
			RegisterScript(FrameStage::Update, FrameStagePosition::Normal, Moment::Update);
			RegisterScript(FrameStage::UIUpdate, FrameStagePosition::Normal, Moment::UIUpdate);
			RegisterScript(FrameStage::LateUpdate, FrameStagePosition::Normal, Moment::LateUpdate);

			_scene = SceneSystem::CreateScene("rigidbody-transform");
			ASSERT_TRUE(_scene.IsValid());
			StartClock(144.0);
#ifdef SHALLTEAR_PHYSICS_BACKEND_STUB
			GTEST_SKIP();
#endif
		}

		void TearDown() override {
			_clock.reset();
			SceneSystem::Terminate();
			FrameStages::UnregisterOwnedBy(&_scriptToken);
			FrameStages::UnregisterOwnedBy(&_packageToken);
			ModuleSystem::Terminate();
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		void RegisterScript(FrameStage stage, FrameStagePosition position, Moment moment) {
			FrameStages::Register(
				stage, position,
				[](const FrameStageArgs&, void* user) {
					if (const auto& script = *static_cast<std::function<void()>*>(user)) {
						script();
					}
				},
				&Script(moment), &_scriptToken);
		}

		std::function<void()>& Script(Moment moment) { return _scripts[static_cast<size_t>(moment)]; }

		void StartCase(f64 framesPerSecond) {
			for (std::function<void()>& script : _scripts) {
				script = {};
			}
			SceneSystem::UnloadScene(_scene);
			FrameStages::Run(FrameStage::EndFrame, FrameStageArgs{});
			_scene = SceneSystem::CreateScene("rigidbody-transform");
			StartClock(framesPerSecond);
		}

		void StartClock(f64 framesPerSecond) {
			_frameSeconds = 1.0 / framesPerSecond;
			_steps.Reset();
			_stepCount = 0;
			FrameTime frame;
			frame.fixedDeltaTime = static_cast<f32>(FIXED_STEP);
			_clock.reset();
			_clock = std::make_unique<Time::FrameScope>(frame);
		}

		void RunFrame() {
			const FrameStageArgs args;
			Time::BeginFrame(_frameSeconds);
			const u32 steps = Time::GetTimeScale() > 0.0f ? _steps.Advance(_frameSeconds) : 0;
			_stepCount += steps;
			for (u32 index = 0; index < steps; ++index) {
				FrameStages::Run(FrameStage::FixedUpdate, args);
			}
			FrameStages::Run(FrameStage::Update, args);
			FrameStages::Run(FrameStage::UIUpdate, args);
			FrameStages::Run(FrameStage::LateUpdate, args);
		}

		void RunFrames(u32 count) {
			for (u32 index = 0; index < count; ++index) {
				RunFrame();
			}
		}

		void RunScriptOnce(Moment moment, const std::function<void()>& script) {
			bool isDone = false;
			Script(moment) = [&] {
				if (!isDone) {
					isDone = true;
					script();
				}
			};
			while (!isDone) {
				RunFrame();
			}
			Script(moment) = {};
		}

		Vec3 SimulatedPosition(Handle<Rigidbody> body) {
			Vec3 position;
			bool isDone = false;
			Script(Moment::AfterStep) = [&] {
				position = body->GetOwner()->GetWorldPosition();
				isDone = true;
			};
			while (!isDone) {
				RunFrame();
			}
			Script(Moment::AfterStep) = {};
			return position;
		}

		Handle<Rigidbody> AddBody(Handle<SceneObject> object, RigidbodyInterpolation mode, const Vec3& velocity) {
			Handle<Rigidbody> body = object->AddComponent<Rigidbody>();
			body->SetUseGravity(false);
			body->SetAngularDamping(0.0f);
			body->SetSleepThreshold(0.0f);
			body->SetInterpolation(mode);
			body->SetLinearVelocity(velocity);
			return body;
		}

		Handle<Rigidbody> MakeBody(const Vec3& position, RigidbodyInterpolation mode, const Vec3& velocity = Vec3{}, Handle<SceneObject> parent = {}) {
			Handle<SceneObject> object = SceneSystem::CreateObject("body", _scene, parent);
			object->SetWorldPosition(position);
			return AddBody(object, mode, velocity);
		}
	};

} // anonymous namespace

TEST_F(RigidbodyTransformFixture, NestedBodiesMoveApart) {
	enum class Order : u8 {
		UpperFirst,
		LowerFirst,
		UpperEnabledAgain,
	};
	for (const Order order : {Order::UpperFirst, Order::LowerFirst, Order::UpperEnabledAgain}) {
		SCOPED_TRACE(static_cast<u32>(order));
		StartCase(144.0);
		Handle<SceneObject> object = SceneSystem::CreateObject("upper", _scene);
		Handle<Rigidbody> upper;
		if (order != Order::LowerFirst) {
			upper = AddBody(object, RigidbodyInterpolation::None, Vec3{5.0f, 0.0f, 0.0f});
		}
		Handle<Rigidbody> lower = MakeBody(Vec3{0.0f, 2.0f, 0.0f}, RigidbodyInterpolation::None, Vec3{0.0f, 0.0f, 2.0f}, object);
		if (order == Order::LowerFirst) {
			upper = AddBody(object, RigidbodyInterpolation::None, Vec3{5.0f, 0.0f, 0.0f});
		} else if (order == Order::UpperEnabledAgain) {
			RunFrames(3);
			upper->SetEnabled(false);
			upper->SetEnabled(true);
			upper->SetLinearVelocity(Vec3{5.0f, 0.0f, 0.0f});
		}
		for (u32 frame = 0; frame < 60; ++frame) {
			RunFrame();
			EXPECT_NEAR(lower->GetOwner()->GetWorldPosition().x, 0.0f, 1e-4f);
		}

		const Vec3 simulated = SimulatedPosition(lower);
		EXPECT_NEAR(simulated.x, 0.0f, 1e-4f);
		EXPECT_NEAR(simulated.z, 2.0f * static_cast<f32>(_stepCount * FIXED_STEP), 1e-3f);
	}
}

TEST_F(RigidbodyTransformFixture, SleepingLowerBodyStaysInPlace) {
	Handle<Rigidbody> upper = MakeBody(Vec3{}, RigidbodyInterpolation::None);
	Handle<Rigidbody> lower = MakeBody(Vec3{0.0f, 2.0f, 0.0f}, RigidbodyInterpolation::None, Vec3{}, upper->GetOwner());
	RunFrames(5);
	lower->Sleep();
	upper->SetLinearVelocity(Vec3{5.0f, 0.0f, 0.0f});
	RunFrames(60);

	EXPECT_TRUE(lower->IsSleeping());
	EXPECT_NEAR(lower->GetOwner()->GetWorldPosition().x, 0.0f, 1e-4f);
	EXPECT_GT(upper->GetOwner()->GetWorldPosition().x, 1.0f);
}

TEST_F(RigidbodyTransformFixture, SleepingBodyIsDrawnStill) {
	for (const RigidbodyInterpolation mode : MODES) {
		StartCase(144.0);
		Handle<Rigidbody> body = MakeBody(Vec3{}, mode, Vec3{1.0f, 0.0f, 0.0f});
		body->SetSleepThreshold(0.05f);
		body->SetLinearDamping(2.0f);
		for (u32 frame = 0; frame < 2000 && !body->IsSleeping(); ++frame) {
			RunFrame();
		}
		ASSERT_TRUE(body->IsSleeping());

		SceneObject& object = *body->GetOwner();
		const f32 place = object.GetWorldPosition().x;
		for (u32 frame = 0; frame < 30; ++frame) {
			RunFrame();
			EXPECT_EQ(object.GetWorldPosition().x, place);
		}
		body->WakeUp();
		EXPECT_NEAR(SimulatedPosition(body).x, place, 1e-6f);
	}
}

TEST_F(RigidbodyTransformFixture, ReleasedKinematicBodyStaysInPlace) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		StartCase(144.0);
		MakeBody(Vec3{100.0f, 0.0f, 0.0f}, RigidbodyInterpolation::Interpolate, Vec3{1.0f, 0.0f, 0.0f});
		Handle<Rigidbody> body = MakeBody(Vec3{}, mode);
		RunFrames(5);
		body->SetKinematic(true);
		for (u32 frame = 1; frame <= 50; ++frame) {
			body->GetOwner()->SetWorldPosition(Vec3{0.4f * static_cast<f32>(frame), 0.0f, 0.0f});
			RunFrame();
		}
		RunFrames(5);

		RunScriptOnce(Moment::Update, [&] { body->SetKinematic(false); });
		for (u32 frame = 0; frame < 10; ++frame) {
			EXPECT_NEAR(body->GetOwner()->GetWorldPosition().x, 20.0f, 1e-3f);
			RunFrame();
		}
	}
}

#endif

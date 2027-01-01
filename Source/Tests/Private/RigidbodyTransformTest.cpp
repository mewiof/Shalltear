#include "TestsPCH.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene/Behavior.h"
#include "Shalltear/Core/Scene/Scene.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/Window/FrameLoop.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#ifndef SHALLTEAR_SHARED

#include "Shalltear/Physics3D/Colliders.h"
#include "Shalltear/Physics3D/Joints.h"
#include "Shalltear/Physics3D/PhysicsListener.h"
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
	constexpr Moment SCRIPT_MOMENTS[] = {Moment::EarlyFixedUpdate, Moment::FixedUpdate, Moment::EarlyUpdate, Moment::Update, Moment::UIUpdate, Moment::LateUpdate};
	constexpr Moment DRAWN_MOMENTS[] = {Moment::UIUpdate, Moment::LateUpdate};

	constexpr bool IsBeforeStep(Moment moment) {
		return moment == Moment::EarlyFixedUpdate || moment == Moment::FixedUpdate;
	}

	constexpr RigidbodyInterpolation MODES[] = {RigidbodyInterpolation::None, RigidbodyInterpolation::Interpolate, RigidbodyInterpolation::Extrapolate};
	constexpr RigidbodyInterpolation DRAWN_MODES[] = {RigidbodyInterpolation::Interpolate, RigidbodyInterpolation::Extrapolate};

	str CaseName(RigidbodyInterpolation mode, Moment moment, f64 framesPerSecond = 0.0) {
		return "mode " + std::to_string(static_cast<u32>(mode)) + ", moment " + std::to_string(static_cast<u32>(moment)) + ", " +
			   std::to_string(static_cast<u32>(framesPerSecond)) + " FPS";
	}

	class PortalVisitor : public Behavior, public PhysicsListener {
	public:
		SLT_REFLECT_COMPONENT(PortalVisitor, Behavior)
		SLT_END_REFLECT()

		Vec3 exit{};
		bool hasLeft = false;

		void OnTriggerEnter(Handle<Collider>) override {
			hasLeft = true;
			GetOwner()->SetWorldPosition(exit);
		}
	};
	SLT_REGISTER_TYPE(PortalVisitor)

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

TEST_F(RigidbodyTransformFixture, WritesFromAnyMomentTeleport) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		for (const Moment moment : SCRIPT_MOMENTS) {
			SCOPED_TRACE(CaseName(mode, moment));
			StartCase(144.0);
			Handle<Rigidbody> body = MakeBody(Vec3{}, mode, Vec3{5.0f, 0.0f, 0.0f});
			const SceneObject& object = *body->GetOwner();
			for (u32 attempt = 1; attempt <= 12; ++attempt) {
				RunFrames(5);
				const Vec3 place{-10.0f, 50.0f * static_cast<f32>(attempt), 3.0f};
				const Quat rotation = Quat::AngleAxis(15.0f * static_cast<f32>(attempt), Vec3::Up());
				RunScriptOnce(moment, [&] {
					body->GetOwner()->SetWorldPosition(place);
					body->GetOwner()->SetWorldRotation(rotation);
				});

				EXPECT_EQ(object.GetWorldPosition().y, place.y);
				EXPECT_EQ(object.GetWorldPosition().z, place.z);
				EXPECT_TRUE(Quat::Approximately(object.GetWorldRotation(), rotation));
				if (!IsBeforeStep(moment)) {
					EXPECT_EQ(object.GetWorldPosition().x, place.x);
				}

				const Vec3 simulated = SimulatedPosition(body);
				EXPECT_NEAR(simulated.x, place.x + 5.0f * static_cast<f32>(FIXED_STEP), IsBeforeStep(moment) ? 0.1f : 1e-3f);
				EXPECT_EQ(simulated.y, place.y);
				EXPECT_TRUE(Quat::Approximately(object.GetWorldRotation(), rotation));
			}
		}
	}
}

TEST_F(RigidbodyTransformFixture, SmallWriteIsDrawnWhereSet) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		for (const Moment moment : {Moment::Update, Moment::UIUpdate, Moment::LateUpdate}) {
			SCOPED_TRACE(CaseName(mode, moment));
			StartCase(144.0);
			Handle<Rigidbody> body = MakeBody(Vec3{}, mode, Vec3{5.0f, 5.0f, 0.0f});
			SceneObject& object = *body->GetOwner();
			for (u32 attempt = 0; attempt < 12; ++attempt) {
				RunFrames(5);
				Vec3 place;
				RunScriptOnce(moment, [&] {
					place = object.GetWorldPosition() + Vec3{0.01f, -0.02f, 0.0f};
					object.SetWorldPosition(place);
				});
				EXPECT_EQ(object.GetWorldPosition(), place);
			}
		}
	}
}

TEST_F(RigidbodyTransformFixture, LatePlacementIgnoresEarlierSpeed) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		for (const Moment moment : DRAWN_MOMENTS) {
			SCOPED_TRACE(CaseName(mode, moment));
			StartCase(144.0);
			Handle<Rigidbody> body = MakeBody(Vec3{0.0f, 100.0f, 0.0f}, mode, Vec3{2.0f, -30.0f, 1.0f});
			RunFrames(31);

			const Vec3 place = body->GetOwner()->GetWorldPosition() + Vec3{0.01f, -0.1f, 0.0f};
			RunScriptOnce(moment, [&] {
				body->SetLinearVelocity(Vec3{});
				body->GetOwner()->SetWorldPosition(place);
			});

			EXPECT_EQ(body->GetOwner()->GetWorldPosition(), place);
			EXPECT_EQ(SimulatedPosition(body).x, place.x);
			EXPECT_EQ(SimulatedPosition(body).y, place.y);
		}
	}
}

TEST_F(RigidbodyTransformFixture, TriggerMovesFallingBody) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		StartCase(144.0);
		Handle<SceneObject> zone = SceneSystem::CreateObject("zone", _scene);
		Handle<BoxCollider> box = zone->AddComponent<BoxCollider>();
		box->SetSize(Vec3{10.0f, 1.0f, 10.0f});
		box->SetTrigger(true);

		Handle<Rigidbody> body = MakeBody(Vec3{0.0f, 2.0f, 0.0f}, mode, Vec3{0.0f, -5.0f, 0.0f});
		body->GetOwner()->AddComponent<SphereCollider>();
		Handle<PortalVisitor> visitor = body->GetOwner()->AddComponent<PortalVisitor>();
		visitor->exit = Vec3{0.0f, 500.0f, 0.0f};
		for (u32 frame = 0; frame < 300 && !visitor->hasLeft; ++frame) {
			RunFrame();
		}

		ASSERT_TRUE(visitor->hasLeft);
		EXPECT_EQ(body->GetOwner()->GetWorldPosition().y, 500.0f);
		EXPECT_NEAR(SimulatedPosition(body).y, 500.0f, 0.1f);
	}
}

TEST_F(RigidbodyTransformFixture, SpawnedBodyStartsWherePlaced) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		StartCase(144.0);
		MakeBody(Vec3{100.0f, 0.0f, 0.0f}, RigidbodyInterpolation::Interpolate, Vec3{1.0f, 0.0f, 0.0f});
		RunFrames(7);

		Handle<Rigidbody> body;
		RunScriptOnce(Moment::Update, [&] {
			body = MakeBody(Vec3{}, mode);
			body->GetOwner()->SetWorldPosition(Vec3{0.0f, 50.0f, 0.0f});
		});

		EXPECT_EQ(body->GetOwner()->GetWorldPosition().y, 50.0f);
		EXPECT_EQ(SimulatedPosition(body).y, 50.0f);
	}
}

TEST_F(RigidbodyTransformFixture, PausedGameTakesWrites) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		for (const Moment moment : {Moment::Update, Moment::LateUpdate}) {
			SCOPED_TRACE(CaseName(mode, moment));
			StartCase(144.0);
			Handle<Rigidbody> body = MakeBody(Vec3{}, mode, Vec3{5.0f, 0.0f, 0.0f});
			RunFrames(33);

			Time::SetTimeScale(0.0f);
			RunScriptOnce(moment, [&] { body->GetOwner()->SetWorldPosition(Vec3{-20.0f, 50.0f, 0.0f}); });
			RunFrames(20);
			EXPECT_EQ(body->GetOwner()->GetWorldPosition(), (Vec3{-20.0f, 50.0f, 0.0f}));

			Time::SetTimeScale(1.0f);
			EXPECT_EQ(SimulatedPosition(body).y, 50.0f);
		}
	}
}

TEST_F(RigidbodyTransformFixture, TurnedBodyKeepsMoving) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		for (const Moment moment : SCRIPT_MOMENTS) {
			for (const f64 framesPerSecond : {60.0, 61.0, 144.0}) {
				SCOPED_TRACE(CaseName(mode, moment, framesPerSecond));
				StartCase(framesPerSecond);
				Handle<Rigidbody> body = MakeBody(Vec3{}, mode, Vec3{5.0f, 0.0f, 0.0f});
				const SceneObject& object = *body->GetOwner();
				RunFrames(10);

				f32 yaw = 0.0f;
				Script(moment) = [&] {
					yaw += 3.0f;
					body->GetOwner()->SetWorldRotation(Quat::AngleAxis(yaw, Vec3::Up()));
				};
				f32 last = object.GetWorldPosition().x;
				const f32 perFrame = 5.0f * static_cast<f32>(_frameSeconds);
				for (u32 frame = 0; frame < 60; ++frame) {
					RunFrame();
					EXPECT_NEAR(object.GetWorldPosition().x - last, perFrame, perFrame * 0.01f);
					last = object.GetWorldPosition().x;
				}
				Script(moment) = {};

				const f32 simulated = SimulatedPosition(body).x;
				EXPECT_NEAR(simulated, 5.0f * static_cast<f32>(_stepCount * FIXED_STEP), 1e-3f);
				EXPECT_TRUE(Quat::Approximately(object.GetWorldRotation(), Quat::AngleAxis(yaw, Vec3::Up())));
			}
		}
	}
}

TEST_F(RigidbodyTransformFixture, SmallMovesAddToMotion) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		for (const Moment moment : SCRIPT_MOMENTS) {
			SCOPED_TRACE(CaseName(mode, moment));
			StartCase(60.0);
			Handle<Rigidbody> body = MakeBody(Vec3{}, mode, Vec3{5.0f, 0.0f, 0.0f});
			RunFrames(10);

			f32 added = 0.0f;
			Script(moment) = [&] {
				SceneObject& object = *body->GetOwner();
				object.SetWorldPosition(object.GetWorldPosition() + Vec3{0.01f, 0.0f, 0.02f});
				added += 0.01f;
			};
			RunFrames(60);
			Script(moment) = {};

			const Vec3 simulated = SimulatedPosition(body);
			EXPECT_NEAR(simulated.x, 5.0f * static_cast<f32>(_stepCount * FIXED_STEP) + added, 2e-3f);
			EXPECT_NEAR(simulated.z, 2.0f * added, 2e-3f);
		}
	}
}

TEST_F(RigidbodyTransformFixture, RewrittenPoseKeepsBodySmooth) {
	for (const f32 distance : {0.0f, 2000.0f}) {
		for (const RigidbodyInterpolation mode : DRAWN_MODES) {
			for (const Moment moment : SCRIPT_MOMENTS) {
				SCOPED_TRACE(CaseName(mode, moment) + ", " + std::to_string(distance) + " m");
				StartCase(144.0);
				Handle<SceneObject> parent = SceneSystem::CreateObject("parent", _scene);
				parent->SetWorldPosition(Vec3{distance + 3.5f, -7.25f, 11.125f});
				parent->SetWorldRotation(Quat::FromEuler(23.0f, 47.0f, 71.0f));
				parent->SetLocalScale(Vec3{1.7f, 1.7f, 1.7f});
				Handle<Rigidbody> body = MakeBody(Vec3{distance, 0.0f, 0.0f}, mode, Vec3{5.0f, 0.0f, 0.0f}, parent);
				SceneObject& object = *body->GetOwner();
				RunFrames(10);

				Script(moment) = [&] {
					object.SetWorldPosition(object.GetWorldPosition());
					object.SetWorldRotation(object.GetWorldRotation());
				};
				f32 last = object.GetWorldPosition().x;
				const f32 perFrame = 5.0f * static_cast<f32>(_frameSeconds);
				for (u32 frame = 0; frame < 60; ++frame) {
					RunFrame();
					EXPECT_NEAR(object.GetWorldPosition().x - last, perFrame, perFrame * 0.03f);
					last = object.GetWorldPosition().x;
				}
				Script(moment) = {};
				EXPECT_NEAR(SimulatedPosition(body).x - distance, 5.0f * static_cast<f32>(_stepCount * FIXED_STEP), 0.02f);
			}
		}
	}
}

TEST_F(RigidbodyTransformFixture, MovingParentCarriesBodySmoothly) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		for (const Moment moment : SCRIPT_MOMENTS) {
			SCOPED_TRACE(CaseName(mode, moment));
			StartCase(144.0);
			Handle<SceneObject> parent = SceneSystem::CreateObject("parent", _scene);
			Handle<Rigidbody> body = MakeBody(Vec3{1.0f, 2.0f, 3.0f}, mode, Vec3{2.0f, 0.0f, 0.0f}, parent);
			RunFrames(10);

			Script(moment) = [&] {
				const f32 perCall = 10.0f * static_cast<f32>(IsBeforeStep(moment) ? FIXED_STEP : _frameSeconds);
				parent->SetWorldPosition(parent->GetWorldPosition() + Vec3{perCall, 0.0f, 0.0f});
			};
			RunFrames(2);
			auto place = [&] { return body->GetOwner()->GetWorldPosition().x - parent->GetWorldPosition().x; };
			f32 last = place();
			const f32 perFrame = 2.0f * static_cast<f32>(_frameSeconds);
			for (u32 frame = 0; frame < 60; ++frame) {
				RunFrame();
				EXPECT_NEAR(place() - last, perFrame, perFrame * 0.05f);
				last = place();
			}
			Script(moment) = {};

			SimulatedPosition(body);
			EXPECT_NEAR(place(), 1.0f + 2.0f * static_cast<f32>(_stepCount * FIXED_STEP), 0.04f);
		}
	}
}

TEST_F(RigidbodyTransformFixture, HeldBodyIsDrawnInPlace) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		for (const Moment moment : {Moment::Update, Moment::LateUpdate}) {
			SCOPED_TRACE(CaseName(mode, moment));
			StartCase(144.0);
			Handle<Rigidbody> body = MakeBody(Vec3{0.0f, 10.0f, 0.0f}, mode, Vec3{0.0f, -5.0f, 0.0f});
			const Quat rotation = Quat::AngleAxis(33.0f, Vec3{1.0f, 2.0f, 3.0f}.Normalized());
			body->SetUseGravity(true);
			body->SetAngularVelocity(Vec3{0.0f, 4.0f, 0.0f});
			Script(moment) = [&] {
				body->GetOwner()->SetWorldPosition(Vec3{0.0f, 10.0f, 0.0f});
				body->GetOwner()->SetWorldRotation(rotation);
			};
			for (u32 frame = 0; frame < 60; ++frame) {
				RunFrame();
				EXPECT_EQ(body->GetOwner()->GetWorldPosition().y, 10.0f);
				EXPECT_EQ(body->GetOwner()->GetWorldRotation(), rotation);
			}
		}
	}
}

TEST_F(RigidbodyTransformFixture, ScriptsReadSimulatedPose) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		StartCase(144.0);
		Handle<Rigidbody> body = MakeBody(Vec3{}, mode, Vec3{5.0f, 0.0f, 0.0f});
		const SceneObject& object = *body->GetOwner();
		f32 simulated = 0.0f;
		f32 previous = 0.0f;
		u32 apart = 0;
		Script(Moment::AfterStep) = [&] {
			previous = simulated;
			simulated = object.GetWorldPosition().x;
		};
		Script(Moment::FixedUpdate) = Script(Moment::Update) = [&] { EXPECT_EQ(object.GetWorldPosition().x, simulated); };
		Script(Moment::LateUpdate) = [&] {
			const f32 drawn = object.GetWorldPosition().x;
			if (mode == RigidbodyInterpolation::Interpolate) {
				EXPECT_GE(drawn, previous);
				EXPECT_LE(drawn, simulated);
			} else {
				EXPECT_GE(drawn, simulated);
			}
			apart += drawn != simulated ? 1 : 0;
		};
		RunFrames(60);
		EXPECT_GT(apart, 30u);
	}
}

TEST_F(RigidbodyTransformFixture, NestedBodiesMoveApart) {
	enum class Order : u8 {
		UpperFirst,
		LowerFirst,
		UpperEnabledAgain,
	};
	for (const Order order : {Order::UpperFirst, Order::LowerFirst, Order::UpperEnabledAgain}) {
		for (const RigidbodyInterpolation upperMode : MODES) {
			for (const RigidbodyInterpolation lowerMode : MODES) {
				SCOPED_TRACE(std::to_string(static_cast<u32>(order)) + " " + std::to_string(static_cast<u32>(upperMode)) + " " + std::to_string(static_cast<u32>(lowerMode)));
				StartCase(144.0);
				Handle<SceneObject> object = SceneSystem::CreateObject("upper", _scene);
				Handle<Rigidbody> upper;
				if (order != Order::LowerFirst) {
					upper = AddBody(object, upperMode, Vec3{5.0f, 0.0f, 0.0f});
				}
				Handle<Rigidbody> lower = MakeBody(Vec3{0.0f, 2.0f, 0.0f}, lowerMode, Vec3{0.0f, 0.0f, 2.0f}, object);
				if (order == Order::LowerFirst) {
					upper = AddBody(object, upperMode, Vec3{5.0f, 0.0f, 0.0f});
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

TEST_F(RigidbodyTransformFixture, ReparentedBodyStaysInPlace) {
	for (const Moment moment : SCRIPT_MOMENTS) {
		for (const RigidbodyInterpolation mode : MODES) {
			SCOPED_TRACE(CaseName(mode, moment));
			StartCase(144.0);
			Handle<Rigidbody> item = MakeBody(Vec3{0.0f, 2.0f, 0.0f}, mode);
			Handle<Rigidbody> carrier = MakeBody(Vec3{}, RigidbodyInterpolation::Interpolate, Vec3{5.0f, 0.0f, 0.0f});
			RunFrames(11);

			RunScriptOnce(moment, [&] { item->GetOwner()->SetParent(carrier->GetOwner()); });
			for (u32 frame = 0; frame < 30; ++frame) {
				RunFrame();
				EXPECT_NEAR(item->GetOwner()->GetWorldPosition().x, 0.0f, 1e-3f);
			}
		}
	}
}

TEST_F(RigidbodyTransformFixture, JointedBodiesFollowTurnedUpperBody) {
	auto run = [this](RigidbodyInterpolation mode, Moment moment) {
		StartCase(144.0);
		Handle<Rigidbody> frame = MakeBody(Vec3{}, mode, Vec3{20.0f, 0.0f, 0.0f});
		frame->GetOwner()->AddComponent<BoxCollider>();
		const Vec3 places[] = {{1.2f, 0.0f, 1.0f}, {-1.2f, 0.0f, -1.0f}};
		std::vector<Handle<Rigidbody>> wheels;
		for (const Vec3& place : places) {
			Handle<Rigidbody> wheel = MakeBody(place, mode, Vec3{20.0f, 0.0f, 0.0f}, frame->GetOwner());
			wheel->GetOwner()->AddComponent<SphereCollider>()->SetRadius(0.3f);
			Handle<HingeJoint> joint = wheel->GetOwner()->AddComponent<HingeJoint>();
			joint->SetEnabled(false);
			joint->SetConnectedBody(frame);
			joint->SetEnabled(true);
			wheel->SetAngularVelocity(Vec3{40.0f, 0.0f, 0.0f});
			wheels.push_back(wheel);
		}
		RunFrames(31);

		f32 open = 0.0f;
		auto measure = [&] {
			const SceneObject& upper = *frame->GetOwner();
			for (size_t index = 0; index < wheels.size(); ++index) {
				const Vec3 place = upper.GetWorldRotation().Inverse() * (wheels[index]->GetOwner()->GetWorldPosition() - upper.GetWorldPosition());
				open = std::max(open, (place - places[index]).Length());
			}
		};
		Script(Moment::AfterStep) = measure;
		u32 calls = 0;
		Script(moment) = [&] {
			SceneObject& upper = *frame->GetOwner();
			if (++calls == 20) {
				upper.SetWorldPosition(Vec3{-300.0f, 5.0f, 40.0f});
			}
			upper.SetWorldRotation((Quat::AngleAxis(2.0f, Vec3::Up()) * upper.GetWorldRotation()).Normalized());
		};
		for (u32 index = 0; index < 90; ++index) {
			RunFrame();
			if (mode == RigidbodyInterpolation::Interpolate) {
				measure();
			}
		}
		return open;
	};

	for (const Moment moment : SCRIPT_MOMENTS) {
		const f32 plain = run(RigidbodyInterpolation::None, moment);
		for (const RigidbodyInterpolation mode : DRAWN_MODES) {
			SCOPED_TRACE(CaseName(mode, moment));
			EXPECT_LT(run(mode, moment), plain + 2e-3f);
		}
	}
}

TEST_F(RigidbodyTransformFixture, LowerBodyIsDrawnWithUpperBody) {
	for (const RigidbodyInterpolation mode : DRAWN_MODES) {
		for (const Moment moment : SCRIPT_MOMENTS) {
			SCOPED_TRACE(CaseName(mode, moment));
			StartCase(144.0);
			Handle<Rigidbody> upper = MakeBody(Vec3{}, mode, Vec3{20.0f, 0.0f, 0.0f});
			Handle<Rigidbody> lower = MakeBody(Vec3{0.0f, 2.0f, 0.0f}, mode, Vec3{20.0f, 0.0f, 0.0f}, upper->GetOwner());
			RunFrames(11);

			RunScriptOnce(moment, [&] { upper->GetOwner()->SetWorldPosition(Vec3{-300.0f, 5.0f, 40.0f}); });
			for (u32 frame = 0; frame < 12; ++frame) {
				EXPECT_NEAR(lower->GetOwner()->GetWorldPosition().x, upper->GetOwner()->GetWorldPosition().x, 1e-3f);
				RunFrame();
			}
		}
	}
}

TEST_F(RigidbodyTransformFixture, MovedPivotBetweenBodiesMovesLowerBody) {
	for (const Moment moment : SCRIPT_MOMENTS) {
		SCOPED_TRACE(CaseName(RigidbodyInterpolation::Interpolate, moment));
		StartCase(144.0);
		Handle<Rigidbody> upper = MakeBody(Vec3{}, RigidbodyInterpolation::Interpolate, Vec3{5.0f, 0.0f, 0.0f});
		Handle<SceneObject> pivot = SceneSystem::CreateObject("pivot", _scene, upper->GetOwner());
		Handle<Rigidbody> lower = MakeBody(Vec3{0.0f, 2.0f, 0.0f}, RigidbodyInterpolation::Interpolate, Vec3{5.0f, 0.0f, 0.0f}, pivot);
		RunFrames(11);

		RunScriptOnce(moment, [&] {
			upper->GetOwner()->SetWorldPosition(upper->GetOwner()->GetWorldPosition() + Vec3{0.0f, 50.0f, 0.0f});
			pivot->SetLocalPosition(Vec3{0.0f, 0.0f, 3.0f});
		});

		const Vec3 simulated = SimulatedPosition(lower);
		EXPECT_NEAR(simulated.x, 5.0f * static_cast<f32>(_stepCount * FIXED_STEP), 2e-3f);
		EXPECT_NEAR(simulated.y, 52.0f, 1e-3f);
		EXPECT_NEAR(simulated.z, 3.0f, 1e-3f);
	}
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

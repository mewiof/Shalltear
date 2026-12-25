#include "TestsPCH.h"

#include "Graphics/RHIBackend.h"

#include "WebGPUTestSupport.h"

#include <array>
#include <chrono>

using namespace Shalltear;

namespace {

	constexpr std::string_view Red = "@fragment fn PSMain() -> @location(0) vec4f { return vec4f(1.0, 0.0, 0.0, 1.0); }\n";
	constexpr std::string_view Blue = "@fragment fn PSMain() -> @location(0) vec4f { return vec4f(0.0, 0.0, 1.0, 1.0); }\n";
	constexpr std::string_view Broken = "@fragment fn PSMain() -> @location(0) vec4f { return missing_name; }\n";

	constexpr std::string_view CountingKernel = R"(@group(3) @binding(1) var<storage, read_write> heap : array<atomic<u32>>;
@group(3) @binding(2) var<uniform> bases : array<vec4u, 16>;
@compute @workgroup_size(1) fn CSMain() {
	atomicAdd(&heap[bases[0].x / 4u], 1u);
}
)";

	constexpr RHI::DescriptorBindingDesc KernelBuffer[] = {{0, 0, RHI::DescriptorType::StorageBuffer, RHI::ShaderStage::Compute}};

	class WebGPUPipelineTest : public WebGPUTest::Fixture {
	protected:
		RHI::TextureHandle _target;

		void SetUp() override {
			WebGPUTest::Fixture::SetUp();
			if (_device) {
				_target = MakeTarget({2, 2});
			}
		}

		void TearDown() override {
			if (_device && _target.IsValid()) {
				_device->DestroyResource(_target);
			}
			WebGPUTest::Fixture::TearDown();
		}

		RHI::PipelineHandle Start(std::string_view pixel, RHI::CullMode cull = RHI::CullMode::Off) {
			return RHI::StartGraphicsPipeline(*_device, DrawDesc(pixel, 0, {}, cull));
		}

		std::array<u8, 3> Draw(RHI::PipelineHandle pipeline, RHI::FrontFace face = RHI::FrontFace::Clockwise) {
			RHI::CommandList& cmd = BeginPass(_target);
			cmd.SetPipeline(pipeline);
			cmd.SetFrontFace(face);
			cmd.Draw(3);
			EndPass(cmd, _target);
			const std::vector<u8> pixels = ReadTexture(_target, 2 * 2 * 4);
			return {pixels[0], pixels[1], pixels[2]};
		}

		template <typename TDone>
		bool PollUntil(TDone&& done) {
			const auto start = std::chrono::steady_clock::now();
			while (!done()) {
				if (std::chrono::steady_clock::now() - start > std::chrono::seconds(20)) {
					return false;
				}
				RHI::PollPipelineBuilds(*_device, true);
			}
			return true;
		}

		bool Settle(RHI::PipelineHandle pipeline) {
			return PollUntil([&] { return RHI::GetPipelineStatus(*_device, pipeline) != RHI::PipelineStatus::Building; });
		}

		u32 Errors() { return _log.Delivered().CountAtLeast(LogLevel::Error); }
	};

	constexpr std::array<u8, 3> Nothing{0, 0, 0};
	constexpr std::array<u8, 3> RedPixel{255, 0, 0};
	constexpr std::array<u8, 3> BluePixel{0, 0, 255};

} // namespace

TEST_F(WebGPUPipelineTest, DrawsAreDroppedUntilBuilt) {
	const RHI::PipelineHandle pipeline = Start(Red);
	ASSERT_TRUE(pipeline.IsValid());
	EXPECT_EQ(RHI::GetPipelineStatus(*_device, pipeline), RHI::PipelineStatus::Building);
	EXPECT_EQ(RHI::GetPipelineBuilds(*_device).unparsedBytes, WebGPUTest::FullscreenVertex.size() + Red.size());
	EXPECT_EQ(Draw(pipeline), Nothing);
	EXPECT_EQ(RHI::GetPipelineBuilds(*_device).droppedDraws, 1u);
	ASSERT_TRUE(Settle(pipeline));
	EXPECT_EQ(RHI::GetPipelineStatus(*_device, pipeline), RHI::PipelineStatus::Ready);
	EXPECT_EQ(RHI::GetPipelineBuilds(*_device).unparsedBytes, 0u);
	EXPECT_EQ(Draw(pipeline), RedPixel);
	EXPECT_EQ(RHI::GetPipelineBuilds(*_device).droppedDraws, 1u);
	EXPECT_EQ(Errors(), 0u) << _log.Delivered().Joined();
	_device->DestroyResource(pipeline);
}

TEST_F(WebGPUPipelineTest, OtherFrontFaceBuildsInBackground) {
	const RHI::PipelineHandle pipeline = Start(Red, RHI::CullMode::Back);
	ASSERT_TRUE(Settle(pipeline));
	const std::array<u8, 3> clockwise = Draw(pipeline);
	EXPECT_EQ(Draw(pipeline, RHI::FrontFace::CounterClockwise), Nothing);
	EXPECT_EQ(RHI::GetPipelineBuilds(*_device).faceBiasBuilds, 1u);
	EXPECT_EQ(RHI::GetPipelineBuilds(*_device).droppedDraws, 1u);
	EXPECT_EQ(RHI::GetPipelineStatus(*_device, pipeline), RHI::PipelineStatus::Ready);
	ASSERT_TRUE(PollUntil([&] { return RHI::GetPipelineBuilds(*_device).faceBiasBuilds == 0; }));
	const std::array<u8, 3> counter = Draw(pipeline, RHI::FrontFace::CounterClockwise);
	EXPECT_NE(clockwise, counter);
	EXPECT_TRUE(clockwise == RedPixel || counter == RedPixel);
	EXPECT_EQ(RHI::WebGPUInternal::GetPipelineVariantCount(*_device, pipeline), 2u);
	_device->DestroyResource(pipeline);
}

TEST_F(WebGPUPipelineTest, RefusedShaderNamesItsPipeline) {
	EXPECT_FALSE(MakeDraw(Broken, 0).IsValid());
	EXPECT_EQ(_log.Delivered().Count("CreateGraphicsPipeline failed ('WebGPUTestDraw')"), 1u) << _log.Delivered().Joined();
	EXPECT_NE(_log.Delivered().Joined().find("missing_name"), str::npos) << _log.Delivered().Joined();

	const RHI::PipelineHandle pipeline = Start(Broken);
	ASSERT_TRUE(pipeline.IsValid());
	ASSERT_TRUE(Settle(pipeline));
	EXPECT_EQ(RHI::GetPipelineStatus(*_device, pipeline), RHI::PipelineStatus::Failed);
	EXPECT_EQ(_log.Delivered().Count("CreateGraphicsPipeline failed ('WebGPUTestDraw')"), 2u) << _log.Delivered().Joined();
	_device->DestroyResource(pipeline);
}

TEST_F(WebGPUPipelineTest, DestroyedPipelineGetsNoResult) {
	const RHI::PipelineHandle gone = Start(Red);
	ASSERT_TRUE(gone.IsValid());
	_device->DestroyResource(gone);
	EXPECT_EQ(RHI::GetPipelineStatus(*_device, gone), RHI::PipelineStatus::Failed);
	const RHI::PipelineHandle pipeline = Start(Blue);
	ASSERT_EQ(pipeline.index, gone.index);
	ASSERT_TRUE(Settle(pipeline));
	ASSERT_TRUE(PollUntil([&] { return RHI::GetPipelineBuilds(*_device).unparsedBytes == 0; }));
	EXPECT_EQ(Draw(pipeline), BluePixel);
	EXPECT_EQ(Errors(), 0u) << _log.Delivered().Joined();
	_device->DestroyResource(pipeline);
}

TEST_F(WebGPUPipelineTest, DispatchesAreDroppedUntilBuilt) {
	const RHI::PipelineHandle kernel = RHI::StartComputePipeline(*_device, KernelDesc(CountingKernel, 0, KernelBuffer));
	const RHI::BufferHandle counter = MakeBuffer(16, RHI::BufferUsage::Storage | RHI::BufferUsage::TransferSrc | RHI::BufferUsage::TransferDst);
	ASSERT_TRUE(kernel.IsValid() && counter.IsValid());
	const std::array<u32, 4> zero{};
	_device->UploadBuffer(counter, WebGPUTest::BytesOf(zero));
	const auto dispatch = [&] {
		RHI::CommandList& cmd = *_device->BeginFrame();
		cmd.TransitionBuffer(counter, RHI::ResourceState::UnorderedAccess);
		cmd.SetPipeline(kernel);
		cmd.BindTransientSet(0, _device->CreateTransientSet(kernel, 0).WriteStorageBuffer(0, counter, 0, 16).Commit());
		cmd.Dispatch(1, 1, 1);
		cmd.TransitionBuffer(counter, RHI::ResourceState::TransferSrc);
		_device->EndFrame();
		_device->WaitIdle();
		u32 value = 0;
		std::memcpy(&value, ReadBuffer(counter, 16).data(), sizeof(value));
		return value;
	};
	EXPECT_EQ(dispatch(), 0u);
	EXPECT_EQ(RHI::GetPipelineBuilds(*_device).droppedDraws, 1u);
	ASSERT_TRUE(Settle(kernel));
	EXPECT_EQ(dispatch(), 1u);
	EXPECT_EQ(Errors(), 0u) << _log.Delivered().Joined();
	_device->DestroyResource(counter);
	_device->DestroyResource(kernel);
}

TEST_F(WebGPUPipelineTest, LostDeviceEndsItsBuilds) {
	const RHI::PipelineHandle gone = Start(Red);
	ASSERT_TRUE(gone.IsValid());
	_device->SimulateLoss(0);
	ASSERT_TRUE(_device->Recover());
	EXPECT_EQ(RHI::GetPipelineStatus(*_device, gone), RHI::PipelineStatus::Failed);
	const RHI::PipelineHandle pipeline = Start(Blue);
	ASSERT_TRUE(Settle(pipeline));
	ASSERT_TRUE(PollUntil([&] { return RHI::GetPipelineBuilds(*_device).unparsedBytes == 0; }));
	EXPECT_EQ(Draw(pipeline), BluePixel);
	EXPECT_EQ(_log.Delivered().Count("CreateGraphicsPipeline failed"), 0u) << _log.Delivered().Joined();
	_device->DestroyResource(gone);
	_device->DestroyResource(pipeline);
}

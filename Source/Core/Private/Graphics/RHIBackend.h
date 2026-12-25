#pragma once

#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Graphics/ShaderTarget.h"

namespace Shalltear::RHI {

	class Device;

	ShaderTarget GetDeviceShaderTarget();

	enum class PipelineStatus : u8 {
		Building = 0,
		Ready,
		Failed
	};

	struct PipelineBuilds {
		size_t unparsedBytes = 0;
		u32 faceBiasBuilds = 0;
		u64 droppedDraws = 0;
	};

	bool BuildsPipelinesInBackground();
	// draws/dispatches dropped until it's ready
	PipelineHandle StartGraphicsPipeline(Device& device, const GraphicsPipelineDesc& desc);
	PipelineHandle StartComputePipeline(Device& device, const ComputePipelineDesc& desc);
	PipelineStatus GetPipelineStatus(const Device& device, PipelineHandle pipeline);
	void WaitForPipeline(Device& device, PipelineHandle pipeline);
	// set suspends when no frame was presented
	void PollPipelineBuilds(Device& device, bool suspends);
	PipelineBuilds GetPipelineBuilds(const Device& device);

} // namespace Shalltear::RHI

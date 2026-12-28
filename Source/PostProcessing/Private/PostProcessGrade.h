#pragma once

#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Math/Matrix.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/PostProcessing/PostProcessingAPI.h"

#include "PostProcessBlend.h"

namespace Shalltear::PostProcessOps {

	// linear Rec.709 in/out
	SHALLTEAR_POSTPROCESSING_API Mat3 WhiteBalanceMatrix(f32 temperature, f32 tint);

	SHALLTEAR_POSTPROCESSING_API Vec3 ToneMultiplier(const Color& color, f32 offset);

	struct GradeGroups {
		bool adjustments = false;
		bool whiteBalance = false;
		bool tones = false;

		bool Any() const { return adjustments || whiteBalance || tones; }
	};

	SHALLTEAR_POSTPROCESSING_API GradeGroups ContributingGroups(const ResolvedPostProcess& resolved);

	inline bool ChangesImage(const ResolvedPostProcess& resolved) {
		return resolved.BloomContributes() || resolved.VignetteContributes() || ContributingGroups(resolved).Any();
	}

} // namespace Shalltear::PostProcessOps

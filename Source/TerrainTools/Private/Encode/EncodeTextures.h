#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Pages/PageSource.h"

namespace Shalltear::TerrainTools {

	// blocks of normals/weights/wide appended to out in ParseCookedPage's order
	bool EncodeTextures(const TerrainImpl::PageData& page, const TerrainImpl::PageFormats& formats, Vector<u8>& out, str& outError);

} // namespace Shalltear::TerrainTools

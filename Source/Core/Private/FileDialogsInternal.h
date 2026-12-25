#pragma once

#include "Platform/FileDialogBackend.h"

#include "Shalltear/Core/CoreAPI.h"

namespace Shalltear::FileDialogsInternal {

	// null to restore family's backend
	SHALLTEAR_CORE_API void InstallBackend(const FileDialogBackend* backend);

} // namespace Shalltear::FileDialogsInternal

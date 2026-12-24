#pragma once

#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/UI/Style.h"

#include <span>
#include <string_view>

namespace Shalltear::EditorInternal {

	struct SelectorMatch {
		i32 specificity = 0;
		u8 pseudoStates = UI::PSEUDO_NONE;
		// states aside
		bool matches = false;
		bool applies = false;
	};

	SelectorMatch MatchSelectors(std::string_view selectors, std::span<const UI::StyleSelectorPart> path);

	str GetSelectorError(std::string_view selectors);

	bool IsClassName(std::string_view text);

	str SelectorLabel(std::string_view selectors);

} // namespace Shalltear::EditorInternal

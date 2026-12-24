#include "StyleSelectorMatch.h"

namespace Shalltear::EditorInternal {

	SelectorMatch MatchSelectors(std::string_view selectors, std::span<const UI::StyleSelectorPart> path) {
		SelectorMatch out;
		UI::StyleSheet probe;
		probe.Parse(str(selectors) + "{}");
		for (const UI::StyleRule& rule : probe.GetRules()) {
			const bool applies = UI::StyleSheet::Matches(rule, path);
			if (out.applies && !applies) {
				continue;
			}
			UI::StyleRule anyState = rule;
			anyState.target.pseudoStates = UI::PSEUDO_NONE;
			for (UI::StyleSelectorPart& part : anyState.ancestors) {
				part.pseudoStates = UI::PSEUDO_NONE;
			}
			if (UI::StyleSheet::Matches(anyState, path)) {
				out = SelectorMatch{rule.specificity, rule.target.pseudoStates, true, applies};
			}
		}
		return out;
	}

	str GetSelectorError(std::string_view selectors) {
		if (const size_t stray = selectors.find_first_of("{}/"); stray != std::string_view::npos) {
			return str("unexpected '") + selectors[stray] + "'";
		}
		UI::StyleSheet probe;
		Vector<UI::StyleSheetError> errors{GetMemoryResource(MemTag::Editor)};
		probe.Parse(str(selectors) + "{}", &errors);
		return errors.empty() ? str() : errors[0].reason;
	}

	bool IsClassName(std::string_view text) {
		UI::StyleSheet probe;
		probe.Parse(str(".") + str(text) + "{}");
		return probe.GetRules().size() == 1 && probe.GetRules()[0].target.classes[0] == StringHash(text);
	}

	str SelectorLabel(std::string_view selectors) {
		str out;
		for (const char c : selectors) {
			if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
				out += c;
			} else if (!out.empty() && out.back() != ' ') {
				out += ' ';
			}
		}
		return out;
	}

} // namespace Shalltear::EditorInternal

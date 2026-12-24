#include "UI/StyleMatch.h"

#include "UI/UIInternal.h"

namespace Shalltear::UI {

	bool StyleSheet::Matches(const StyleRule& rule, std::span<const StyleSelectorPart> path) {
		if (path.empty() || !MatchesPart(rule.target, path.front())) {
			return false;
		}
		auto up = [path](size_t& at, StyleSelectorPart& out) {
			if (++at >= path.size()) {
				return false;
			}
			out = path[at];
			return true;
		};
		return rule.ancestors.empty() || MatchAncestors(std::span<const StyleSelectorPart>(rule.ancestors), size_t{0}, up) == AncestorMatch::Found;
	}

	void Context::GetStylePath(ElementHandle handle, Vector<StyleSelectorPart>& out) const {
		out.clear();
		for (u32 index = _impl->ResolveIndex(handle); index != INVALID_UI_INDEX; index = _impl->E(index).parent) {
			out.push_back(_impl->IdentityOf(index));
		}
	}

} // namespace Shalltear::UI

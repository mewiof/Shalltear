#pragma once

#include "Shalltear/Core/UI/Style.h"

#include <bit>
#include <span>

namespace Shalltear::UI {

	[[nodiscard]] inline bool HasClass(const StyleSelectorPart& part, StringHash klass) {
		bool found = false;
		for (const StringHash& own : part.classes) {
			found |= own == klass;
		}
		return found;
	}

	[[nodiscard]] inline bool MatchesIdentity(const StyleSelectorPart& wanted, const StyleSelectorPart& element) {
		for (const StringHash& klass : wanted.classes) {
			if (klass != StringHash{} && !HasClass(element, klass)) {
				return false;
			}
		}
		return (wanted.tag == StringHash{} || wanted.tag == element.tag) && (wanted.id == StringHash{} || wanted.id == element.id);
	}

	[[nodiscard]] inline bool MatchesStates(u8 wanted, u8 states) {
		return wanted == PSEUDO_NONE || ((wanted & states) == wanted && wanted >= std::bit_floor(states));
	}

	[[nodiscard]] inline bool MatchesPart(const StyleSelectorPart& wanted, const StyleSelectorPart& element) {
		return MatchesIdentity(wanted, element) && MatchesStates(wanted.pseudoStates, element.pseudoStates);
	}

	enum class AncestorMatch : u8 {
		Found,
		Missed,
		// root passed (higher candidates would too)
		RanOut,
	};

	// up(cursor, out) should step to parent, false past root
	template <typename Cursor, typename Up>
	AncestorMatch MatchAncestors(std::span<const StyleSelectorPart> wanted, Cursor cursor, const Up& up) {
		StyleSelectorPart parent;
		while (up(cursor, parent)) {
			if (MatchesPart(wanted.back(), parent)) {
				const AncestorMatch rest = wanted.size() == 1 ? AncestorMatch::Found : MatchAncestors(wanted.first(wanted.size() - 1), cursor, up);
				if (rest != AncestorMatch::Missed) {
					return rest;
				}
			}
			if (wanted.back().isParent) {
				return AncestorMatch::Missed;
			}
		}
		return AncestorMatch::RanOut;
	}

} // namespace Shalltear::UI

#include "Graphics/FaultAddress.h"

#include <cstring>

namespace Shalltear::RHI {

	namespace {

		constexpr u64 NULL_ADDRESS_REACH = 64ull << 10;

		void AppendCount(str& text, const char* before, u64 count, const char* after) {
			text.append(before).append(std::to_string(count)).append(after);
		}

	} // anonymous namespace

	AddressRange RangeOfAllocation(std::span<const AddressRange> reported, u64 blockSize, u64 offset, u64 size) {
		AddressRange largest;
		for (const AddressRange& range : reported) {
			if (range.size > largest.size) {
				largest = range;
			}
		}
		// image reported as its whole memory block (damn NVIDIA driver)
		return largest.size >= blockSize ? AddressRange{largest.base + offset, size} : largest;
	}

	ResourceIdentity::ResourceIdentity(const char* name, AddressRange addresses) : range(addresses) {
		if (!name) {
			return;
		}
		const size_t length = std::strlen(name);
		size_t start = length < sizeof(debugName) ? 0 : length - sizeof(debugName) + 1;
		while ((name[start] & 0xC0) == 0x80) {
			++start;
		}
		std::memcpy(debugName, name + start, length - start + 1);
	}

	void DestroyedResources::Add(const ResourceIdentity& identity, const char* kind, u64 atMs) {
		if (identity.range.size == 0) {
			return;
		}
		if (_entries.size() < DESTROYED_HISTORY) {
			_entries.push_back({identity, kind, atMs});
			return;
		}
		_entries[_oldest] = {identity, kind, atMs};
		_oldest = (_oldest + 1) % DESTROYED_HISTORY;
	}

	void DestroyedResources::Clear() {
		_entries.clear();
		_oldest = 0;
	}

	FaultSuspect::FaultSuspect(u64 address, u64 precision) {
		const u64 below = precision > 0 ? precision - 1 : 0;
		_low = address & ~below;
		_high = address | below;
	}

	void FaultSuspect::Consider(const ResourceIdentity& identity, const char* kind, u64 destroyedMs) {
		const AddressRange& range = identity.range;
		if (range.size == 0 || range.base > _high) {
			return;
		}
		const u64 end = range.base + range.size;
		const u64 distance = end > _low ? 0 : _low - end + 1;
		Match& match = destroyedMs == LIVE ? _live : _destroyed;
		if (distance < match.distance || (distance == match.distance && destroyedMs >= match.destroyedMs)) {
			match = {&identity, kind, distance, destroyedMs};
		}
	}

	str FaultSuspect::Describe(u64 nowMs, const char* unknown) const {
		if (_high < NULL_ADDRESS_REACH) {
			return "null address";
		}
		if (!_live.identity && !_destroyed.identity) {
			return unknown;
		}
		const bool live = _live.identity && _live.distance <= _destroyed.distance;
		str text;
		Append(text, live ? _live : _destroyed, nowMs);
		if (live && _live.distance == 0 && _destroyed.distance == 0) {
			text.append(", was ");
			Append(text, _destroyed, nowMs);
		}
		return text;
	}

	void FaultSuspect::Append(str& text, const Match& match, u64 nowMs) {
		if (match.distance > 0) {
			AppendCount(text, "", match.distance - 1, " B past ");
		}
		text.append(match.kind);
		if (*match.identity->debugName) {
			text.append(" '").append(match.identity->debugName).append("'");
		}
		AppendCount(text, " (", match.identity->range.size, " B");
		if (match.destroyedMs != LIVE) {
			AppendCount(text, ", destroyed ", nowMs - match.destroyedMs, " ms ago");
		}
		text.append(")");
	}

} // namespace Shalltear::RHI

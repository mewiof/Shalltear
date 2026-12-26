#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"

#include <span>
#include <string>

namespace Shalltear::RHI {

	class Device;

	struct AddressRange {
		u64 base = 0;
		u64 size = 0;
	};

	SHALLTEAR_CORE_API AddressRange RangeOfAllocation(std::span<const AddressRange> reported, u64 blockSize, u64 offset, u64 size);

	struct SHALLTEAR_CORE_API ResourceIdentity {
		AddressRange range;
		char debugName[80] = {};

		ResourceIdentity() = default;
		explicit ResourceIdentity(const char* name, AddressRange addresses = {});
	};

	struct DestroyedResource {
		ResourceIdentity identity;
		const char* kind = nullptr;
		u64 atMs = 0;
	};

	inline constexpr u32 DESTROYED_HISTORY = 4096;

	class SHALLTEAR_CORE_API DestroyedResources {
	public:
		void Add(const ResourceIdentity& identity, const char* kind, u64 atMs);
		void Clear();

		std::span<const DestroyedResource> GetAll() const { return {_entries.data(), _entries.size()}; }
	private:
		Vector<DestroyedResource> _entries{GetMemoryResource(MemTag::Graphics)};
		u32 _oldest = 0;
	};

	inline constexpr u64 PAST_END_REACH = 16ull << 20;

	class SHALLTEAR_CORE_API FaultSuspect {
	public:
		static constexpr u64 LIVE = ~0ull;

		// precision as in VkDeviceFaultAddressInfoEXT (0 or a power of 2)
		FaultSuspect(u64 address, u64 precision);

		void Consider(const ResourceIdentity& identity, const char* kind, u64 destroyedMs = LIVE);
		str Describe(u64 nowMs, const char* unknown = "no known resource") const;
	private:
		struct Match {
			const ResourceIdentity* identity = nullptr;
			const char* kind = nullptr;
			u64 distance = PAST_END_REACH;
			u64 destroyedMs = 0;
		};

		u64 _low = 0;
		u64 _high = 0;
		Match _live;
		Match _destroyed;

		static void Append(str& text, const Match& match, u64 nowMs);
	};

	SHALLTEAR_CORE_API str DescribeAddress(const Device& device, u64 address, u64 precision);
	SHALLTEAR_CORE_API std::span<const ResourceIdentity> GetBufferIdentities(const Device& device);
	SHALLTEAR_CORE_API std::span<const ResourceIdentity> GetTextureIdentities(const Device& device);

} // namespace Shalltear::RHI

#include "TestsPCH.h"

#include "Graphics/FaultAddress.h"

using namespace Shalltear;
using RHI::AddressRange;
using RHI::FaultSuspect;
using RHI::ResourceIdentity;

namespace {

	constexpr u64 FAULT_PAGE = 0x1000;

	const ResourceIdentity Sparks("Sparks", {0x7000000, 0x10000});
	const ResourceIdentity Atlas("Atlas", {0x7100000, 0x800000});

	str DescribeLive(u64 address, u64 precision = FAULT_PAGE) {
		const ResourceIdentity unknownRange("Lost");
		FaultSuspect suspect(address, precision);
		suspect.Consider(unknownRange, "buffer");
		suspect.Consider(Sparks, "buffer");
		suspect.Consider(Atlas, "texture");
		return suspect.Describe(0);
	}

} // anonymous namespace

TEST(FaultAddressTest, AddressNamesItsResource) {
	EXPECT_EQ(DescribeLive(0x7000000), "buffer 'Sparks' (65536 B)");
	EXPECT_EQ(DescribeLive(0x700f000), "buffer 'Sparks' (65536 B)");
	EXPECT_EQ(DescribeLive(0x7100000), "texture 'Atlas' (8388608 B)");
	EXPECT_EQ(DescribeLive(0x78ff000), "texture 'Atlas' (8388608 B)");

	const ResourceIdentity unnamed(nullptr, Sparks.range);
	FaultSuspect suspect(0x7000010, 0);
	suspect.Consider(unnamed, "swapchain image");
	EXPECT_EQ(suspect.Describe(0), "swapchain image (65536 B)");
}

TEST(FaultAddressTest, AddressPastEndNamesResourceBelow) {
	constexpr u64 ATLAS_END = 0x7900000;
	EXPECT_EQ(DescribeLive(0x7010000), "0 B past buffer 'Sparks' (65536 B)");
	EXPECT_EQ(DescribeLive(0x70ff000), "978944 B past buffer 'Sparks' (65536 B)");
	EXPECT_EQ(DescribeLive(ATLAS_END + RHI::PAST_END_REACH - FAULT_PAGE), "16773120 B past texture 'Atlas' (8388608 B)");
	EXPECT_EQ(DescribeLive(ATLAS_END + RHI::PAST_END_REACH), "no known resource");
	EXPECT_EQ(DescribeLive(0x6fff000), "no known resource");
	EXPECT_EQ(DescribeLive(0x82069d0000), "no known resource");
}

TEST(FaultAddressTest, LowAddressIsNull) {
	EXPECT_EQ(DescribeLive(0), "null address");
	EXPECT_EQ(DescribeLive(0xf000), "null address");
	EXPECT_EQ(DescribeLive(0x10000), "no known resource");
	EXPECT_EQ(FaultSuspect(0, 0).Describe(0), "null address");
}

TEST(FaultAddressTest, PrecisionCoversItsPage) {
	const ResourceIdentity small("Small", {0x7000800, 0x100});
	auto describe = [&small](u64 address, u64 precision) {
		FaultSuspect suspect(address, precision);
		suspect.Consider(small, "buffer");
		return suspect.Describe(0);
	};
	for (u64 precision : {0ull, 1ull, 0x100ull}) {
		EXPECT_EQ(describe(0x7000010, precision), "no known resource") << precision;
		EXPECT_EQ(describe(0x7000a00, precision), "256 B past buffer 'Small' (256 B)") << precision;
	}
	EXPECT_EQ(describe(0x7000010, FAULT_PAGE), "buffer 'Small' (256 B)");
	EXPECT_EQ(describe(0x7000a00, FAULT_PAGE), "buffer 'Small' (256 B)");
	EXPECT_EQ(describe(0x7001000, FAULT_PAGE), "1792 B past buffer 'Small' (256 B)");
}

TEST(FaultAddressTest, LatestDestroyedResourceNamed) {
	const ResourceIdentity old("Old", Sparks.range);
	const ResourceIdentity recent("Recent", Sparks.range);
	for (bool oldFirst : {false, true}) {
		FaultSuspect suspect(Sparks.range.base, FAULT_PAGE);
		suspect.Consider(oldFirst ? old : recent, "buffer", oldFirst ? 200 : 900);
		suspect.Consider(oldFirst ? recent : old, "buffer", oldFirst ? 900 : 200);
		EXPECT_EQ(suspect.Describe(950), "buffer 'Recent' (65536 B, destroyed 50 ms ago)") << oldFirst;
	}
}

TEST(FaultAddressTest, ReusedAddressNamesBothResources) {
	const ResourceIdentity old("Old", {0x6000000, 0x2000000});
	for (bool liveFirst : {false, true}) {
		FaultSuspect suspect(Sparks.range.base, FAULT_PAGE);
		if (liveFirst) {
			suspect.Consider(Sparks, "buffer");
		}
		suspect.Consider(old, "texture", 200);
		if (!liveFirst) {
			suspect.Consider(Sparks, "buffer");
		}
		EXPECT_EQ(suspect.Describe(950), "buffer 'Sparks' (65536 B), was texture 'Old' (33554432 B, destroyed 750 ms ago)") << liveFirst;
	}
}

TEST(FaultAddressTest, NearestResourceNamed) {
	const ResourceIdentity below("Below", {0x6ff0000, 0x8000});
	const ResourceIdentity nearer("Nearer", {0x6ff0000, 0xc000});
	FaultSuspect inDestroyed(Sparks.range.base, FAULT_PAGE);
	inDestroyed.Consider(below, "buffer");
	inDestroyed.Consider(Sparks, "buffer", 200);
	EXPECT_EQ(inDestroyed.Describe(950), "buffer 'Sparks' (65536 B, destroyed 750 ms ago)");

	FaultSuspect inLive(Sparks.range.base, FAULT_PAGE);
	inLive.Consider(below, "buffer", 200);
	inLive.Consider(Sparks, "buffer");
	EXPECT_EQ(inLive.Describe(950), "buffer 'Sparks' (65536 B)");

	FaultSuspect pastBoth(Sparks.range.base, FAULT_PAGE);
	pastBoth.Consider(below, "buffer");
	pastBoth.Consider(nearer, "buffer", 200);
	EXPECT_EQ(pastBoth.Describe(950), "16384 B past buffer 'Nearer' (49152 B, destroyed 750 ms ago)");
}

TEST(FaultAddressTest, LongNameKeepsItsEnd) {
	const str file = "/WoodenCrate_Albedo.png";
	const str whole = str(79 - file.size(), 'a') + file;
	EXPECT_EQ(ResourceIdentity(whole.c_str()).debugName, whole);
	EXPECT_EQ(ResourceIdentity(("b" + whole).c_str()).debugName, whole);
	EXPECT_EQ(ResourceIdentity(("project://Assets/" + whole).c_str()).debugName, whole);
	EXPECT_EQ(ResourceIdentity(("\xD0\xB6" + whole.substr(1)).c_str()).debugName, whole.substr(1));
	EXPECT_STREQ(ResourceIdentity("").debugName, "");
	EXPECT_STREQ(ResourceIdentity(nullptr).debugName, "");
}

TEST(FaultAddressTest, BlockReportCutToAllocation) {
	using Range = std::pair<u64, u64>;
	auto rangeOf = [](std::initializer_list<AddressRange> reported, u64 blockSize, u64 offset, u64 size) {
		const AddressRange range = RHI::RangeOfAllocation({reported.begin(), reported.size()}, blockSize, offset, size);
		return Range(range.base, range.size);
	};
	EXPECT_EQ(rangeOf({{0x6f90000, 0x1000000}}, 0x1000000, 0x500000, 0x800000), Range(0x7490000, 0x800000));
	EXPECT_EQ(rangeOf({{0x7490000, 0x7f0000}}, 0x1000000, 0x500000, 0x800000), Range(0x7490000, 0x7f0000));
	EXPECT_EQ(rangeOf({{0x7000000, 0x800000}}, 0x800000, 0, 0x800000), Range(0x7000000, 0x800000));
	EXPECT_EQ(rangeOf({{0x9000000, 0x1000}, {0x7490000, 0x7f0000}, {0xa000000, 0x2000}}, 0x1000000, 0x500000, 0x800000), Range(0x7490000, 0x7f0000));
	EXPECT_EQ(rangeOf({}, 0x1000000, 0x500000, 0x800000), Range(0, 0));
}

TEST(FaultAddressTest, HistoryDropsOldestFirst) {
	constexpr u32 DROPPED_COUNT = 10;
	RHI::DestroyedResources history;
	for (u32 round = 0; round < 2; ++round) {
		history.Add(ResourceIdentity("NoRange"), "buffer", 5);
		EXPECT_TRUE(history.GetAll().empty()) << round;
		for (u32 i = 0; i < RHI::DESTROYED_HISTORY + DROPPED_COUNT; ++i) {
			history.Add(ResourceIdentity(std::to_string(i).c_str(), {0x7000000 + i * FAULT_PAGE, FAULT_PAGE}), "buffer", i);
		}
		ASSERT_EQ(history.GetAll().size(), RHI::DESTROYED_HISTORY);
		u64 oldest = ~0ull;
		u64 newest = 0;
		for (const RHI::DestroyedResource& resource : history.GetAll()) {
			EXPECT_EQ(resource.identity.debugName, std::to_string(resource.atMs));
			EXPECT_EQ(resource.identity.range.base, 0x7000000 + resource.atMs * FAULT_PAGE);
			oldest = std::min(oldest, resource.atMs);
			newest = std::max(newest, resource.atMs);
		}
		EXPECT_EQ(oldest, DROPPED_COUNT) << round;
		EXPECT_EQ(newest, RHI::DESTROYED_HISTORY + DROPPED_COUNT - 1) << round;
		history.Clear();
	}
}

#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "TerrainFixtures.h"

#include "Shalltear/Core/Graphics/TextureCodecs.h"
#include "Shalltear/Core/Jobs/JobSystem.h"

#include "Encode/Encode.h"
#include "Pages/CookedPages.h"

#include <algorithm>
#include <cstring>

using namespace Shalltear;
using namespace Shalltear::TerrainImpl;
using namespace TerrainTest;

namespace {

	constexpr TextureFamily TEXTURE_FAMILIES[] = {TextureFamily::Desktop, TextureFamily::Mobile};

	PageData Paint(const LayerWeights& weights, u32 layers) {
		PageData page;
		FillModelPage(ModelGrid(), page.key, page, Shape::Level, NodeForm::Model);
		FillModelNormals(ModelGrid(), page.key, Shape::Level, 0.0, page.normals);
		FillModelWeights(ModelGrid(), page.key, weights, layers, page);
		return page;
	}

	struct WeightTextures {
		Vector<u8> blocks[2] = {Vector<u8>(GetMemoryResource(MemTag::Scene)), Vector<u8>(GetMemoryResource(MemTag::Scene))};
		Vector<u8> texels[2] = {Vector<u8>(PAGE_TEXTURE_BYTES, u8{0}, GetMemoryResource(MemTag::Scene)),
								Vector<u8>(PAGE_TEXTURE_BYTES, u8{0}, GetMemoryResource(MemTag::Scene))};

		u32 GetSum(size_t at) const {
			u32 sum = 0;
			for (const Vector<u8>& texture : texels) {
				sum += static_cast<u32>(texture[at]) + texture[at + 1] + texture[at + 2] + texture[at + 3];
			}
			return sum;
		}
	};

	void DecodeMips(RHI::Format format, WeightTextures& textures) {
		for (u32 texture = 0; texture < 2; ++texture) {
			for (u32 mip = 0; mip < PAGE_MIPS && !textures.blocks[texture].empty(); ++mip) {
				const i32 side = static_cast<i32>(PageMipSide(mip));
				const std::span<const u8> blocks(textures.blocks[texture].data() + PageMipOffsetAt(format, mip), static_cast<size_t>(PageMipBytesAt(format, mip)));
				const std::span<u8> level(textures.texels[texture].data() + PageMipOffset(mip), static_cast<size_t>(side) * static_cast<size_t>(side) * 4);
				EXPECT_TRUE(TextureCodecs::Find(format)->decode(format, blocks, Vec2I(side, side), level));
			}
		}
	}

	f64 LayersMoved(const WeightTextures& a, const WeightTextures& b, size_t at) {
		const f64 sumA = std::max(a.GetSum(at), 1u);
		const f64 sumB = std::max(b.GetSum(at), 1u);
		f64 moved = 0.0;
		for (u32 texture = 0; texture < 2; ++texture) {
			for (size_t channel = at; channel < at + 4; ++channel) {
				moved += 0.5 * std::abs(a.texels[texture][channel] / sumA - b.texels[texture][channel] / sumB);
			}
		}
		return moved;
	}

	WeightTextures Painted(const PageData& page) {
		WeightTextures textures;
		textures.texels[0] = page.weights;
		if (!page.wide.empty()) {
			textures.texels[1] = page.wide;
		}
		return textures;
	}

	WeightTextures Packed(const PageData& page, TextureFamily family) {
		WeightTextures textures;
		const PageFormats formats = PageFormatsFor(family);
		Vector<u8> bytes{GetMemoryResource(MemTag::Scene)};
		u32 headSize = 0;
		str error;
		PageData packed;
		EXPECT_TRUE(TerrainTools::EncodePage(page, formats, bytes, headSize, error)) << error;
		EXPECT_TRUE(ParseCookedPage(bytes, page.key, formats, false, packed));
		textures.blocks[0] = packed.weights;
		textures.blocks[1] = packed.wide;
		DecodeMips(formats.weights, textures);
		return textures;
	}

	WeightTextures CodecOnly(const PageData& page, TextureFamily family) {
		WeightTextures textures;
		const RHI::Format format = PageFormatsFor(family).weights;
		const Vector<u8>* chains[] = {&page.weights, &page.wide};
		for (u32 texture = 0; texture < 2 && !chains[texture]->empty(); ++texture) {
			TextureEncodeInput input;
			input.texels = *chains[texture];
			input.size = Vec2I(static_cast<i32>(PAGE_TEXELS), static_cast<i32>(PAGE_TEXELS));
			input.mipLevels = PAGE_MIPS;
			input.suppliedLevels = PAGE_MIPS;
			input.meaning = TexelMeaning::Linear;
			EXPECT_TRUE(TextureCodecs::Find(format)->encode(format, input, textures.blocks[texture]));
		}
		DecodeMips(format, textures);
		return textures;
	}

} // anonymous namespace

class TerrainEncodeTest : public ::testing::Test {
protected:
	void SetUp() override { JobSystem::Initialize(); }
	void TearDown() override { JobSystem::Terminate(); }
};

TEST_F(TerrainEncodeTest, PackedGroundHasNoHoles) {
	for (const TextureFamily family : TEXTURE_FAMILIES) {
		for (const u32 layers : {4u, 8u}) {
			const PageData page = Paint(Patches(layers, 3), layers);
			const WeightTextures painted = Painted(page);
			const WeightTextures packed = Packed(page, family);
			u32 opened = 0;
			for (size_t at = 0; at < PAGE_TEXTURE_BYTES; at += 4) {
				ASSERT_GE(painted.GetSum(at), 250u);
				opened += packed.GetSum(at) < 128 ? 1 : 0;
			}
			EXPECT_EQ(opened, 0u) << layers << " layers, family " << static_cast<u32>(family);
		}
	}
}

TEST_F(TerrainEncodeTest, PackedHolesStayOpen) {
	for (const TextureFamily family : TEXTURE_FAMILIES) {
		for (const u32 layers : {4u, 8u}) {
			const PageData page = Paint(Patches(layers, 4, true), layers);
			const WeightTextures painted = Painted(page);
			const WeightTextures packed = Packed(page, family);
			u32 holes = 0;
			u32 closed = 0;
			for (size_t at = 0; at < PAGE_TEXTURE_BYTES; at += 4) {
				if (painted.GetSum(at) == 0) {
					++holes;
					closed += packed.GetSum(at) >= 128 ? 1 : 0;
				}
			}
			EXPECT_GT(holes, 4000u);
			EXPECT_EQ(closed, 0u) << layers << " layers, family " << static_cast<u32>(family);
		}
	}
}

TEST_F(TerrainEncodeTest, OnlyMisreadBlocksChange) {
	for (const TextureFamily family : TEXTURE_FAMILIES) {
		const PageData page = Paint(Patches(6, 4, true), 6);
		const WeightTextures painted = Painted(page);
		const WeightTextures plain = CodecOnly(page, family);
		const WeightTextures packed = Packed(page, family);
		ASSERT_FALSE(packed.blocks[1].empty());
		u32 changed = 0;
		u32 touched = 0;
		u32 texels = 0;
		f64 moved = 0.0;
		size_t block = 0;
		for (u32 mip = 0; mip < PAGE_MIPS; ++mip) {
			const u32 side = PageMipSide(mip);
			for (u32 z = 0; z < side; z += 4) {
				for (u32 x = 0; x < side; x += 4, block += 16) {
					if (std::memcmp(plain.blocks[0].data() + block, packed.blocks[0].data() + block, 16) == 0 &&
						std::memcmp(plain.blocks[1].data() + block, packed.blocks[1].data() + block, 16) == 0) {
						continue;
					}
					u32 worst = 0;
					for (u32 texel = 0; texel < 16; ++texel) {
						const size_t row = std::min(z + texel / 4, side - 1);
						const size_t column = std::min(x + texel % 4, side - 1);
						const size_t at = PageMipOffset(mip) + (row * side + column) * 4;
						const u32 want = painted.GetSum(at);
						const u32 got = plain.GetSum(at);
						worst = std::max(worst, want > got ? want - got : got - want);
						if (want >= 128) {
							++texels;
							moved += LayersMoved(painted, packed, at);
						}
					}
					++changed;
					touched += worst < 64 ? 1 : 0;
				}
			}
		}
		EXPECT_GT(changed, 50u);
		EXPECT_EQ(touched, 0u);
		EXPECT_LT(moved / texels, 0.21);
	}
}

TEST_F(TerrainEncodeTest, MissingEncoderLeavesBytesAlone) {
	const PageData page = Paint(Patches(1, 4), 1);
	Vector<u8> bytes(3, u8{7}, GetMemoryResource(MemTag::Scene));
	u32 headSize = 0;
	str error;
	EXPECT_FALSE(TerrainTools::EncodePage(page, PageFormats{}, bytes, headSize, error));
	EXPECT_NE(error.find("no encoder"), str::npos) << error;
	EXPECT_EQ(bytes.size(), 3u);
}

#endif

#include "Encode/EncodeTextures.h"

#include "Shalltear/Core/Graphics/TextureCodecs.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <iterator>
#include <vector>

namespace Shalltear::TerrainTools {

	using namespace TerrainImpl;

	namespace {

		constexpr u32 BLOCK_SIDE = 4;
		constexpr u32 BLOCK_TEXELS = BLOCK_SIDE * BLOCK_SIDE;
		constexpr u32 TEXTURE_LAYERS = 4;
		constexpr u32 HALF_COVERAGE = 128;
		// under 1/2 of 255, terrain shaders discard there
		constexpr u32 COVERAGE_TOLERANCE = 96;
		constexpr f32 BLENDS[] = {0.0f, 0.125f, 0.25f, 0.5f, 1.0f};

		constexpr size_t PageBlockCount() {
			size_t count = 0;
			for (u32 mip = 0; mip < PAGE_MIPS; ++mip) {
				const size_t side = (PageMipSide(mip) + BLOCK_SIDE - 1) / BLOCK_SIDE;
				count += side * side;
			}
			return count;
		}

		using LayerWeights = std::array<f32, PALETTE_SIZE>;
		using BlockWeights = std::array<LayerWeights, BLOCK_TEXELS>;

		// blocks of RGBA8 texels in 1 column, 1 texture after another
		class BlockStrip {
		public:
			BlockStrip(u32 textures, size_t blocks)
				: _textures(textures), _blocks(blocks), _texels(textures * blocks * BLOCK_TEXELS * TEXTURE_LAYERS, u8{0}, GetMemoryResource(MemTag::Editor)) {}

			u32 GetTextureCount() const { return _textures; }
			size_t GetBlockCount() const { return _blocks; }

			void SetChain(u32 texture, const Vector<u8>& chain) {
				u8* to = At(texture, 0, 0);
				for (u32 mip = 0; mip < PAGE_MIPS; ++mip) {
					const u8* texels = chain.data() + PageMipOffset(mip);
					const u32 side = PageMipSide(mip);
					for (u32 z = 0; z < side; z += BLOCK_SIDE) {
						for (u32 x = 0; x < side; x += BLOCK_SIDE) {
							for (u32 texel = 0; texel < BLOCK_TEXELS; ++texel, to += TEXTURE_LAYERS) {
								const size_t row = std::min(z + texel / BLOCK_SIDE, side - 1);
								const size_t column = std::min(x + texel % BLOCK_SIDE, side - 1);
								std::memcpy(to, texels + (row * side + column) * TEXTURE_LAYERS, TEXTURE_LAYERS);
							}
						}
					}
				}
			}

			BlockWeights GetWeights(size_t block) const {
				BlockWeights weights{};
				for (u32 texel = 0; texel < BLOCK_TEXELS; ++texel) {
					for (u32 layer = 0; layer < _textures * TEXTURE_LAYERS; ++layer) {
						weights[texel][layer] = At(layer / TEXTURE_LAYERS, block, texel)[layer % TEXTURE_LAYERS];
					}
				}
				return weights;
			}

			void SetWeights(size_t block, const BlockWeights& weights) {
				for (u32 texel = 0; texel < BLOCK_TEXELS; ++texel) {
					const f32 fit = 255.0f / std::max(*std::max_element(weights[texel].begin(), weights[texel].end()), 255.0f);
					for (u32 layer = 0; layer < _textures * TEXTURE_LAYERS; ++layer) {
						At(layer / TEXTURE_LAYERS, block, texel)[layer % TEXTURE_LAYERS] = static_cast<u8>(std::lround(weights[texel][layer] * fit));
					}
				}
			}

			u32 GetCoverage(size_t block, u32 texel) const {
				u32 sum = 0;
				for (u32 texture = 0; texture < _textures; ++texture) {
					const u8* weights = At(texture, block, texel);
					sum += static_cast<u32>(weights[0]) + weights[1] + weights[2] + weights[3];
				}
				return sum;
			}

			bool Encode(RHI::Format format, Vector<u8>& out, str& outError) const {
				const TextureCodec* codec = TextureCodecs::Find(format);
				if (!codec) {
					outError = std::format("no encoder for texture format {} is registered", static_cast<u32>(format));
					return false;
				}
				TextureEncodeInput input;
				input.texels = _texels;
				input.size = GetSize();
				input.meaning = TexelMeaning::Linear;
				if (!codec->encode(format, input, out) || out.size() != RHI::FormatLevelBytes(format, input.size)) {
					outError = std::format("couldn't encode a page's mips as texture format {}", static_cast<u32>(format));
					return false;
				}
				return true;
			}

			bool Decode(RHI::Format format, const Vector<u8>& blocks, str& outError) {
				const TextureCodec* codec = TextureCodecs::Find(format);
				if (!codec || !codec->decode(format, blocks, GetSize(), _texels)) {
					outError = std::format("couldn't decode a page's mips from texture format {}", static_cast<u32>(format));
					return false;
				}
				return true;
			}
		private:
			Vec2I GetSize() const { return Vec2I(static_cast<i32>(BLOCK_SIDE), static_cast<i32>(_textures * _blocks * BLOCK_SIDE)); }
			size_t IndexOf(u32 texture, size_t block, u32 texel) const { return ((texture * _blocks + block) * BLOCK_TEXELS + texel) * TEXTURE_LAYERS; }
			u8* At(u32 texture, size_t block, u32 texel) { return _texels.data() + IndexOf(texture, block, texel); }
			const u8* At(u32 texture, size_t block, u32 texel) const { return _texels.data() + IndexOf(texture, block, texel); }

			u32 _textures = 1;
			size_t _blocks = 0;
			Vector<u8> _texels;
		};

		struct OpenBlock {
			size_t block = 0;
			BlockWeights weights{};
		};

		// sums out of BC7's ass where 3+ layers meet (0.23 for 1)
		bool ReadsAsPainted(const BlockStrip& painted, size_t block, const BlockStrip& decoded, size_t decodedBlock) {
			for (u32 texel = 0; texel < BLOCK_TEXELS; ++texel) {
				const u32 want = painted.GetCoverage(block, texel);
				const u32 got = decoded.GetCoverage(decodedBlock, texel);
				if (want >= HALF_COVERAGE ? got + COVERAGE_TOLERANCE < want : got > want + COVERAGE_TOLERANCE) {
					return false;
				}
			}
			return true;
		}

		// scale is free, shaders divide weights by their sum
		void Rescale(const BlockStrip& painted, const BlockStrip& decoded, size_t decodedBlock, OpenBlock& open) {
			for (u32 texel = 0; texel < BLOCK_TEXELS; ++texel) {
				const u32 want = painted.GetCoverage(open.block, texel);
				const f32 ratio = static_cast<f32>(want) / static_cast<f32>(std::max(decoded.GetCoverage(decodedBlock, texel), 1u));
				const f32 scale = want >= HALF_COVERAGE ? std::clamp(ratio, 1.0f, 2.0f) : std::clamp(ratio, 0.5f, 1.0f);
				for (f32& weight : open.weights[texel]) {
					weight *= scale;
				}
			}
		}

		f32 Sum(const LayerWeights& weights) {
			f32 sum = 0.0f;
			for (const f32 weight : weights) {
				sum += weight;
			}
			return sum;
		}

		BlockWeights Blend(const BlockWeights& weights, f32 amount) {
			LayerWeights mix{};
			for (const LayerWeights& texel : weights) {
				for (u32 layer = 0; layer < PALETTE_SIZE; ++layer) {
					mix[layer] += texel[layer];
				}
			}
			const f32 total = std::max(Sum(mix), 1.0f);
			BlockWeights out = weights;
			for (LayerWeights& texel : out) {
				const f32 share = Sum(texel) / total;
				for (u32 layer = 0; layer < PALETTE_SIZE; ++layer) {
					texel[layer] += (mix[layer] * share - texel[layer]) * amount;
				}
			}
			return out;
		}

		bool RepairCoverage(const BlockStrip& painted, RHI::Format format, Vector<u8>& blocks, str& outError) {
			const u32 textures = painted.GetTextureCount();
			const size_t blockCount = painted.GetBlockCount();
			const size_t blockBytes = blocks.size() / (textures * blockCount);
			BlockStrip decoded(textures, blockCount);
			if (!decoded.Decode(format, blocks, outError)) {
				return false;
			}
			std::vector<OpenBlock> open;
			for (size_t block = 0; block < blockCount; ++block) {
				if (!ReadsAsPainted(painted, block, decoded, block)) {
					Rescale(painted, decoded, block, open.emplace_back(OpenBlock{block, painted.GetWeights(block)}));
				}
			}
			Vector<u8> encoded{GetMemoryResource(MemTag::Editor)};
			for (const size_t tries : {size_t{1}, std::size(BLENDS)}) {
				if (open.empty()) {
					break;
				}
				BlockStrip tried(textures, open.size() * tries);
				for (size_t at = 0; at < open.size(); ++at) {
					for (size_t blend = 0; blend < tries; ++blend) {
						tried.SetWeights(at * tries + blend, Blend(open[at].weights, BLENDS[blend]));
					}
				}
				if (!tried.Encode(format, encoded, outError) || !tried.Decode(format, encoded, outError)) {
					return false;
				}
				size_t left = 0;
				for (size_t at = 0; at < open.size(); ++at) {
					const size_t first = at * tries;
					size_t picked = first;
					while (picked < first + tries && !ReadsAsPainted(painted, open[at].block, tried, picked)) {
						++picked;
					}
					if (picked == first + tries) {
						Rescale(painted, tried, first, open[at]);
						open[left++] = open[at];
						continue;
					}
					for (u32 texture = 0; texture < textures; ++texture) {
						std::memcpy(blocks.data() + (texture * blockCount + open[at].block) * blockBytes,
									encoded.data() + (texture * tried.GetBlockCount() + picked) * blockBytes, blockBytes);
					}
				}
				open.resize(left);
			}
			return true;
		}

	} // anonymous namespace

	bool EncodeTextures(const PageData& page, const PageFormats& formats, Vector<u8>& out, str& outError) {
		const bool wide = (page.flags & PAGE_FLAG_WIDE_WEIGHTS) != 0;
		if (page.normals.size() != PAGE_TEXTURE_BYTES || page.weights.size() != PAGE_TEXTURE_BYTES || (wide && page.wide.size() != PAGE_TEXTURE_BYTES)) {
			outError = "a page has no texture chain to encode";
			return false;
		}
		BlockStrip normals(1, PageBlockCount());
		normals.SetChain(0, page.normals);
		BlockStrip weights(wide ? 2 : 1, PageBlockCount());
		weights.SetChain(0, page.weights);
		if (wide) {
			weights.SetChain(1, page.wide);
		}
		Vector<u8> normalBlocks{GetMemoryResource(MemTag::Editor)};
		Vector<u8> weightBlocks{GetMemoryResource(MemTag::Editor)};
		if (!normals.Encode(formats.normals, normalBlocks, outError) || !weights.Encode(formats.weights, weightBlocks, outError) ||
			!RepairCoverage(weights, formats.weights, weightBlocks, outError)) {
			return false;
		}
		out.insert(out.end(), normalBlocks.begin(), normalBlocks.end());
		out.insert(out.end(), weightBlocks.begin(), weightBlocks.end());
		return true;
	}

} // namespace Shalltear::TerrainTools

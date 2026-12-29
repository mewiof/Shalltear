#include "TestsPCH.h"

#include "UI/DrawPlan.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

using namespace Shalltear;

namespace {

	struct Image {
		Vec2I size{};
		std::vector<Vec4> texels;

		explicit Image(Vec2I sizePx) : size(sizePx), texels(static_cast<size_t>(sizePx.x) * sizePx.y) {}
		Vec4& At(i32 x, i32 y) { return texels[static_cast<size_t>(y) * size.x + x]; }
		const Vec4& At(i32 x, i32 y) const { return texels[static_cast<size_t>(y) * size.x + x]; }
	};

	f32 RoundedDistance(Vec2 p, const UI::Rect& box, const UI::Radii& radii) {
		const f32 dx = p.x - (box.x + box.w * 0.5f);
		const f32 dy = p.y - (box.y + box.h * 0.5f);
		const f32 radius = dx <= 0.0f ? (dy <= 0.0f ? radii.topLeft : radii.bottomLeft) : (dy <= 0.0f ? radii.topRight : radii.bottomRight);
		const f32 qx = std::abs(dx) - box.w * 0.5f + radius;
		const f32 qy = std::abs(dy) - box.h * 0.5f + radius;
		return std::min(std::max(qx, qy), 0.0f) + std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) - radius;
	}

	f32 Coverage(f32 distance, f32 softness) {
		const f32 halfWidth = 0.5f * (1.0f + softness);
		const f32 t = std::clamp((distance + halfWidth) / (2.0f * halfWidth), 0.0f, 1.0f);
		return 1.0f - t * t * (3.0f - 2.0f * t);
	}

	Vec2 TurnedBack(Vec2 p, const UI::UIQuad& quad) {
		if ((quad.flags & UI::QUAD_FLAG_ROTATED) == 0) {
			return p;
		}
		const Vec2 center{quad.rect.x + quad.rect.w * 0.5f, quad.rect.y + quad.rect.h * 0.5f};
		const f32 c = std::cos(quad.rotation);
		const f32 s = std::sin(quad.rotation);
		const Vec2 d{p.x - center.x, p.y - center.y};
		return {center.x + d.x * c + d.y * s, center.y - d.x * s + d.y * c};
	}

	Vec4 Sampled(const Image& image, f32 u, f32 v, bool filtered) {
		auto texel = [&](i32 x, i32 y) { return image.At(std::clamp(x, 0, image.size.x - 1), std::clamp(y, 0, image.size.y - 1)); };
		const f32 x = u * static_cast<f32>(image.size.x);
		const f32 y = v * static_cast<f32>(image.size.y);
		if (!filtered) {
			return texel(static_cast<i32>(std::floor(x)), static_cast<i32>(std::floor(y)));
		}
		const f32 left = std::floor(x - 0.5f);
		const f32 top = std::floor(y - 0.5f);
		const f32 fx = x - 0.5f - left;
		const f32 fy = y - 0.5f - top;
		const i32 x0 = static_cast<i32>(left);
		const i32 y0 = static_cast<i32>(top);
		auto mix = [](const Vec4& a, const Vec4& b, f32 t) { return Vec4{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t}; };
		return mix(mix(texel(x0, y0), texel(x0 + 1, y0), fx), mix(texel(x0, y0 + 1), texel(x0 + 1, y0 + 1), fx), fy);
	}

	f32 WedgeCoverage(Vec2 p, const Color& wedge) {
		constexpr f32 TAU = 2.0f * std::numbers::pi_v<f32>;
		f32 angle = std::atan2(p.y - wedge.g, p.x - wedge.r) - wedge.b;
		angle -= TAU * std::floor(angle / TAU);
		return angle <= wedge.a ? 1.0f : 0.0f;
	}

	bool ShadeQuad(const UI::UIQuad& quad, Vec2 p, const Image* sampled, bool filtered, bool plain, Vec4& out) {
		const UI::Rect& clip = quad.clipRect;
		if (p.x < std::floor(clip.x) || p.y < std::floor(clip.y) || p.x > std::ceil(clip.x + clip.w) || p.y > std::ceil(clip.y + clip.h)) {
			return false;
		}
		const Vec2 at = TurnedBack(p, quad);
		const f32 u = (at.x - quad.rect.x) / quad.rect.w;
		const f32 v = (at.y - quad.rect.y) / quad.rect.h;
		if (u < 0.0f || v < 0.0f || u > 1.0f || v > 1.0f) {
			return false;
		}
		const bool ring = (quad.flags & UI::QUAD_FLAG_RING) != 0;
		const bool wedge = (quad.flags & UI::QUAD_FLAG_RADIAL_FILL) != 0;
		const f32 t = ring || wedge ? 0.0f : ((quad.flags & UI::QUAD_FLAG_GRADIENT_VERTICAL) != 0 ? v : u);
		auto mix = [t](f32 a, f32 b) { return a + (b - a) * t; };
		out = {mix(quad.color0.r, quad.color1.r), mix(quad.color0.g, quad.color1.g), mix(quad.color0.b, quad.color1.b), mix(quad.color0.a, quad.color1.a)};
		if (sampled) {
			const Vec4 texel = Sampled(*sampled, quad.uv.x + u * quad.uv.w, quad.uv.y + v * quad.uv.h, filtered);
			const f32 divide = texel.w > 0.0f ? 1.0f / texel.w : 1.0f;
			out = {out.x * texel.x * divide, out.y * texel.y * divide, out.z * texel.z * divide, out.w * texel.w};
		}
		if (plain) {
			return true;
		}
		const f32 clipDistance = RoundedDistance(p, clip, quad.clipRadii);
		auto covered = [&](const UI::Rect& shape, const UI::Radii& radii) {
			const f32 distance = RoundedDistance(at, shape, radii);
			return quad.softness > 0.0f ? Coverage(distance, quad.softness) * Coverage(clipDistance, 0.0f) : Coverage(std::max(distance, clipDistance), 0.0f);
		};
		f32 coverage = covered((quad.flags & UI::QUAD_FLAG_SDF_FROM_UV) != 0 ? quad.uv : quad.rect, quad.radii);
		if (ring) {
			coverage = std::max(0.0f, coverage - covered(quad.uv, {quad.color1.r, quad.color1.g, quad.color1.b, quad.color1.a}));
		}
		out.w *= wedge ? coverage * WedgeCoverage(p, quad.color1) : coverage;
		return true;
	}

	void DrawQuad(Image& target, const UI::UIQuad& quad, Vec2I origin, const Image* sampled, UI::SamplerKind sampler, bool plain, u64& shaded) {
		const UI::Rect& clip = quad.clipRect;
		const bool turned = (quad.flags & UI::QUAD_FLAG_ROTATED) != 0;
		const UI::Rect seen = turned ? clip : UI::RectIntersect(clip, quad.rect);
		const i32 left = std::max(0, static_cast<i32>(std::floor(seen.x)) - origin.x);
		const i32 top = std::max(0, static_cast<i32>(std::floor(seen.y)) - origin.y);
		const i32 right = std::min(target.size.x, static_cast<i32>(std::ceil(seen.x + seen.w)) - origin.x);
		const i32 bottom = std::min(target.size.y, static_cast<i32>(std::ceil(seen.y + seen.h)) - origin.y);
		const bool filtered = sampler != UI::SamplerKind::NearestClamp;
		for (i32 y = top; y < bottom; ++y) {
			for (i32 x = left; x < right; ++x) {
				Vec4 source;
				if (!ShadeQuad(quad, {static_cast<f32>(x + origin.x) + 0.5f, static_cast<f32>(y + origin.y) + 0.5f}, sampled, filtered, plain, source)) {
					continue;
				}
				++shaded;
				Vec4& texel = target.At(x, y);
				const f32 keep = 1.0f - source.w;
				texel = {source.x * source.w + texel.x * keep, source.y * source.w + texel.y * keep, source.z * source.w + texel.z * keep, source.w + texel.w * keep};
			}
		}
	}

	Image DrawLayerByLayer(const UI::RenderList& list, Vec2I size) {
		struct Layer {
			Image image;
			Vec2I origin{};
		};
		std::vector<Layer> stack;
		stack.push_back({Image(size), {}});
		Image closed({1, 1});
		u64 shaded = 0;
		for (const UI::UICommand& command : list.commands) {
			if (command.kind == UI::UICommandKind::PushLayer) {
				const UI::Rect& bounds = command.layerBounds;
				const Vec2I origin{static_cast<i32>(bounds.x), static_cast<i32>(bounds.y)};
				stack.push_back({Image({std::max(1, static_cast<i32>(bounds.w)), std::max(1, static_cast<i32>(bounds.h))}), origin});
			} else if (command.kind == UI::UICommandKind::PopLayer) {
				closed = std::move(stack.back().image);
				stack.pop_back();
			} else if (command.kind == UI::UICommandKind::Quads) {
				for (u32 i = 0; i < command.quadCount; ++i) {
					DrawQuad(stack.back().image, list.quads[command.firstQuad + i], stack.back().origin,
							 command.texture == UI::LayerCompositeTexture ? &closed : nullptr, command.sampler, false, shaded);
				}
			}
		}
		return std::move(stack.front().image);
	}

	Image DrawPlanned(const UI::DrawPlan& plan, u64& shaded) {
		std::vector<Image> images;
		for (u32 index = 0; index < plan.GetTargetCount(); ++index) {
			images.emplace_back(plan.GetTarget(index).sizePx);
		}
		for (u32 depth = plan.GetDepth() + 1; depth-- > 0;) {
			for (u32 index = 0; index < plan.GetTargetCount(); ++index) {
				const UI::DrawTarget& target = plan.GetTarget(index);
				if (target.depth != depth) {
					continue;
				}
				for (const UI::DrawBatch& batch : target.batches) {
					EXPECT_TRUE(batch.page == 0 || plan.GetTarget(batch.page).depth > depth);
					for (u32 i = 0; i < batch.quadCount; ++i) {
						DrawQuad(images[index], target.quads[batch.firstQuad + i], {}, batch.page != 0 ? &images[batch.page] : nullptr, batch.sampler, batch.plain, shaded);
					}
				}
			}
		}
		return std::move(images.front());
	}

	f32 LargestDifference(const Image& a, const Image& b) {
		f32 largest = 0.0f;
		for (size_t i = 0; i < a.texels.size(); ++i) {
			const Vec4& x = a.texels[i];
			const Vec4& y = b.texels[i];
			largest = std::max({largest, std::abs(x.x - y.x), std::abs(x.y - y.y), std::abs(x.z - y.z), std::abs(x.w - y.w)});
		}
		return largest;
	}

	struct ListBuilder {
		UI::RenderList list;

		void Add(const UI::UIQuad& quad, RHI::TextureHandle texture = {}) {
			UI::UICommand command;
			command.texture = texture;
			command.firstQuad = static_cast<u32>(list.quads.size());
			command.quadCount = 1;
			list.quads.push_back(quad);
			list.commands.push_back(command);
		}

		void Push(const UI::Rect& bounds) {
			UI::UICommand command;
			command.kind = UI::UICommandKind::PushLayer;
			command.layerBounds = bounds;
			list.commands.push_back(command);
		}

		void Pop(const UI::UIQuad& composite) {
			UI::UICommand command;
			command.kind = UI::UICommandKind::PopLayer;
			list.commands.push_back(command);
			Add(composite, UI::LayerCompositeTexture);
		}
	};

	UI::UIQuad Box(const UI::Rect& rect, Color color, const UI::Rect& clip = UI::InfiniteClip) {
		UI::UIQuad quad;
		quad.rect = rect;
		quad.color0 = color;
		quad.color1 = color;
		quad.clipRect = clip;
		return quad;
	}

	UI::UIQuad Composite(const UI::Rect& bounds, f32 opacity, const UI::Radii& radii = {}, const UI::Rect& clip = UI::InfiniteClip) {
		UI::UIQuad quad = Box(bounds, Color(1.0f, 1.0f, 1.0f, opacity), clip);
		quad.uv = {0.0f, 0.0f, 1.0f, 1.0f};
		quad.radii = radii;
		quad.flags = UI::QUAD_FLAG_PREMULTIPLIED;
		return quad;
	}

	UI::UIQuad Ring(const UI::Rect& rect, f32 width, Color color, f32 radius, f32 innerRadius, const UI::Rect& clip) {
		UI::UIQuad quad = Box(rect, color, clip);
		quad.radii = UI::Radii::All(radius);
		quad.uv = {rect.x + width, rect.y + width, rect.w - 2.0f * width, rect.h - 2.0f * width};
		quad.color1 = Color(innerRadius, innerRadius, innerRadius, innerRadius);
		quad.flags = UI::QUAD_FLAG_RING;
		return quad;
	}

	class SceneMaker {
	public:
		SceneMaker(u32 seed, Vec2I size) : _random(seed), _size(size) {}

		UI::RenderList Make() {
			const UI::Rect all{0.0f, 0.0f, static_cast<f32>(_size.x), static_cast<f32>(_size.y)};
			Fill(all, 0);
			return std::move(_out.list);
		}
	private:
		i32 Pick(i32 low, i32 high) { return std::uniform_int_distribution<i32>(low, high)(_random); }

		Color AnyColor() {
			auto part = [this] { return static_cast<f32>(Pick(0, 16)) / 16.0f; };
			return Color(part(), part(), part(), Pick(0, 2) == 0 ? static_cast<f32>(Pick(0, 7)) / 8.0f : 1.0f);
		}

		UI::Rect Within(const UI::Rect& outer) {
			const i32 w = static_cast<i32>(outer.w);
			const i32 h = static_cast<i32>(outer.h);
			const i32 left = Pick(0, 1) == 0 ? 0 : Pick(0, w / 2);
			const i32 top = Pick(0, 1) == 0 ? 0 : Pick(0, h / 2);
			const i32 width = Pick(0, 1) == 0 ? w - left : Pick(1, w - left);
			const i32 height = Pick(0, 1) == 0 ? h - top : Pick(1, h - top);
			return {outer.x + static_cast<f32>(left), outer.y + static_cast<f32>(top), static_cast<f32>(width), static_cast<f32>(height)};
		}

		void AnyQuad(const UI::Rect& clip) {
			const UI::Rect rect = Within(clip);
			switch (Pick(0, 7)) {
			case 6: {
				UI::UIQuad quad = Box(rect, AnyColor(), clip);
				quad.color1 = Color(rect.x + rect.w * 0.5f, rect.y + rect.h * 0.5f, static_cast<f32>(Pick(0, 6)), static_cast<f32>(Pick(1, 6)));
				quad.flags = UI::QUAD_FLAG_RADIAL_FILL;
				_out.Add(quad);
				break;
			}
			case 7:
				if (rect.w >= 24.0f && rect.h >= 24.0f && Pick(0, 2) == 0) {
					UI::UIQuad quad = Box(Within(rect), AnyColor(), rect);
					quad.clipRadii = UI::Radii::All(static_cast<f32>(Pick(1, 12)));
					_out.Add(quad);
				}
				break;
			case 0:
				if (rect.w > 8.0f && rect.h > 8.0f) {
					UI::UIQuad quad = Ring(rect, static_cast<f32>(Pick(1, 3)), AnyColor(), static_cast<f32>(Pick(0, 1) * 9), static_cast<f32>(Pick(0, 7)), clip);
					quad.softness = Pick(0, 3) == 0 ? static_cast<f32>(Pick(1, 8)) : 0.0f;
					_out.Add(quad);
				}
				break;
			case 1: {
				UI::UIQuad quad = Box(rect, AnyColor(), clip);
				quad.radii = {static_cast<f32>(Pick(0, 12)), static_cast<f32>(Pick(0, 12)), static_cast<f32>(Pick(0, 12)), static_cast<f32>(Pick(0, 12))};
				if (rect.w >= 24.0f && rect.h >= 24.0f) {
					_out.Add(quad);
				}
				break;
			}
			case 2: {
				const f32 blur = static_cast<f32>(Pick(1, 12));
				UI::UIQuad quad = Box({rect.x - blur, rect.y - blur, rect.w + 2.0f * blur, rect.h + 2.0f * blur}, AnyColor(), clip);
				quad.uv = rect;
				quad.softness = blur;
				quad.flags = UI::QUAD_FLAG_SDF_FROM_UV;
				_out.Add(quad);
				break;
			}
			case 3: {
				UI::UIQuad quad = Box(rect, AnyColor(), clip);
				quad.color1 = AnyColor();
				quad.flags = Pick(0, 1) == 0 ? UI::QUAD_FLAG_GRADIENT_VERTICAL : 0u;
				_out.Add(quad);
				break;
			}
			default:
				_out.Add(Box(rect, AnyColor(), clip));
				break;
			}
		}

		void Fill(const UI::Rect& clip, u32 depth) {
			for (i32 item = Pick(2, 5); item > 0; --item) {
				if (depth >= 3 || Pick(0, 2) != 0) {
					AnyQuad(clip);
					continue;
				}
				const UI::Rect bounds = Within(clip);
				const i32 kind = Pick(0, 4);
				if (kind == 0) {
					const UI::Rect padded{bounds.x + 2.0f, bounds.y + 2.0f, bounds.w - 4.0f, bounds.h - 4.0f};
					if (padded.w < 1.0f || padded.h < 1.0f) {
						continue;
					}
					UI::UIQuad composite = Composite(bounds, 1.0f, {}, clip);
					composite.flags |= UI::QUAD_FLAG_ROTATED;
					composite.rotation = 0.5f;
					_out.Push(bounds);
					Fill(padded, depth + 1);
					_out.Pop(composite);
					continue;
				}
				const f32 radius = bounds.w >= 40.0f && bounds.h >= 40.0f ? static_cast<f32>(Pick(0, 19)) + 0.5f * static_cast<f32>(Pick(0, 1)) : 0.0f;
				_out.Push(bounds);
				Fill(bounds, depth + 1);
				_out.Pop(Composite(bounds, kind == 1 ? static_cast<f32>(Pick(0, 3)) / 4.0f : 1.0f, UI::Radii::All(radius), clip));
			}
		}

		std::mt19937 _random;
		Vec2I _size;
		ListBuilder _out;
	};

	void BuildPlan(UI::DrawPlan& plan, const UI::RenderList& list, Vec2I size, bool withPages = true) {
		const UI::RenderList* only = &list;
		plan.Build({&only, 1}, size, withPages);
	}

	u64 PagePixels(const UI::DrawPlan& plan) {
		u64 pixels = 0;
		for (u32 index = 1; index < plan.GetTargetCount(); ++index) {
			const Vec2I size = plan.GetTarget(index).sizePx;
			pixels += static_cast<u64>(size.x) * static_cast<u64>(size.y);
		}
		return pixels;
	}

	u64 ShadedPixels(const UI::DrawPlan& plan) {
		u64 shaded = 0;
		DrawPlanned(plan, shaded);
		return shaded;
	}

} // namespace

TEST(UIDrawPlanTest, RandomScenesMatchLayers) {
	const Vec2I size{220, 180};
	u32 withPages = 0;
	u32 withPlain = 0;
	u32 nested = 0;
	for (u32 seed = 1; seed <= 60; ++seed) {
		SCOPED_TRACE(seed);
		const UI::RenderList list = SceneMaker(seed, size).Make();
		UI::DrawPlan plan;
		BuildPlan(plan, list, size);
		u64 shaded = 0;
		EXPECT_LT(LargestDifference(DrawLayerByLayer(list, size), DrawPlanned(plan, shaded)), 0.002f);
		withPages += plan.GetTargetCount() > 1 ? 1 : 0;
		nested += plan.GetDepth() > 1 ? 1 : 0;
		withPlain += std::any_of(plan.GetTarget(0).batches.begin(), plan.GetTarget(0).batches.end(), [](const UI::DrawBatch& batch) { return batch.plain; }) ? 1 : 0;
	}
	EXPECT_GT(withPages, 20u);
	EXPECT_GT(withPlain, 20u);
	EXPECT_GT(nested, 10u);
}

TEST(UIDrawPlanTest, RoundedClipPagesOnlyCorners) {
	const UI::Rect card{100.0f, 100.0f, 1200.0f, 800.0f};
	ListBuilder builder;
	builder.Push(card);
	builder.Add(Box(card, Color::Red(), card));
	builder.Add(Box({100.0f, 100.0f, 1200.0f, 40.0f}, Color::Blue(), card));
	builder.Pop(Composite(card, 1.0f, UI::Radii::All(8.0f)));

	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, {1920, 1080});
	ASSERT_EQ(plan.GetTargetCount(), 2u);
	EXPECT_LE(PagePixels(plan), 64u * 64u);
	const UI::DrawBatch& corners = plan.GetTarget(0).batches.back();
	EXPECT_EQ(corners.page, 1u);
	EXPECT_EQ(corners.quadCount, 4u);
	EXPECT_EQ(corners.sampler, UI::SamplerKind::NearestClamp);
}

TEST(UIDrawPlanTest, RoundedQuadClipNeedsWholeLayer) {
	const UI::Rect card{100.0f, 100.0f, 600.0f, 400.0f};
	for (bool atCorner : {false, true}) {
		const UI::Rect swatch{atCorner ? 100.0f : 300.0f, atCorner ? 100.0f : 300.0f, 40.0f, 40.0f};
		ListBuilder builder;
		builder.Add(Box({0.0f, 0.0f, 800.0f, 600.0f}, Color::Green()));
		builder.Push(card);
		builder.Add(Box({100.0f, 100.0f, 300.0f, 400.0f}, Color::Red(), card));
		UI::UIQuad quad = Box(swatch, Color::Blue(), swatch);
		quad.clipRadii = UI::Radii::All(6.0f);
		builder.Add(quad);
		builder.Pop(Composite(card, 1.0f, UI::Radii::All(8.0f)));

		const Vec2I size{800, 600};
		UI::DrawPlan plan;
		BuildPlan(plan, builder.list, size);
		ASSERT_EQ(plan.GetTargetCount(), 2u);
		EXPECT_EQ(PagePixels(plan) > 64u * 64u, atCorner);
		u64 shaded = 0;
		EXPECT_LT(LargestDifference(DrawLayerByLayer(builder.list, size), DrawPlanned(plan, shaded)), 0.002f);
	}
}

TEST(UIDrawPlanTest, ClipWithoutArcsNeedsNoPage) {
	const UI::Rect card{0.0f, 0.0f, 300.0f, 200.0f};
	ListBuilder builder;
	builder.Push(card);
	builder.Add(Box(card, Color::Red(), card));
	builder.Pop(Composite(card, 1.0f));

	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, {640, 480});
	EXPECT_EQ(plan.GetTargetCount(), 1u);
	EXPECT_EQ(ShadedPixels(plan), 300u * 200u);
}

TEST(UIDrawPlanTest, FadedGroupPageFitsContent) {
	const UI::Rect window{0.0f, 0.0f, 1920.0f, 1080.0f};
	ListBuilder builder;
	builder.Push(window);
	builder.Add(Box({500.0f, 400.0f, 30.0f, 20.0f}, Color::Red(), window));
	builder.Add(Box({505.0f, 405.0f, 10.0f, 10.0f}, Color::Blue(), window));
	builder.Pop(Composite(window, 0.5f, {}, window));

	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, {1920, 1080});
	ASSERT_EQ(plan.GetTargetCount(), 2u);
	EXPECT_EQ(plan.GetTarget(1).sizePx, (Vec2I{64, 64}));
	EXPECT_EQ(ShadedPixels(plan), 600u + 100u + 600u);
}

TEST(UIDrawPlanTest, FadedGroupFitsTurnedLayer) {
	const Vec2I size{200, 200};
	const UI::Rect window{0.0f, 0.0f, 200.0f, 200.0f};
	const UI::Rect bar{20.0f, 90.0f, 160.0f, 20.0f};
	ListBuilder builder;
	builder.Push(window);
	builder.Push(bar);
	builder.Add(Box({22.0f, 92.0f, 156.0f, 16.0f}, Color::Red(), bar));
	UI::UIQuad turned = Composite(bar, 1.0f, {}, window);
	turned.flags |= UI::QUAD_FLAG_ROTATED;
	turned.rotation = std::numbers::pi_v<f32> * 0.5f;
	builder.Pop(turned);
	builder.Pop(Composite(window, 0.5f, {}, window));
	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, size);
	u64 shaded = 0;
	EXPECT_LT(LargestDifference(DrawLayerByLayer(builder.list, size), DrawPlanned(plan, shaded)), 0.002f);
}

TEST(UIDrawPlanTest, InvisibleGroupsDrawNothing) {
	const UI::Rect window{0.0f, 0.0f, 640.0f, 480.0f};
	ListBuilder faded;
	const UI::Rect card{20.0f, 20.0f, 200.0f, 200.0f};
	faded.Push(window);
	faded.Add(Box(window, Color::Red(), window));
	faded.Push(card);
	faded.Add(Box(card, Color::Blue(), card));
	faded.Pop(Composite(card, 1.0f, UI::Radii::All(8.0f), window));
	faded.Pop(Composite(window, 0.0f, {}, window));
	UI::DrawPlan plan;
	BuildPlan(plan, faded.list, {640, 480});
	EXPECT_EQ(plan.GetTargetCount(), 1u);
	EXPECT_EQ(ShadedPixels(plan), 0u);

	ListBuilder empty;
	empty.Push(window);
	empty.Add(Box(window, Color(1.0f, 1.0f, 1.0f, 0.0f), window));
	empty.Pop(Composite(window, 0.5f, {}, window));
	BuildPlan(plan, empty.list, {640, 480});
	EXPECT_EQ(plan.GetTargetCount(), 1u);
	EXPECT_EQ(ShadedPixels(plan), 0u);
}

TEST(UIDrawPlanTest, BorderShadesItsBand) {
	const UI::Rect panel{10.0f, 10.0f, 600.0f, 400.0f};
	ListBuilder builder;
	builder.Add(Ring(panel, 1.0f, Color::White(), 0.0f, 0.0f, UI::InfiniteClip));
	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, {640, 480});
	EXPECT_EQ(ShadedPixels(plan), 2u * 600u + 2u * 398u);
}

TEST(UIDrawPlanTest, CoveredBoxesAreCut) {
	const UI::Rect window{0.0f, 0.0f, 640.0f, 480.0f};
	ListBuilder builder;
	builder.Add(Box(window, Color::Red()));
	builder.Add(Box({0.0f, 0.0f, 300.0f, 480.0f}, Color::Blue()));
	builder.Add(Box({310.0f, 20.0f, 300.0f, 400.0f}, Color::Green()));
	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, {640, 480});
	EXPECT_EQ(ShadedPixels(plan), 640u * 480u);

	ListBuilder glass;
	glass.Add(Box(window, Color::Red()));
	glass.Add(Box(window, Color(0.0f, 0.0f, 1.0f, 0.5f)));
	BuildPlan(plan, glass.list, {640, 480});
	EXPECT_EQ(ShadedPixels(plan), 2u * 640u * 480u);

	ListBuilder picture;
	picture.Add(Box(window, Color::Red()));
	picture.Add(Box(window, Color::White()), RHI::TextureHandle{5, 1});
	BuildPlan(plan, picture.list, {640, 480});
	EXPECT_EQ(plan.GetTarget(0).batches.size(), 2u);
	EXPECT_EQ(ShadedPixels(plan), 2u * 640u * 480u);
}

TEST(UIDrawPlanTest, SmallBoxesOnTopKeepLargeCover) {
	const UI::Rect window{0.0f, 0.0f, 800.0f, 450.0f};
	ListBuilder builder;
	builder.Add(Box(window, Color::Red()));
	builder.Add(Box(window, Color::Blue()));
	builder.Add(Box({140.0f, 10.0f, 8.0f, 8.0f}, Color::White()));
	for (i32 index = 0; index < 15; ++index) {
		builder.Add(Box({static_cast<f32>(index % 5) * 150.0f, static_cast<f32>(index / 5) * 150.0f, 130.0f, 130.0f}, Color::Green()));
	}
	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, {800, 450});
	EXPECT_LE(ShadedPixels(plan), 800u * 450u + 8u * 8u + 15u * 130u * 130u);
}

TEST(UIDrawPlanTest, CutBoxesStayInOrder) {
	const Vec2I size{400, 200};
	ListBuilder builder;
	builder.Add(Box({0.0f, 0.0f, 300.0f, 200.0f}, Color(1.0f, 0.0f, 0.0f, 0.5f)));
	builder.Add(Box({100.0f, 0.0f, 300.0f, 200.0f}, Color(0.0f, 0.0f, 1.0f, 0.5f)));
	builder.Add(Box({120.0f, 30.0f, 140.0f, 140.0f}, Color::White()));
	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, size);
	u64 shaded = 0;
	EXPECT_LT(LargestDifference(DrawLayerByLayer(builder.list, size), DrawPlanned(plan, shaded)), 0.002f);
	EXPECT_EQ(shaded, 2u * (300u * 200u - 140u * 140u) + 140u * 140u);
}

TEST(UIDrawPlanTest, LaterListHidesEarlier) {
	const UI::Rect window{0.0f, 0.0f, 640.0f, 480.0f};
	ListBuilder builders[2];
	builders[0].Add(Box({20.0f, 20.0f, 300.0f, 200.0f}, Color::Red()));
	builders[0].Add(Ring({20.0f, 20.0f, 300.0f, 200.0f}, 100.0f, Color::White(), 0.0f, 0.0f, UI::InfiniteClip));
	builders[1].Add(Box(window, Color::Blue()));
	const UI::RenderList* lists[2] = {&builders[0].list, &builders[1].list};
	UI::DrawPlan plan;
	plan.Build(lists, {640, 480});
	EXPECT_EQ(ShadedPixels(plan), 640u * 480u);
}

TEST(UIDrawPlanTest, ShadowBatchesKeepTheirList) {
	ListBuilder builders[2];
	for (ListBuilder& builder : builders) {
		UI::UIQuad shadow = Box({0.0f, 0.0f, 20.0f, 20.0f}, Color::Black());
		shadow.flags = UI::QUAD_FLAG_GLYPH;
		builder.Add(shadow, UI::ShadowMaskTexture);
	}
	const UI::RenderList* lists[2] = {&builders[0].list, &builders[1].list};
	UI::DrawPlan plan;
	plan.Build(lists, {640, 480});
	const UI::DrawTarget& window = plan.GetTarget(0);
	ASSERT_EQ(window.batches.size(), 2u);
	EXPECT_EQ(window.batches[0].shadowList, 0u);
	EXPECT_EQ(window.batches[1].shadowList, 1u);
}

TEST(UIDrawPlanTest, FullPageOpensAnother) {
	const UI::Rect window{0.0f, 0.0f, 2700.0f, 420.0f};
	ListBuilder builder;
	for (i32 index = 0; index < 30; ++index) {
		builder.Push(window);
		builder.Add(Box({static_cast<f32>(index) * 75.0f, 0.0f, 410.0f, 410.0f}, Color::Red(), window));
		builder.Pop(Composite(window, 0.5f, {}, window));
	}
	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, {2700, 420});
	ASSERT_EQ(plan.GetTargetCount(), 3u);

	std::vector<UI::Rect> used[3];
	const UI::DrawTarget& target = plan.GetTarget(0);
	for (const UI::DrawBatch& batch : target.batches) {
		ASSERT_NE(batch.page, 0u);
		const Vec2I page = plan.GetTarget(batch.page).sizePx;
		EXPECT_LE(page.x, 2048);
		EXPECT_LE(page.y, 2048);
		for (u32 i = batch.firstQuad; i < batch.firstQuad + batch.quadCount; ++i) {
			const UI::UIQuad& quad = target.quads[i];
			const f32 x = quad.uv.x * static_cast<f32>(page.x) + quad.clipRect.x - quad.rect.x;
			const f32 y = quad.uv.y * static_cast<f32>(page.y) + quad.clipRect.y - quad.rect.y;
			const UI::Rect tile{std::round(x), std::round(y), quad.clipRect.w, quad.clipRect.h};
			EXPECT_GE(tile.x, 0.0f);
			EXPECT_GE(tile.y, 0.0f);
			EXPECT_LE(tile.x + tile.w, static_cast<f32>(page.x));
			EXPECT_LE(tile.y + tile.h, static_cast<f32>(page.y));
			for (const UI::Rect& other : used[batch.page]) {
				EXPECT_EQ(UI::RectIntersect(tile, other), UI::Rect{});
			}
			used[batch.page].push_back(tile);
		}
	}
	EXPECT_EQ(used[1].size() + used[2].size(), 30u);
}

TEST(UIDrawPlanTest, ManyGroupsShareFewPageSizes) {
	const UI::Rect window{0.0f, 0.0f, 1920.0f, 1080.0f};
	std::vector<Vec2I> sizes;
	ListBuilder builder;
	UI::DrawPlan plan;
	for (i32 index = 0; index < 40; ++index) {
		builder.Push(window);
		builder.Add(Box({static_cast<f32>(index) * 45.0f, 100.0f, 40.0f, 20.0f}, Color::Red(), window));
		builder.Pop(Composite(window, 0.5f, {}, window));
		BuildPlan(plan, builder.list, {1920, 1080});
		ASSERT_EQ(plan.GetTargetCount(), 2u);
		if (sizes.empty() || !(plan.GetTarget(1).sizePx == sizes.back())) {
			sizes.push_back(plan.GetTarget(1).sizePx);
		}
	}
	EXPECT_LE(sizes.size(), 6u);
}

TEST(UIDrawPlanTest, TurnedLayerFiltersNoNeighbor) {
	const Vec2I size{128, 64};
	const UI::Rect window{0.0f, 0.0f, 128.0f, 64.0f};
	ListBuilder builder;
	const UI::Rect card{70.0f, 10.0f, 40.0f, 40.0f};
	builder.Push(card);
	builder.Add(Box(card, Color::White(), card));
	builder.Pop(Composite(card, 0.9f, {}, window));
	const UI::Rect turned{12.0f, 12.0f, 40.0f, 40.0f};
	builder.Push(turned);
	builder.Add(Box({20.0f, 20.0f, 24.0f, 24.0f}, Color::Red(), turned));
	UI::UIQuad composite = Composite(turned, 1.0f, {}, window);
	composite.flags |= UI::QUAD_FLAG_ROTATED;
	composite.rotation = 0.3f;
	builder.Pop(composite);
	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, size);
	ASSERT_EQ(plan.GetTargetCount(), 2u);
	u64 shaded = 0;
	EXPECT_LT(LargestDifference(DrawLayerByLayer(builder.list, size), DrawPlanned(plan, shaded)), 0.002f);
}

TEST(UIDrawPlanTest, WithoutPagesContentStaysInPlace) {
	const UI::Rect card{20.0f, 20.0f, 200.0f, 200.0f};
	ListBuilder builder;
	builder.Push(card);
	builder.Add(Box(card, Color::Red(), card));
	builder.Pop(Composite(card, 0.5f, UI::Radii::All(8.0f)));
	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, {640, 480}, false);
	EXPECT_EQ(plan.GetTargetCount(), 1u);
	EXPECT_EQ(ShadedPixels(plan), 200u * 200u);
}

TEST(UIDrawPlanTest, UnmatchedPopKeepsContent) {
	ListBuilder builder;
	builder.Add(Box({0.0f, 0.0f, 50.0f, 50.0f}, Color::Red()));
	UI::UICommand pop;
	pop.kind = UI::UICommandKind::PopLayer;
	builder.list.commands.push_back(pop);
	builder.Add(Composite({0.0f, 0.0f, 300.0f, 300.0f}, 1.0f, UI::Radii::All(8.0f)), UI::LayerCompositeTexture);
	builder.Add(Box({50.0f, 0.0f, 50.0f, 50.0f}, Color::Blue()));
	UI::DrawPlan plan;
	BuildPlan(plan, builder.list, {640, 480});
	EXPECT_EQ(ShadedPixels(plan), 2u * 50u * 50u);
}

TEST(UIDrawPlanTest, PlanIsReusable) {
	const Vec2I size{220, 180};
	UI::DrawPlan plan;
	u64 pagePixels[3] = {};
	for (u32 round = 0; round < 3; ++round) {
		SCOPED_TRACE(round);
		const UI::RenderList list = SceneMaker(round == 1 ? 9 : 3, size).Make();
		BuildPlan(plan, list, size);
		u64 shaded = 0;
		EXPECT_LT(LargestDifference(DrawLayerByLayer(list, size), DrawPlanned(plan, shaded)), 0.002f);
		pagePixels[round] = PagePixels(plan);
	}
	EXPECT_GT(pagePixels[0], 0u);
	EXPECT_EQ(pagePixels[2], pagePixels[0]);
}

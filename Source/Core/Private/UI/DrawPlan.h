#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/UI/RenderList.h"

#include <span>

namespace Shalltear::UI {

	struct DrawBatch {
		RHI::TextureHandle texture;
		SamplerKind sampler = SamplerKind::LinearClamp;
		bool plain = false;
		// used over texture when set
		u32 page = 0;
		u32 shadowList = 0;
		u32 firstQuad = 0;
		u32 quadCount = 0;
	};

	struct DrawTarget {
		Vec2I sizePx{};
		u32 depth = 0;
		Vector<UIQuad> quads{GetMemoryResource(MemTag::UI)};
		Vector<DrawBatch> batches{GetMemoryResource(MemTag::UI)};

		Vec2I cursor{};
		i32 shelf = 0;
		bool shared = false;
	};

	// draw pages first (deepest -> shallowest), target 0 last
	class SHALLTEAR_CORE_API DrawPlan {
	public:
		// lists from back to front (layer content in place without pages)
		void Build(std::span<const RenderList* const> lists, Vec2I targetSizePx, bool withPages = true);

		[[nodiscard]] u32 GetTargetCount() const { return _targetCount; }
		[[nodiscard]] const DrawTarget& GetTarget(u32 index) const { return _targets[index]; }
		[[nodiscard]] u32 GetDepth() const { return _depth; }
	private:
		struct Box {
			f32 x0 = 0.0f;
			f32 y0 = 0.0f;
			f32 x1 = 0.0f;
			f32 y1 = 0.0f;

			[[nodiscard]] bool IsEmpty() const { return !(x1 > x0 && y1 > y0); }
			[[nodiscard]] f32 GetArea() const { return IsEmpty() ? 0.0f : (x1 - x0) * (y1 - y0); }
			[[nodiscard]] bool Contains(const Box& other) const {
				return x0 <= other.x0 && y0 <= other.y0 && x1 >= other.x1 && y1 >= other.y1;
			}
		};

		enum class ScopeKind : u8 {
			Inline = 0,
			Hidden,
			Corners,
			Whole,
		};

		struct Tile {
			Box box;
			Vec2 at{};
			u32 page = 0;
		};

		struct Scope {
			u32 parent = 0;
			u32 depth = 0;
			const UIQuad* composite = nullptr;
			ScopeKind kind = ScopeKind::Inline;
			bool turned = false;
			bool wantsInk = false;
			bool uncuttable = false;
			Box ink;
			Box cornerFree;
			Tile tiles[4];

			[[nodiscard]] bool HasPage() const { return kind == ScopeKind::Corners || kind == ScopeKind::Whole; }
			[[nodiscard]] bool MayReachCorner(const Box& box) const {
				return (box.y0 < cornerFree.y0 || box.y1 > cornerFree.y1) && (box.x0 < cornerFree.x0 || box.x1 > cornerFree.x1);
			}
		};

		struct Cover {
			Box box;
			u32 quad = 0;
		};

		// largest opaque boxes
		struct Covers {
			Cover items[8];
			u32 count = 0;
		};

		static Box Cut(const Box& a, const Box& b);
		static Box Joined(const Box& a, const Box& b);
		static Box Seen(const UIQuad& quad);
		static Box Outward(const Box& box);
		static Box InnerPart(const UIQuad& quad);
		// up to 4 parts
		static u32 Subtract(const Box& from, const Box& hole, Box* out);

		void AddList(const RenderList& list, u32 index, bool withPages);
		void FindScopes(const RenderList& list, bool withPages);
		void Classify(Scope& scope, bool withPages) const;
		void Measure(u32 scope, const UIQuad* quads, u32 count);
		void MarkUncuttable(u32 scope, const Box& seen);
		void Finish(Scope& scope, const Rect& bounds);
		void PlaceTile(Tile& tile, const Box& box, u32 depth);
		u32 AddTarget(Vec2I sizePx, u32 depth);

		[[nodiscard]] bool StaysWhole(u32 scope, const UIQuad& quad) const;
		void AppendRun(const UIQuad* quads, u32 count, const DrawBatch& as);
		void Place(u32 scope, const UIQuad& quad, const DrawBatch& as);
		void PlaceComposite(const Scope& scope, const DrawBatch& as);
		void Emit(u32 scope, const UIQuad& quad, const DrawBatch& as, const Box& part, u32 corner = 0);
		void Append(u32 target, const UIQuad& quad, const DrawBatch& as, const Box& part, Vec2 shift);
		static void AddToBatch(DrawTarget& target, const DrawBatch& as, u32 firstQuad, u32 quadCount);
		static void HideCovered(DrawTarget& target);
		static void AppendUncovered(DrawTarget& target, u32 quad, const Box& box, const Covers& covers, u32 cover);

		Vector<DrawTarget> _targets{GetMemoryResource(MemTag::UI)};
		u32 _targetCount = 0;
		u32 _depth = 0;

		Vector<Scope> _scopes{GetMemoryResource(MemTag::UI)};
		Vector<u32> _scopeOf{GetMemoryResource(MemTag::UI)};
	};

} // namespace Shalltear::UI

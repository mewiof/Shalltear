#include "UI/DrawPlan.h"

#include "UI/UIInternal.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace Shalltear::UI {

	namespace {

		constexpr f32 PLAIN_MIN_AREA = 128.0f * 128.0f;
		constexpr f32 HOLE_MIN_AREA = 256.0f;
		constexpr f32 COVERED_MIN_AREA = 64.0f * 64.0f;

		constexpr i32 PAGE_MAX_PX = 2048;
		constexpr i32 PAGE_STEP_PX = 64;
		constexpr i32 SHARED_TILE_MAX_PX = 512;
		// bilinear reach of a turned composite
		constexpr i32 TILE_GAP_PX = 1;

		// few sizes (textures are pooled by size)
		i32 PageExtent(i32 usedPx, bool shared) {
			const i32 stepped = (usedPx + PAGE_STEP_PX - 1) / PAGE_STEP_PX * PAGE_STEP_PX;
			return shared ? static_cast<i32>(std::bit_ceil(static_cast<u32>(stepped))) : stepped;
		}

		bool IsWhole(f32 value) {
			return std::floor(value) == value;
		}

		bool IsWhole(const Rect& rect) {
			return IsWhole(rect.x) && IsWhole(rect.y) && IsWhole(rect.w) && IsWhole(rect.h);
		}

		bool IsInvisible(const UIQuad& quad) {
			return quad.color0.a <= 0.0f && (quad.color1.a <= 0.0f || (quad.flags & (QUAD_FLAG_RING | QUAD_FLAG_RADIAL_FILL)) != 0);
		}

		bool IsUntinted(const Color& color) {
			return color.r == 1.0f && color.g == 1.0f && color.b == 1.0f && color.a == 1.0f;
		}

	} // anonymous namespace

	DrawPlan::Box DrawPlan::Cut(const Box& a, const Box& b) {
		return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
	}

	DrawPlan::Box DrawPlan::Joined(const Box& a, const Box& b) {
		if (a.IsEmpty()) {
			return b;
		}
		if (b.IsEmpty()) {
			return a;
		}
		return {std::min(a.x0, b.x0), std::min(a.y0, b.y0), std::max(a.x1, b.x1), std::max(a.y1, b.y1)};
	}

	DrawPlan::Box DrawPlan::Outward(const Box& box) {
		return {std::floor(box.x0), std::floor(box.y0), std::ceil(box.x1), std::ceil(box.y1)};
	}

	DrawPlan::Box DrawPlan::Seen(const UIQuad& quad) {
		const Rect rect = (quad.flags & QUAD_FLAG_ROTATED) != 0 ? RotatedBounds(quad.rect, quad.rotation) : quad.rect;
		// must match UI_SUBPIXEL_MARGIN_PX in UI.hlsl
		const f32 margin = (quad.flags & QUAD_FLAG_SUBPIXEL) != 0 ? 1.0f : 0.0f;
		const Rect& clip = quad.clipRect;
		return Cut({rect.x - margin, rect.y - margin, rect.x + rect.w + margin, rect.y + rect.h + margin},
				   {clip.x, clip.y, clip.x + clip.w, clip.y + clip.h});
	}

	// must match UI.hlsl (coverage 0 inside a ring, 1 elsewhere)
	DrawPlan::Box DrawPlan::InnerPart(const UIQuad& quad) {
		constexpr u32 UNEVEN = QUAD_FLAG_GLYPH | QUAD_FLAG_ROTATED | QUAD_FLAG_RADIAL_FILL | QUAD_FLAG_SUBPIXEL;
		if ((quad.flags & UNEVEN) != 0 || !quad.clipRadii.IsZero()) {
			return {};
		}
		const bool ring = (quad.flags & QUAD_FLAG_RING) != 0;
		const Rect& shape = ring || (quad.flags & QUAD_FLAG_SDF_FROM_UV) != 0 ? quad.uv : quad.rect;
		const Radii& radii = quad.radii;
		f32 side = 0.5f * std::max(quad.softness, 0.0f);
		f32 top = std::max({side, radii.topLeft, radii.topRight});
		f32 bottom = std::max({side, radii.bottomLeft, radii.bottomRight});
		if (ring) {
			constexpr f32 ARC_INSET = 1.0f - 0.5f * std::numbers::sqrt2_v<f32>;
			side += ARC_INSET * std::max({0.0f, quad.color1.r, quad.color1.g, quad.color1.b, quad.color1.a});
			top = side;
			bottom = side;
		}
		const Rect& rect = quad.rect;
		const Rect& clip = quad.clipRect;
		return {std::ceil(std::max({shape.x + side, rect.x, clip.x})), std::ceil(std::max({shape.y + top, rect.y, clip.y})),
				std::floor(std::min({shape.x + shape.w - side, rect.x + rect.w, clip.x + clip.w})),
				std::floor(std::min({shape.y + shape.h - bottom, rect.y + rect.h, clip.y + clip.h}))};
	}

	u32 DrawPlan::Subtract(const Box& from, const Box& hole, Box* out) {
		const Box gone = Cut(from, hole);
		if (gone.IsEmpty()) {
			out[0] = from;
			return 1;
		}
		u32 count = 0;
		for (const Box& part : {Box{from.x0, from.y0, from.x1, gone.y0}, Box{from.x0, gone.y1, from.x1, from.y1},
								Box{from.x0, gone.y0, gone.x0, gone.y1}, Box{gone.x1, gone.y0, from.x1, gone.y1}}) {
			if (!part.IsEmpty()) {
				out[count++] = part;
			}
		}
		return count;
	}

	u32 DrawPlan::AddTarget(Vec2I sizePx, u32 depth) {
		if (_targetCount == _targets.size()) {
			_targets.emplace_back();
		}
		DrawTarget& target = _targets[_targetCount];
		target.sizePx = sizePx;
		target.depth = depth;
		target.quads.clear();
		target.batches.clear();
		target.cursor = {};
		target.shelf = 0;
		target.shared = false;
		_depth = std::max(_depth, depth);
		return _targetCount++;
	}

	void DrawPlan::PlaceTile(Tile& tile, const Box& box, u32 depth) {
		const Vec2I size{static_cast<i32>(box.x1 - box.x0), static_cast<i32>(box.y1 - box.y0)};
		tile.box = box;
		tile.page = 0;
		const bool shared = size.x <= SHARED_TILE_MAX_PX && size.y <= SHARED_TILE_MAX_PX;
		for (u32 index = _targetCount; shared && index-- > 1;) {
			DrawTarget& page = _targets[index];
			if (!page.shared || page.depth != depth) {
				continue;
			}
			if (page.cursor.x + size.x > PAGE_MAX_PX) {
				page.cursor = {0, page.cursor.y + page.shelf + TILE_GAP_PX};
				page.shelf = 0;
			}
			tile.page = page.cursor.y + size.y <= PAGE_MAX_PX ? index : 0;
			break;
		}
		if (tile.page == 0) {
			tile.page = AddTarget({}, depth);
		}
		DrawTarget& page = _targets[tile.page];
		page.shared = shared;
		tile.at = {static_cast<f32>(page.cursor.x), static_cast<f32>(page.cursor.y)};
		page.sizePx = {std::max(page.sizePx.x, PageExtent(page.cursor.x + size.x, shared)), std::max(page.sizePx.y, PageExtent(page.cursor.y + size.y, shared))};
		page.cursor.x += size.x + TILE_GAP_PX;
		page.shelf = std::max(page.shelf, size.y);
	}

	void DrawPlan::Classify(Scope& scope, bool withPages) const {
		scope.kind = ScopeKind::Hidden;
		if (!scope.composite || IsInvisible(*scope.composite) || _scopes[scope.parent].kind == ScopeKind::Hidden) {
			return;
		}
		if (!withPages) {
			scope.kind = ScopeKind::Inline;
			return;
		}
		const UIQuad& composite = *scope.composite;
		u32 above = scope.parent;
		while (above != 0 && !_scopes[above].HasPage()) {
			above = _scopes[above].parent;
		}
		scope.depth = _scopes[above].depth + 1;
		scope.kind = ScopeKind::Whole;
		scope.turned = (composite.flags & QUAD_FLAG_ROTATED) != 0;
		scope.wantsInk = !scope.turned && composite.clipRadii.IsZero();
		if (composite.flags != QUAD_FLAG_PREMULTIPLIED || !composite.clipRadii.IsZero() || !IsWhole(composite.rect) ||
			!IsUntinted(composite.color0) || !IsUntinted(composite.color1)) {
			return;
		}

		const Rect& rect = composite.rect;
		const f32 topLeft = std::ceil(std::max(composite.radii.topLeft, 0.0f));
		const f32 topRight = std::ceil(std::max(composite.radii.topRight, 0.0f));
		const f32 bottomRight = std::ceil(std::max(composite.radii.bottomRight, 0.0f));
		const f32 bottomLeft = std::ceil(std::max(composite.radii.bottomLeft, 0.0f));
		if (topLeft + topRight > rect.w || bottomLeft + bottomRight > rect.w || topLeft + bottomLeft > rect.h || topRight + bottomRight > rect.h) {
			return;
		}
		scope.wantsInk = _scopes[scope.parent].wantsInk;
		if (composite.radii.IsZero()) {
			scope.kind = ScopeKind::Inline;
			return;
		}
		scope.kind = ScopeKind::Corners;
		const f32 right = rect.x + rect.w;
		const f32 bottom = rect.y + rect.h;
		scope.tiles[0].box = {rect.x, rect.y, rect.x + topLeft, rect.y + topLeft};
		scope.tiles[1].box = {right - topRight, rect.y, right, rect.y + topRight};
		scope.tiles[2].box = {right - bottomRight, bottom - bottomRight, right, bottom};
		scope.tiles[3].box = {rect.x, bottom - bottomLeft, rect.x + bottomLeft, bottom};
		scope.cornerFree = {rect.x + std::max(topLeft, bottomLeft), rect.y + std::max(topLeft, topRight),
							right - std::max(topRight, bottomRight), bottom - std::max(bottomLeft, bottomRight)};
	}

	void DrawPlan::Measure(u32 scope, const UIQuad* quads, u32 count) {
		const bool wantsInk = _scopes[scope].wantsInk;
		for (const UIQuad* quad = quads; quad != quads + count; ++quad) {
			const bool uncuttable = !quad->clipRadii.IsZero();
			if (!uncuttable && !wantsInk) {
				continue;
			}
			const Box seen = Seen(*quad);
			if (uncuttable) {
				MarkUncuttable(scope, seen);
			}
			if (!IsInvisible(*quad)) {
				_scopes[scope].ink = Joined(_scopes[scope].ink, seen);
			}
		}
	}

	void DrawPlan::MarkUncuttable(u32 scope, const Box& seen) {
		for (u32 at = scope; at != 0 && _scopes[at].kind != ScopeKind::Whole; at = _scopes[at].parent) {
			_scopes[at].uncuttable = _scopes[at].uncuttable || _scopes[at].MayReachCorner(seen);
		}
	}

	void DrawPlan::Finish(Scope& scope, const Rect& bounds) {
		Scope& parent = _scopes[scope.parent];
		if (scope.kind == ScopeKind::Corners && scope.uncuttable) {
			scope.kind = ScopeKind::Whole;
			scope.wantsInk = false;
			std::fill(std::begin(scope.tiles), std::end(scope.tiles), Tile{});
		}
		if (scope.kind == ScopeKind::Corners) {
			for (Tile& tile : scope.tiles) {
				if (!tile.box.IsEmpty()) {
					PlaceTile(tile, tile.box, scope.depth);
				}
			}
		}
		if (scope.kind == ScopeKind::Whole) {
			Box box = Outward({bounds.x, bounds.y, bounds.x + bounds.w, bounds.y + bounds.h});
			if (scope.wantsInk) {
				box = Cut(box, Outward(scope.ink));
			}
			if (box.IsEmpty()) {
				scope.kind = ScopeKind::Hidden;
				return;
			}
			PlaceTile(scope.tiles[0], box, scope.depth);
			const Box seen = Seen(*scope.composite);
			if (!scope.composite->clipRadii.IsZero()) {
				MarkUncuttable(scope.parent, seen);
			}
			if (parent.wantsInk) {
				parent.ink = Joined(parent.ink, scope.turned ? seen : Cut(seen, box));
			}
			return;
		}
		if (scope.kind != ScopeKind::Hidden) {
			parent.ink = Joined(parent.ink, scope.ink);
		}
	}

	void DrawPlan::FindScopes(const RenderList& list, bool withPages) {
		_scopes.clear();
		const Scope none;
		_scopes.push_back(none);
		_scopeOf.clear();
		_scopeOf.resize(list.commands.size());
		u32 open = 0;
		// backwards: composite before content
		for (size_t index = list.commands.size(); index-- > 0;) {
			const UICommand& command = list.commands[index];
			if (command.kind == UICommandKind::PopLayer) {
				Scope scope;
				scope.parent = open;
				if (index + 1 < list.commands.size()) {
					const UICommand& next = list.commands[index + 1];
					if (next.kind == UICommandKind::Quads && next.texture == LayerCompositeTexture && next.quadCount > 0) {
						scope.composite = &list.quads[next.firstQuad];
					}
				}
				Classify(scope, withPages);
				open = static_cast<u32>(_scopes.size());
				_scopes.push_back(scope);
				_scopeOf[index] = open;
			} else if (command.kind == UICommandKind::PushLayer && open != 0) {
				_scopeOf[index] = open;
				Finish(_scopes[open], command.layerBounds);
				open = _scopes[open].parent;
			} else if (command.kind == UICommandKind::Quads && open != 0 && _scopes[open].kind != ScopeKind::Hidden &&
					   command.texture != LayerCompositeTexture) {
				Measure(open, list.quads.data() + command.firstQuad, command.quadCount);
			}
		}
	}

	void DrawPlan::AddToBatch(DrawTarget& target, const DrawBatch& as, u32 firstQuad, u32 quadCount) {
		if (!target.batches.empty()) {
			DrawBatch& last = target.batches.back();
			if (last.texture == as.texture && last.sampler == as.sampler && last.plain == as.plain && last.page == as.page && last.shadowList == as.shadowList) {
				last.quadCount += quadCount;
				return;
			}
		}
		target.batches.push_back(as);
		target.batches.back().firstQuad = firstQuad;
		target.batches.back().quadCount = quadCount;
	}

	void DrawPlan::Append(u32 target, const UIQuad& quad, const DrawBatch& as, const Box& part, Vec2 shift) {
		DrawTarget& into = _targets[target];
		const u32 index = static_cast<u32>(into.quads.size());
		into.quads.push_back(quad);
		UIQuad& made = into.quads.back();
		// don't cut rounded clips (damn arcs would move)
		if (quad.clipRadii.IsZero()) {
			made.clipRect = RectIntersect(quad.clipRect, {part.x0, part.y0, part.x1 - part.x0, part.y1 - part.y0});
		}
		made.rect.x += shift.x;
		made.rect.y += shift.y;
		made.clipRect.x += shift.x;
		made.clipRect.y += shift.y;
		if ((quad.flags & (QUAD_FLAG_SDF_FROM_UV | QUAD_FLAG_RING)) != 0) {
			made.uv.x += shift.x;
			made.uv.y += shift.y;
		}
		if ((quad.flags & QUAD_FLAG_RADIAL_FILL) != 0) {
			made.color1.r += shift.x;
			made.color1.g += shift.y;
		}
		AddToBatch(into, as, index, 1);
	}

	void DrawPlan::Emit(u32 scope, const UIQuad& quad, const DrawBatch& as, const Box& part, u32 corner) {
		for (; scope != 0; scope = _scopes[scope].parent, corner = 0) {
			const Scope& over = _scopes[scope];
			if (over.kind == ScopeKind::Hidden) {
				return;
			}
			const bool whole = over.kind == ScopeKind::Whole;
			if (!whole && (over.kind != ScopeKind::Corners || !over.MayReachCorner(part))) {
				continue;
			}
			for (; corner < std::size(over.tiles); ++corner) {
				const Tile& tile = over.tiles[corner];
				const Box inside = Cut(part, tile.box);
				if (inside.IsEmpty()) {
					continue;
				}
				DrawBatch tiled = as;
				tiled.plain = as.plain && whole;
				Append(tile.page, quad, tiled, inside, {tile.at.x - tile.box.x0, tile.at.y - tile.box.y0});
				if (whole) {
					return;
				}
				Box rest[4];
				const u32 count = Subtract(part, tile.box, rest);
				for (u32 i = 0; i < count; ++i) {
					Emit(scope, quad, as, rest[i], corner + 1);
				}
				return;
			}
			if (whole) {
				return;
			}
		}
		Append(0, quad, as, part, {});
	}

	bool DrawPlan::StaysWhole(u32 scope, const UIQuad& quad) const {
		const Rect& rect = quad.rect;
		if (quad.color0.a <= 0.0f || (quad.flags & (QUAD_FLAG_ROTATED | QUAD_FLAG_SUBPIXEL)) != 0) {
			return false;
		}
		const f32 worthwhile = (quad.flags & QUAD_FLAG_RING) != 0 ? HOLE_MIN_AREA : PLAIN_MIN_AREA;
		if ((quad.flags & QUAD_FLAG_GLYPH) == 0 && rect.w * rect.h >= worthwhile) {
			return false;
		}
		const Box box{rect.x, rect.y, rect.x + rect.w, rect.y + rect.h};
		for (u32 at = scope; at != 0; at = _scopes[at].parent) {
			const Scope& over = _scopes[at];
			if (over.kind != ScopeKind::Inline && (over.kind != ScopeKind::Corners || over.MayReachCorner(box))) {
				return false;
			}
		}
		return true;
	}

	void DrawPlan::AppendRun(const UIQuad* quads, u32 count, const DrawBatch& as) {
		if (count == 0) {
			return;
		}
		DrawTarget& into = _targets[0];
		AddToBatch(into, as, static_cast<u32>(into.quads.size()), count);
		for (const UIQuad* quad = quads; quad != quads + count; ++quad) {
			into.quads.push_back(*quad);
		}
	}

	void DrawPlan::Place(u32 scope, const UIQuad& quad, const DrawBatch& as) {
		const Box seen = Seen(quad);
		if (seen.IsEmpty()) {
			return;
		}
		const bool ring = (quad.flags & QUAD_FLAG_RING) != 0;
		Box inner = InnerPart(quad);
		if (inner.GetArea() < (ring ? HOLE_MIN_AREA : PLAIN_MIN_AREA)) {
			inner = {};
		}
		Box edges[4];
		const u32 count = Subtract(Outward(seen), inner, edges);
		for (u32 i = 0; i < count; ++i) {
			Emit(scope, quad, as, edges[i]);
		}
		if (!ring && !inner.IsEmpty()) {
			DrawBatch plain = as;
			plain.plain = true;
			Emit(scope, quad, plain, inner);
		}
	}

	void DrawPlan::PlaceComposite(const Scope& scope, const DrawBatch& as) {
		for (const Tile& tile : scope.tiles) {
			if (!scope.HasPage() || tile.box.IsEmpty()) {
				continue;
			}
			UIQuad quad = *scope.composite;
			DrawBatch batch = as;
			batch.texture = {};
			batch.page = tile.page;
			const Rect shown{tile.box.x0, tile.box.y0, tile.box.x1 - tile.box.x0, tile.box.y1 - tile.box.y0};
			// a turned rect isn't in layer space
			const Rect& from = scope.turned ? shown : quad.rect;
			const f32 perPixelX = 1.0f / static_cast<f32>(_targets[tile.page].sizePx.x);
			const f32 perPixelY = 1.0f / static_cast<f32>(_targets[tile.page].sizePx.y);
			quad.uv = {(from.x - shown.x + tile.at.x) * perPixelX, (from.y - shown.y + tile.at.y) * perPixelY, from.w * perPixelX, from.h * perPixelY};
			if (!scope.turned && IsWhole(quad.rect)) {
				batch.sampler = SamplerKind::NearestClamp;
			}
			if (!scope.turned && quad.clipRadii.IsZero()) {
				quad.clipRect = RectIntersect(quad.clipRect, shown);
			}
			Place(scope.parent, quad, batch);
		}
	}

	void DrawPlan::AppendUncovered(DrawTarget& target, u32 quad, const Box& box, const Covers& covers, u32 cover) {
		for (; cover < covers.count; ++cover) {
			const Cover& over = covers.items[cover];
			if (over.quad <= quad || Cut(box, over.box).GetArea() < COVERED_MIN_AREA) {
				continue;
			}
			Box rest[4];
			const u32 count = over.box.Contains(box) ? 0 : Subtract(box, over.box, rest);
			for (u32 i = 0; i < count; ++i) {
				AppendUncovered(target, quad, rest[i], covers, cover + 1);
			}
			return;
		}
		UIQuad made = target.quads[quad];
		made.clipRect = {box.x0, box.y0, box.x1 - box.x0, box.y1 - box.y0};
		target.quads.push_back(made);
	}

	void DrawPlan::HideCovered(DrawTarget& target) {
		Covers covers;
		for (size_t index = target.batches.size(); index-- > 0;) {
			DrawBatch& batch = target.batches[index];
			const u32 end = batch.firstQuad + batch.quadCount;
			for (u32 i = batch.firstQuad; batch.plain && i < end; ++i) {
				const UIQuad& quad = target.quads[i];
				if (batch.texture.IsValid() || batch.page != 0 || quad.color0.a < 1.0f || quad.color1.a < 1.0f) {
					continue;
				}
				const Box seen = Seen(quad);
				Cover* slot = covers.items + covers.count;
				if (covers.count < std::size(covers.items)) {
					++covers.count;
				} else {
					slot = std::min_element(covers.items, slot, [](const Cover& a, const Cover& b) { return a.box.GetArea() < b.box.GetArea(); });
					if (slot->box.GetArea() >= seen.GetArea()) {
						continue;
					}
				}
				*slot = {seen, i};
			}
			if (covers.count == 0) {
				continue;
			}
			const u32 first = static_cast<u32>(target.quads.size());
			for (u32 i = batch.firstQuad; i < end; ++i) {
				const Rect& rect = target.quads[i].rect;
				if (batch.plain) {
					AppendUncovered(target, i, Seen(target.quads[i]), covers, 0);
				} else if (rect.w * rect.h >= COVERED_MIN_AREA) {
					const Box seen = Seen(target.quads[i]);
					for (u32 cover = 0; cover < covers.count; ++cover) {
						if (covers.items[cover].box.Contains(seen)) {
							target.quads[i].clipRect = {};
						}
					}
				}
			}
			if (batch.plain) {
				batch.firstQuad = first;
				batch.quadCount = static_cast<u32>(target.quads.size()) - first;
			}
		}
	}

	void DrawPlan::Build(std::span<const RenderList* const> lists, Vec2I targetSizePx, bool withPages) {
		_targetCount = 0;
		_depth = 0;
		AddTarget(targetSizePx, 0);
		for (size_t index = 0; index < lists.size(); ++index) {
			AddList(*lists[index], static_cast<u32>(index), withPages);
		}
		for (u32 target = 0; target < _targetCount; ++target) {
			HideCovered(_targets[target]);
		}
	}

	void DrawPlan::AddList(const RenderList& list, u32 listIndex, bool withPages) {
		FindScopes(list, withPages);
		u32 scope = 0;
		u32 closed = 0;
		for (size_t index = 0; index < list.commands.size(); ++index) {
			const UICommand& command = list.commands[index];
			if (command.kind == UICommandKind::PushLayer) {
				scope = _scopeOf[index] != 0 ? _scopeOf[index] : scope;
				continue;
			}
			if (command.kind == UICommandKind::PopLayer) {
				closed = scope != 0 && _scopeOf[index] == scope ? scope : 0;
				scope = closed != 0 ? _scopes[closed].parent : scope;
				continue;
			}
			if (command.kind != UICommandKind::Quads || command.quadCount == 0) {
				continue;
			}

			DrawBatch as;
			as.texture = command.texture;
			as.sampler = command.sampler;
			as.shadowList = command.texture == ShadowMaskTexture ? listIndex : 0;
			if (command.texture == LayerCompositeTexture) {
				PlaceComposite(_scopes[closed], as);
				closed = 0;
				continue;
			}
			const UIQuad* quads = list.quads.data() + command.firstQuad;
			u32 run = 0;
			for (u32 i = 0; i < command.quadCount; ++i) {
				if (StaysWhole(scope, quads[i])) {
					continue;
				}
				AppendRun(quads + run, i - run, as);
				run = i + 1;
				if (!IsInvisible(quads[i])) {
					Place(scope, quads[i], as);
				}
			}
			AppendRun(quads + run, command.quadCount - run, as);
		}
	}

} // namespace Shalltear::UI

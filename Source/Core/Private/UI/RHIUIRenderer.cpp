#include "UI/RHIUIRenderer.h"

#include "Asset/EngineBuiltins.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Profiler.h"

#include <cmath>
#include <cstring>
#include <functional>

namespace Shalltear::UI {

	namespace {

		struct UIPushConstants {
			f32 viewportSize[2];
			f32 originPx[2];
			u64 quadAddress;
			u32 textureFlags;
			u32 passMode;
		};
		static_assert(sizeof(UIPushConstants) == 32);

		constexpr u32 UI_TEXTURE_DECODES = 1u;

		// must match UI_PASS_* in UI.hlsl
		constexpr u32 UI_PASS_COLOR = 0u;
		constexpr u32 UI_PASS_COVERAGE = 1u;
		constexpr u32 UI_PASS_BLUR_X = 2u;
		constexpr u32 UI_PASS_BLUR_Y = 3u;
		constexpr u32 UI_PASS_PLAIN = 4u;

		u32 TextureFlagsFor(RHI::Format format) {
			return RHI::IsSRGB(format) ? UI_TEXTURE_DECODES : 0u;
		}

		RectI ToPixelRect(const Rect& rect) {
			i32 x = static_cast<i32>(std::floor(rect.x));
			i32 y = static_cast<i32>(std::floor(rect.y));
			i32 x1 = static_cast<i32>(std::ceil(rect.x + rect.w));
			i32 y1 = static_cast<i32>(std::ceil(rect.y + rect.h));
			return RectI{x, y, std::max(0, x1 - x), std::max(0, y1 - y)};
		}

	} // anonymous namespace

	RHIUIRenderer::RHIUIRenderer(RHI::Device* device)
		: _device(device) {
	}

	RHIUIRenderer::~RHIUIRenderer() {
		if (!_device) {
			return;
		}
		for (PipelineEntry& entry : _pipelines) {
			if (entry.pipeline.IsValid()) {
				_device->DestroyResource(entry.pipeline);
			}
		}
		for (size_t i = 0; i < static_cast<size_t>(SamplerKind::Count); ++i) {
			if (_samplers[i].IsValid()) {
				_device->DestroyResource(_samplers[i]);
			}
		}
		if (_whiteTexture.IsValid()) {
			_device->DestroyResource(_whiteTexture);
		}
		for (PooledTarget& target : _targetPool) {
			if (target.texture.IsValid()) {
				_device->DestroyResource(target.texture);
			}
		}
		for (RHI::TextureHandle atlas : _atlases) {
			if (atlas.IsValid()) {
				_device->DestroyResource(atlas);
			}
		}
		if (Asset* shader = _shader.Get()) {
			AssetDatabase::UnloadAsset(shader);
		}
	}

	// UNORM, the painter blends in encoded space
	RHI::TextureHandle RHIUIRenderer::CreateAtlas(Vec2I size, AtlasFormat format) {
		if (!_device) {
			return {};
		}
		RHI::TextureDesc desc;
		desc.size = size;
		desc.format = format == AtlasFormat::RGBA8 ? RHI::Format::RGBA8Unorm : RHI::Format::R8Unorm;
		desc.usage = RHI::TextureUsage::Sampled | RHI::TextureUsage::TransferDst;
		desc.debugName = format == AtlasFormat::RGBA8 ? "UIIconAtlas" : "UIGlyphAtlas";
		RHI::TextureHandle atlas = _device->CreateTextureResource(desc);
		if (atlas.IsValid()) {
			ClearAtlas(atlas);
			_atlases.push_back(atlas);
		}
		return atlas;
	}

	void RHIUIRenderer::ClearAtlas(RHI::TextureHandle atlas) {
		const Vec2I size = _device->GetTextureSize(atlas);
		Vector<u8> zero{GetMemoryResource(MemTag::UI)};
		zero.resize(static_cast<size_t>(RHI::FormatLevelBytes(_device->GetTextureFormat(atlas), size)), 0);
		_device->UploadTextureRegion(atlas, {zero.data(), zero.size()}, RectI{0, 0, size.x, size.y});
	}

	void RHIUIRenderer::FillWhiteTexture() {
		const u8 whitePixel[4] = {255, 255, 255, 255};
		_device->UploadTexture(_whiteTexture, whitePixel);
	}

	void RHIUIRenderer::RestoreDeviceContent() {
		if (!_device) {
			return;
		}
		for (PipelineEntry& entry : _pipelines) {
			if (entry.pipeline.IsValid()) {
				_device->DestroyResource(entry.pipeline);
			}
		}
		_pipelines.clear();
		if (_whiteTexture.IsValid()) {
			FillWhiteTexture();
		}
		for (RHI::TextureHandle atlas : _atlases) {
			ClearAtlas(atlas);
		}
	}

	void RHIUIRenderer::UpdateAtlas(RHI::TextureHandle atlas, RectI region, std::span<const u8> pixels) {
		if (_device && atlas.IsValid()) {
			_device->UploadTextureRegion(atlas, pixels, region);
		}
	}

	void RHIUIRenderer::DestroyAtlas(RHI::TextureHandle atlas) {
		if (_device && std::erase(_atlases, atlas) > 0) {
			_device->DestroyResource(atlas);
		}
	}

	RHI::PipelineHandle RHIUIRenderer::GetOrCreatePipeline(RHI::Format targetFormat) {
		if (!_shaderLoadAttempted) {
			_shaderLoadAttempted = true;
			Asset* asset = AssetDatabase::LoadAssetByGuid(EngineBuiltins::UIShader);
			if (asset && asset->GetAssetTypeId() == StringHash("ShaderAsset")) {
				_shader = Handle<ShaderAsset>(static_cast<ShaderAsset*>(asset));
				_shaderVersion = static_cast<ShaderAsset*>(asset)->version;
			} else {
				if (asset) {
					AssetDatabase::UnloadAsset(asset);
				}
				SLT_LOG_WARN("UI", "the UI shader is unavailable. UI rendering disabled");
			}
		}
		ShaderAsset* shader = _shader.Get();
		if (!shader) {
			return {};
		}

		if (shader->version != _shaderVersion) {
			for (PipelineEntry& entry : _pipelines) {
				if (entry.pipeline.IsValid()) {
					_device->DestroyResource(entry.pipeline);
				}
			}
			_pipelines.clear();
			_shaderVersion = shader->version;
		}

		for (const PipelineEntry& entry : _pipelines) {
			if (entry.format == targetFormat) {
				return entry.pipeline;
			}
		}

		const ShaderVariant* code = shader->GetVariant(SHADER_BASE_VARIANT);
		if (!code) {
			return {};
		}

		RHI::GraphicsPipelineDesc desc;
		desc.vertexCode = {code->vertexCode.data(), code->vertexCode.size()};
		desc.pixelCode = {code->pixelCode.data(), code->pixelCode.size()};
		desc.bindings = {shader->bindings.data(), shader->bindings.size()};
		desc.pushConstantSize = shader->pushConstantSize;
		desc.blend = shader->renderState.blend;
		desc.depth = shader->renderState.depth;
		desc.cull = shader->renderState.cull;
		desc.colorFormats[0] = targetFormat;
		desc.colorFormatCount = 1;
		desc.depthFormat = RHI::Format::Unknown;
		desc.debugName = "UIPipeline";
		RHI::PipelineHandle pipeline = _device->CreateGraphicsPipeline(desc);
		if (pipeline.IsValid()) {
			_pipelines.push_back({targetFormat, pipeline});
		}
		return pipeline;
	}

	RHI::TextureHandle RHIUIRenderer::AcquireTarget(Vec2I size, RHI::Format format, const char* debugName) {
		for (PooledTarget& target : _targetPool) {
			if (!target.usedThisSubmit && target.size == size && target.format == format) {
				target.usedThisSubmit = true;
				target.lastUsedSubmit = _submitIndex;
				return target.texture;
			}
		}
		RHI::TextureDesc desc;
		desc.size = size;
		desc.format = format;
		desc.usage = RHI::TextureUsage::RenderTarget | RHI::TextureUsage::Sampled;
		desc.debugName = debugName;
		RHI::TextureHandle texture = _device->CreateTextureResource(desc);
		if (texture.IsValid()) {
			_targetPool.push_back({texture, size, format, true, _submitIndex});
		}
		return texture;
	}

	void RHIUIRenderer::ReuseTarget(RHI::TextureHandle texture) {
		for (PooledTarget& target : _targetPool) {
			target.usedThisSubmit = target.usedThisSubmit && !(target.texture == texture);
		}
	}

	RHI::TextureHandle RHIUIRenderer::DrawShadowMasks(RHI::CommandList& cmd, const RenderList& list, u64 quadsAddress,
													  u64 blurQuadsAddress, u32 blurQuadCount) {
		RHI::Device& device = *_device;
		const Vec2I size = list.shadowAtlasSizePx;
		RHI::PipelineHandle pipeline = GetOrCreatePipeline(RHI::Format::R8Unorm);
		if (!pipeline.IsValid() || blurQuadCount == 0) {
			return {};
		}
		RHI::TextureHandle mask = AcquireTarget(size, RHI::Format::R8Unorm, "UIShadowMask");
		RHI::TextureHandle blurred = AcquireTarget(size, RHI::Format::R8Unorm, "UIShadowBlur");
		if (!mask.IsValid() || !blurred.IsValid()) {
			return {};
		}

		struct CoverageTarget {
			RHI::TextureHandle texture;
			Vec2I size{};
			RHI::PipelineHandle pipeline;
		};
		const CoverageTarget maskTarget{mask, size, pipeline};
		const CoverageTarget blurTarget{blurred, size, pipeline};

		RHI::TextureHandle boundTexture{0xFFFFFFFEu, 0};
		SamplerKind boundSampler = SamplerKind::Count;
		u32 boundFlags = 0;
		auto open = [&](const CoverageTarget& target, bool clear) {
			cmd.TransitionTexture(target.texture, RHI::ResourceState::RenderTarget);
			RHI::RenderPassDesc::Attachment attachment;
			attachment.texture = target.texture;
			attachment.load = clear ? RHI::LoadOp::Clear : RHI::LoadOp::Load;
			attachment.clearColor = Color::Clear();
			RHI::RenderPassDesc pass;
			pass.colorAttachments = {&attachment, 1};
			cmd.BeginRenderPass(pass);
			cmd.SetPipeline(target.pipeline);
			cmd.SetViewportScissor(RectI{0, 0, target.size.x, target.size.y});
			boundTexture = RHI::TextureHandle{0xFFFFFFFEu, 0};
			boundSampler = SamplerKind::Count;
		};
		auto bind = [&](const CoverageTarget& target, RHI::TextureHandle texture, SamplerKind sampler) {
			if (texture == boundTexture && sampler == boundSampler) {
				return;
			}
			RHI::TransientSet set = device.CreateTransientSet(target.pipeline, 1)
										.WriteTexture(1, texture)
										.WriteSampler(2, _samplers[static_cast<size_t>(sampler)])
										.Commit();
			cmd.BindTransientSet(1, set);
			boundTexture = texture;
			boundSampler = sampler;
			boundFlags = TextureFlagsFor(device.GetTextureFormat(texture));
		};
		auto draw = [&](const CoverageTarget& target, u64 address, Vec2 origin, u32 passMode, u32 quadCount) {
			UIPushConstants push;
			push.viewportSize[0] = static_cast<f32>(target.size.x);
			push.viewportSize[1] = static_cast<f32>(target.size.y);
			push.originPx[0] = origin.x;
			push.originPx[1] = origin.y;
			push.quadAddress = address;
			push.textureFlags = boundFlags;
			push.passMode = passMode;
			cmd.PushConstants({reinterpret_cast<const u8*>(&push), sizeof(push)});
			cmd.Draw(quadCount * 6);
			++_lastDrawCalls;
		};
		auto quadAddress = [&](u32 firstQuad) { return quadsAddress + static_cast<u64>(firstQuad) * sizeof(UIQuad); };

		const RHI::PipelineHandle layerPipeline = GetOrCreatePipeline(RHI::Format::RGBA16Float);
		std::function<void(size_t, size_t, const CoverageTarget&, const RectI&, Vec2)> cover;
		cover = [&](size_t begin, size_t end, const CoverageTarget& target, const RectI& scissor, Vec2 origin) {
			for (size_t j = begin; j < end; ++j) {
				const UICommand& command = list.commands[j];
				if (command.kind == UICommandKind::PushLayer) {
					size_t pop = j + 1;
					for (u32 depth = 1; pop < end; ++pop) {
						depth += list.commands[pop].kind == UICommandKind::PushLayer ? 1u : 0u;
						depth -= list.commands[pop].kind == UICommandKind::PopLayer ? 1u : 0u;
						if (depth == 0) {
							break;
						}
					}
					const size_t composite = pop + 1;
					const bool turned = composite < end && list.commands[composite].kind == UICommandKind::Quads &&
										list.commands[composite].texture == LayerCompositeTexture && list.commands[composite].quadCount > 0 &&
										(list.quads[list.commands[composite].firstQuad].flags & QUAD_FLAG_ROTATED) != 0;
					if (!turned) {
						continue;
					}
					const RectI bounds = ToPixelRect(command.layerBounds);
					const Vec2I layerSize{std::max(1, bounds.size.x), std::max(1, bounds.size.y)};
					const CoverageTarget scratch{AcquireTarget(layerSize, RHI::Format::RGBA16Float, "UIShadowLayer"), layerSize, layerPipeline};
					if (scratch.texture.IsValid() && scratch.pipeline.IsValid()) {
						cmd.EndRenderPass();
						open(scratch, true);
						cover(j + 1, pop, scratch, RectI{0, 0, layerSize.x, layerSize.y},
							  {static_cast<f32>(bounds.position.x), static_cast<f32>(bounds.position.y)});
						cmd.EndRenderPass();
						cmd.TransitionTexture(scratch.texture, RHI::ResourceState::ShaderResource);
						open(target, false);
						cmd.SetScissor(scissor);
						bind(target, scratch.texture, list.commands[composite].sampler);
						draw(target, quadAddress(list.commands[composite].firstQuad), origin, UI_PASS_COVERAGE, 1);
					}
					j = composite;
					continue;
				}
				if (command.kind != UICommandKind::Quads || command.quadCount == 0 ||
					command.texture == ShadowMaskTexture || command.texture == LayerCompositeTexture) {
					continue;
				}
				RHI::TextureHandle texture = command.texture;
				if (!texture.IsValid() || !device.IsAlive(texture)) {
					texture = _whiteTexture;
				}
				bind(target, texture, command.sampler);
				draw(target, quadAddress(command.firstQuad), origin, UI_PASS_COVERAGE, command.quadCount);
			}
		};

		open(maskTarget, true);
		for (size_t i = 0; i < list.commands.size(); ++i) {
			if (list.commands[i].kind != UICommandKind::PushShadow) {
				continue;
			}
			const UIShadowCaster& caster = list.shadowCasters[list.commands[i].shadowCaster];
			if (caster.slot.size.x <= 0 || caster.slot.size.y <= 0) {
				continue;
			}
			size_t scopeEnd = i + 1;
			for (u32 depth = 1; scopeEnd < list.commands.size(); ++scopeEnd) {
				depth += list.commands[scopeEnd].kind == UICommandKind::PushShadow ? 1u : 0u;
				depth -= list.commands[scopeEnd].kind == UICommandKind::PopShadow ? 1u : 0u;
				if (depth == 0) {
					break;
				}
			}
			cmd.SetScissor(caster.slot);
			const Vec2 origin{caster.source.x - static_cast<f32>(caster.slot.position.x + caster.marginPx),
							  caster.source.y - static_cast<f32>(caster.slot.position.y + caster.marginPx)};
			cover(i + 1, scopeEnd, maskTarget, caster.slot, origin);
		}
		cmd.EndRenderPass();

		cmd.TransitionTexture(mask, RHI::ResourceState::ShaderResource);
		open(blurTarget, true);
		bind(blurTarget, mask, SamplerKind::NearestClamp);
		draw(blurTarget, blurQuadsAddress, {0.0f, 0.0f}, UI_PASS_BLUR_X, blurQuadCount);
		cmd.EndRenderPass();
		cmd.TransitionTexture(blurred, RHI::ResourceState::ShaderResource);
		open(maskTarget, true);
		bind(maskTarget, blurred, SamplerKind::NearestClamp);
		draw(maskTarget, blurQuadsAddress, {0.0f, 0.0f}, UI_PASS_BLUR_Y, blurQuadCount);
		cmd.EndRenderPass();
		cmd.TransitionTexture(mask, RHI::ResourceState::ShaderResource);
		ReuseTarget(blurred);
		return mask;
	}

	void RHIUIRenderer::ExpireTargets() {
		++_submitIndex;
		for (size_t i = _targetPool.size(); i-- > 0;) {
			PooledTarget& target = _targetPool[i];
			target.usedThisSubmit = false;
			if (target.lastUsedSubmit + RETENTION_SUBMITS >= _submitIndex) {
				continue;
			}
			if (target.texture.IsValid()) {
				_device->DestroyResource(target.texture);
			}
			_targetPool.erase(_targetPool.begin() + static_cast<i64>(i));
		}
		while (_targetPool.size() > MAX_POOLED_TARGETS) {
			size_t oldest = 0;
			for (size_t i = 1; i < _targetPool.size(); ++i) {
				if (_targetPool[i].lastUsedSubmit < _targetPool[oldest].lastUsedSubmit) {
					oldest = i;
				}
			}
			if (_targetPool[oldest].texture.IsValid()) {
				_device->DestroyResource(_targetPool[oldest].texture);
			}
			_targetPool.erase(_targetPool.begin() + static_cast<i64>(oldest));
		}
	}

	bool RHIUIRenderer::AcquirePages(const SubmitInfo& info) {
		_planTargets.clear();
		_planTargets.push_back({info.target, 0});
		if (_plan.GetTargetCount() > 1 && !GetOrCreatePipeline(RHI::Format::RGBA16Float).IsValid()) {
			return false;
		}
		for (u32 page = 1; page < _plan.GetTargetCount(); ++page) {
			_planTargets.push_back({AcquireTarget(_plan.GetTarget(page).sizePx, RHI::Format::RGBA16Float, "UILayer"), 0});
			if (!_planTargets.back().texture.IsValid()) {
				return false;
			}
		}
		return true;
	}

	void RHIUIRenderer::DrawPlanTarget(RHI::CommandList& cmd, u32 index, RHI::LoadOp load) {
		RHI::Device& device = *_device;
		const DrawTarget& target = _plan.GetTarget(index);
		const PlanTarget& into = _planTargets[index];
		const RHI::PipelineHandle pipeline = GetOrCreatePipeline(device.GetTextureFormat(into.texture));

		RHI::RenderPassDesc::Attachment attachment;
		attachment.texture = into.texture;
		attachment.load = load;
		attachment.clearColor = Color::Clear();
		RHI::RenderPassDesc pass;
		pass.colorAttachments = {&attachment, 1};
		cmd.BeginRenderPass(pass);
		if (!target.batches.empty()) {
			cmd.SetPipeline(pipeline);
			cmd.SetViewportScissor(RectI{0, 0, target.sizePx.x, target.sizePx.y});
		}

		RHI::TextureHandle boundTexture{0xFFFFFFFEu, 0};
		SamplerKind boundSampler = SamplerKind::Count;
		u32 textureFlags = 0;
		for (const DrawBatch& batch : target.batches) {
			if (batch.quadCount == 0) {
				continue;
			}
			RHI::TextureHandle texture = batch.page != 0 ? _planTargets[batch.page].texture : batch.texture;
			if (texture == ShadowMaskTexture) {
				texture = _shadowMasks[batch.shadowList];
				if (!texture.IsValid()) {
					continue;
				}
			}
			if (!texture.IsValid() || !device.IsAlive(texture)) {
				texture = _whiteTexture;
			}
			if (!(texture == boundTexture) || batch.sampler != boundSampler) {
				SLT_PROFILE_ZONE("UI.Set");
				RHI::TransientSet set = device.CreateTransientSet(pipeline, 1)
											.WriteTexture(1, texture)
											.WriteSampler(2, _samplers[static_cast<size_t>(batch.sampler)])
											.Commit();
				cmd.BindTransientSet(1, set);
				boundTexture = texture;
				boundSampler = batch.sampler;
				textureFlags = TextureFlagsFor(device.GetTextureFormat(texture));
			}

			UIPushConstants push;
			push.viewportSize[0] = static_cast<f32>(target.sizePx.x);
			push.viewportSize[1] = static_cast<f32>(target.sizePx.y);
			push.originPx[0] = 0.0f;
			push.originPx[1] = 0.0f;
			push.quadAddress = into.quadAddress + static_cast<u64>(batch.firstQuad) * sizeof(UIQuad);
			push.textureFlags = textureFlags;
			push.passMode = batch.plain ? UI_PASS_PLAIN : UI_PASS_COLOR;
			cmd.PushConstants({reinterpret_cast<const u8*>(&push), sizeof(push)});
			cmd.Draw(batch.quadCount * 6);
			++_lastDrawCalls;
			_lastQuads += batch.quadCount;
		}
		cmd.EndRenderPass();
	}

	RHI::TextureHandle RHIUIRenderer::DrawShadows(RHI::CommandList& cmd, const RenderList& list) {
		u32 blurQuadCount = 0;
		if (list.shadowAtlasSizePx.x > 0 && list.shadowAtlasSizePx.y > 0) {
			for (const UIShadowCaster& caster : list.shadowCasters) {
				blurQuadCount += caster.slot.size.x > 0 && caster.slot.size.y > 0 ? 1u : 0u;
			}
		}
		if (blurQuadCount == 0) {
			return {};
		}
		SLT_PROFILE_ZONE("UI.ShadowMasks");
		// uncut quads for masks
		const u64 quadBytes = list.quads.size() * sizeof(UIQuad);
		const RHI::TransientAllocation allocation = _device->AllocateTransient(quadBytes + blurQuadCount * sizeof(UIQuad), 16);
		if (!allocation.IsValid()) {
			return {};
		}
		std::memcpy(allocation.cpu, list.quads.data(), quadBytes);
		UIQuad* blurQuads = reinterpret_cast<UIQuad*>(static_cast<u8*>(allocation.cpu) + quadBytes);
		for (const UIShadowCaster& caster : list.shadowCasters) {
			if (caster.slot.size.x <= 0 || caster.slot.size.y <= 0) {
				continue;
			}
			UIQuad quad;
			quad.rect = {static_cast<f32>(caster.slot.position.x), static_cast<f32>(caster.slot.position.y),
						 static_cast<f32>(caster.slot.size.x), static_cast<f32>(caster.slot.size.y)};
			quad.color0 = Color::White();
			quad.color1 = Color::White();
			quad.clipRect = InfiniteClip;
			quad.softness = caster.blurPx;
			*blurQuads++ = quad;
		}
		const u64 address = _device->GetBufferDeviceAddress(allocation.buffer) + allocation.offset;
		if (address == allocation.offset) {
			return {};
		}
		return DrawShadowMasks(cmd, list, address, address + quadBytes, blurQuadCount);
	}

	void RHIUIRenderer::Submit(const RenderList& list, const SubmitInfo& info) {
		const RenderList* only = &list;
		SubmitLists({&only, 1}, info, RHI::LoadOp::Load);
	}

	void RHIUIRenderer::SubmitLists(std::span<const RenderList* const> lists, const SubmitInfo& info, RHI::LoadOp load) {
		_lastDrawCalls = 0;
		_lastQuads = 0;
		if (!_device || !info.commandList || !info.target.IsValid()) {
			return;
		}
		RHI::Device& device = *_device;
		RHI::CommandList& cmd = *info.commandList;
		if (!GetOrCreatePipeline(device.GetTextureFormat(info.target)).IsValid()) {
			lists = {};
		}

		if (!_samplersCreated) {
			RHI::SamplerDesc samplerDesc;
			samplerDesc.filter = RHI::FilterMode::Linear;
			samplerDesc.addressMode = RHI::AddressMode::ClampToEdge;
			samplerDesc.debugName = "UILinearClamp";
			_samplers[static_cast<size_t>(SamplerKind::LinearClamp)] = device.CreateSamplerResource(samplerDesc);
			samplerDesc.addressMode = RHI::AddressMode::Repeat;
			samplerDesc.debugName = "UILinearWrap";
			_samplers[static_cast<size_t>(SamplerKind::LinearWrap)] = device.CreateSamplerResource(samplerDesc);
			samplerDesc.mipFilter = RHI::FilterMode::Nearest;
			samplerDesc.addressMode = RHI::AddressMode::ClampToEdge;
			samplerDesc.debugName = "UIBilinearClamp";
			_samplers[static_cast<size_t>(SamplerKind::BilinearClamp)] = device.CreateSamplerResource(samplerDesc);
			samplerDesc.filter = RHI::FilterMode::Nearest;
			samplerDesc.debugName = "UINearestClamp";
			_samplers[static_cast<size_t>(SamplerKind::NearestClamp)] = device.CreateSamplerResource(samplerDesc);
			samplerDesc.addressMode = RHI::AddressMode::Repeat;
			samplerDesc.debugName = "UINearestWrap";
			_samplers[static_cast<size_t>(SamplerKind::NearestWrap)] = device.CreateSamplerResource(samplerDesc);
			_samplersCreated = true;
		}
		if (!_whiteTexture.IsValid()) {
			RHI::TextureDesc whiteDesc;
			whiteDesc.size = {1, 1};
			whiteDesc.format = RHI::Format::RGBA8Unorm;
			whiteDesc.usage = RHI::TextureUsage::Sampled | RHI::TextureUsage::TransferDst;
			whiteDesc.debugName = "UIWhite";
			_whiteTexture = device.CreateTextureResource(whiteDesc);
			FillWhiteTexture();
		}

		ExpireTargets();
		_plan.Build(lists, info.targetSizePx);
		if (!AcquirePages(info)) {
			_plan.Build(lists, info.targetSizePx, false);
			_planTargets.resize(1);
		}

		u64 bytes = 0;
		for (u32 index = 0; index < _plan.GetTargetCount(); ++index) {
			bytes += _plan.GetTarget(index).quads.size() * sizeof(UIQuad);
		}
		if (bytes > 0) {
			const RHI::TransientAllocation allocation = device.AllocateTransient(bytes, 16);
			const u64 base = allocation.IsValid() ? device.GetBufferDeviceAddress(allocation.buffer) : 0;
			if (base == 0) {
				lists = {};
				_plan.Build(lists, info.targetSizePx);
			}
			u64 offset = 0;
			for (u32 index = 0; index < _plan.GetTargetCount(); ++index) {
				const Vector<UIQuad>& quads = _plan.GetTarget(index).quads;
				if (!quads.empty()) {
					std::memcpy(static_cast<u8*>(allocation.cpu) + offset, quads.data(), quads.size() * sizeof(UIQuad));
				}
				_planTargets[index].quadAddress = base + allocation.offset + offset;
				offset += quads.size() * sizeof(UIQuad);
			}
		}

		_shadowMasks.clear();
		for (const RenderList* list : lists) {
			_shadowMasks.push_back(DrawShadows(cmd, *list));
		}
		for (u32 depth = _plan.GetDepth(); depth > 0; --depth) {
			for (u32 index = 1; index < _plan.GetTargetCount(); ++index) {
				if (_plan.GetTarget(index).depth == depth) {
					cmd.TransitionTexture(_planTargets[index].texture, RHI::ResourceState::RenderTarget);
					DrawPlanTarget(cmd, index, RHI::LoadOp::Clear);
					cmd.TransitionTexture(_planTargets[index].texture, RHI::ResourceState::ShaderResource);
				}
			}
		}
		if (!_plan.GetTarget(0).batches.empty() || load != RHI::LoadOp::Load) {
			DrawPlanTarget(cmd, 0, load);
		}
	}

} // namespace Shalltear::UI

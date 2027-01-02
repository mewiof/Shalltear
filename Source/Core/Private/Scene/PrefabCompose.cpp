#include "FragmentBuilder.h"
#include "SceneDocument.h"
#include "SceneInternal.h"
#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/BuildInfo.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Reflection/Walk.h"
#include "Shalltear/Core/Scene/Behavior.h"
#include "Shalltear/Core/Scene/Prefab.h"
#include "Shalltear/Core/Scene/Scene.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Serialization/HandleResolver.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace Shalltear {

	using namespace SceneInternal;
	namespace SI = SerializerInternal;

	namespace {

		u64 FoldPath(u64 seed, const PrefabTargetPath& path) {
			u64 key = seed;
			for (const PrefabFileRef& hop : path.hops) {
				key = FoldRef(key, hop.file, hop.localId);
			}
			return FoldRef(key, path.leaf.file, path.leaf.localId);
		}

		bool SamePath(const PrefabTargetPath& a, const PrefabTargetPath& b) {
			if (!(a.leaf == b.leaf) || a.hops.size() != b.hops.size()) {
				return false;
			}
			for (size_t i = 0; i < a.hops.size(); ++i) {
				if (!(a.hops[i] == b.hops[i])) {
					return false;
				}
			}
			return true;
		}

		struct ComposeContext {
			Scene* scene = nullptr;
			bool detached = false;

			SceneInternal::SceneAssetBinder assets;

			std::unordered_map<u64, Object*> correspondence;
			std::unordered_map<u64, PrefabTargetPath> keyPaths;
			std::unordered_map<u64, u64> keyTypes;
			std::unordered_map<u64, u64> idToKey;
			std::unordered_map<u64, const TypeInfo*> keyTypeInfos;

			std::unordered_map<u64, Object*> reusePool;
			const HashMap<u64, u64>* reuseTypes = nullptr;

			std::unordered_set<u64> newObjectIds;
			std::vector<std::pair<Component*, const TypeInfo*>> newComponents;

			std::vector<Guid> activeStack;

			std::vector<Guid> prefabs;
			std::vector<Guid> models;
			std::vector<SI::HandleFixupJob>* fixups = nullptr;

			bool failed = false;
		};

		struct ChainDomain {
			std::unordered_map<u64, u64> relToAbs;
			u64 absSeed = 0;
		};

		struct DomainStackEntry {
			ChainDomain* domain;
			u64 relSeed;
		};

		void RegisterKeyInDomains(std::vector<DomainStackEntry>& domains, const Guid& file, u64 rowId, u64 absKey) {
			for (DomainStackEntry& entry : domains) {
				entry.domain->relToAbs[FoldRef(entry.relSeed, file, rowId)] = absKey;
			}
		}

		template <typename List>
		void AddUnique(List& list, const Guid& guid) {
			if (std::find(list.begin(), list.end(), guid) == list.end()) {
				list.push_back(guid);
			}
		}

		constexpr u32 MAX_CHAIN_DEPTH = 32;

		// caller must release 1 reference per element
		bool WalkChain(const Guid& leafGuid, std::vector<PrefabAsset*>& outChainRootFirst) {
			std::unordered_set<Guid> seen;
			std::vector<PrefabAsset*> leafFirst;
			Guid cursor = leafGuid;
			while (cursor.IsValid()) {
				if (leafFirst.size() >= MAX_CHAIN_DEPTH) {
					SLT_LOG_ERROR("Scene", "prefab chain exceeds depth {}", MAX_CHAIN_DEPTH);
					break;
				}
				if (!seen.insert(cursor).second) {
					SLT_LOG_ERROR("Scene", "prefab chain cycle at {}", cursor);
					break;
				}
				Asset* asset = AssetDatabase::LoadAssetByGuid(cursor);
				if (!asset || asset->GetAssetTypeId() != PrefabAsset::GetReflectType()->name) {
					SLT_LOG_ERROR("Scene", "prefab {} not loadable", cursor);
					if (asset) {
						AssetDatabase::UnloadAsset(asset);
					}
					break;
				}
				PrefabAsset* prefab = static_cast<PrefabAsset*>(asset);
				leafFirst.push_back(prefab);
				if (!prefab->GetFragment()) {
					SLT_LOG_ERROR("Scene", "prefab {} has no parsed fragment", cursor);
					break;
				}
				cursor = prefab->GetBasePrefab();
				if (!cursor.IsValid()) {
					outChainRootFirst.assign(leafFirst.rbegin(), leafFirst.rend());
					return true;
				}
			}
			for (PrefabAsset* prefab : leafFirst) {
				AssetDatabase::UnloadAsset(prefab);
			}
			return false;
		}

		struct FragmentBuildResult {
			SceneObject* root = nullptr;
			std::unordered_map<u64, u64> localIds;
			struct BuiltRow {
				const SceneDocumentRow* row;
				SceneObject* object;
				bool reused;
				std::vector<std::pair<u64, Component*>> components;
			};
			std::vector<BuiltRow> built;
		};

		struct LoadScopeCtx {
			std::unordered_map<u64, u64>* map;
			Scene* scene;
			SceneInternal::SceneAssetBinder* assets;
		};

		bool ComposeLoadScopeToHandle(void* user, const Guid& guid, StringHash, u64* outId) {
			LoadScopeCtx* ctx = static_cast<LoadScopeCtx*>(user);
			if (guid.high != SLT_LOCAL_SENTINEL) {
				return ctx->assets->Resolve(ctx->scene, guid, outId);
			}
			auto it = ctx->map->find(guid.low);
			*outId = it != ctx->map->end() ? it->second : 0;
			return true;
		}

		// caller adds the layer's objects if instanceLayerDoc is null
		SceneObject* ComposeChain(ComposeContext& ctx, const Guid& prefabGuid,
								  const OverrideLayer* instanceLayer, const SceneDocument* instanceLayerDoc,
								  const Guid& instanceLayerFile,
								  SceneObject* parent, i32 insertIndex,
								  u64 absSeed, std::vector<DomainStackEntry> parentDomains,
								  const std::vector<PrefabFileRef>& hops, PrefabAsset** outLeafAsset);

		SceneObject* BuildFragmentRows(ComposeContext& ctx, const SceneDocument& document,
									   const std::vector<const SceneDocumentRow*>& rows,
									   const Guid& declaringFile, u64 absSeed,
									   std::vector<DomainStackEntry>& domains,
									   const std::vector<PrefabFileRef>& hops,
									   SceneObject* rootParent, i32 rootInsertIndex) {
			FragmentBuildResult result;
			std::unordered_map<u64, SceneObject*> objectByRowId;
			struct DeferredInstance {
				const SceneDocumentRow* row;
			};

			for (const SceneDocumentRow* row : rows) {
				if (row->kind == SceneDocumentRow::Kind::Instance) {
					continue;
				}
				std::vector<std::pair<u64, Component*>> builtComponents;
				const TypeInfo* type = TypeRegistry::FindType(row->type);
				if (!type || !type->createFn || !TypeRegistry::IsDerivedFrom(type, SceneObject::GetReflectType())) {
					SLT_LOG_WARN("Scene", "prefab row {}: unknown entity type. Subtree skipped", row->id);
					continue;
				}

				const u64 key = FoldRef(absSeed, declaringFile, row->id);
				SceneObject* object = nullptr;
				bool reused = false;
				auto poolIt = ctx.reusePool.find(key);
				if (poolIt != ctx.reusePool.end()) {
					auto typeIt = ctx.reuseTypes ? ctx.reuseTypes->find(key) : HashMap<u64, u64>::const_iterator{};
					bool typeMatches = ctx.reuseTypes && typeIt != ctx.reuseTypes->end() && typeIt->second == row->type.GetValue();
					if (typeMatches) {
						object = static_cast<SceneObject*>(poolIt->second);
						reused = true;
					}
					ctx.reusePool.erase(poolIt);
				}
				if (!object) {
					object = static_cast<SceneObject*>(TypeRegistry::CreateObjectInstance(type, MemTag::Scene));
					ctx.newObjectIds.insert(object->GetInstanceId());
				}

				SceneInternalAccess::LocalIdOf(*object) = row->id;
				SceneInternalAccess::PrefabKeyOf(*object) = key;
				objectByRowId[row->id] = object;
				result.localIds[row->id] = object->GetInstanceId();
				ctx.correspondence[key] = object;
				ctx.keyTypes[key] = row->type.GetValue();
				ctx.keyTypeInfos[key] = type;
				ctx.idToKey[object->GetInstanceId()] = key;
				PrefabTargetPath path;
				for (const PrefabFileRef& hop : hops) {
					path.hops.push_back(hop);
				}
				path.leaf = PrefabFileRef{declaringFile, row->id};
				ctx.keyPaths[key] = std::move(path);
				RegisterKeyInDomains(domains, declaringFile, row->id, key);

				for (const SceneDocumentComponentRow& componentRow : row->components) {
					const TypeInfo* componentType = TypeRegistry::FindType(componentRow.type);
					const u64 componentKey = FoldRef(absSeed, declaringFile, componentRow.id);
					Component* component = nullptr;
					auto componentPoolIt = ctx.reusePool.find(componentKey);
					if (componentPoolIt != ctx.reusePool.end()) {
						auto typeIt = ctx.reuseTypes ? ctx.reuseTypes->find(componentKey) : HashMap<u64, u64>::const_iterator{};
						bool typeMatches = ctx.reuseTypes && typeIt != ctx.reuseTypes->end() && typeIt->second == componentRow.type.GetValue();
						if (typeMatches) {
							bool pooledIsPreserved = IsPreservedComponentType(componentPoolIt->second->GetType());
							if (pooledIsPreserved != (componentType == nullptr)) {
								typeMatches = false;
							}
						}
						if (typeMatches) {
							component = static_cast<Component*>(componentPoolIt->second);
						}
						ctx.reusePool.erase(componentPoolIt);
					}
					if (!component) {
						component = componentType ? CreateComponentInstance(componentType) : nullptr;
						if (!component) {
							component = MakePreservedComponent(document, componentRow);
							componentType = UnresolvedComponent::GetReflectType();
						}
						AttachComponentRaw(*object, componentType, *component);
						ctx.newComponents.push_back({component, componentType});
					}
					SceneInternalAccess::LocalIdOf(*component) = componentRow.id;
					SceneInternalAccess::PrefabKeyOf(*component) = componentKey;
					result.localIds[componentRow.id] = component->GetInstanceId();
					builtComponents.push_back({componentRow.id, component});
					ctx.correspondence[componentKey] = component;
					ctx.keyTypes[componentKey] = componentRow.type.GetValue();
					ctx.keyTypeInfos[componentKey] = componentType;
					ctx.idToKey[component->GetInstanceId()] = componentKey;
					PrefabTargetPath componentPath;
					for (const PrefabFileRef& hop : hops) {
						componentPath.hops.push_back(hop);
					}
					componentPath.leaf = PrefabFileRef{declaringFile, componentRow.id};
					ctx.keyPaths[componentKey] = std::move(componentPath);
					RegisterKeyInDomains(domains, declaringFile, componentRow.id, componentKey);
				}
				result.built.push_back({row, object, reused, std::move(builtComponents)});
			}

			SceneObject* builtRoot = nullptr;
			for (const SceneDocumentRow* row : rows) {
				SceneObject* parent = nullptr;
				bool isSubsetRoot = false;
				if (row->parent != 0) {
					auto it = objectByRowId.find(row->parent);
					parent = it != objectByRowId.end() ? it->second : nullptr;
					if (!parent) {
						isSubsetRoot = true;
						parent = rootParent;
					}
				} else {
					isSubsetRoot = true;
					parent = rootParent;
				}

				if (row->kind == SceneDocumentRow::Kind::Instance) {
					u64 nestedSeed = FoldRef(absSeed, declaringFile, row->id);
					std::vector<PrefabFileRef> nestedHops = hops;
					nestedHops.push_back(PrefabFileRef{declaringFile, row->id});
					std::vector<DomainStackEntry> nestedDomains = domains;
					for (DomainStackEntry& entry : nestedDomains) {
						entry.relSeed = FoldRef(entry.relSeed, declaringFile, row->id);
					}
					SceneObject* nestedRoot = ComposeChain(ctx, row->prefab, &row->overrides, &document, declaringFile,
														   parent, isSubsetRoot ? rootInsertIndex : -1,
														   nestedSeed, nestedDomains, nestedHops, nullptr);
					if (isSubsetRoot && !builtRoot) {
						builtRoot = nestedRoot;
					}
					continue;
				}

				auto builtIt = std::find_if(result.built.begin(), result.built.end(),
											[&](const FragmentBuildResult::BuiltRow& b) { return b.row == row; });
				if (builtIt == result.built.end()) {
					continue;
				}
				SceneObject& object = *builtIt->object;
				i32 index = isSubsetRoot ? rootInsertIndex : -1;

				if (builtIt->reused) {
					if (SceneInternalAccess::ParentOf(object) != parent) {
						SceneObject* oldParent = SceneInternalAccess::ParentOf(object);
						Vector<SceneObject*>& oldSiblings = oldParent ? SceneInternalAccess::ChildrenOf(*oldParent)
																	  : SceneInternalAccess::RootsOf(*SceneInternalAccess::SceneOf(object));
						oldSiblings.erase(std::find(oldSiblings.begin(), oldSiblings.end(), &object));
						SceneInternalAccess::ParentOf(object) = parent;
						Vector<SceneObject*>& siblings = parent ? SceneInternalAccess::ChildrenOf(*parent)
																: SceneInternalAccess::RootsOf(*SceneInternalAccess::SceneOf(object));
						siblings.push_back(&object);
						MarkStructureChanged(SceneInternalAccess::SceneOf(object));
					}
				} else if (ctx.scene && !ctx.detached) {
					SceneInternalAccess::ParentOf(object) = parent;
					Vector<SceneObject*>& siblings = parent ? SceneInternalAccess::ChildrenOf(*parent)
															: SceneInternalAccess::RootsOf(*ctx.scene);
					if (index < 0 || static_cast<size_t>(index) >= siblings.size()) {
						siblings.push_back(&object);
					} else {
						siblings.insert(siblings.begin() + index, &object);
					}
					SceneInternalAccess::SceneOf(object) = ctx.scene;
					ListSceneObject(*ctx.scene, object);
					GetState().ownerById[object.GetInstanceId()] = ctx.scene;
					for (const auto& slot : SceneInternalAccess::ComponentsOf(object)) {
						GetState().ownerById[slot.ptr->GetInstanceId()] = ctx.scene;
					}
				} else {
					SceneInternalAccess::ParentOf(object) = parent;
					if (parent) {
						SceneInternalAccess::ChildrenOf(*parent).push_back(&object);
					}
				}
				if (isSubsetRoot && !builtRoot) {
					builtRoot = &object;
				}
			}

			{
				LoadScopeCtx scopeCtx{&result.localIds, ctx.scene, &ctx.assets};
				ScopedHandleResolver scope({nullptr, &ComposeLoadScopeToHandle, &scopeCtx});
				std::vector<SI::HandleFixupJob> fixups;
				for (const FragmentBuildResult::BuiltRow& built : result.built) {
					ReadBlob(document, built.row->fields, built.object, SceneObject::GetReflectType(), fixups);
					for (const SceneDocumentComponentRow& componentRow : built.row->components) {
						for (const auto& [rowId, component] : built.components) {
							if (rowId != componentRow.id) {
								continue;
							}
							for (const auto& slot : SceneInternalAccess::ComponentsOf(*built.object)) {
								if (slot.ptr == component) {
									if (!IsPreservedComponentType(slot.type)) {
										ReadBlob(document, componentRow.fields, component, slot.type, fixups);
									}
									break;
								}
							}
							break;
						}
					}
				}
				SI::RunHandleFixups(fixups);
			}
			return builtRoot;
		}

		std::vector<const SceneDocumentRow*> CollectSubtreeRows(const SceneDocument& document, u64 rootRowId) {
			std::unordered_set<u64> wanted{rootRowId};
			bool grew = true;
			while (grew) {
				grew = false;
				for (const SceneDocumentRow& row : document.rows) {
					if (row.parent != 0 && wanted.count(row.parent) && !wanted.count(row.id)) {
						wanted.insert(row.id);
						grew = true;
					}
				}
			}
			std::vector<const SceneDocumentRow*> rows;
			for (const SceneDocumentRow& row : document.rows) {
				if (wanted.count(row.id)) {
					rows.push_back(&row);
				}
			}
			return rows;
		}

		void RemoveKeyedEntry(ComposeContext& ctx, u64 key) {
			auto it = ctx.correspondence.find(key);
			if (it != ctx.correspondence.end()) {
				ctx.idToKey.erase(it->second->GetInstanceId());
				ctx.correspondence.erase(it);
			}
			ctx.keyPaths.erase(key);
			ctx.keyTypes.erase(key);
			ctx.keyTypeInfos.erase(key);
		}

		const ContainerInfo* ListOf(const FieldInfo& field) {
			const ContainerInfo* list = (field.flags & FieldFlagContainer) != 0 ? field.container : nullptr;
			return list && list->sizeFn && list->resizeFn && list->atFn ? list : nullptr;
		}

		// instance = element's address
		FieldInfo ElementField(const ContainerInfo& list, size_t index) {
			FieldInfo field{};
			field.name = StringHash(static_cast<u64>(index));
			field.fieldType = list.elementType;
			field.size = list.elementSize;
			field.flags = list.elementFlags;
			field.addrFn = +[](void* element) { return element; };
			return field;
		}

		struct FieldPlace {
			void* instance = nullptr;
			const FieldInfo* field = nullptr;
			FieldInfo element{};
		};

		enum class PathWalk : u8 {
			Found,
			PastEnd,
			Unresolved,
		};

		PathWalk WalkFieldPath(void* instance, const TypeInfo* type, std::span<const StringHash> path, FieldPlace& out) {
			out.instance = instance;
			for (size_t segment = 0; segment < path.size(); ++segment) {
				if (out.field) {
					void* value = out.field->addrFn(out.instance);
					if (const ContainerInfo* list = ListOf(*out.field)) {
						const u64 index = path[segment].GetValue();
						if (index >= list->sizeFn(value)) {
							return PathWalk::PastEnd;
						}
						out.instance = list->atFn(value, static_cast<size_t>(index));
						out.element = ElementField(*list, static_cast<size_t>(index));
						out.field = &out.element;
						continue;
					}
					if (!(out.field->flags & FieldFlagSubobject)) {
						return PathWalk::Unresolved;
					}
					out.instance = value;
					type = out.field->fieldType;
				}
				out.field = FindField(type, path[segment]);
				if (!out.field || !out.field->addrFn) {
					return PathWalk::Unresolved;
				}
			}
			return out.field ? PathWalk::Found : PathWalk::Unresolved;
		}

		constexpr size_t MAX_UNBACKED_ELEMENTS = 1u << 16;

		// a corrupt length should not eat all the damn memory
		bool SetListLength(const ContainerInfo& list, void* value, const Variant& length, size_t opCount) {
			if (!length.Is<u32>() || length.As<u32>() > std::max(MAX_UNBACKED_ELEMENTS, list.sizeFn(value) + opCount)) {
				return false;
			}
			list.resizeFn(value, length.As<u32>());
			return true;
		}

		void ApplyLayer(ComposeContext& ctx, ChainDomain& domain, const OverrideLayer& layer,
						const SceneDocument* declaringDoc, const Guid& declaringFile, const SceneObject* root,
						std::vector<DomainStackEntry>& domains, const std::vector<PrefabFileRef>& hops) {
			auto resolveTarget = [&](const PrefabTargetPath& path) -> std::pair<u64, Object*> {
				u64 relKey = FoldPath(0, path);
				auto absIt = domain.relToAbs.find(relKey);
				if (absIt == domain.relToAbs.end()) {
					return {0, nullptr};
				}
				auto it = ctx.correspondence.find(absIt->second);
				return {absIt->second, it != ctx.correspondence.end() ? it->second : nullptr};
			};

			for (const RemovedObjectOp& op : layer.removedObjects) {
				auto [key, target] = resolveTarget(op.target);
				if (!target) {
					continue;
				}
				SceneObject* object = static_cast<SceneObject*>(target);
				if (object == root) {
					continue;
				}
				bool isNewObject = ctx.newObjectIds.count(object->GetInstanceId()) != 0;
				struct KeyReaper {
					ComposeContext* ctx;
					void Visit(SceneObject& node) {
						auto idIt = ctx->idToKey.find(node.GetInstanceId());
						if (idIt != ctx->idToKey.end()) {
							RemoveKeyedEntry(*ctx, idIt->second);
						}
						ctx->newObjectIds.erase(node.GetInstanceId());
						for (const auto& slot : SceneInternalAccess::ComponentsOf(node)) {
							auto slotIt = ctx->idToKey.find(slot.ptr->GetInstanceId());
							if (slotIt != ctx->idToKey.end()) {
								RemoveKeyedEntry(*ctx, slotIt->second);
							}
							Component* component = slot.ptr;
							ctx->newComponents.erase(std::remove_if(ctx->newComponents.begin(), ctx->newComponents.end(),
																	[&](const auto& pair) { return pair.first == component; }),
													 ctx->newComponents.end());
						}
						for (SceneObject* child : SceneInternalAccess::ChildrenOf(node)) {
							Visit(*child);
						}
					}
				};
				KeyReaper reaper{&ctx};
				reaper.Visit(*object);

				if (isNewObject) {
					FinalizeSubtree(*object, false);
				} else {
					DoomSubtree(*object);
				}
			}
			for (const RemovedComponentOp& op : layer.removedComponents) {
				auto [key, target] = resolveTarget(op.target);
				if (!target) {
					continue;
				}
				Component* component = static_cast<Component*>(target);
				RemoveKeyedEntry(ctx, key);
				bool isNew = std::find_if(ctx.newComponents.begin(), ctx.newComponents.end(),
										  [&](const auto& pair) { return pair.first == component; }) != ctx.newComponents.end();
				if (isNew || ctx.newObjectIds.count(SceneInternalAccess::OwnerOf(*component)->GetInstanceId())) {
					SceneObject* owner = SceneInternalAccess::OwnerOf(*component);
					auto& slots = SceneInternalAccess::ComponentsOf(*owner);
					slots.erase(std::find_if(slots.begin(), slots.end(),
											 [&](const auto& slot) { return slot.ptr == component; }));
					MarkStructureChanged(SceneInternalAccess::SceneOf(*owner));
					ctx.newComponents.erase(std::remove_if(ctx.newComponents.begin(), ctx.newComponents.end(),
														   [&](const auto& pair) { return pair.first == component; }),
											ctx.newComponents.end());
					GetState().ownerById.erase(component->GetInstanceId());
					TypeRegistry::DestroyObjectInstance(component);
				} else {
					DoomComponentOnly(*component);
				}
			}

			for (const AddedObjectOp& op : layer.addedObjects) {
				if (!declaringDoc || op.rootRowId == 0) {
					continue;
				}
				auto [parentKey, parentTarget] = resolveTarget(op.parent);
				if (!parentTarget) {
					SLT_LOG_WARN("Scene", "added-object op: parent path unresolved. Skipped");
					continue;
				}
				std::vector<const SceneDocumentRow*> rows = CollectSubtreeRows(*declaringDoc, op.rootRowId);
				if (rows.empty()) {
					continue;
				}
				BuildFragmentRows(ctx, *declaringDoc, rows, declaringFile, domain.absSeed, domains, hops,
								  static_cast<SceneObject*>(parentTarget), static_cast<i32>(op.insertIndex));
			}
			for (const AddedComponentOp& op : layer.addedComponents) {
				if (!declaringDoc || op.componentRowId == 0) {
					continue;
				}
				auto [ownerKey, ownerTarget] = resolveTarget(op.owner);
				if (!ownerTarget) {
					SLT_LOG_WARN("Scene", "added-component op: owner path unresolved. Skipped");
					continue;
				}
				const SceneDocumentComponentRow* componentRow = nullptr;
				for (const SceneDocumentComponentRow& loose : declaringDoc->looseComponents) {
					if (loose.id == op.componentRowId) {
						componentRow = &loose;
						break;
					}
				}
				if (!componentRow) {
					continue;
				}
				SceneObject* owner = static_cast<SceneObject*>(ownerTarget);
				const u64 key = FoldRef(domain.absSeed, declaringFile, componentRow->id);

				Component* component = nullptr;
				auto poolIt = ctx.reusePool.find(key);
				if (poolIt != ctx.reusePool.end()) {
					auto typeIt = ctx.reuseTypes ? ctx.reuseTypes->find(key) : HashMap<u64, u64>::const_iterator{};
					bool typeMatches = ctx.reuseTypes && typeIt != ctx.reuseTypes->end() &&
									   typeIt->second == componentRow->type.GetValue();
					if (typeMatches && IsPreservedComponentType(poolIt->second->GetType()) !=
										   (TypeRegistry::FindType(componentRow->type) == nullptr)) {
						typeMatches = false;
					}
					if (typeMatches) {
						component = static_cast<Component*>(poolIt->second);
					}
					ctx.reusePool.erase(poolIt);
				}
				const TypeInfo* componentType = TypeRegistry::FindType(componentRow->type);
				bool preserved = false;
				if (!component) {
					component = componentType ? CreateComponentInstance(componentType) : nullptr;
					if (!component) {
						component = MakePreservedComponent(*declaringDoc, *componentRow);
						componentType = UnresolvedComponent::GetReflectType();
						preserved = true;
					}
					AttachComponentRaw(*owner, componentType, *component);
					ctx.newComponents.push_back({component, componentType});
				}
				SceneInternalAccess::LocalIdOf(*component) = componentRow->id;
				SceneInternalAccess::PrefabKeyOf(*component) = key;
				ctx.correspondence[key] = component;
				ctx.keyTypes[key] = componentRow->type.GetValue();
				ctx.keyTypeInfos[key] = componentType;
				ctx.idToKey[component->GetInstanceId()] = key;
				PrefabTargetPath path;
				for (const PrefabFileRef& hop : hops) {
					path.hops.push_back(hop);
				}
				path.leaf = PrefabFileRef{declaringFile, componentRow->id};
				ctx.keyPaths[key] = std::move(path);
				RegisterKeyInDomains(domains, declaringFile, componentRow->id, key);
				if (!preserved && !IsPreservedComponentType(componentType)) {
					std::vector<SI::HandleFixupJob> fixups;
					ReadBlob(*declaringDoc, componentRow->fields, component, componentType, fixups);
					SI::RunHandleFixups(fixups);
				}
			}

			// list lengths before elements
			std::vector<u64> order(layer.properties.size());
			for (size_t i = 0; i < order.size(); ++i) {
				order[i] = (static_cast<u64>(layer.properties[i].fieldPath.size()) << 32) | i;
			}
			std::sort(order.begin(), order.end());

			Object* synced = nullptr;
			const TypeInfo* syncedType = nullptr;
			bool wrote = false;
			bool deferred = false;
			auto finishSynced = [&]() {
				if (wrote) {
					SyncFieldsAfterWrite(synced, syncedType);
				}
				if (deferred) {
					ctx.fixups->push_back({synced, StringHash(), Guid{}, syncedType});
				}
				wrote = deferred = false;
			};
			for (u64 slot : order) {
				const PropertyOverrideOp& op = layer.properties[static_cast<u32>(slot)];
				auto [key, target] = resolveTarget(op.target);
				if (!target || op.fieldPath.empty()) {
					continue;
				}
				auto typeIt = ctx.keyTypeInfos.find(key);
				if (typeIt == ctx.keyTypeInfos.end() || !typeIt->second || IsPreservedComponentType(typeIt->second)) {
					continue;
				}
				if (target != synced) {
					finishSynced();
					synced = target;
					syncedType = typeIt->second;
					SyncFieldsBeforeRead(synced, syncedType);
				}
				FieldPlace place;
				const PathWalk walk = WalkFieldPath(target, syncedType, op.fieldPath, place);
				if (walk == PathWalk::PastEnd) {
					continue;
				}
				if (walk == PathWalk::Unresolved) {
					SLT_LOG_WARN("Scene", "property op: field path unresolved. Skipped");
					continue;
				}
				const FieldInfo* field = place.field;
				void* fieldPtr = field->addrFn(place.instance);
				const ContainerInfo* list = ListOf(*field);
				const bool fits = list ? SetListLength(*list, fieldPtr, op.value.direct, order.size())
									   : !op.value.isHandle || (field->flags & FieldFlagHandle) != 0;
				if (!fits) {
					SLT_LOG_WARN("Scene", "property op: value doesn't fit its field. Skipped");
					continue;
				}
				wrote = true;
				if (list) {
					continue;
				}
				if (op.value.isHandle) {
					u64 resolved = 0;
					const Guid& guid = op.value.handleGuid;
					// target may not be loaded yet
					if (ctx.fixups && !declaringDoc && (guid.high == SLT_LOCAL_SENTINEL || guid.high == SLT_LIVE_SENTINEL)) {
						ctx.fixups->push_back({fieldPtr, op.value.handlePointee, guid});
						deferred = true;
						continue;
					}
					if (Object* live = op.value.liveTarget.Get()) {
						resolved = live->GetInstanceId();
					} else if (guid.high == SLT_PREFAB_KEY_SENTINEL) {
						auto absIt = domain.relToAbs.find(guid.low);
						if (absIt != domain.relToAbs.end()) {
							auto corrIt = ctx.correspondence.find(absIt->second);
							resolved = corrIt != ctx.correspondence.end() ? corrIt->second->GetInstanceId() : 0;
						}
					} else if (guid.high == SLT_LOCAL_SENTINEL) {
						resolved = HandleResolver::ToHandle(guid, op.value.handlePointee);
					} else if (guid.IsValid() && !ctx.assets.Resolve(ctx.scene, guid, &resolved)) {
						resolved = HandleResolver::ToHandle(guid, op.value.handlePointee);
					}
					*reinterpret_cast<u64*>(fieldPtr) = resolved;
				} else {
					SetFieldValue(field, place.instance, &op.value.direct);
				}
			}
			finishSynced();
		}

		SceneObject* ComposeChain(ComposeContext& ctx, const Guid& prefabGuid,
								  const OverrideLayer* instanceLayer, const SceneDocument* instanceLayerDoc,
								  const Guid& instanceLayerFile,
								  SceneObject* parent, i32 insertIndex,
								  u64 absSeed, std::vector<DomainStackEntry> parentDomains,
								  const std::vector<PrefabFileRef>& hops, PrefabAsset** outLeafAsset) {
			for (const Guid& active : ctx.activeStack) {
				if (active == prefabGuid) {
					SLT_LOG_ERROR("Scene", "nested prefab cycle at {}. Row skipped", prefabGuid);
					return nullptr;
				}
			}
			ctx.activeStack.push_back(prefabGuid);

			std::vector<PrefabAsset*> chain;
			if (!WalkChain(prefabGuid, chain)) {
				ctx.activeStack.pop_back();
				return nullptr;
			}
			for (const PrefabAsset* prefab : chain) {
				AddUnique(ctx.prefabs, prefab->assetId);
				if (prefab->GetKind() == PrefabKind::Model) {
					AddUnique(ctx.models, prefab->assetId);
				}
			}

			ChainDomain domain;
			domain.absSeed = absSeed;
			std::vector<DomainStackEntry> domains = std::move(parentDomains);
			domains.push_back({&domain, 0});

			const SceneDocument& rootDoc = *chain.front()->GetFragment();
			Guid rootFile = chain.front()->assetId;
			std::unordered_set<u64> layerOwned = ComputeLayerOwnedRows(rootDoc);
			std::vector<const SceneDocumentRow*> rows;
			u32 rootRows = 0;
			for (const SceneDocumentRow& row : rootDoc.rows) {
				if (layerOwned.count(row.id)) {
					continue;
				}
				if (row.parent == 0) {
					++rootRows;
				}
				rows.push_back(&row);
			}
			SLT_CORE_ASSERT_MSG(rootRows == 1, "root prefab must declare 1 root object");

			SceneObject* root = BuildFragmentRows(ctx, rootDoc, rows, rootFile, absSeed, domains, hops,
												  parent, insertIndex);
			if (!root) {
				for (PrefabAsset* prefab : chain) {
					AssetDatabase::UnloadAsset(prefab);
				}
				ctx.activeStack.pop_back();
				return nullptr;
			}

			for (PrefabAsset* prefab : chain) {
				ApplyLayer(ctx, domain, prefab->GetOverrides(), prefab->GetFragment(), prefab->assetId, root,
						   domains, hops);
			}
			if (instanceLayer) {
				ApplyLayer(ctx, domain, *instanceLayer, instanceLayerDoc, instanceLayerFile, root,
						   domains, hops);
			}

			for (size_t i = 0; i < chain.size(); ++i) {
				bool isLeaf = i + 1 == chain.size();
				if (isLeaf && outLeafAsset) {
					*outLeafAsset = chain[i];
				} else {
					AssetDatabase::UnloadAsset(chain[i]);
				}
			}
			ctx.activeStack.pop_back();
			return root;
		}

		void DeriveAndDispatch(ComposeContext& ctx, SceneObject& root, bool freshIsland) {
			SceneInternalAccess::MarkWorldDirty(root);
			struct ScaleDeriver {
				static void Visit(SceneObject& node) {
					SceneInternalAccess::DeriveScaleKind(node);
					for (SceneObject* child : SceneInternalAccess::ChildrenOf(node)) {
						Visit(*child);
					}
				}
			};
			ScaleDeriver::Visit(root);

			if (ctx.detached) {
				return;
			}
			DeriveActiveSubtree(root);

			if (freshIsland) {
				DispatchIslandAttach(root);
				return;
			}
			for (const auto& [component, componentType] : ctx.newComponents) {
				if (component->IsPendingDestroy()) {
					continue;
				}
				{
					HookGuard guard;
					SceneInternalAccess::OnAttach(*component);
				}
				if (component->IsEffectivelyEnabled()) {
					if (TypeRegistry::IsDerivedFrom(componentType, Behavior::GetReflectType())) {
						RegisterTicks(*static_cast<Behavior*>(component));
					}
					HookGuard guard;
					SceneInternalAccess::OnEnable(*component);
				}
			}
		}

		void StoreContextInRecord(ComposeContext& ctx, PrefabInstanceRecord& record) {
			record.correspondence.clear();
			record.keyPaths.clear();
			record.keyTypes.clear();
			for (const auto& [key, object] : ctx.correspondence) {
				record.correspondence[key] = object;
			}
			for (const auto& [key, path] : ctx.keyPaths) {
				record.keyPaths[key] = path;
			}
			for (const auto& [key, typeHash] : ctx.keyTypes) {
				record.keyTypes[key] = typeHash;
			}
		}

		PrefabInstanceRecord* CreateRecord(ComposeContext& ctx, Scene& scene, SceneObject& root,
										   const Guid& prefabGuid, PrefabAsset* leafAsset, u64 sceneRowId) {
			PrefabInstanceRecord* record = New<PrefabInstanceRecord>(MemTag::Scene);
			record->prefabGuid = prefabGuid;
			record->chainGuids.assign(ctx.prefabs.begin(), ctx.prefabs.end());
			record->root = Handle<SceneObject>(&root);
			record->asset = leafAsset;
			record->sceneRowId = sceneRowId;
			StoreContextInRecord(ctx, *record);

			Vector<PrefabInstanceRecord*>& records = SceneInternalAccess::InstancesOf(scene);
			records.push_back(record);
			SceneInternalAccess::PrefabRecordOf(root) = static_cast<u32>(records.size());
			return record;
		}

		struct DiffMaps {
			const std::unordered_map<u64, u64>* liveIdToKey;
			const std::unordered_map<u64, u64>* stagingIdToKey;
			const HashMap<u64, Object*>* liveByKey;
		};

		// null live/staging = list element only the other has
		struct RowDiffer {
			const PrefabTargetPath& target;
			const DiffMaps& maps;
			OverrideLayer& layer;
			PrefabInstanceDiff* sink = nullptr;
			Object* liveObject = nullptr;
			std::vector<StringHash> fieldPath;

			static void Box(const FieldInfo& field, const void* holder, Variant& out) {
				if (const ContainerInfo* list = ListOf(field)) {
					out = static_cast<u32>(list->sizeFn(field.addrFn(const_cast<void*>(holder))));
				} else {
					GetFieldValue(&field, holder, &out);
				}
			}

			void Emit(const FieldInfo& field, const void* live, const void* staging, OverrideValue value = {}, u64 baseHandleId = 0) {
				const bool isHandle = value.isHandle;
				fieldPath.push_back(field.name);
				if (live && !isHandle) {
					Box(field, live, value.direct);
				}
				if (live && (isHandle || !value.direct.IsEmpty())) {
					PropertyOverrideOp op;
					op.target = target;
					op.fieldPath.assign(fieldPath.begin(), fieldPath.end());
					op.value = std::move(value);
					layer.properties.push_back(std::move(op));
				}
				if (sink) {
					PrefabInstanceDiff::Property property;
					property.target = Handle<Object>(liveObject);
					property.row = target;
					property.fieldPath.assign(fieldPath.begin(), fieldPath.end());
					property.isHandle = isHandle;
					property.baseHandleId = baseHandleId;
					if (staging && !isHandle) {
						Box(field, staging, property.base);
					}
					sink->properties.push_back(std::move(property));
				}
				fieldPath.pop_back();
			}

			void DiffType(const TypeInfo* type, const void* live, const void* staging) {
				std::vector<const FieldInfo*> fields;
				SI::CollectSerializedFields(type, fields);
				DiffFields(fields, live, staging);
			}

			void DiffFields(const std::vector<const FieldInfo*>& fields, const void* live, const void* staging) {
				for (const FieldInfo* field : fields) {
					if (field->addrFn) {
						DiffField(*field, live, staging);
					}
				}
			}

			void DiffField(const FieldInfo& field, const void* live, const void* staging) {
				const void* livePtr = live ? field.addrFn(const_cast<void*>(live)) : nullptr;
				const void* stagingPtr = staging ? field.addrFn(const_cast<void*>(staging)) : nullptr;
				const bool both = live && staging;
				switch (SI::CategorizeField(&field)) {
				case SI::FieldCategory::Handle:
					DiffHandle(field, live, staging);
					break;
				case SI::FieldCategory::Subobject:
					fieldPath.push_back(field.name);
					DiffType(field.fieldType, livePtr, stagingPtr);
					fieldPath.pop_back();
					break;
				case SI::FieldCategory::Str:
					if (!both || *reinterpret_cast<const str*>(livePtr) != *reinterpret_cast<const str*>(stagingPtr)) {
						Emit(field, live, staging);
					}
					break;
				case SI::FieldCategory::Enum:
				case SI::FieldCategory::Guid:
				case SI::FieldCategory::MathPrim:
				case SI::FieldCategory::Prim:
				case SI::FieldCategory::Trivial:
					if (!both || std::memcmp(livePtr, stagingPtr, field.size) != 0) {
						Emit(field, live, staging);
					}
					break;
				case SI::FieldCategory::Container:
					if (const ContainerInfo* list = ListOf(field)) {
						DiffList(field, *list, live, staging);
					}
					break;
				default:
					break;
				}
			}

			void DiffHandle(const FieldInfo& field, const void* live, const void* staging) {
				const u64 liveId = live ? *reinterpret_cast<const u64*>(field.addrFn(const_cast<void*>(live))) : 0;
				const u64 stagingId = staging ? *reinterpret_cast<const u64*>(field.addrFn(const_cast<void*>(staging))) : 0;
				auto liveKeyIt = maps.liveIdToKey->find(liveId);
				auto stagingKeyIt = maps.stagingIdToKey->find(stagingId);
				const bool liveKeyed = liveKeyIt != maps.liveIdToKey->end();
				const bool stagingKeyed = stagingKeyIt != maps.stagingIdToKey->end();
				if (live && staging && liveKeyed == stagingKeyed &&
					(liveKeyed ? liveKeyIt->second == stagingKeyIt->second : liveId == stagingId)) {
					return;
				}

				OverrideValue value;
				value.isHandle = true;
				if (liveKeyed) {
					value.handleGuid = Guid{liveKeyIt->second, SLT_PREFAB_KEY_SENTINEL};
				} else if (liveId != 0 && !HandleResolver::ToGuid(liveId, &value.handleGuid, &value.handlePointee)) {
					value.handleGuid = Guid{};
					value.liveTarget = Handle<Object>(ObjectRegistry::Resolve(liveId));
				}
				u64 baseHandleId = stagingId;
				if (stagingKeyed && sink) {
					auto counterpart = maps.liveByKey->find(stagingKeyIt->second);
					baseHandleId = counterpart != maps.liveByKey->end() ? counterpart->second->GetInstanceId() : 0;
				}
				Emit(field, live, staging, std::move(value), baseHandleId);
			}

			void DiffList(const FieldInfo& field, const ContainerInfo& list, const void* live, const void* staging) {
				void* liveList = live ? field.addrFn(const_cast<void*>(live)) : nullptr;
				void* stagingList = staging ? field.addrFn(const_cast<void*>(staging)) : nullptr;
				const size_t liveCount = liveList ? list.sizeFn(liveList) : 0;
				const size_t stagingCount = stagingList ? list.sizeFn(stagingList) : 0;
				if (!liveList || !stagingList || liveCount != stagingCount) {
					Emit(field, live, staging);
				}

				const bool structs = (list.elementFlags & FieldFlagSubobject) != 0;
				std::vector<const FieldInfo*> members;
				if (structs) {
					SI::CollectSerializedFields(list.elementType, members);
				}
				fieldPath.push_back(field.name);
				const size_t count = sink ? std::max(liveCount, stagingCount) : liveCount;
				for (size_t i = 0; i < count; ++i) {
					const void* liveElement = i < liveCount ? list.atFn(liveList, i) : nullptr;
					const void* stagingElement = i < stagingCount ? list.atFn(stagingList, i) : nullptr;
					if (liveElement && stagingElement && std::memcmp(liveElement, stagingElement, list.elementSize) == 0) {
						continue;
					}
					const FieldInfo element = ElementField(list, i);
					if (!structs) {
						DiffField(element, liveElement, stagingElement);
						continue;
					}
					fieldPath.push_back(element.name);
					DiffFields(members, liveElement, stagingElement);
					fieldPath.pop_back();
				}
				fieldPath.pop_back();
			}
		};

		Object* LiveCounterpartOf(const ComposeContext& stagingCtx, const PrefabInstanceRecord& record, Object* stagingObject) {
			if (!stagingObject) {
				return nullptr;
			}
			auto keyIt = stagingCtx.idToKey.find(stagingObject->GetInstanceId());
			if (keyIt == stagingCtx.idToKey.end()) {
				return nullptr;
			}
			auto liveIt = record.correspondence.find(keyIt->second);
			return liveIt != record.correspondence.end() ? liveIt->second : nullptr;
		}

		bool IsLostRow(const ComposeContext& staging, u64 key, const PrefabTargetPath& path) {
			if (staging.correspondence.contains(key)) {
				return false;
			}
			// another node can get the number
			return path.leaf.localId >= FRAGMENT_NAMED_ROW_BASE ||
				   std::find(staging.models.begin(), staging.models.end(), path.leaf.file) == staging.models.end();
		}

		bool DiffInstanceInternal(PrefabInstanceRecord& record, const Guid& stagingGuid,
								  OverrideLayer& fresh, PrefabInstanceDiff* sink) {
			SceneObject* liveRoot = record.root.Get();
			if (!liveRoot || liveRoot->IsPendingDestroy()) {
				return false;
			}

			ComposeContext stagingCtx;
			stagingCtx.detached = true;
			SceneObject* stagingRoot = ComposeChain(stagingCtx, stagingGuid, nullptr, nullptr,
													Guid{}, nullptr, -1, 0, {}, {}, nullptr);
			if (!stagingRoot) {
				return false;
			}
			if (SceneInternalAccess::PrefabKeyOf(*liveRoot) != SceneInternalAccess::PrefabKeyOf(*stagingRoot)) {
				SLT_LOG_WARN("Scene", "prefab diff: {} doesn't compose the root row the live graph came from", stagingGuid);
				FinalizeSubtree(*stagingRoot, false);
				return false;
			}

			std::unordered_map<u64, u64> liveIdToKey;
			for (const auto& [key, object] : record.correspondence) {
				liveIdToKey[object->GetInstanceId()] = key;
			}
			DiffMaps maps{&liveIdToKey, &stagingCtx.idToKey, &record.correspondence};

			std::vector<u64> keys;
			keys.reserve(stagingCtx.correspondence.size());
			for (const auto& [key, object] : stagingCtx.correspondence) {
				keys.push_back(key);
			}
			const Vector<PropertyOverrideOp>& last = record.liveOverrides.properties;
			std::vector<u64> lastKeys(last.size());
			for (size_t i = 0; i < last.size(); ++i) {
				if (i > 0 && SamePath(last[i].target, last[i - 1].target)) {
					lastKeys[i] = lastKeys[i - 1];
					continue;
				}
				lastKeys[i] = FoldPath(0, last[i].target);
				if (IsLostRow(stagingCtx, lastKeys[i], last[i].target)) {
					keys.push_back(lastKeys[i]);
				}
			}
			std::sort(keys.begin(), keys.end());
			keys.erase(std::unique(keys.begin(), keys.end()), keys.end());

			auto copyLast = [&](u64 key) {
				for (size_t i = 0; i < last.size(); ++i) {
					if (lastKeys[i] != key) {
						continue;
					}
					OverrideValue& value = fresh.properties.emplace_back(last[i]).value;
					if (const auto part = liveIdToKey.find(value.liveTarget.GetInstanceId()); part != liveIdToKey.end()) {
						value.handleGuid = Guid{part->second, SLT_PREFAB_KEY_SENTINEL};
						value.liveTarget = Handle<Object>();
					}
				}
			};
			for (const RemovedObjectOp& op : record.liveOverrides.removedObjects) {
				if (IsLostRow(stagingCtx, FoldPath(0, op.target), op.target)) {
					fresh.removedObjects.push_back(op);
				}
			}
			for (const RemovedComponentOp& op : record.liveOverrides.removedComponents) {
				if (IsLostRow(stagingCtx, FoldPath(0, op.target), op.target)) {
					fresh.removedComponents.push_back(op);
				}
			}

			for (u64 key : keys) {
				const auto staged = stagingCtx.correspondence.find(key);
				if (staged == stagingCtx.correspondence.end()) {
					copyLast(key);
					continue;
				}
				Object* stagingObject = staged->second;
				auto liveIt = record.correspondence.find(key);
				Object* liveObject = liveIt != record.correspondence.end() ? liveIt->second : nullptr;
				bool liveIsObject = stagingCtx.keyTypes[key] == SceneObject::GetReflectType()->name.GetValue();
				bool liveGone = !liveObject;
				if (!liveGone) {
					if (liveIsObject) {
						liveGone = static_cast<SceneObject*>(liveObject)->IsPendingDestroy();
					} else {
						liveGone = static_cast<Component*>(liveObject)->IsPendingDestroy();
					}
				}
				const PrefabTargetPath& path = stagingCtx.keyPaths[key];
				if (liveGone) {
					if (liveIsObject) {
						SceneObject* stagingNode = static_cast<SceneObject*>(stagingObject);
						SceneObject* stagingParent = SceneInternalAccess::ParentOf(*stagingNode);
						bool parentAlsoGone = false;
						if (stagingParent) {
							auto parentKeyIt = stagingCtx.idToKey.find(stagingParent->GetInstanceId());
							if (parentKeyIt != stagingCtx.idToKey.end()) {
								auto parentLiveIt = record.correspondence.find(parentKeyIt->second);
								parentAlsoGone = parentLiveIt == record.correspondence.end() ||
												 static_cast<SceneObject*>(parentLiveIt->second)->IsPendingDestroy();
							}
						}
						if (!parentAlsoGone) {
							RemovedObjectOp op;
							op.target = path;
							fresh.removedObjects.push_back(std::move(op));
							if (sink) {
								PrefabInstanceDiff::RemovedObject removed;
								removed.parent = Handle<SceneObject>(static_cast<SceneObject*>(LiveCounterpartOf(stagingCtx, record, stagingParent)));
								removed.row = path;
								removed.name = stagingNode->name;
								sink->removedObjects.push_back(std::move(removed));
							}
						}
					} else {
						Component* stagingComponent = static_cast<Component*>(stagingObject);
						SceneObject* stagingOwner = SceneInternalAccess::OwnerOf(*stagingComponent);
						auto ownerKeyIt = stagingCtx.idToKey.find(stagingOwner->GetInstanceId());
						bool ownerAlsoGone = false;
						if (ownerKeyIt != stagingCtx.idToKey.end()) {
							auto ownerLiveIt = record.correspondence.find(ownerKeyIt->second);
							ownerAlsoGone = ownerLiveIt == record.correspondence.end() ||
											static_cast<SceneObject*>(ownerLiveIt->second)->IsPendingDestroy();
						}
						if (!ownerAlsoGone) {
							RemovedComponentOp op;
							op.target = path;
							fresh.removedComponents.push_back(std::move(op));
							if (sink) {
								PrefabInstanceDiff::RemovedComponent removed;
								removed.owner = Handle<SceneObject>(static_cast<SceneObject*>(LiveCounterpartOf(stagingCtx, record, stagingOwner)));
								removed.row = path;
								removed.type = stagingCtx.keyTypeInfos[key]->name;
								const auto& slots = SceneInternalAccess::ComponentsOf(*stagingOwner);
								for (u32 i = 0; i < slots.size(); ++i) {
									if (slots[i].ptr == stagingComponent) {
										removed.index = i;
										break;
									}
								}
								sink->removedComponents.push_back(std::move(removed));
							}
						}
					}
					continue;
				}
				const TypeInfo* type = stagingCtx.keyTypeInfos[key];
				if (IsPreservedComponentType(type) || IsPreservedComponentType(liveObject->GetType())) {
					copyLast(key);
					continue;
				}
				SyncFieldsBeforeRead(liveObject, type);
				SyncFieldsBeforeRead(stagingObject, type);
				RowDiffer{path, maps, fresh, sink, liveObject, {}}.DiffType(type, liveObject, stagingObject);
			}

			// parts can be moved out of the instance
			struct AdditionScanner {
				const ComposeContext& staging;
				const HashMap<u64, Object*>& liveByKey;
				OverrideLayer& fresh;
				PrefabInstanceDiff* sink;

				bool IsAddition(u64 key) const {
					return key == 0 || !staging.correspondence.contains(key);
				}

				void Visit(SceneObject& stagingNode) {
					const u64 key = SceneInternalAccess::PrefabKeyOf(stagingNode);
					if (const auto live = liveByKey.find(key); live != liveByKey.end()) {
						Scan(static_cast<SceneObject&>(*live->second), staging.keyPaths.at(key));
					}
					for (SceneObject* child : SceneInternalAccess::ChildrenOf(stagingNode)) {
						Visit(*child);
					}
				}

				void Scan(SceneObject& node, const PrefabTargetPath& path) {
					if (node.IsPendingDestroy()) {
						return;
					}
					for (const auto& slot : SceneInternalAccess::ComponentsOf(node)) {
						const u64 key = SceneInternalAccess::PrefabKeyOf(*slot.ptr);
						if (slot.ptr->IsPendingDestroy() || !IsAddition(key)) {
							continue;
						}
						if (sink) {
							sink->addedComponents.push_back(Handle<Component>(slot.ptr));
						}
						if (key == 0) {
							AddedComponentOp op;
							op.owner = path;
							op.liveComponent = Handle<Component>(slot.ptr);
							fresh.addedComponents.push_back(std::move(op));
						}
					}
					for (SceneObject* child : SceneInternalAccess::ChildrenOf(node)) {
						const u64 key = SceneInternalAccess::PrefabKeyOf(*child);
						const bool isInstance = SceneInternalAccess::PrefabRecordOf(*child) != 0;
						if (child->IsPendingDestroy() || (!isInstance && !IsAddition(key))) {
							continue;
						}
						if (sink) {
							sink->addedObjects.push_back(Handle<SceneObject>(child));
						}
						if (key == 0 || isInstance) {
							AddedObjectOp op;
							op.parent = path;
							op.insertIndex = child->GetSiblingIndex();
							op.liveRoot = Handle<SceneObject>(child);
							fresh.addedObjects.push_back(std::move(op));
						}
					}
				}
			};
			AdditionScanner{stagingCtx, record.correspondence, fresh, sink}.Visit(*stagingRoot);

			FinalizeSubtree(*stagingRoot, false);
			return true;
		}

		bool RecordInstanceOverridesInternal(PrefabInstanceRecord& record) {
			OverrideLayer fresh;
			if (!DiffInstanceInternal(record, record.prefabGuid, fresh, nullptr)) {
				return false;
			}
			record.liveOverrides = std::move(fresh);
			return true;
		}

		void RefreshOverridesBelow(SceneObject& node) {
			for (SceneObject* child : SceneInternalAccess::ChildrenOf(node)) {
				if (PrefabInstanceRecord* record = FindInstanceRecord(*child)) {
					RecordInstanceOverridesInternal(*record);
				}
				RefreshOverridesBelow(*child);
			}
		}

		const TypeInfo* SlotTypeOf(Component& component) {
			for (const auto& slot : SceneInternalAccess::ComponentsOf(*SceneInternalAccess::OwnerOf(component))) {
				if (slot.ptr == &component) {
					return slot.type;
				}
			}
			return component.GetType();
		}

		template <typename Fn>
		void ForEachAddition(const OverrideLayer& layer, Fn&& fn) {
			for (const AddedObjectOp& op : layer.addedObjects) {
				if (SceneObject* object = op.liveRoot.Get(); object && !object->IsPendingDestroy()) {
					fn(*object);
				}
			}
			for (const AddedComponentOp& op : layer.addedComponents) {
				if (Component* component = op.liveComponent.Get(); component && !component->IsPendingDestroy()) {
					fn(*component);
				}
			}
		}

		struct RowMapper {
			RowMap& map;
			u64& nextId;

			void operator()(Component& component) {
				map.objects[component.GetInstanceId()] = {nextId++, SlotTypeOf(component)->name.GetValue()};
			}

			void operator()(SceneObject& node) {
				if (node.IsPendingDestroy()) {
					return;
				}
				if (PrefabInstanceRecord* record = FindInstanceRecord(node)) {
					map.instanceRoots[node.GetInstanceId()] = nextId++;
					ForEachAddition(record->liveOverrides, *this);
					return;
				}
				map.objects[node.GetInstanceId()] = {nextId++, SceneObject::GetReflectType()->name.GetValue()};
				for (const auto& slot : SceneInternalAccess::ComponentsOf(node)) {
					if (!slot.ptr->IsPendingDestroy()) {
						(*this)(*slot.ptr);
					}
				}
				for (SceneObject* child : SceneInternalAccess::ChildrenOf(node)) {
					(*this)(*child);
				}
			}
		};

		// a 2nd recording stores the links this drops
		bool PrefabRowToGuid(void* user, u64 instanceId, Guid* outGuid, StringHash* outPointeeType) {
			const RowMap* map = static_cast<const RowMap*>(user);
			if (const auto row = map->objects.find(instanceId); row != map->objects.end()) {
				*outGuid = Guid{row->second.id, SLT_LOCAL_SENTINEL};
				*outPointeeType = StringHash(row->second.type);
				return true;
			}
			*outGuid = Guid{};
			*outPointeeType = StringHash();
			return GetState().ownerById.contains(instanceId);
		}

		bool CopyRowToGuid(void* user, u64 instanceId, Guid* outGuid, StringHash* outPointeeType) {
			const RowMap* map = static_cast<const RowMap*>(user);
			if (!map->objects.contains(instanceId) && GetState().ownerById.contains(instanceId)) {
				*outGuid = Guid{instanceId, SLT_LIVE_SENTINEL};
				*outPointeeType = StringHash();
				return true;
			}
			return PrefabRowToGuid(user, instanceId, outGuid, outPointeeType);
		}

		struct RowDomain {
			u64 seed = 0;
			Vector<PrefabFileRef> hops{GetMemoryResource(MemTag::Scene)};
		};

		struct PrefabRowAdopter {
			const RowMap& map;
			Guid file;
			PrefabInstanceRecord& record;

			void Claim(Object& row, u64& prefabKey, u64 key, u64 type, PrefabTargetPath&& path) {
				prefabKey = key;
				record.correspondence[key] = &row;
				record.keyTypes[key] = type;
				record.keyPaths[key] = std::move(path);
			}

			template <typename Row>
			void ClaimNew(Row& row, u64 type, const RowDomain& domain) {
				const u64 rowId = map.objects.at(row.GetInstanceId()).id;
				SceneInternalAccess::LocalIdOf(row) = rowId;
				PrefabTargetPath path;
				path.hops = domain.hops;
				path.leaf = PrefabFileRef{file, rowId};
				Claim(row, SceneInternalAccess::PrefabKeyOf(row), FoldRef(domain.seed, file, rowId), type, std::move(path));
			}

			void Adopt(Component& component, const RowDomain& domain) {
				const TypeInfo* type = SlotTypeOf(component);
				const StringHash declared = IsPreservedComponentType(type)
												? SceneInternalAccess::UnresolvedTypeOf(static_cast<UnresolvedComponent&>(component))
												: type->name;
				ClaimNew(component, declared.GetValue(), domain);
			}

			void AdoptPlain(SceneObject& node, const RowDomain& domain) {
				ClaimNew(node, SceneObject::GetReflectType()->name.GetValue(), domain);
				for (const auto& slot : SceneInternalAccess::ComponentsOf(node)) {
					if (!slot.ptr->IsPendingDestroy()) {
						Adopt(*slot.ptr, domain);
					}
				}
				for (SceneObject* child : SceneInternalAccess::ChildrenOf(node)) {
					Adopt(*child, domain);
				}
			}

			void Adopt(SceneObject& node, const RowDomain& domain) {
				if (node.IsPendingDestroy()) {
					return;
				}
				if (PrefabInstanceRecord* nested = FindInstanceRecord(node)) {
					AdoptInstance(node, *nested, domain);
				} else {
					AdoptPlain(node, domain);
				}
			}

			void AdoptInstance(SceneObject& root, PrefabInstanceRecord& nested, const RowDomain& outer) {
				const PrefabFileRef row{file, map.instanceRoots.at(root.GetInstanceId())};
				RowDomain domain{FoldRef(outer.seed, row.file, row.localId), outer.hops};
				domain.hops.push_back(row);
				ForEachAddition(nested.liveOverrides, [&](auto& added) { Adopt(added, domain); });

				for (const auto& [key, live] : nested.correspondence) {
					const PrefabTargetPath& known = nested.keyPaths[key];
					PrefabTargetPath path;
					path.hops = domain.hops;
					for (const PrefabFileRef& hop : known.hops) {
						path.hops.push_back(hop);
					}
					path.leaf = known.leaf;
					const u64 type = nested.keyTypes[key];
					u64& prefabKey = type == SceneObject::GetReflectType()->name.GetValue()
										 ? SceneInternalAccess::PrefabKeyOf(static_cast<SceneObject&>(*live))
										 : SceneInternalAccess::PrefabKeyOf(static_cast<Component&>(*live));
					Claim(*live, prefabKey, FoldPath(domain.seed, known), type, std::move(path));
				}
				for (const Guid& guid : nested.chainGuids) {
					AddUnique(record.chainGuids, guid);
				}
				for (const PropertyOverrideOp& op : nested.liveOverrides.properties) {
					if (op.value.liveTarget.GetInstanceId() == 0) {
						continue;
					}
					PropertyOverrideOp& link = record.liveOverrides.properties.emplace_back(op);
					link.target.hops = domain.hops;
					for (const PrefabFileRef& hop : op.target.hops) {
						link.target.hops.push_back(hop);
					}
				}

				nested.correspondence.clear();
				const u32 index = SceneInternalAccess::PrefabRecordOf(root);
				SceneInternalAccess::PrefabRecordOf(root) = 0;
				ReleaseInstanceRecord(*SceneInternalAccess::SceneOf(root), index);
			}
		};

		void CollectPrefabs(const Guid& prefab, std::vector<Guid>& out) {
			std::vector<PrefabAsset*> chain;
			if (std::find(out.begin(), out.end(), prefab) != out.end() || !WalkChain(prefab, chain)) {
				return;
			}
			for (const PrefabAsset* asset : chain) {
				AddUnique(out, asset->assetId);
			}
			for (PrefabAsset* asset : chain) {
				for (const SceneDocumentRow& row : asset->GetFragment()->rows) {
					if (row.kind == SceneDocumentRow::Kind::Instance) {
						CollectPrefabs(row.prefab, out);
					}
				}
				AssetDatabase::UnloadAsset(asset);
			}
		}

		SceneObject* FindInstanceUsing(SceneObject& node, const Guid& prefab) {
			if (node.IsPendingDestroy()) {
				return nullptr;
			}
			if (const PrefabInstanceRecord* record = FindInstanceRecord(node)) {
				const Vector<Guid>& used = record->chainGuids;
				if (std::find(used.begin(), used.end(), prefab) != used.end()) {
					return &node;
				}
			}
			for (SceneObject* child : SceneInternalAccess::ChildrenOf(node)) {
				if (SceneObject* found = FindInstanceUsing(*child, prefab)) {
					return found;
				}
			}
			return nullptr;
		}

		void CollectGraphCorrespondence(SceneObject& root, PrefabInstanceRecord& record) {
			struct KeyWalker {
				PrefabInstanceRecord* record;
				void Visit(SceneObject& node) {
					if (node.IsPendingDestroy()) {
						return;
					}
					if (u64 key = SceneInternalAccess::PrefabKeyOf(node); key != 0) {
						record->correspondence[key] = &node;
					}
					for (const auto& slot : SceneInternalAccess::ComponentsOf(node)) {
						if (slot.ptr->IsPendingDestroy()) {
							continue;
						}
						if (u64 key = SceneInternalAccess::PrefabKeyOf(*slot.ptr); key != 0) {
							record->correspondence[key] = slot.ptr;
						}
					}
					for (SceneObject* child : SceneInternalAccess::ChildrenOf(node)) {
						Visit(*child);
					}
				}
			};
			KeyWalker{&record}.Visit(root);
		}

		PrefabFileRef RootRowOf(const Guid& prefab) {
			PrefabFileRef root;
			std::vector<PrefabAsset*> chain;
			if (!WalkChain(prefab, chain)) {
				return root;
			}
			const SceneDocument& document = *chain.front()->GetFragment();
			const std::unordered_set<u64> layerOwned = ComputeLayerOwnedRows(document);
			for (const SceneDocumentRow& row : document.rows) {
				if (row.parent == 0 && row.kind == SceneDocumentRow::Kind::Object && !layerOwned.contains(row.id)) {
					root = PrefabFileRef{chain.front()->assetId, row.id};
					break;
				}
			}
			for (PrefabAsset* asset : chain) {
				AssetDatabase::UnloadAsset(asset);
			}
			return root;
		}

		void RemergeRecord(Scene& scene, u32 recordIndex1Based) {
			PrefabInstanceRecord* record = SceneInternalAccess::InstancesOf(scene)[recordIndex1Based - 1];
			if (!record) {
				return;
			}
			SceneObject* liveRoot = record->root.Get();
			if (!liveRoot || liveRoot->IsPendingDestroy()) {
				return;
			}

			ComposeContext ctx;
			ctx.scene = &scene;
			for (const auto& [key, object] : record->correspondence) {
				ctx.reusePool[key] = object;
			}
			ctx.reuseTypes = &record->keyTypes;

			// a replaced file can have another root row
			const u64 oldRootKey = SceneInternalAccess::PrefabKeyOf(*liveRoot);
			const PrefabFileRef rootRow = RootRowOf(record->prefabGuid);
			if (const u64 rootKey = FoldRef(0, rootRow.file, rootRow.localId); rootRow.file.IsValid() && rootKey != oldRootKey) {
				const PrefabTargetPath oldPath = record->keyPaths[oldRootKey];
				for (PropertyOverrideOp& op : record->liveOverrides.properties) {
					if (SamePath(op.target, oldPath)) {
						op.target.leaf = rootRow;
					}
				}
				ctx.reusePool.erase(oldRootKey);
				ctx.reusePool[rootKey] = liveRoot;
				record->keyTypes[rootKey] = SceneObject::GetReflectType()->name.GetValue();
			}

			SceneObject* parent = SceneInternalAccess::ParentOf(*liveRoot);
			SceneObject* composedRoot = ComposeChain(ctx, record->prefabGuid, &record->liveOverrides, nullptr,
													 Guid{}, parent, -1, 0, {}, {}, nullptr);
			if (!composedRoot) {
				SLT_LOG_ERROR("Scene", "re-merge failed for prefab {}", record->prefabGuid);
				return;
			}
			SLT_CORE_ASSERT_MSG(composedRoot == liveRoot, "re-merge must reuse the instance root");

			for (const auto& [key, object] : ctx.reusePool) {
				auto typeIt = record->keyTypes.find(key);
				bool isObject = typeIt != record->keyTypes.end() &&
								typeIt->second == SceneObject::GetReflectType()->name.GetValue();
				if (isObject) {
					SceneObject* gone = static_cast<SceneObject*>(object);
					if (!gone->IsPendingDestroy()) {
						DoomSubtree(*gone);
					}
				} else {
					Component* gone = static_cast<Component*>(object);
					if (!gone->IsPendingDestroy()) {
						DoomComponentOnly(*gone);
					}
				}
			}

			record->chainGuids.assign(ctx.prefabs.begin(), ctx.prefabs.end());
			StoreContextInRecord(ctx, *record);
			DeriveAndDispatch(ctx, *liveRoot, false);
		}

	} // anonymous namespace

	namespace SceneInternal {

		void RefreshInstanceOverrides(Scene& scene, const void* ownerModule) {
			auto hasPart = [ownerModule](const PrefabInstanceRecord& record) {
				return std::any_of(record.correspondence.begin(), record.correspondence.end(),
								   [ownerModule](const auto& part) { return part.second->GetType()->ownerModule == ownerModule; });
			};
			Vector<PrefabInstanceRecord*>& records = SceneInternalAccess::InstancesOf(scene);
			for (PrefabInstanceRecord* record : records) {
				if (record && (!ownerModule || hasPart(*record))) {
					RecordInstanceOverridesInternal(*record);
				}
			}
		}

		SceneObject* ComposeDetachedInstance(const PrefabInstanceRecord& record, std::unordered_map<u64, Object*>& outParts) {
			ComposeContext ctx;
			ctx.detached = true;
			SceneObject* root = ComposeChain(ctx, record.prefabGuid, &record.liveOverrides, nullptr,
											 Guid{}, nullptr, -1, 0, {}, {}, nullptr);
			outParts = std::move(ctx.correspondence);
			return root;
		}

		Object* FindInstancePart(const PrefabInstanceRecord& record, const PrefabTargetPath& path, StringHash type) {
			const u64 key = FoldPath(0, path);
			const auto known = record.keyTypes.find(key);
			if (known == record.keyTypes.end() || known->second != type.GetValue()) {
				return nullptr;
			}
			const auto live = record.correspondence.find(key);
			return live != record.correspondence.end() ? live->second : nullptr;
		}

		SceneObject* FindInstanceObject(const PrefabInstanceRecord& record, const PrefabTargetPath& path) {
			return static_cast<SceneObject*>(FindInstancePart(record, path, SceneObject::GetReflectType()->name));
		}

		PrefabInstanceRecord* ComposeInstanceRow(const SceneDocumentRow& row, Scene& scene, SceneObject* parent,
												 i32 insertIndex, std::vector<SI::HandleFixupJob>& fixups) {
			ComposeContext ctx;
			ctx.scene = &scene;
			ctx.fixups = &fixups;

			PrefabAsset* leafAsset = nullptr;
			SceneObject* root = ComposeChain(ctx, row.prefab, &row.overrides, nullptr,
											 Guid{}, parent, insertIndex, 0, {}, {}, &leafAsset);
			if (!root) {
				SLT_LOG_WARN("Scene", "instance row {}: prefab {} failed to compose. Skipped", row.id, row.prefab);
				return nullptr;
			}

			PrefabInstanceRecord* record = CreateRecord(ctx, scene, *root, row.prefab, leafAsset, row.id);

			record->liveOverrides = row.overrides;
			for (PropertyOverrideOp& op : record->liveOverrides.properties) {
				OverrideValue& value = op.value;
				if (value.handleGuid.high == SLT_LOCAL_SENTINEL || value.handleGuid.high == SLT_LIVE_SENTINEL) {
					fixups.push_back({&value.liveTarget, value.handlePointee, value.handleGuid});
					value.handleGuid = Guid{};
				}
			}
			for (AddedObjectOp& op : record->liveOverrides.addedObjects) {
				op.liveRoot = Handle<SceneObject>();
				op.rootRowId = 0;
			}
			for (AddedComponentOp& op : record->liveOverrides.addedComponents) {
				op.liveComponent = Handle<Component>();
				op.componentRowId = 0;
			}

			SceneInternalAccess::MarkWorldDirty(*root);
			struct ScaleDeriver {
				static void Visit(SceneObject& node) {
					SceneInternalAccess::DeriveScaleKind(node);
					for (SceneObject* child : SceneInternalAccess::ChildrenOf(node)) {
						Visit(*child);
					}
				}
			};
			ScaleDeriver::Visit(*root);
			return record;
		}

		u64 EmitInstanceRow(SceneDocument& document, const RowMap& map, const PrefabInstanceRecord& record, u64 parentRowId) {
			const SceneObject* instanceRoot = record.root.Get();
			if (!instanceRoot) {
				return 0;
			}
			SceneDocumentRow row;
			row.id = map.instanceRoots.at(instanceRoot->GetInstanceId());
			row.parent = parentRowId;
			row.kind = SceneDocumentRow::Kind::Instance;
			row.prefab = record.prefabGuid;

			const OverrideLayer& live = record.liveOverrides;
			for (const PropertyOverrideOp& op : live.properties) {
				if (document.isPrefab && op.value.liveTarget.GetInstanceId() != 0) {
					continue;
				}
				row.overrides.properties.push_back(op);
				PropertyOverrideOp& fileOp = row.overrides.properties.back();
				if (Object* target = fileOp.value.liveTarget.Get()) {
					if (!HandleResolver::ToGuid(target->GetInstanceId(), &fileOp.value.handleGuid,
												&fileOp.value.handlePointee)) {
						SLT_LOG_WARN("Scene", "an override on '{}' points at an object that isn't in a scene. Writing null",
									 instanceRoot->name);
						fileOp.value.handleGuid = Guid{};
					}
				}
				fileOp.value.liveTarget = Handle<Object>();
			}
			for (const RemovedObjectOp& op : live.removedObjects) {
				row.overrides.removedObjects.push_back(op);
			}
			for (const RemovedComponentOp& op : live.removedComponents) {
				row.overrides.removedComponents.push_back(op);
			}

			for (const AddedObjectOp& op : live.addedObjects) {
				SceneObject* liveRoot = op.liveRoot.Get();
				if (!liveRoot) {
					continue;
				}
				AddedObjectOp fileOp;
				fileOp.parent = op.parent;
				fileOp.insertIndex = op.insertIndex;
				fileOp.rootRowId = EmitSubtree(document, map, *liveRoot, 0);
				if (fileOp.rootRowId != 0) {
					row.overrides.addedObjects.push_back(std::move(fileOp));
				}
			}

			for (const AddedComponentOp& op : live.addedComponents) {
				Component* liveComponent = op.liveComponent.Get();
				if (!liveComponent || liveComponent->IsPendingDestroy()) {
					continue;
				}
				SceneDocumentComponentRow componentRow =
					BuildComponentRow(document, *liveComponent, SlotTypeOf(*liveComponent), map.objects.at(liveComponent->GetInstanceId()).id);
				AddedComponentOp fileOp;
				fileOp.owner = op.owner;
				fileOp.componentRowId = componentRow.id;
				document.looseComponents.push_back(std::move(componentRow));
				row.overrides.addedComponents.push_back(std::move(fileOp));
			}

			const u64 rowId = row.id;
			document.rows.push_back(std::move(row));
			return rowId;
		}

	} // namespace SceneInternal

	Handle<SceneObject> SceneSystem::Instantiate(const Guid& prefabId, Handle<Scene> sceneHandle,
												 Handle<SceneObject> parentHandle, const Vec3& position, const Quat& rotation) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		SLT_CORE_ASSERT_MSG(IsStructuralMutationLegal(), "Instantiate is illegal inside lifecycle hooks");
		SystemState& state = GetState();
		if (!state.initialized || !IsStructuralMutationLegal() || !prefabId.IsValid()) {
			return Handle<SceneObject>();
		}

		SceneObject* parent = parentHandle.Get();
		if (parent && parent->IsPendingDestroy()) {
			return Handle<SceneObject>();
		}
		Scene* scene = parent ? SceneInternalAccess::SceneOf(*parent) : sceneHandle.Get();
		if (!scene) {
			scene = state.primary.Get();
		}
		if (!scene || scene->GetState() != SceneState::Loaded) {
			SLT_LOG_WARN("Scene", "Instantiate: no loaded target scene");
			return Handle<SceneObject>();
		}

		ComposeContext ctx;
		ctx.scene = scene;
		PrefabAsset* leafAsset = nullptr;
		SceneObject* root = ComposeChain(ctx, prefabId, nullptr, nullptr, Guid{},
										 parent, -1, 0, {}, {}, &leafAsset);
		if (!root) {
			return Handle<SceneObject>();
		}
		CreateRecord(ctx, *scene, *root, prefabId, leafAsset, 0);

		if (position != Vec3::Zero() || rotation != Quat::Identity()) {
			root->SetLocalPosition(position);
			root->SetLocalRotation(rotation);
		}

		DeriveAndDispatch(ctx, *root, true);
		return Handle<SceneObject>(root);
	}

	namespace {

		void ReleaseDetachedAssets(u64 rootId) {
			Vector<DetachedAsset>& held = GetState().detachedAssets;
			for (size_t at = held.size(); at-- > 0;) {
				if (held[at].root != rootId) {
					continue;
				}
				if (Asset* asset = held[at].asset.Get()) {
					AssetDatabase::UnloadAsset(asset);
				}
				held[at] = held.back();
				held.pop_back();
			}
		}

	} // anonymous namespace

	Handle<SceneObject> SceneSystem::InstantiateDetached(const Guid& prefabId) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		SLT_CORE_ASSERT_MSG(IsStructuralMutationLegal(), "InstantiateDetached is illegal inside lifecycle hooks");
		SystemState& state = GetState();
		if (!state.initialized || !IsStructuralMutationLegal() || !prefabId.IsValid()) {
			return Handle<SceneObject>();
		}

		ComposeContext ctx;
		ctx.detached = true;
		SceneObject* root = ComposeChain(ctx, prefabId, nullptr, nullptr, Guid{},
										 nullptr, -1, 0, {}, {}, nullptr);
		if (!root) {
			return Handle<SceneObject>();
		}
		DeriveAndDispatch(ctx, *root, true);
		for (const Handle<Asset>& asset : ctx.assets.unowned) {
			state.detachedAssets.push_back({root->GetInstanceId(), asset});
		}
		ctx.assets.unowned.clear();
		return Handle<SceneObject>(root);
	}

	void SceneSystem::DestroyDetached(Handle<SceneObject> rootHandle) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		SceneObject* root = rootHandle.Get();
		if (!root) {
			return;
		}
		if (SceneInternalAccess::SceneOf(*root) != nullptr || SceneInternalAccess::ParentOf(*root) != nullptr) {
			SLT_LOG_WARN("Scene", "DestroyDetached on an object that belongs to a scene. Use Destroy");
			return;
		}
		const u64 rootId = root->GetInstanceId();
		FinalizeSubtree(*root, false);
		ReleaseDetachedAssets(rootId);
	}

	Handle<SceneObject> SceneSystem::Instantiate(Handle<SceneObject> sourceHandle, Handle<SceneObject> parentHandle) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		SLT_CORE_ASSERT_MSG(IsStructuralMutationLegal(), "Instantiate is illegal inside lifecycle hooks");
		SystemState& state = GetState();
		SceneObject* source = sourceHandle.Get();
		if (!state.initialized || !IsStructuralMutationLegal() || !source || source->IsPendingDestroy()) {
			return Handle<SceneObject>();
		}
		Scene* sourceScene = SceneInternalAccess::SceneOf(*source);
		SceneObject* parent = parentHandle.Get();
		Scene* targetScene = parent ? SceneInternalAccess::SceneOf(*parent) : sourceScene;
		if (!targetScene) {
			return Handle<SceneObject>();
		}

		if (PrefabInstanceRecord* record = FindInstanceRecord(*source)) {
			RecordInstanceOverridesInternal(*record);
		}
		RefreshOverridesBelow(*source);

		RowMap map;
		SceneDocument* document = NewDocument(source->name, true);
		RowMapper{map, document->nextLocalId}(*source);
		{
			ScopedHandleResolver scope({&CopyRowToGuid, nullptr, &map});
			EmitSubtree(*document, map, *source, 0);
		}
		SceneObject* clone = InstantiateCopy(*document, map, *targetScene, parent);
		Delete(document);
		if (!clone) {
			return Handle<SceneObject>();
		}
		DeriveActiveSubtree(*clone);
		DispatchIslandAttach(*clone);
		return Handle<SceneObject>(clone);
	}

	static bool PathHoldsAModel(const Path& path, const char* op) {
		Guid existing = AssetDatabase::LookupGuid(path);
		if (!existing.IsValid()) {
			return false;
		}
		Asset* occupant = AssetDatabase::LoadAssetByGuid(existing);
		bool isModel = occupant && TypeRegistry::IsDerivedFrom(occupant->GetType(), PrefabAsset::GetReflectType()) &&
					   static_cast<PrefabAsset*>(occupant)->GetKind() == PrefabKind::Model;
		if (occupant) {
			AssetDatabase::UnloadAsset(occupant);
		}
		if (isModel) {
			SLT_LOG_WARN("Scene", "{}: '{}' is a model file (its prefab is regenerated on import)", op, path.ToString());
		}
		return isModel;
	}

	// takes ownership of document
	static Guid WritePrefabDocument(SceneDocument* document, const Path& path) {
		PrefabAsset* wrapper = New<PrefabAsset>(MemTag::Scene);
		wrapper->virtualPath = path.ToString();
		wrapper->assetId = AssetDatabase::LookupGuid(path);
		SceneInternalAccess::FragmentOf(*wrapper) = document;
		AssetDatabase::SaveAsset(wrapper);
		Guid guid = wrapper->assetId;
		Delete(wrapper);
		return guid;
	}

	static void RefreshAllOverrides() {
		for (const Handle<Scene>& scene : GetState().allScenes) {
			if (Scene* loaded = scene.Get()) {
				RefreshInstanceOverrides(*loaded);
			}
		}
	}

	// takes ownership of document. Caller notifies instances of the old file
	static PrefabAsset* WriteAndLoadPrefab(SceneDocument* document, const Path& path) {
		const Guid existing = AssetDatabase::LookupGuid(path);
		const Asset* replaced = existing.IsValid() ? AssetDatabase::FindLoadedByGuid(existing) : nullptr;
		if (replaced) {
			RefreshAllOverrides();
		}
		const Guid guid = WritePrefabDocument(document, path);
		Asset* loaded = guid.IsValid() ? AssetDatabase::LoadAssetByGuid(guid) : nullptr;
		PrefabAsset* prefab = loaded && TypeRegistry::IsDerivedFrom(loaded->GetType(), PrefabAsset::GetReflectType())
								  ? static_cast<PrefabAsset*>(loaded)
								  : nullptr;
		if (prefab && loaded == replaced) {
			prefab->Import(FileSystem::Resolve(path));
		}
		if (!prefab || !prefab->GetFragment()) {
			SLT_LOG_ERROR("Scene", "Couldn't load '{}' after the save", path.ToString());
			if (loaded) {
				AssetDatabase::UnloadAsset(loaded);
			}
			return nullptr;
		}
		return prefab;
	}

	bool SceneSystem::IsPrefabLinked(Handle<SceneObject> object) {
		SceneObject* node = object.Get();
		if (!node) {
			return false;
		}
		return SceneInternalAccess::PrefabRecordOf(*node) != 0 || SceneInternalAccess::PrefabKeyOf(*node) != 0;
	}

	bool SceneSystem::IsPrefabInstanceRoot(Handle<SceneObject> object) {
		SceneObject* node = object.Get();
		return node && SceneInternalAccess::PrefabRecordOf(*node) != 0;
	}

	static bool MergeRecordIntoLeaf(PrefabInstanceRecord* record, SceneDocument* leafDoc);

	Guid SceneSystem::SavePrefab(Handle<SceneObject> rootHandle, const Path& path) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		SLT_CORE_ASSERT_MSG(IsStructuralMutationLegal(), "SavePrefab is illegal inside lifecycle hooks");
		SystemState& state = GetState();
		SceneObject* root = rootHandle.Get();
		if (!state.initialized || !IsStructuralMutationLegal() || !root || root->IsPendingDestroy()) {
			return Guid{};
		}
		Scene* scene = SceneInternalAccess::SceneOf(*root);
		if (!scene) {
			return Guid{};
		}
		if (IsPrefabLinked(rootHandle)) {
			SLT_LOG_WARN("Scene", "SavePrefab: '{}' is already prefab-linked", root->name);
			return Guid{};
		}
		if (PathHoldsAModel(path, "SavePrefab")) {
			return Guid{};
		}
		const Guid existing = AssetDatabase::LookupGuid(path);
		if (SceneObject* inside = existing.IsValid() ? FindInstanceUsing(*root, existing) : nullptr) {
			SLT_LOG_WARN("Scene", "SavePrefab: '{}' would contain itself. Remove '{}' (or save to another file)", path.ToString(), inside->name);
			return Guid{};
		}

		RefreshOverridesBelow(*root);
		RowMap map;
		SceneDocument* document = NewDocument(root->name, false);
		document->isPrefab = true;
		RowMapper{map, document->nextLocalId}(*root);
		{
			ScopedHandleResolver scope({&PrefabRowToGuid, nullptr, &map});
			EmitSubtree(*document, map, *root, 0);
		}
		ReportPreservedRows(*document, root->name);
		const bool replaces = existing.IsValid() && AssetDatabase::FindLoadedByGuid(existing);
		PrefabAsset* leafAsset = WriteAndLoadPrefab(document, path);
		if (!leafAsset) {
			return Guid{};
		}
		const Guid guid = leafAsset->assetId;

		ComposeContext ctx;
		ctx.prefabs.push_back(guid);
		PrefabInstanceRecord* record = CreateRecord(ctx, *scene, *root, guid, leafAsset, 0);
		PrefabRowAdopter{map, guid, *record}.AdoptPlain(*root, RowDomain{});

		if (RecordInstanceOverridesInternal(*record) && (replaces || !record->liveOverrides.properties.empty())) {
			MergeRecordIntoLeaf(record, leafAsset->_fragment);
			RecordInstanceOverridesInternal(*record);
		}
		return guid;
	}

	namespace {

		u64 FoldSegment(u64 key, StringHash segment) {
			return FoldRef(key, Guid{segment.GetValue(), 0}, 0);
		}

		u64 PropertyKey(const PropertyOverrideOp& op) {
			u64 key = FoldPath(0, op.target);
			for (StringHash segment : op.fieldPath) {
				key = FoldSegment(key, segment);
			}
			return key;
		}

		// u32 at list's path = new length
		void DropCutElements(Vector<PropertyOverrideOp>& properties, const Vector<PropertyOverrideOp>& applied) {
			std::unordered_map<u64, u64> lengths;
			for (const PropertyOverrideOp& op : applied) {
				if (const u32* length = op.value.direct.TryGet<u32>()) {
					lengths[PropertyKey(op)] = *length;
				}
			}
			if (lengths.empty()) {
				return;
			}
			std::erase_if(properties, [&lengths](const PropertyOverrideOp& op) {
				u64 key = FoldPath(0, op.target);
				for (size_t i = 0; i + 1 < op.fieldPath.size(); ++i) {
					key = FoldSegment(key, op.fieldPath[i]);
					auto length = lengths.find(key);
					if (length != lengths.end() && op.fieldPath[i + 1].GetValue() >= length->second) {
						return true;
					}
				}
				return false;
			});
		}

	} // anonymous namespace

	static void WriteAdditions(PrefabInstanceRecord& record, SceneDocument& document, const Guid& file) {
		const OverrideLayer added = record.liveOverrides;
		RowMap map;
		ForEachAddition(added, RowMapper{map, document.nextLocalId});
		{
			ScopedHandleResolver scope({&PrefabRowToGuid, nullptr, &map});
			for (const AddedObjectOp& op : added.addedObjects) {
				SceneObject* liveRoot = op.liveRoot.Get();
				AddedObjectOp fileOp;
				fileOp.parent = op.parent;
				fileOp.insertIndex = op.insertIndex;
				fileOp.rootRowId = liveRoot ? EmitSubtree(document, map, *liveRoot, 0) : 0;
				if (fileOp.rootRowId != 0) {
					document.prefabOverrides.addedObjects.push_back(std::move(fileOp));
				}
			}
			for (const AddedComponentOp& op : added.addedComponents) {
				Component* component = op.liveComponent.Get();
				if (!component || component->IsPendingDestroy()) {
					continue;
				}
				AddedComponentOp fileOp;
				fileOp.owner = op.owner;
				fileOp.componentRowId = map.objects.at(component->GetInstanceId()).id;
				document.looseComponents.push_back(
					BuildComponentRow(document, *component, SlotTypeOf(*component), fileOp.componentRowId));
				document.prefabOverrides.addedComponents.push_back(std::move(fileOp));
			}
		}
		PrefabRowAdopter adopter{map, file, record};
		ForEachAddition(added, [&adopter](auto& row) { adopter.Adopt(row, RowDomain{}); });
	}

	static bool MergeRecordIntoLeaf(PrefabInstanceRecord* record, SceneDocument* leafDoc) {
		PrefabAsset* leaf = record->asset;

		if (leaf && leaf->GetKind() == PrefabKind::Model) {
			SLT_LOG_WARN("Scene", "'{}' is a model prefab, rebuilt from its source file on every import. Override on the instance (or make a Prefab Variant)", leaf->virtualPath);
			return false;
		}
		for (const AddedObjectOp& op : record->liveOverrides.addedObjects) {
			SceneObject* added = op.liveRoot.Get();
			if (const SceneObject* inside = added ? FindInstanceUsing(*added, leaf->assetId) : nullptr) {
				SLT_LOG_ERROR("Scene", "'{}' would contain itself. Remove '{}' from it", leaf->virtualPath, inside->name);
				return false;
			}
		}

		leafDoc->isPrefab = true;
		if (!record->liveOverrides.addedObjects.empty() || !record->liveOverrides.addedComponents.empty()) {
			WriteAdditions(*record, *leafDoc, leaf->assetId);
			RecordInstanceOverridesInternal(*record);
		}
		const OverrideLayer applied = record->liveOverrides;
		OverrideLayer& target = leafDoc->prefabOverrides;

		DropCutElements(target.properties, applied.properties);
		std::unordered_map<u64, u64> slots;
		for (size_t i = 0; i < target.properties.size(); ++i) {
			slots[PropertyKey(target.properties[i])] = i;
		}
		for (const PropertyOverrideOp& op : applied.properties) {
			const u64 key = PropertyKey(op);
			if (slots.contains(key)) {
				target.properties[slots[key]] = op;
			} else {
				slots[key] = target.properties.size();
				target.properties.push_back(op);
			}
			PropertyOverrideOp& promoted = target.properties[slots[key]];
			if (promoted.value.liveTarget.GetInstanceId() != 0) {
				SLT_LOG_WARN("Scene", "an override pointing at a scene object can't be applied to a prefab (field written null in '{}')",
							 leaf ? leaf->virtualPath : str("<prefab>"));
				promoted.value.liveTarget = Handle<Object>();
				promoted.value.handleGuid = Guid{};
			}
		}
		for (const RemovedObjectOp& op : applied.removedObjects) {
			target.removedObjects.push_back(op);
		}
		for (const RemovedComponentOp& op : applied.removedComponents) {
			target.removedComponents.push_back(op);
		}
		OverrideLayer links;
		for (const PropertyOverrideOp& op : applied.properties) {
			if (op.value.liveTarget.GetInstanceId() != 0) {
				links.properties.push_back(op);
			}
		}
		record->liveOverrides = std::move(links);

		AssetDatabase::SaveAsset(leaf);
		SceneSystem::NotifyPrefabChanged(leaf->assetId);
		return true;
	}

	bool SceneSystem::ApplyInstanceOverridesToBase(Handle<SceneObject> instanceRootHandle) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		SLT_CORE_ASSERT_MSG(IsStructuralMutationLegal(), "ApplyInstanceOverridesToBase is illegal inside lifecycle hooks");
		SystemState& state = GetState();
		SceneObject* instanceRoot = instanceRootHandle.Get();
		if (!state.initialized || !IsStructuralMutationLegal() || !instanceRoot) {
			return false;
		}
		PrefabInstanceRecord* record = FindInstanceRecord(*instanceRoot);
		if (!record || !record->asset || !record->asset->_fragment) {
			return false;
		}

		RefreshAllOverrides();
		if (!MergeRecordIntoLeaf(record, record->asset->_fragment)) {
			return false;
		}
		RecordInstanceOverridesInternal(*record);
		return true;
	}

	bool SceneSystem::ApplyDetachedToPrefab(Handle<SceneObject> rootHandle, const Guid& prefabId) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		SLT_CORE_ASSERT_MSG(IsStructuralMutationLegal(), "ApplyDetachedToPrefab is illegal inside lifecycle hooks");
		SystemState& state = GetState();
		SceneObject* root = rootHandle.Get();
		if (!state.initialized || !IsStructuralMutationLegal() || !root || !prefabId.IsValid()) {
			return false;
		}
		if (SceneInternalAccess::SceneOf(*root) != nullptr || SceneInternalAccess::ParentOf(*root) != nullptr) {
			SLT_LOG_WARN("Scene", "ApplyDetachedToPrefab on an object that belongs to a scene. Use ApplyInstanceOverridesToBase");
			return false;
		}

		Asset* asset = AssetDatabase::LoadAssetByGuid(prefabId);
		PrefabAsset* leaf = asset && TypeRegistry::IsDerivedFrom(asset->GetType(), PrefabAsset::GetReflectType())
								? static_cast<PrefabAsset*>(asset)
								: nullptr;
		if (!leaf || !leaf->_fragment) {
			if (asset) {
				AssetDatabase::UnloadAsset(asset);
			}
			return false;
		}

		RefreshAllOverrides();
		PrefabInstanceRecord record;
		record.prefabGuid = prefabId;
		record.root = rootHandle;
		record.asset = leaf;
		CollectGraphCorrespondence(*root, record);

		if (!RecordInstanceOverridesInternal(record)) {
			AssetDatabase::UnloadAsset(leaf);
			return false;
		}
		bool merged = MergeRecordIntoLeaf(&record, leaf->_fragment);
		if (merged) {
			RecordInstanceOverridesInternal(record);
		}
		AssetDatabase::UnloadAsset(leaf);
		return merged;
	}

	Guid SceneSystem::CreatePrefabVariant(const Guid& basePrefab, const Path& path) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		if (!GetState().initialized || !basePrefab.IsValid() || path.ToString().empty()) {
			return Guid{};
		}
		std::vector<Guid> used;
		CollectPrefabs(basePrefab, used);
		if (used.empty()) {
			SLT_LOG_WARN("Scene", "CreatePrefabVariant: {} isn't a loadable prefab", basePrefab);
			return Guid{};
		}
		if (std::find(used.begin(), used.end(), AssetDatabase::LookupGuid(path)) != used.end()) {
			SLT_LOG_WARN("Scene", "CreatePrefabVariant: the base already uses '{}'. Save to another file", path.ToString());
			return Guid{};
		}
		if (PathHoldsAModel(path, "CreatePrefabVariant")) {
			return Guid{};
		}
		PrefabAsset* variant = WriteAndLoadPrefab(BuildVariantDocument(basePrefab, path), path);
		if (!variant) {
			return Guid{};
		}
		const Guid guid = variant->assetId;
		NotifyPrefabChanged(guid);
		AssetDatabase::UnloadAsset(variant);
		return guid;
	}

	Guid SceneSystem::SavePrefabVariant(Handle<SceneObject> rootHandle, const Path& path) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		SLT_CORE_ASSERT_MSG(IsStructuralMutationLegal(), "SavePrefabVariant is illegal inside lifecycle hooks");
		SystemState& state = GetState();
		SceneObject* root = rootHandle.Get();
		if (!state.initialized || !IsStructuralMutationLegal() || !root || root->IsPendingDestroy() || path.ToString().empty()) {
			return Guid{};
		}
		PrefabInstanceRecord* record = FindInstanceRecord(*root);
		if (!record || !record->asset || !record->asset->_fragment) {
			SLT_LOG_WARN("Scene", "SavePrefabVariant: '{}' isn't a prefab instance root", root->name);
			return Guid{};
		}
		if (Guid existing = AssetDatabase::LookupGuid(path); existing.IsValid() && FindInstanceUsing(*root, existing)) {
			SLT_LOG_WARN("Scene", "SavePrefabVariant: the instance already uses '{}'. Save to another file", path.ToString());
			return Guid{};
		}
		if (PathHoldsAModel(path, "SavePrefabVariant")) {
			return Guid{};
		}

		// captured before the record is repointed
		if (!RecordInstanceOverridesInternal(*record)) {
			return Guid{};
		}
		RefreshOverridesBelow(*root);

		PrefabAsset* variant = WriteAndLoadPrefab(BuildVariantDocument(record->prefabGuid, path), path);
		if (!variant) {
			return Guid{};
		}
		const Guid guid = variant->assetId;
		AssetDatabase::UnloadAsset(record->asset);
		record->asset = variant;
		record->prefabGuid = guid;

		if (!MergeRecordIntoLeaf(record, variant->_fragment)) {
			SLT_LOG_ERROR("Scene", "SavePrefabVariant: '{}' was written but the instance's overrides didn't merge into it", path.ToString());
			return guid;
		}
		RecordInstanceOverridesInternal(*record);
		return guid;
	}

	bool SceneSystem::RevertInstanceOverrides(Handle<SceneObject> instanceRootHandle) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		SLT_CORE_ASSERT_MSG(IsStructuralMutationLegal(), "RevertInstanceOverrides is illegal inside lifecycle hooks");
		SceneObject* instanceRoot = instanceRootHandle.Get();
		if (!GetState().initialized || !IsStructuralMutationLegal() || !instanceRoot) {
			return false;
		}
		Scene* scene = SceneInternalAccess::SceneOf(*instanceRoot);
		PrefabInstanceRecord* record = FindInstanceRecord(*instanceRoot);
		if (!record) {
			return false;
		}
		record->liveOverrides = OverrideLayer{};
		RemergeRecord(*scene, SceneInternalAccess::PrefabRecordOf(*instanceRoot));
		return true;
	}

	bool SceneSystem::DiffPrefabInstance(Handle<SceneObject> rootHandle, PrefabInstanceDiff& out, const Guid& against) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		out = PrefabInstanceDiff{};
		SceneObject* root = rootHandle.Get();
		if (!GetState().initialized || !root || root->IsPendingDestroy()) {
			return false;
		}
		Scene* scene = SceneInternalAccess::SceneOf(*root);
		if (PrefabInstanceRecord* record = FindInstanceRecord(*root)) {
			Guid staging = against.IsValid() ? against : record->prefabGuid;
			if (against.IsValid() && against != record->prefabGuid) {
				bool inChain = false;
				for (const Guid& chainGuid : record->chainGuids) {
					inChain = inChain || chainGuid == against;
				}
				if (!inChain) {
					SLT_LOG_WARN("Scene", "DiffPrefabInstance: {} isn't in the instance's prefab chain", against);
					return false;
				}
			}
			OverrideLayer layer;
			return DiffInstanceInternal(*record, staging, layer, &out);
		}
		if (scene || SceneInternalAccess::ParentOf(*root) != nullptr || !against.IsValid()) {
			return false;
		}
		PrefabInstanceRecord record;
		record.prefabGuid = against;
		record.root = rootHandle;
		CollectGraphCorrespondence(*root, record);
		OverrideLayer layer;
		return DiffInstanceInternal(record, against, layer, &out);
	}

	bool SceneSystem::RevertInstanceOverrides(Handle<SceneObject> instanceRootHandle, std::span<const PrefabTargetPath> rows) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		SLT_CORE_ASSERT_MSG(IsStructuralMutationLegal(), "RevertInstanceOverrides is illegal inside lifecycle hooks");
		SceneObject* instanceRoot = instanceRootHandle.Get();
		if (!GetState().initialized || !IsStructuralMutationLegal() || !instanceRoot) {
			return false;
		}
		Scene* scene = SceneInternalAccess::SceneOf(*instanceRoot);
		PrefabInstanceRecord* record = FindInstanceRecord(*instanceRoot);
		if (!record) {
			return false;
		}
		if (!RecordInstanceOverridesInternal(*record)) {
			return false;
		}
		auto named = [rows](const PrefabTargetPath& path) {
			for (const PrefabTargetPath& row : rows) {
				if (SamePath(row, path)) {
					return true;
				}
			}
			return false;
		};
		OverrideLayer& live = record->liveOverrides;
		std::erase_if(live.properties, [&named](const PropertyOverrideOp& op) { return named(op.target); });
		std::erase_if(live.removedComponents, [&named](const RemovedComponentOp& op) { return named(op.target); });
		std::erase_if(live.removedObjects, [&named](const RemovedObjectOp& op) { return named(op.target); });
		RemergeRecord(*scene, SceneInternalAccess::PrefabRecordOf(*instanceRoot));
		return true;
	}

	u32 SceneSystem::GetPrefabEpoch() {
		return GetState().prefabEpoch;
	}

	void SceneSystem::NotifyPrefabChanged(const Guid& prefabId) {
		SLT_SCENE_ASSERT_MAIN_THREAD();
		SystemState& state = GetState();
		if (!state.initialized || !prefabId.IsValid()) {
			return;
		}
		++state.prefabEpoch;
		for (const Handle<Scene>& sceneHandle : state.allScenes) {
			Scene* scene = sceneHandle.Get();
			if (!scene) {
				continue;
			}
			Vector<PrefabInstanceRecord*>& records = SceneInternalAccess::InstancesOf(*scene);
			size_t count = records.size();
			for (size_t i = 0; i < count; ++i) {
				PrefabInstanceRecord* record = records[i];
				if (!record) {
					continue;
				}
				bool affected = record->prefabGuid == prefabId;
				for (const Guid& chainGuid : record->chainGuids) {
					affected = affected || chainGuid == prefabId;
				}
				if (affected) {
					RemergeRecord(*scene, static_cast<u32>(i + 1));
				}
			}
		}
	}

} // namespace Shalltear

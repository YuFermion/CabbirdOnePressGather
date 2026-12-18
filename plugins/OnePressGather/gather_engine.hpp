#pragma once

#include "il2cpp_runtime.hpp"
#include "settings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace one_press_gather {

enum class GatherKind : std::uint8_t {
    None = 0,
    Direct = 1,
    Attack = 2,
    Tool = 3,
    LooseDrop = 4
};

struct InterceptedTarget {
    std::int32_t mapId{};
    std::int32_t sid{};
    bool hasRealMapId{};
    rt::Vec3 position{};
    std::int32_t tool{-1};
    std::int32_t toolConfig{};
    std::int32_t steps{3};
};

enum class ClickDecision : std::uint8_t {
    PassThroughOther = 0,
    PassThroughGather = 1,
    InterceptTool = 2
};

struct ClickInspection {
    ClickDecision decision{ClickDecision::PassThroughOther};
    std::int32_t sid{};
    InterceptedTarget target{};
};

class GatherEngine final {
public:
    static constexpr const char* kWorld = "Lens.Gameplay.Modules.Azur.AzurWorld";
    static constexpr const char* kScene = "Azur.Gameplay.World.Service.SceneService";
    static constexpr const char* kMap = "Azur.Gameplay.World.Service.Map.MapService";
    static constexpr const char* kWorldMapMgr = "Azur.Gameplay.World.WorldMapMgr";
    static constexpr const char* kWorldUnitMgr = "Azur.Gameplay.Units.WorldUnitMgr";
    static constexpr const char* kWorldInstance = "Azur.Gameplay.Units.World.WorldInstance";
    static constexpr const char* kInteractMgr = "Azur.Gameplay.World.WorldInteract.WorldInteractManager";
    static constexpr const char* kInteractObj = "Azur.Gameplay.World.WorldInteract.WorldInteractObject";
    static constexpr const char* kInteractHost = "Azur.Gameplay.World.WorldInteract.WorldInteractHost";
    static constexpr const char* kInteractAction = "Azur.Gameplay.World.WorldInteract.WorldInteractActionBase";
    static constexpr const char* kInteractData = "Azur.Gameplay.World.WorldInteract.WorldInteractData";
    static constexpr const char* kInteractType = "Azur.Gameplay.World.WorldInteract.InteractType";
    static constexpr const char* kInvoker = "Azur.Gameplay.World.WorldInteract.WorldInteractActionInvoker";
    static constexpr const char* kPlayerStatus = "Azur.Gameplay.World.WorldInteract.PlayerInteractStatus";
    static constexpr const char* kInteractReason =
        "Azur.Gameplay.World.WorldInteract.WorldInteractActionInvoker.InteractReason";
    static constexpr const char* kObjectType = "Lens.Gameplay.Modules.Azur.EWorldObjectType";
    static constexpr const char* kWireInteractType = "Protocal.Cs.WorldObjInteractType";
    static constexpr const char* kEntityMgr = "Lens.Gameplay.Modules.BigWorld.EntityManager";
    static constexpr const char* kBattleMgr = "Lens.Gameplay.Modules.BigWorld.BattleManager";
    static constexpr const char* kEntityHandle = "Lens.Gameplay.Modules.BigWorld.EntityHandle";
    static constexpr const char* kEntity = "Lens.Gameplay.Modules.BigWorld.Entity";
    static constexpr const char* kBaseData = "Lens.Gameplay.Modules.BigWorld.BaseData";
    static constexpr const char* kItemEntity = "Lens.Gameplay.Modules.BigWorld.ItemEntity";
    static constexpr const char* kWorldEntity = "Lens.Gameplay.Modules.BigWorld.WorldEntity";
    static constexpr const char* kBreakableUnit = "Azur.Gameplay.Units.World.BreakableItem";
    static constexpr const char* kWorldUnit = "Azur.Gameplay.Units.World.WorldUnit";
    static constexpr const char* kToolStore = "Lens.Gameplay.UI.CollectionToolStore";
    static constexpr const char* kToolTable = "Azur.Gameplay.Table.TDCollectionToolTable";
    static constexpr const char* kToolRow = "Azur.Gameplay.Table.TDCollectionTool";
    static constexpr const char* kSimpleCollection = "Azur.Gameplay.World.WorldInteract.SimpleCollectionAction";
    static constexpr const char* kDefaultInteract = "Azur.Gameplay.World.WorldInteract.DefaultWorldInteractAction";
    static constexpr const char* kAstraxiomAction = "Azur.Gameplay.World.WorldInteract.PickupAstraxiomAction";
    static constexpr const char* kBookAction = "Azur.Gameplay.World.WorldInteract.PickUpBookAction";

    static constexpr double kNativePromptRadiusSq = 4.5 * 4.5;
    static constexpr double kBurstWindowSeconds = 0.15;
    static constexpr double kAutoGatherIntervalSeconds = 0.20;

    // Read-only inspection called from the optional TryTriggerButtonClick detour.
    // Never sends network packets or invokes interactive actions recursively.
    ClickInspection InspectButtonClick(const CabbirdIl2CppApiV2& api, rt::Object* manager, std::int32_t sid,
                                       const Settings& settings) noexcept {
        ClickInspection result{};
        result.sid = sid;
        try {
            if (!manager || sid <= 0) return result;
            rt::Runtime r(api, &cache_);
            auto* dict = r.Ref(
                manager, "m_AllWorldInteracts",
                "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.World.WorldInteract.WorldInteractObject>");
            if (!dict) return result;

            auto* obj = LookupInteractBySid(r, dict, sid);
            if (!obj) return result;

            auto* action = r.Invoke(r.Method(kInteractObj, "GetAction", kInteractAction), obj);
            if (!action) return result;
            const auto actionName = r.TypeName(action);

            if (actionName == kSimpleCollection || actionName == kAstraxiomAction || actionName == kBookAction) {
                result.decision = ClickDecision::PassThroughGather;
                return result;
            }

            if (!actionName.ends_with(".HitCollectionAction")) {
                result.decision = ClickDecision::PassThroughOther;
                return result;
            }

            // Type 3 (pickaxe/axe) prompt pressed!
            if (!settings.enabled || !settings.includeType3Tool || !settings.interceptNativePrompt) {
                result.decision = ClickDecision::PassThroughGather;
                return result;
            }

            // Do not intercept if the game's own swing animation is already in progress.
            if (r.Read<std::int32_t>(action, "m_InteractAnimProcessID", "System.Int32") != -1) {
                result.decision = ClickDecision::PassThroughGather;
                return result;
            }

            const auto resolved = ResolveInteractMapId(r, obj, sid);
            const auto pos = TryReadInteractPos(r, obj);
            const std::int32_t realMapId = resolved.realMapId ? resolved.id : 0;
            if (!pos || TargetKey(realMapId, sid, resolved.realMapId) == 0) {
                result.decision = ClickDecision::PassThroughGather;
                return result;
            }

            // Confirm a live BreakableItem with SetDamageRecord or OnDamageToDestroy exists before swallowing click.
            if (!HasBreakableTarget(r, action, realMapId, sid)) {
                result.decision = ClickDecision::PassThroughGather;
                return result;
            }

            auto* world = r.Invoke(r.Method(kWorld, "get_Instance", kWorld, {}, true));
            const auto city = world ? r.PropertyValue<std::int32_t>(world, "CurWorldId") : 0;
            auto* service = r.Invoke(r.Method(kWorld, "get_service", kScene, {}, true));
            auto* map = service ? r.Ref(service, "map", kMap) : nullptr;

            std::int32_t tool = ReadActionToolType(r, action);
            std::int32_t steps = 3;
            if (map && city > 0 && realMapId > 0) {
                if (const auto meta = ResolveBreakMetaForObject(r, map, city, realMapId)) {
                    if (tool <= 0) tool = meta->tool;
                    steps = meta->steps;
                }
            }

            std::int32_t toolConfig = 0;
            const auto tools = ReadBestTools(r);
            if (tool > 0) {
                toolConfig = (tool >= 1 && tool <= 2 && tools.known)
                                 ? tools.ids[static_cast<std::size_t>(tool)]
                                 : 0;
                if (toolConfig <= 0) {
                    toolConfig = ReadBestToolConfig(r, tool, action);
                }
                // If the player lacks the required pickaxe/axe, let the game show its own tip.
                if (tools.known && toolConfig <= 0) {
                    result.decision = ClickDecision::PassThroughGather;
                    return result;
                }
            } else if (tools.known && tools.ids[1] <= 0 && tools.ids[2] <= 0) {
                result.decision = ClickDecision::PassThroughGather;
                return result;
            }

            result.decision = ClickDecision::InterceptTool;
            result.target = {realMapId, sid, resolved.realMapId, *pos, tool, toolConfig, steps};
            return result;
        } catch (...) {
            result.decision = ClickDecision::PassThroughOther;
            return result;
        }
    }

    // Per-frame Game tick: advances incremental scene scan, drives pending native multi-hit tasks,
    // and dispatches queued intercepts or gather-key presses.
    void Tick(const CabbirdIl2CppApiV2& api, const CabbirdUnityPlayerSnapshotV1& player,
              const Settings& settings, bool gatherKeyPressed, bool nativeGatherTriggered,
              const std::vector<InterceptedTarget>& intercepted, std::int32_t skipNativeSid,
              bool nativeNonGatherJustRan, std::string& outWarning) {
        if (!PlayerValid(player)) return;
        if (!settings.enabled && intercepted.empty() && activeReplies_.empty() && pendingNativeHits_.empty()) {
            return;
        }

        rt::Runtime r(api, &cache_);
        if (!WorldReady(r)) return;

        auto* world = r.Invoke(r.Method(kWorld, "get_Instance", kWorld, {}, true));
        auto* service = r.Invoke(r.Method(kWorld, "get_service", kScene, {}, true));
        auto* map = service ? r.Ref(service, "map", kMap) : nullptr;
        if (!world || !map) return;

        const auto city = r.PropertyValue<std::int32_t>(world, "CurWorldId");
        if (city <= 0) return;

        const double now = GameTime(r);
        if (city != city_ || now < lastTime_) {
            ResetScene(r);
            city_ = city;
        }
        lastTime_ = now;

        BindEnums(r);
        PruneCooldowns(now);
        PollReplies(r, now);
        StepSceneScan(r, map, city, now);
        StepPendingNativeHits(r, map, now);

        const rt::Vec3 playerPos{
            static_cast<float>(player.position[0]),
            static_cast<float>(player.position[1]),
            static_cast<float>(player.position[2])};

        const bool withinBurst = lastBurstAt_ >= 0.0 && (now - lastBurstAt_) < kBurstWindowSeconds;
        if (!withinBurst) {
            lastBurstDispatched_ = 0u;
            lastBurstSwept_ = false;
        }

        const std::size_t budget =
            settings.gatherAllInRange ? static_cast<std::size_t>(settings.maxPerPress) : 1u;

        // 1. Dispatch any Type 3 targets intercepted by the TryTriggerButtonClick hook.
        std::size_t interceptedDispatched{};
        if (settings.enabled && settings.includeType3Tool) {
            for (const auto& target : intercepted) {
                if (DispatchInterceptedTool(r, map, target, settings, now, outWarning)) {
                    ++interceptedDispatched;
                }
            }
        }
        if (interceptedDispatched > 0u) {
            if (!withinBurst) {
                lastBurstAt_ = now;
                lastBurstDispatched_ = 0u;
                lastBurstSwept_ = false;
            }
            lastBurstDispatched_ += interceptedDispatched;
            nextAutoGatherAt_ = std::max(nextAutoGatherAt_, now + kAutoGatherIntervalSeconds);
        }

        // If vanilla F natively handled a close gather target (PassThroughGather), count it toward the burst.
        const bool nativePassThroughGather = nativeGatherTriggered && intercepted.empty();
        if (nativePassThroughGather && settings.enabled) {
            if (!withinBurst) {
                lastBurstAt_ = now;
                lastBurstDispatched_ = 0u;
                lastBurstSwept_ = false;
            }
            if (lastBurstDispatched_ == 0u) {
                lastBurstDispatched_ = 1u;
            }
            nextAutoGatherAt_ = std::max(nextAutoGatherAt_, now + kAutoGatherIntervalSeconds);
        }

        // 2. Decide whether to scan and dispatch targets in range.
        // Manual sweep runs on explicit hotkey press, or when a native gather fired and gatherAllInRange is enabled
        // so adjacent-frame ordering between the hotkey callback and TryTriggerButtonClick never drops a sweep.
        // Pass-by auto-gather runs on a light throttle whenever enabled and no manual sweep is already running.
        const bool manualSweep =
            settings.enabled && (gatherKeyPressed || (nativeGatherTriggered && settings.gatherAllInRange != 0));
        const bool autoPassSweep =
            settings.enabled && !manualSweep && settings.autoGatherOnPassBy != 0 && now >= nextAutoGatherAt_;
        if (!manualSweep && !autoPassSweep) return;

        const bool burstActiveNow =
            manualSweep && lastBurstAt_ >= 0.0 && (now - lastBurstAt_) < kBurstWindowSeconds;
        if (burstActiveNow) {
            if (lastBurstSwept_) return;
            if (!settings.gatherAllInRange && lastBurstDispatched_ >= 1u) return;
            if (lastBurstDispatched_ >= budget) return;
        }

        nextAutoGatherAt_ = now + kAutoGatherIntervalSeconds;

        const auto interactScan = ScanInteracts(r, playerPos, settings.gatherRange);
        if (manualSweep) {
            const bool otherPromptCloser =
                interactScan.hasNativeOtherPrompt &&
                interactScan.minOtherPromptDistSq < interactScan.minGatherPromptDistSq;
            if (settings.yieldToOtherPrompts && !nativeGatherTriggered &&
                (nativeNonGatherJustRan || otherPromptCloser)) {
                return;
            }
        } else if (settings.yieldToOtherPrompts && nativeNonGatherJustRan) {
            return;
        }

        std::vector<Candidate> candidates;
        CollectCandidates(r, map, playerPos, settings, now, interactScan, skipNativeSid, candidates);

        const std::size_t remainingBudget =
            burstActiveNow ? (budget > lastBurstDispatched_ ? budget - lastBurstDispatched_ : 0u) : budget;
        if (remainingBudget == 0u) return;

        std::size_t dispatched{};
        if (!candidates.empty()) {
            bool yieldedOneNativeDirect = false;
            const auto tools = ReadBestTools(r);
            const auto nativeState = ReadNativeInteractState(r);

            for (const auto& candidate : candidates) {
                if (dispatched >= remainingBudget) break;
                // If the player pressed the vanilla F key while a native Type 1 prompt is already active
                // and TryTriggerButtonClick has not yet reported skipNativeSid on this tick, yield at most
                // ONE closest native Direct prompt to the game so we do not duplicate that single click.
                if (manualSweep && candidate.kind == GatherKind::Direct && candidate.hasNativePrompt &&
                    candidate.distanceSq <= kNativePromptRadiusSq && settings.gatherKey == kDefaultGatherKey &&
                    skipNativeSid == 0 && !yieldedOneNativeDirect) {
                    yieldedOneNativeDirect = true;
                    ++dispatched;
                    continue;
                }
                if (ExecuteCandidate(r, map, candidate, tools, nativeState, now, outWarning)) {
                    ++dispatched;
                }
            }
        }

        if (manualSweep) {
            if (!burstActiveNow) {
                lastBurstAt_ = now;
                lastBurstDispatched_ = dispatched;
            } else {
                lastBurstDispatched_ += dispatched;
            }
            lastBurstSwept_ = true;
        }
    }

    // Must be called from the Game stop cleanup callback before Unload.
    void CleanupGame(const CabbirdIl2CppApiV2& api) noexcept {
        try {
            rt::Runtime r(api, &cache_);
            ResetScene(r);
        } catch (...) {}
        cache_.Clear();
        spawnerMeta_.clear();
        toolDamageCache_.clear();
        enumsBound_ = false;
        city_ = 0;
    }

    // Lifecycle fallback in case Game stop cleanup did not run.
    bool ReleaseHandlesLifecycle(const CabbirdIl2CppServiceV2* il2cpp) noexcept {
        bool ok = true;
        for (auto& req : activeReplies_) {
            if (req && !req->inbox.Release(il2cpp)) ok = false;
        }
        activeReplies_.clear();
        pendingNativeHits_.clear();
        return ok;
    }

private:
    struct BreakMeta {
        std::int32_t tool{};
        std::int32_t steps{1};
    };

    struct ResolvedMapId {
        std::int32_t id{};
        bool realMapId{};
    };

    struct BestTools {
        bool known{};
        std::array<std::int32_t, 3> ids{};
    };

    struct NativeInteractState {
        std::int32_t playerStatus{};
        bool battle{};
        bool valid{};
    };

    enum class HitResult : std::uint8_t {
        Delivered = 0,
        Busy = 1,
        NotFound = 2,
        Completed = 3
    };

    struct DirectNode {
        std::int32_t id{};
        rt::Vec3 position{};
        bool dynamic{};
    };

    struct BreakableNode {
        std::int32_t id{};
        rt::Vec3 position{};
        std::int32_t tool{};
        std::int32_t steps{1};
        bool playable{};
    };

    struct InteractEntry {
        std::int32_t sid{};
        std::int32_t mapId{};
        bool hasRealMapId{};
        rt::Vec3 position{};
        GatherKind kind{GatherKind::None};
        bool canTrigger{};
        bool animBusy{};
        std::int32_t toolTypeId{-1};
    };

    struct InteractScan {
        bool hasNativeOtherPrompt{};
        double minOtherPromptDistSq{std::numeric_limits<double>::infinity()};
        double minGatherPromptDistSq{std::numeric_limits<double>::infinity()};
        std::vector<InteractEntry> gatherEntries;
        std::unordered_map<std::int32_t, InteractEntry> byMapId;
    };

    struct Candidate {
        GatherKind kind{GatherKind::None};
        std::int32_t mapId{};
        std::int32_t sid{};
        bool hasRealMapId{};
        std::int32_t entityId{};
        std::int32_t configId{};
        rt::Vec3 position{};
        double distanceSq{};
        std::int32_t tool{-1};
        std::int32_t toolConfig{};
        std::int32_t steps{1};
        bool playable{};
        bool hasNativePrompt{};
        bool dynamic{};
    };

    struct ReplyTask {
        std::int32_t mapId{};
        double sentAt{};
        rt::ReplyInbox inbox;
    };

    struct NativeHitJob {
        std::int32_t key{};
        std::int32_t mapId{};
        std::int32_t sid{};
        bool hasRealMapId{};
        rt::Vec3 position{};
        std::int32_t tool{-1};
        std::int32_t toolConfig{};
        std::int32_t damage{};
        std::int32_t maxHits{16};
        std::int32_t hitsIssued{};
        std::int32_t consecutiveMisses{};
        double nextHitAt{};
        double deadline{};
    };

    struct ScanWork {
        bool active{};
        std::size_t typeIndex{};
        std::size_t idIndex{};
        std::vector<std::int32_t> currentIds;
        std::vector<DirectNode> nextDirect;
        std::vector<BreakableNode> nextBreakable;
        std::set<std::int32_t> seenDirect;
        std::set<std::int32_t> seenBreakable;
    };

    static std::int32_t TargetKey(std::int32_t mapId, std::int32_t sid, bool hasRealMapId) noexcept {
        if (hasRealMapId && mapId > 0) return mapId;
        if (sid > 0) return -sid;
        return mapId;
    }

    static bool PlayerValid(const CabbirdUnityPlayerSnapshotV1& player) noexcept {
        return (player.flags & CABBIRD_UNITY_PLAYER_V1_VALID) != 0u &&
               std::isfinite(player.position[0]) && std::isfinite(player.position[1]) &&
               std::isfinite(player.position[2]);
    }

    static double DistanceSq(const rt::Vec3& a, const rt::Vec3& b) noexcept {
        const double dx = static_cast<double>(a.x) - b.x;
        const double dy = static_cast<double>(a.y) - b.y;
        const double dz = static_cast<double>(a.z) - b.z;
        return dx * dx + dy * dy + dz * dz;
    }

    static int CellCoord(float v) noexcept {
        return static_cast<int>(std::floor(static_cast<double>(v) / 12.0));
    }

    static bool ValidPos(const rt::Vec3& p) noexcept {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
               std::abs(p.x) < 1e8f && std::abs(p.y) < 1e8f && std::abs(p.z) < 1e8f;
    }

    static double GameTime(rt::Runtime& r) {
        const auto value = r.Value<float>(
            r.Invoke(r.Method("UnityEngine.Time", "get_realtimeSinceStartup", "System.Single", {}, true)));
        rt::Require(std::isfinite(value) && value >= 0.0f, "Game time is invalid");
        return static_cast<double>(value);
    }

    static bool WorldReady(rt::Runtime& r) {
        if (const auto* inLoading =
                r.TryMethod("Azur.Gameplay.Flows.GameFlow", "get_inLoading", "System.Boolean", {}, true)) {
            if (r.Value<bool>(r.Invoke(inLoading))) return false;
        }
        auto* world = r.Invoke(r.Method(kWorld, "get_Instance", kWorld, {}, true));
        auto* service = r.Invoke(r.Method(kWorld, "get_service", kScene, {}, true));
        if (!world || !service || !r.PropertyValue<bool>(service, "inScene")) return false;
        auto* map = r.Ref(service, "map", kMap);
        if (!map) return false;
        if (const auto* prepared = r.TryMethod(kMap, "get_IsScenePrepared", "System.Boolean")) {
            if (!r.Value<bool>(r.Invoke(prepared, map))) return false;
        }
        if (const auto* getStory = r.TryMethod(kWorld, "get_StoryMgr", "Lens.Gameplay.Story.StoryManager", {}, true)) {
            if (auto* story = r.Invoke(getStory)) {
                if (const auto* playing = r.TryMethod(r.ClassOf(story), "get_IsPlaying", "System.Boolean")) {
                    if (r.Value<bool>(r.Invoke(playing, story))) return false;
                }
            }
        }
        if (const auto* blocked = r.TryMethod("Lens.Gameplay.Modules.Azur.WorldAdapter", "IsBlockBattleByUI",
                                              "System.Boolean", {}, true)) {
            if (r.Value<bool>(r.Invoke(blocked))) return false;
        }
        return true;
    }

    static rt::Object* TableRow(rt::Runtime& r, const char* owner, const char* rowType, std::int32_t id) {
        if (id <= 0) return nullptr;
        auto current = id;
        auto* row = r.Invoke(r.Method(owner, "GetData", rowType, {"System.Int32"}, true), nullptr, {&current});
        if (!row) return nullptr;
        return r.PropertyValue<std::int32_t>(row, "id") == id ? row : nullptr;
    }

    static std::optional<rt::Vec3> TryReadVector3(const rt::Runtime& r, rt::Object* boxed) noexcept {
        if (!boxed) return std::nullopt;
        try {
            const auto vec = r.Value<rt::Vec3>(boxed, "UnityEngine.Vector3");
            if (!ValidPos(vec)) return std::nullopt;
            return vec;
        } catch (...) {
            return std::nullopt;
        }
    }

    static std::optional<rt::Vec3> TryReadInteractPos(rt::Runtime& r, rt::Object* obj) noexcept {
        if (!obj) return std::nullopt;
        try {
            return TryReadVector3(r, r.Invoke(r.Method(kInteractObj, "GetWorldPosition", "UnityEngine.Vector3"), obj));
        } catch (...) {
            return std::nullopt;
        }
    }

    static ResolvedMapId ResolveInteractMapId(rt::Runtime& r, rt::Object* obj, std::int32_t fallbackSid) noexcept {
        try {
            auto* host = r.Invoke(r.Method(kInteractObj, "get_Host", kInteractHost), obj);
            if (!host) return {fallbackSid, false};

            // Path 1: WorldEntity.GetWorldGuid()
            try {
                if (auto* entity = r.Invoke(r.Method(kInteractHost, "GetWorldEntity", kWorldEntity), host)) {
                    const auto guid = r.Value<std::int32_t>(
                        r.Invoke(r.Method(kWorldEntity, "GetWorldGuid", "System.Int32"), entity));
                    if (guid > 0) return {guid, true};
                }
            } catch (...) {}

            // Path 2: WorldInteractHost.m_Go -> WorldInstance.worldUnitID -> WorldUnitMgr.GetWorldUnit -> WorldMapId
            try {
                if (auto* goField = r.TryField(r.ClassOf(host), "m_Go", "UnityEngine.GameObject")) {
                    if (auto* go = r.Read<rt::Object*>(host, goField)) {
                        if (auto* wiCls = r.TryClass(kWorldInstance)) {
                            const auto* getComp = r.TryMethod(r.ClassOf(go), "GetComponentInParent",
                                                              "UnityEngine.Component",
                                                              {"System.Type", "System.Boolean"});
                            if (getComp) {
                                auto* wiType = r.SystemType(wiCls);
                                bool inactive = true;
                                if (auto* inst = r.Invoke(getComp, go, {wiType, &inactive}); inst && r.Is(inst, wiCls)) {
                                    const auto unitId = r.PropertyValue<std::uint64_t>(inst, "worldUnitID");
                                    if (unitId > 0u) {
                                        if (const auto* getUnitMgr =
                                                r.TryMethod(kWorld, "get_worldUnitMgr", kWorldUnitMgr, {}, true)) {
                                            if (auto* unitMgr = r.Invoke(getUnitMgr)) {
                                                if (const auto* getUnit = r.TryMethod(r.ClassOf(unitMgr),
                                                                                      "GetWorldUnit", kWorldUnit,
                                                                                      {"System.UInt64"})) {
                                                    auto arg = unitId;
                                                    if (auto* unit = r.Invoke(getUnit, unitMgr, {&arg})) {
                                                        const auto mapId =
                                                            r.PropertyValue<std::int32_t>(unit, "WorldMapId");
                                                        if (mapId > 0) return {mapId, true};
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            } catch (...) {}
        } catch (...) {}
        return {fallbackSid, false};
    }

    static rt::Object* LookupInteractBySid(rt::Runtime& r, rt::Object* dict, std::int32_t sid) {
        auto* cls = r.ClassOf(dict);
        const auto* tryGet = r.TryMethod(
            cls, "TryGetValue", "System.Boolean",
            {"System.Int32", "Azur.Gameplay.World.WorldInteract.WorldInteractObject&"});
        if (!tryGet) return nullptr;
        auto key = sid;
        rt::Object* found{};
        if (!r.Value<bool>(r.Invoke(tryGet, dict, {&key, &found}))) return nullptr;
        return found ? r.Keep(found) : nullptr;
    }

    static BestTools ReadBestTools(rt::Runtime& r) noexcept {
        BestTools tools{};
        try {
            const auto* getStore = r.TryMethod(kToolStore, "GetStore", kToolStore, {}, true);
            if (!getStore) return tools;
            auto* store = r.Invoke(getStore);
            if (!store) return tools;
            const auto* getBest =
                r.TryMethod(r.ClassOf(store), "GetBestToolConfigId", "System.Int32", {"System.Int32"});
            if (!getBest) return tools;
            for (std::int32_t tool : {1, 2}) {
                auto arg = tool;
                tools.ids[static_cast<std::size_t>(tool)] =
                    r.Value<std::int32_t>(r.Invoke(getBest, store, {&arg}));
            }
            tools.known = true;
        } catch (...) {}
        return tools;
    }

    static std::int32_t ReadBestToolConfig(rt::Runtime& r, std::int32_t toolTypeId,
                                           rt::Object* action = nullptr) noexcept {
        try {
            const auto* getStore = r.TryMethod(kToolStore, "GetStore", kToolStore, {}, true);
            if (!getStore) return 0;
            auto* store = r.Invoke(getStore);
            if (!store) return 0;

            std::int32_t cfgId = 0;
            if (toolTypeId > 0) {
                if (const auto* getBest =
                        r.TryMethod(r.ClassOf(store), "GetBestToolConfigId", "System.Int32", {"System.Int32"})) {
                    auto arg = toolTypeId;
                    cfgId = r.Value<std::int32_t>(r.Invoke(getBest, store, {&arg}));
                }
            }
            if (cfgId <= 0 && action) {
                if (const auto* tryUsable = r.TryMethod(r.ClassOf(action), "TryGetUsableToolConfigId",
                                                        "System.Boolean", {kToolStore, "System.Int32&"})) {
                    std::int32_t outCfg{};
                    if (r.Value<bool>(r.Invoke(tryUsable, action, {store, &outCfg})) && outCfg > 0) {
                        cfgId = outCfg;
                    }
                }
            }
            return cfgId;
        } catch (...) {
            return 0;
        }
    }

    static std::int32_t ReadActionToolType(rt::Runtime& r, rt::Object* action) noexcept {
        if (!action) return -1;
        try {
            if (auto* f = r.TryField(r.ClassOf(action), "m_ToolTypeId", "System.Int32")) {
                const auto val = r.Read<std::int32_t>(action, f);
                if (val > 0) return val;
            }
        } catch (...) {}
        return -1;
    }

    static std::int32_t ReadActionDamage(rt::Runtime& r, rt::Object* action) noexcept {
        if (!action) return 0;
        try {
            if (auto* f = r.TryField(r.ClassOf(action), "m_Damage", "System.Int32")) {
                const auto val = r.Read<std::int32_t>(action, f);
                if (val > 0) return val;
            }
        } catch (...) {}
        return 0;
    }

    std::int32_t ReadToolDamage(rt::Runtime& r, std::int32_t toolCfgId) noexcept {
        if (toolCfgId <= 0) return 0;
        if (const auto it = toolDamageCache_.find(toolCfgId); it != toolDamageCache_.end()) {
            return it->second;
        }
        try {
            if (auto* row = TableRow(r, kToolTable, kToolRow, toolCfgId)) {
                const auto dmg = r.PropertyValue<std::int32_t>(row, "damage");
                if (dmg > 0) {
                    toolDamageCache_[toolCfgId] = dmg;
                    return dmg;
                }
            }
        } catch (...) {}
        return 0;
    }

    static bool IsUnitComplete(rt::Runtime& r, rt::Object* unit) noexcept {
        if (!unit) return false;
        try {
            if (const auto* getComplete = r.TryMethod(r.ClassOf(unit), "GetStateComplete", "System.Boolean")) {
                if (r.Value<bool>(r.Invoke(getComplete, unit))) return true;
            }
        } catch (...) {}
        return false;
    }

    static std::int32_t TryGetUnitFullHp(rt::Runtime& r, rt::Object* unit) noexcept {
        if (!unit) return 0;
        try {
            if (const auto* getFull = r.TryMethod(r.ClassOf(unit), "GetFullHp", "System.Int32")) {
                const auto hp = r.Value<std::int32_t>(r.Invoke(getFull, unit));
                if (hp > 0) return hp;
            }
        } catch (...) {}
        return 0;
    }

    static std::int32_t ComputeStepDamage(rt::Runtime& r, rt::Object* unit) noexcept {
        if (!unit) return 1;
        try {
            const auto fullHp = TryGetUnitFullHp(r, unit);
            std::int32_t allStep = 1;
            if (const auto* getSteps = r.TryMethod(r.ClassOf(unit), "GetAllStep", "System.Int32")) {
                allStep = std::max<std::int32_t>(1, r.Value<std::int32_t>(r.Invoke(getSteps, unit)));
            }
            if (fullHp > 0) {
                return std::max<std::int32_t>(1, (fullHp + allStep - 1) / allStep);
            }
        } catch (...) {}
        return 1;
    }

    static bool HasBreakableHitMethod(rt::Runtime& r, rt::Object* unit) noexcept {
        if (!unit) return false;
        auto* cls = r.ClassOf(unit);
        return r.TryMethod(cls, "SetDamageRecord", "System.Void",
                           {"UnityEngine.Vector3", "System.Int32", "System.Int32", "System.Int32",
                            kWireInteractType}) != nullptr ||
               r.TryMethod(cls, "OnDamageToDestroy", "System.Void", {"UnityEngine.Vector3"}) != nullptr;
    }

    static NativeInteractState ReadNativeInteractState(rt::Runtime& r) noexcept {
        NativeInteractState state{};
        try {
            const auto* getStatus = r.TryMethod(kInvoker, "GetPlayerStatus", kPlayerStatus, {}, true);
            const auto* getCtrl = r.TryMethod(kEntityMgr, "get_ControllingEntity", kEntityHandle, {}, true);
            const auto* inBattle = r.TryMethod(kBattleMgr, "IsInBattle", "System.Boolean", {kEntityHandle}, true);
            if (!getStatus || !getCtrl || !inBattle) return state;

            state.playerStatus = r.Value<std::int32_t>(r.Invoke(getStatus), kPlayerStatus);
            auto* entity = r.Invoke(getCtrl);
            if (!entity) return state;
            void* arg = entity;
            auto* cls = r.ClassOf(entity);
            if (cls && r.Api().il2cpp_class_is_valuetype(cls)) {
                arg = r.Payload(entity);
            }
            state.battle = r.Value<bool>(r.Invoke(inBattle, nullptr, {arg}));
            state.valid = true;
        } catch (...) {}
        return state;
    }

    static bool IsObjectActive(rt::Runtime& r, rt::Object* map, std::int32_t id) {
        auto arg = id;
        return r.Value<bool>(r.Invoke(r.Method(kMap, "IsObjectActive", "System.Boolean", {"System.Int32"}), map, {&arg}));
    }

    static bool IsObjectComplete(rt::Runtime& r, rt::Object* map, std::int32_t id) {
        auto arg = id;
        return r.Value<bool>(
            r.Invoke(r.Method(kMap, "IsObjectComplete", "System.Boolean", {"System.Int32"}), map, {&arg}));
    }

    static bool IsUnitDisposed(rt::Runtime& r, rt::Object* unit) noexcept {
        if (!unit) return true;
        try {
            if (const auto* isDisp = r.TryMethod(r.ClassOf(unit), "IsDispose", "System.Boolean")) {
                return r.Value<bool>(r.Invoke(isDisp, unit));
            }
        } catch (...) {}
        return false;
    }

    // Read-only check used by InspectButtonClick so we never swallow a click if hitting the unit cannot run.
    static bool HasBreakableTarget(rt::Runtime& r, rt::Object* action, std::int32_t mapId,
                                   std::int32_t sid) noexcept {
        try {
            std::array<std::int32_t, 2> ids{mapId, sid};
            for (const auto candidateId : ids) {
                if (candidateId <= 0) continue;
                for (const char* getter : {"GetBreakableItem", "GetBreakableItemByGuid"}) {
                    const auto* getUnit =
                        r.TryMethod(r.ClassOf(action), getter, kBreakableUnit, {"System.Int32"});
                    if (!getUnit) continue;
                    auto arg = candidateId;
                    auto* unit = r.Invoke(getUnit, action, {&arg});
                    if (!unit || IsUnitDisposed(r, unit)) continue;
                    if (HasBreakableHitMethod(r, unit)) {
                        return true;
                    }
                }
            }
        } catch (...) {}

        if (mapId > 0) {
            try {
                if (auto* mgr = r.Invoke(r.Method(kWorld, "get_WorldMapMgr", kWorldMapMgr, {}, true))) {
                    if (const auto* getUnit =
                            r.TryMethod(r.ClassOf(mgr), "GetWorldMapUnit", kWorldUnit, {"System.Int32"})) {
                        auto arg = mapId;
                        if (auto* unit = r.Invoke(getUnit, mgr, {&arg}); unit && !IsUnitDisposed(r, unit)) {
                            if (HasBreakableHitMethod(r, unit)) {
                                return true;
                            }
                        }
                    }
                }
            } catch (...) {}
        }
        return false;
    }

    void BindEnums(rt::Runtime& r) {
        if (enumsBound_) return;
        objectTypes_.clear();
        for (const char* name : {"Item", "KiboEgg", "Wumi", "BreakableItem", "PlayableBreakableItem"}) {
            if (const auto val = r.TryEnum(kObjectType, name)) {
                objectTypes_.emplace(name, *val);
            }
        }
        interactNormal_ = r.Enum(kWireInteractType, "InteractNormal");
        interactCollectTool_ = r.TryEnum(kWireInteractType, "InteractCollectTool");
        interactAttacked_ = r.Enum(kWireInteractType, "InteractAttacked");
        btnClickReason_ = r.Enum(kInteractReason, "BtnClick");
        interactVoice_ = r.TryEnum(kInteractType, "FoundVoiceOnce");
        interactBook_ = r.TryEnum(kInteractType, "pickUpBook");
        enumsBound_ = true;
    }

    std::optional<BreakMeta> BreakMetaBySpawner(rt::Runtime& r, std::int32_t spawnerId) {
        if (spawnerId <= 0) return std::nullopt;
        if (const auto it = spawnerMeta_.find(spawnerId); it != spawnerMeta_.end()) return it->second;

        auto* spawner = TableRow(r, "Azur.Gameplay.Table.TDWorldSpawnerTable",
                                 "Azur.Gameplay.Table.TDWorldSpawner", spawnerId);
        const auto resId = spawner ? r.PropertyValue<std::int32_t>(spawner, "resourceId") : 0;
        auto* item = TableRow(r, "Azur.Gameplay.Table.TDWorldItemTable", "Azur.Gameplay.Table.TDWorldItem", resId);
        const auto tmplId = item ? r.PropertyValue<std::int32_t>(item, "templateId") : 0;
        auto* tmpl = TableRow(r, "Azur.Gameplay.Table.TDWorldBreakableTemplateTable",
                              "Azur.Gameplay.Table.TDWorldBreakableTemplate", tmplId);
        if (!tmpl) {
            spawnerMeta_[spawnerId] = std::nullopt;
            return std::nullopt;
        }
        auto tool = r.PropertyValue<std::int32_t>(tmpl, "toolTypeID");
        auto steps = r.PropertyValue<float>(tmpl, "allStep");
        const auto overwriteId = r.PropertyValue<std::int32_t>(item, "overwriteId");
        if (overwriteId > 0) {
            if (auto* ov = TableRow(r, "Azur.Gameplay.Table.TDWorldBreakableOverwriteTable",
                                    "Azur.Gameplay.Table.TDWorldBreakableOverwrite", overwriteId)) {
                const auto ovTool = r.PropertyValue<std::int32_t>(ov, "toolTypeID");
                const auto ovSteps = r.PropertyValue<float>(ov, "allStep");
                if (ovTool != 0) tool = ovTool;
                if (ovSteps > 0.0f) steps = ovSteps;
            }
        }
        if (!std::isfinite(steps) || tool < 0 || tool > 2) {
            spawnerMeta_[spawnerId] = std::nullopt;
            return std::nullopt;
        }
        BreakMeta result{tool, static_cast<std::int32_t>(std::clamp(std::floor(steps), 1.0f, 20.0f))};
        spawnerMeta_[spawnerId] = result;
        return result;
    }

    std::optional<BreakMeta> ResolveBreakMetaForObject(rt::Runtime& r, rt::Object* map, std::int32_t city,
                                                       std::int32_t mapId) {
        if (mapId <= 0) return std::nullopt;
        if (const auto it = breakableById_.find(mapId); it != breakableById_.end()) {
            const auto& node = breakableNodes_[it->second];
            return BreakMeta{node.tool, node.steps};
        }
        try {
            auto idArg = mapId;
            auto cityArg = city;
            auto* row = r.Invoke(
                r.Method("Azur.Gameplay.Table.TDWorldmapTable", "GetData", "Azur.Gameplay.Table.TDWorldmap",
                         {"System.Int32", "System.Int32"}, true),
                nullptr, {&idArg, &cityArg});
            std::int32_t spawnerId{};
            if (row && r.PropertyValue<std::int32_t>(row, "id") == mapId &&
                r.PropertyValue<std::int32_t>(row, "cityId") == city) {
                spawnerId = r.PropertyValue<std::int32_t>(row, "spawnerId");
            } else if (const auto* getDyn = r.TryMethod(kMap, "GetDynamicData",
                                                        "Azur.Gameplay.Table.WorldMapObjCfgData", {"System.Int32"})) {
                auto* dyn = r.Invoke(getDyn, map, {&idArg});
                if (dyn && r.Read<std::int32_t>(dyn, "worldMapId", "System.Int32") == mapId &&
                    r.Read<std::int32_t>(dyn, "mapId", "System.Int32") == city) {
                    spawnerId = r.Read<std::int32_t>(dyn, "spawnerId", "System.Int32");
                }
            }
            return BreakMetaBySpawner(r, spawnerId);
        } catch (...) {
            return std::nullopt;
        }
    }

    void StartSceneScan(rt::Runtime& r, rt::Object* map) {
        scan_ = {};
        scan_.active = true;
        scan_.typeIndex = 0u;
        scan_.idIndex = 0u;

        // Also capture respawning KiboEggs from reborn positions if exposed.
        try {
            if (const auto eggIt = objectTypes_.find("KiboEgg"); eggIt != objectTypes_.end()) {
                const auto* reborn = r.TryMethod(kMap, "GetObjectsIdByTypeFromRebornPos",
                                                 "System.Collections.Generic.List<System.Int32>", {kObjectType});
                auto* mgr = r.Invoke(r.Method(kWorld, "get_WorldMapMgr", kWorldMapMgr, {}, true));
                const auto* createPos =
                    mgr ? r.TryMethod(r.ClassOf(mgr), "GetWorldMapCreatePos", "System.Boolean",
                                      {"System.Int32", "UnityEngine.Vector3&"})
                        : nullptr;
                if (reborn && createPos) {
                    auto typeArg = eggIt->second;
                    for (const auto id : r.Ints(r.Invoke(reborn, map, {&typeArg}))) {
                        if (id <= 0 || !scan_.seenDirect.insert(id).second) continue;
                        auto wanted = id;
                        rt::Vec3 pt{};
                        if (r.Value<bool>(r.Invoke(createPos, mgr, {&wanted, &pt})) && ValidPos(pt) &&
                            !(pt.x == 0.0f && pt.y == 0.0f && pt.z == 0.0f)) {
                            scan_.nextDirect.push_back({id, pt, true});
                        }
                    }
                }
            }
        } catch (...) {}
    }

    void StepSceneScan(rt::Runtime& r, rt::Object* map, std::int32_t city, double now) {
        if (!scan_.active) {
            if (!cacheReady_ || now - cacheBuiltAt_ >= 45.0) StartSceneScan(r, map);
            return;
        }

        static constexpr std::array<const char*, 5> kScanOrder = {
            "Item", "KiboEgg", "Wumi", "BreakableItem", "PlayableBreakableItem"};
        static constexpr std::size_t kBudgetPerFrame = 128u;
        std::size_t budget = 0u;

        while (budget < kBudgetPerFrame && scan_.typeIndex < kScanOrder.size()) {
            const char* typeName = kScanOrder[scan_.typeIndex];
            const bool isBreakable = (scan_.typeIndex >= 3u);
            const bool isPlayable = (scan_.typeIndex == 4u);

            if (scan_.currentIds.empty() && scan_.idIndex == 0u) {
                const auto found = objectTypes_.find(typeName);
                if (found == objectTypes_.end()) {
                    ++scan_.typeIndex;
                    continue;
                }
                try {
                    auto cityArg = city;
                    auto typeArg = found->second;
                    auto* list = r.Invoke(
                        r.Method(kMap, "GetObjectsIdByType", "System.Collections.Generic.List<System.Int32>",
                                 {"System.Int32", kObjectType}),
                        map, {&cityArg, &typeArg});
                    scan_.currentIds = r.Ints(list);
                } catch (...) {
                    scan_.currentIds.clear();
                }
                if (scan_.currentIds.empty()) {
                    ++scan_.typeIndex;
                    continue;
                }
            }

            while (budget < kBudgetPerFrame && scan_.idIndex < scan_.currentIds.size()) {
                const auto id = scan_.currentIds[scan_.idIndex++];
                ++budget;
                if (id <= 0) continue;

                try {
                    std::optional<rt::Vec3> pos;
                    std::int32_t spawnerId{};

                    auto idArg = id;
                    auto cityArg = city;
                    auto* row = r.Invoke(
                        r.Method("Azur.Gameplay.Table.TDWorldmapTable", "GetData", "Azur.Gameplay.Table.TDWorldmap",
                                 {"System.Int32", "System.Int32"}, true),
                        nullptr, {&idArg, &cityArg});
                    if (row && r.PropertyValue<std::int32_t>(row, "id") == id &&
                        r.PropertyValue<std::int32_t>(row, "cityId") == city) {
                        pos = TryReadVector3(r, r.GetProperty(row, "Position", "UnityEngine.Vector3"));
                        spawnerId = r.PropertyValue<std::int32_t>(row, "spawnerId");
                    } else if (const auto* getDyn = r.TryMethod(kMap, "GetDynamicData",
                                                                "Azur.Gameplay.Table.WorldMapObjCfgData",
                                                                {"System.Int32"})) {
                        auto* dyn = r.Invoke(getDyn, map, {&idArg});
                        if (dyn && r.Read<std::int32_t>(dyn, "worldMapId", "System.Int32") == id &&
                            r.Read<std::int32_t>(dyn, "mapId", "System.Int32") == city) {
                            pos = TryReadVector3(r, r.FieldBox(dyn, "pos", "UnityEngine.Vector3"));
                            spawnerId = r.Read<std::int32_t>(dyn, "spawnerId", "System.Int32");
                        }
                    }
                    if (!pos) continue;

                    if (isBreakable) {
                        if (!scan_.seenBreakable.insert(id).second) continue;
                        const auto meta = BreakMetaBySpawner(r, spawnerId);
                        if (!meta) continue;
                        scan_.nextBreakable.push_back({id, *pos, meta->tool, meta->steps, isPlayable});
                    } else {
                        if (!scan_.seenDirect.insert(id).second) continue;
                        scan_.nextDirect.push_back({id, *pos, false});
                    }
                } catch (...) {
                    continue;
                }
            }

            if (scan_.idIndex >= scan_.currentIds.size()) {
                scan_.currentIds.clear();
                scan_.idIndex = 0u;
                ++scan_.typeIndex;
            }
        }

        if (scan_.typeIndex >= kScanOrder.size()) {
            directNodes_ = std::move(scan_.nextDirect);
            breakableNodes_ = std::move(scan_.nextBreakable);
            directGrid_.clear();
            breakableGrid_.clear();
            breakableById_.clear();
            for (std::size_t i = 0u; i < directNodes_.size(); ++i) {
                directGrid_[{CellCoord(directNodes_[i].position.x), CellCoord(directNodes_[i].position.z)}].push_back(i);
            }
            for (std::size_t i = 0u; i < breakableNodes_.size(); ++i) {
                breakableGrid_[{CellCoord(breakableNodes_[i].position.x), CellCoord(breakableNodes_[i].position.z)}]
                    .push_back(i);
                breakableById_[breakableNodes_[i].id] = i;
            }
            cacheReady_ = true;
            cacheBuiltAt_ = now;
            scan_ = {};
        }
    }

    InteractScan ScanInteracts(rt::Runtime& r, const rt::Vec3& playerPos, float range) {
        InteractScan scan{};
        const double rangeSq = static_cast<double>(range) * range;
        auto* manager = r.Invoke(r.Method(kWorld, "get_InteractMgr", kInteractMgr, {}, true));
        if (!manager) return scan;
        auto* dict = r.Ref(
            manager, "m_AllWorldInteracts",
            "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.World.WorldInteract.WorldInteractObject>");
        if (!dict) return scan;

        const auto* getInteractType = r.TryMethod(kInteractObj, "GetInteractType", kInteractType);

        for (auto* obj : r.Items(dict, 4096u)) {
            if (!obj) continue;
            try {
                if (!r.PropertyValue<bool>(obj, "IsEnabled")) continue;
                const bool canTrigger = r.PropertyValue<bool>(obj, "CanTrigger");
                auto* action = r.Invoke(r.Method(kInteractObj, "GetAction", kInteractAction), obj);
                if (!action) continue;
                const auto actionName = r.TypeName(action);

                const auto pos = TryReadInteractPos(r, obj);
                if (!pos) continue;
                const double distSq = DistanceSq(*pos, playerPos);

                GatherKind kind = GatherKind::None;
                if (actionName == kSimpleCollection) {
                    kind = GatherKind::Direct;
                } else if (actionName.ends_with(".HitCollectionAction")) {
                    kind = GatherKind::Tool;
                } else {
                    // Only treat an object as a competing native prompt when it is genuinely triggerable
                    // within vanilla interaction reach and is not a passive AOI hint/voice/pickup trigger.
                    if (!canTrigger || distSq > kNativePromptRadiusSq) continue;
                    if (actionName == kAstraxiomAction || actionName == kBookAction ||
                        actionName.ends_with(".ChestTipsAction") ||
                        actionName.find("Tips") != std::string::npos ||
                        actionName.find("Voice") != std::string::npos) {
                        continue;
                    }
                    if (getInteractType) {
                        const auto iType = r.Value<std::int32_t>(r.Invoke(getInteractType, obj), kInteractType);
                        if ((interactVoice_ && iType == *interactVoice_) ||
                            (interactBook_ && iType == *interactBook_)) {
                            continue;
                        }
                    }
                    if (actionName == kDefaultInteract &&
                        !r.PropertyValue<bool>(obj, "HasInteractionAction")) {
                        continue;
                    }
                    auto* host = r.Invoke(r.Method(kInteractObj, "get_Host", kInteractHost), obj);
                    if (!host ||
                        !r.Value<bool>(r.Invoke(r.Method(kInteractHost, "IsHostValid", "System.Boolean"), host))) {
                        continue;
                    }
                    scan.hasNativeOtherPrompt = true;
                    if (distSq < scan.minOtherPromptDistSq) scan.minOtherPromptDistSq = distSq;
                    continue;
                }

                if (canTrigger && distSq <= kNativePromptRadiusSq && distSq < scan.minGatherPromptDistSq) {
                    scan.minGatherPromptDistSq = distSq;
                }
                if (distSq > rangeSq) continue;

                const auto sid =
                    r.Value<std::int32_t>(r.Invoke(r.Method(kInteractObj, "GetSID", "System.Int32"), obj));
                const auto resolved = ResolveInteractMapId(r, obj, sid);
                const auto animProc = r.Read<std::int32_t>(action, "m_InteractAnimProcessID", "System.Int32");
                const std::int32_t realMapId = resolved.realMapId ? resolved.id : 0;
                const std::int32_t toolTypeId =
                    (kind == GatherKind::Tool) ? ReadActionToolType(r, action) : -1;
                InteractEntry entry{
                    sid, realMapId, resolved.realMapId, *pos, kind, canTrigger, animProc != -1, toolTypeId};
                scan.gatherEntries.push_back(entry);
                if (resolved.realMapId && realMapId > 0) scan.byMapId[realMapId] = entry;
            } catch (...) {
                continue;
            }
        }
        return scan;
    }

    void CollectCandidates(rt::Runtime& r, rt::Object* map, const rt::Vec3& playerPos, const Settings& settings,
                           double now, const InteractScan& interacts, std::int32_t skipNativeSid,
                           std::vector<Candidate>& out) {
        const double range = static_cast<double>(settings.gatherRange);
        const double rangeSq = range * range;
        const int span = std::max(1, static_cast<int>(std::ceil(range / 12.0)));
        const int cx = CellCoord(playerPos.x);
        const int cz = CellCoord(playerPos.z);
        std::set<std::int32_t> seenMapIds;
        std::set<std::int32_t> seenSids;

        const auto onCooldown = [&](std::int32_t key) {
            if (key == 0) return false;
            if (pendingNativeHits_.contains(key)) return true;
            const auto it = mapCooldown_.find(key);
            return it != mapCooldown_.end() && it->second > now;
        };

        // A. Live WorldInteractManager gatherable entries (Type 1 SimpleCollectionAction + Type 3 HitCollectionAction).
        for (const auto& entry : interacts.gatherEntries) {
            if (entry.animBusy) continue;
            if (entry.kind == GatherKind::Direct && !settings.includeType1Direct) continue;
            if (entry.kind == GatherKind::Tool && !settings.includeType3Tool) continue;
            if (entry.sid > 0 && skipNativeSid != 0 && entry.sid == skipNativeSid) continue;

            const auto key = TargetKey(entry.mapId, entry.sid, entry.hasRealMapId);
            if (key == 0 || onCooldown(key)) continue;
            if (entry.hasRealMapId && entry.mapId > 0 && IsObjectComplete(r, map, entry.mapId)) continue;

            Candidate c{};
            c.kind = entry.kind;
            c.mapId = entry.mapId;
            c.sid = entry.sid;
            c.hasRealMapId = entry.hasRealMapId;
            c.position = entry.position;
            c.distanceSq = DistanceSq(entry.position, playerPos);
            c.hasNativePrompt = entry.canTrigger;
            if (entry.kind == GatherKind::Tool) {
                c.tool = entry.toolTypeId;
                c.steps = 3;
                if (entry.hasRealMapId && entry.mapId > 0) {
                    if (const auto meta = ResolveBreakMetaForObject(r, map, city_, entry.mapId)) {
                        if (c.tool <= 0) c.tool = meta->tool;
                        c.steps = meta->steps;
                    }
                }
            }
            if (entry.hasRealMapId && entry.mapId > 0) seenMapIds.insert(entry.mapId);
            if (entry.sid > 0) seenSids.insert(entry.sid);
            out.push_back(c);
        }

        // B. Cached map Type 1 direct collectibles (Item / KiboEgg / Wumi) within range.
        if (settings.includeType1Direct && cacheReady_) {
            for (int gx = cx - span; gx <= cx + span; ++gx) {
                for (int gz = cz - span; gz <= cz + span; ++gz) {
                    const auto cell = directGrid_.find({gx, gz});
                    if (cell == directGrid_.end()) continue;
                    for (const auto idx : cell->second) {
                        const auto& node = directNodes_[idx];
                        if (seenMapIds.contains(node.id) || onCooldown(node.id)) continue;
                        const double d2 = DistanceSq(node.position, playerPos);
                        if (d2 > rangeSq) continue;
                        if (IsObjectComplete(r, map, node.id)) continue;
                        if (!node.dynamic && !IsObjectActive(r, map, node.id)) continue;

                        Candidate c{};
                        c.kind = GatherKind::Direct;
                        c.mapId = node.id;
                        c.hasRealMapId = true;
                        c.position = node.position;
                        c.distanceSq = d2;
                        c.dynamic = node.dynamic;
                        if (const auto it = interacts.byMapId.find(node.id); it != interacts.byMapId.end()) {
                            c.sid = it->second.sid;
                            c.hasNativePrompt = it->second.canTrigger;
                            if (c.sid > 0 && ((skipNativeSid != 0 && c.sid == skipNativeSid) ||
                                              seenSids.contains(c.sid))) {
                                continue;
                            }
                        }
                        seenMapIds.insert(node.id);
                        out.push_back(c);
                    }
                }
            }
        }

        // C. Cached map Type 2 (tool == 0) & Type 3 (tool == 1/2) breakable collectibles within range.
        if ((settings.includeType2Attack || settings.includeType3Tool) && cacheReady_) {
            for (int gx = cx - span; gx <= cx + span; ++gx) {
                for (int gz = cz - span; gz <= cz + span; ++gz) {
                    const auto cell = breakableGrid_.find({gx, gz});
                    if (cell == breakableGrid_.end()) continue;
                    for (const auto idx : cell->second) {
                        const auto& node = breakableNodes_[idx];
                        if (seenMapIds.contains(node.id) || onCooldown(node.id)) continue;
                        if (node.playable && !settings.includePlayableBreakable) continue;
                        const GatherKind kind = (node.tool == 0) ? GatherKind::Attack : GatherKind::Tool;
                        if (kind == GatherKind::Attack && !settings.includeType2Attack) continue;
                        if (kind == GatherKind::Tool && !settings.includeType3Tool) continue;

                        const double d2 = DistanceSq(node.position, playerPos);
                        if (d2 > rangeSq) continue;
                        if (!IsObjectActive(r, map, node.id) || IsObjectComplete(r, map, node.id)) continue;

                        Candidate c{};
                        c.kind = kind;
                        c.mapId = node.id;
                        c.hasRealMapId = true;
                        c.position = node.position;
                        c.distanceSq = d2;
                        c.tool = node.tool;
                        c.steps = node.steps;
                        c.playable = node.playable;
                        if (const auto it = interacts.byMapId.find(node.id); it != interacts.byMapId.end()) {
                            c.sid = it->second.sid;
                            c.hasNativePrompt = it->second.canTrigger;
                            if (it->second.animBusy) continue;
                            if (c.sid > 0 && ((skipNativeSid != 0 && c.sid == skipNativeSid) ||
                                              seenSids.contains(c.sid))) {
                                continue;
                            }
                        }
                        seenMapIds.insert(node.id);
                        out.push_back(c);
                    }
                }
            }
        }

        // D. Live loaded BreakableItem units (covers nodes before static scan completes or dynamic spawns).
        if (settings.includeType2Attack || settings.includeType3Tool) {
            CollectLiveWorldBreakables(r, map, playerPos, rangeSq, settings, now, interacts, skipNativeSid,
                                       seenMapIds, seenSids, out);
        }

        // E. Loose dropped ItemEntity objects (e.g. drops popped out of a broken node).
        if (settings.includeLooseDrops) {
            CollectLooseDrops(r, playerPos, rangeSq, now, out);
        }

        std::sort(out.begin(), out.end(), [](const Candidate& a, const Candidate& b) {
            return a.distanceSq < b.distanceSq;
        });
    }

    void CollectLiveWorldBreakables(rt::Runtime& r, rt::Object* map, const rt::Vec3& playerPos, double rangeSq,
                                    const Settings& settings, double now, const InteractScan& interacts,
                                    std::int32_t skipNativeSid, std::set<std::int32_t>& seenMapIds,
                                    const std::set<std::int32_t>& seenSids, std::vector<Candidate>& out) {
        const auto breakIt = objectTypes_.find("BreakableItem");
        const auto playIt = objectTypes_.find("PlayableBreakableItem");
        if (breakIt == objectTypes_.end() && playIt == objectTypes_.end()) return;

        auto* mgr = r.Invoke(r.Method(kWorld, "get_WorldMapMgr", kWorldMapMgr, {}, true));
        if (!mgr) return;
        auto* units = r.Ref(
            mgr, "m_AllWorldMapUnits",
            "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.Units.World.WorldUnit>");
        if (!units) return;

        for (auto* unit : r.Items(units, 4096u)) {
            if (!unit) continue;
            try {
                if (IsUnitDisposed(r, unit)) continue;
                const auto objType = r.Read<std::int32_t>(unit, "ObjectType", kObjectType);
                const bool isBreak = (breakIt != objectTypes_.end() && objType == breakIt->second);
                const bool isPlay = (playIt != objectTypes_.end() && objType == playIt->second);
                if (!isBreak && !(isPlay && settings.includePlayableBreakable)) continue;

                const auto id = r.PropertyValue<std::int32_t>(unit, "WorldMapId");
                if (id <= 0 || seenMapIds.contains(id)) continue;
                if (pendingNativeHits_.contains(id)) continue;
                if (const auto cd = mapCooldown_.find(id); cd != mapCooldown_.end() && cd->second > now) continue;

                rt::Object* posBox{};
                if (const auto* getPos = r.TryMethod(r.ClassOf(unit), "get_Position", "UnityEngine.Vector3")) {
                    posBox = r.Invoke(getPos, unit);
                }
                const auto pos = TryReadVector3(r, posBox);
                if (!pos) continue;
                const double d2 = DistanceSq(*pos, playerPos);
                if (d2 > rangeSq) continue;
                if (!IsObjectActive(r, map, id) || IsObjectComplete(r, map, id)) continue;

                const auto meta = ResolveBreakMetaForObject(r, map, city_, id);
                if (!meta) continue;
                const GatherKind kind = (meta->tool == 0) ? GatherKind::Attack : GatherKind::Tool;
                if (kind == GatherKind::Attack && !settings.includeType2Attack) continue;
                if (kind == GatherKind::Tool && !settings.includeType3Tool) continue;

                Candidate c{};
                c.kind = kind;
                c.mapId = id;
                c.hasRealMapId = true;
                c.position = *pos;
                c.distanceSq = d2;
                c.tool = meta->tool;
                c.steps = meta->steps;
                c.playable = isPlay;
                if (const auto it = interacts.byMapId.find(id); it != interacts.byMapId.end()) {
                    c.sid = it->second.sid;
                    c.hasNativePrompt = it->second.canTrigger;
                    if (it->second.animBusy) continue;
                    if (c.sid > 0 && ((skipNativeSid != 0 && c.sid == skipNativeSid) ||
                                      seenSids.contains(c.sid))) {
                        continue;
                    }
                }
                seenMapIds.insert(id);
                out.push_back(c);
            } catch (...) {
                continue;
            }
        }
    }

    void CollectLooseDrops(rt::Runtime& r, const rt::Vec3& playerPos, double rangeSq, double now,
                           std::vector<Candidate>& out) {
        const auto* getAllItems = r.TryMethod(
            kEntityMgr, "GetAllItems",
            "System.Collections.Generic.List<Lens.Gameplay.Modules.BigWorld.EntityHandle>", {}, true);
        if (!getAllItems) return;
        auto* list = r.Invoke(getAllItems);
        if (!list) return;

        auto* baseDataCls = r.Class(kBaseData);
        auto* itemCls = r.TryClass(kItemEntity);
        for (auto* handle : r.Items(list, 1024u)) {
            if (!handle) continue;
            try {
                if (!r.Value<bool>(r.Invoke(r.Method(kEntityHandle, "IsValid", "System.Boolean"), handle))) continue;
                auto* entity = r.Invoke(r.Method(kEntityHandle, "get_entity", kEntity), handle);
                if (!entity) continue;
                auto* data = r.Ref(entity, "data");
                if (!data || !r.Is(data, baseDataCls)) continue;

                const auto entityId = r.Read<std::int32_t>(data, "<entityId>k__BackingField", "System.Int32");
                const auto configId = r.Read<std::int32_t>(data, "<configId>k__BackingField", "System.Int32");
                if (entityId <= 0 || configId <= 0) continue;
                if (const auto cd = looseCooldown_.find(entityId); cd != looseCooldown_.end() && cd->second > now) {
                    continue;
                }
                if (itemCls && r.Is(entity, itemCls) &&
                    r.Read<std::int32_t>(data, "<registeredID>k__BackingField", "System.Int32") > 0) {
                    continue;
                }
                const auto pos =
                    TryReadVector3(r, r.Invoke(r.Method(kBaseData, "GetPosition", "UnityEngine.Vector3"), data));
                if (!pos) continue;
                const double d2 = DistanceSq(*pos, playerPos);
                if (d2 > rangeSq) continue;

                Candidate c{};
                c.kind = GatherKind::LooseDrop;
                c.entityId = entityId;
                c.configId = configId;
                c.position = *pos;
                c.distanceSq = d2;
                c.hasNativePrompt = false;
                out.push_back(c);
            } catch (...) {
                continue;
            }
        }
    }

    bool DispatchInterceptedTool(rt::Runtime& r, rt::Object* map, const InterceptedTarget& target,
                                 const Settings&, double now, std::string& outWarning) {
        const auto key = TargetKey(target.mapId, target.sid, target.hasRealMapId);
        if (key == 0) return false;
        if (pendingNativeHits_.contains(key)) return false;
        if (target.hasRealMapId && target.mapId > 0 && IsObjectComplete(r, map, target.mapId)) return false;

        Candidate c{};
        c.kind = GatherKind::Tool;
        c.mapId = target.mapId;
        c.sid = target.sid;
        c.hasRealMapId = target.hasRealMapId;
        c.position = target.position;
        c.tool = target.tool;
        c.toolConfig = target.toolConfig;
        c.steps = std::max<std::int32_t>(1, target.steps);

        BestTools tools{};
        if (target.tool >= 1 && target.tool <= 2 && target.toolConfig > 0) {
            tools.known = true;
            tools.ids[static_cast<std::size_t>(target.tool)] = target.toolConfig;
        }
        const NativeInteractState unusedState{};
        return ExecuteCandidate(r, map, c, tools, unusedState, now, outWarning);
    }

    bool ExecuteCandidate(rt::Runtime& r, rt::Object* map, const Candidate& c, const BestTools& tools,
                          const NativeInteractState& nativeState, double now, std::string& outWarning) {
        if (c.kind == GatherKind::LooseDrop) {
            looseCooldown_[c.entityId] = now + 2.0;
            SendTryInteract(r, map, c.configId, c.entityId, interactNormal_, 0, 0, now);
            return true;
        }

        if (c.kind == GatherKind::Direct) {
            const auto key = TargetKey(c.mapId, c.sid, c.hasRealMapId);
            if (c.sid > 0 && TryNativeInteractClick(r, c.sid, nativeState)) {
                if (key != 0) mapCooldown_[key] = now + 2.5;
                return true;
            }
            if (c.hasRealMapId && c.mapId > 0) {
                mapCooldown_[c.mapId] = now + 2.5;
                SendTryInteract(r, map, c.mapId, 0, interactNormal_, 0, 0, now);
                return true;
            }
            return false;
        }

        // Type 2 (Attack) and Type 3 (Tool): resolve required gathering tool config and deliver
        // per-hit BreakableItem.SetDamageRecord(..., InteractCollectTool) so every damage step
        // keeps the full tool efficiency bonus without triggering the 3-hit swing animation lock.
        std::int32_t toolConfig = c.toolConfig;
        if (c.tool > 0 && toolConfig <= 0) {
            if (c.tool >= 1 && c.tool <= 2 && tools.known) {
                toolConfig = tools.ids[static_cast<std::size_t>(c.tool)];
            } else {
                toolConfig = ReadBestToolConfig(r, c.tool);
            }
        }
        if (tools.known) {
            if (c.tool > 0 && toolConfig <= 0) {
                outWarning = "Missing required gathering tool for type " + std::to_string(c.tool);
                const auto key = TargetKey(c.mapId, c.sid, c.hasRealMapId);
                if (key != 0) mapCooldown_[key] = now + 3.0;
                return false;
            }
            if (c.kind == GatherKind::Tool && c.tool < 0 && tools.ids[1] <= 0 && tools.ids[2] <= 0) {
                outWarning = "Missing required gathering tool";
                const auto key = TargetKey(c.mapId, c.sid, c.hasRealMapId);
                if (key != 0) mapCooldown_[key] = now + 3.0;
                return false;
            }
        }

        return ExecuteNativeHitBreakable(r, map, c, toolConfig, now);
    }

    bool TryNativeInteractClick(rt::Runtime& r, std::int32_t sid, const NativeInteractState& nativeState) noexcept {
        try {
            auto* manager = r.Invoke(r.Method(kWorld, "get_InteractMgr", kInteractMgr, {}, true));
            if (!manager) return false;
            auto* dict = r.Ref(
                manager, "m_AllWorldInteracts",
                "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.World.WorldInteract.WorldInteractObject>");
            if (!dict) return false;
            auto* obj = LookupInteractBySid(r, dict, sid);
            if (!obj || !r.PropertyValue<bool>(obj, "IsEnabled")) return false;
            auto* action = r.Invoke(r.Method(kInteractObj, "GetAction", kInteractAction), obj);
            if (!action || r.Read<std::int32_t>(action, "m_InteractAnimProcessID", "System.Int32") != -1) return false;
            auto* host = r.Invoke(r.Method(kInteractObj, "get_Host", kInteractHost), obj);
            if (!host || !r.Value<bool>(r.Invoke(r.Method(kInteractHost, "IsHostValid", "System.Boolean"), host))) {
                return false;
            }
            auto* data = r.Invoke(r.Method(kInteractObj, "get_Data", kInteractData), obj);
            if (!data) return false;
            bool inRange = true;
            if (!r.Value<bool>(r.Invoke(r.Method(r.ClassOf(action), "CanTrigger", "System.Boolean",
                                                 {"System.Boolean", kInteractData}),
                                        action, {&inRange, data}))) {
                return false;
            }
            if (nativeState.valid) {
                if (const auto* battleOk =
                        r.TryMethod(kInteractObj, "IsBattleStatusValid", "System.Boolean", {"System.Boolean"})) {
                    auto battleArg = nativeState.battle;
                    if (!r.Value<bool>(r.Invoke(battleOk, obj, {&battleArg}))) return false;
                }
                if (const auto* invokable =
                        r.TryMethod(kInteractObj, "IsActionInvokerInvokable", "System.Boolean", {kPlayerStatus})) {
                    auto statusArg = nativeState.playerStatus;
                    if (!r.Value<bool>(r.Invoke(invokable, obj, {&statusArg}))) return false;
                }
            }
            auto reason = btnClickReason_;
            r.Invoke(r.Method(kInteractObj, "TriggerInteractEvt", "System.Void", {kInteractReason}), obj, {&reason});
            return true;
        } catch (...) {
            return false;
        }
    }

    bool ExecuteNativeHitBreakable(rt::Runtime& r, rt::Object* map, const Candidate& c, std::int32_t toolConfig,
                                   double now) {
        const auto key = TargetKey(c.mapId, c.sid, c.hasRealMapId);
        if (key == 0) return false;

        NativeHitJob job{};
        job.key = key;
        job.mapId = c.hasRealMapId ? c.mapId : 0;
        job.sid = c.sid;
        job.hasRealMapId = c.hasRealMapId;
        job.position = c.position;
        job.tool = c.tool;
        job.toolConfig = toolConfig;
        job.maxHits = std::clamp(c.steps + 12, 12, 36);
        job.deadline = now + 15.0;

        const auto res = DeliverNativeHit(r, job);
        if (res == HitResult::Completed) {
            mapCooldown_[key] = now + 15.0;
            return true;
        }
        if (res == HitResult::Delivered) {
            job.hitsIssued = 1;
            job.nextHitAt = now + 0.30;
            mapCooldown_[key] = now + 4.0;
            pendingNativeHits_[key] = job;
            return true;
        }
        if (res == HitResult::Busy) {
            mapCooldown_[key] = now + 0.30;
            return false;
        }

        // If BreakableItem unit isn't loaded or doesn't expose a hit method, fall back for Type 2 only.
        if (c.kind == GatherKind::Attack && c.tool == 0 && c.hasRealMapId && c.mapId > 0) {
            mapCooldown_[c.mapId] = now + 4.0;
            SendTryInteract(r, map, c.mapId, 0, interactAttacked_, 0, 0, now);
            return true;
        }
        mapCooldown_[key] = now + 0.50;
        return false;
    }

    HitResult InvokeBreakableHit(rt::Runtime& r, rt::Object* unit, rt::Object* action, NativeHitJob& job) {
        if (!unit || IsUnitDisposed(r, unit)) return HitResult::NotFound;
        if (IsUnitComplete(r, unit)) return HitResult::Completed;

        std::int32_t toolTypeId = job.tool;
        if (const auto actionTool = ReadActionToolType(r, action); actionTool > 0) {
            toolTypeId = actionTool;
        }
        std::int32_t toolCfgId = job.toolConfig;
        if (toolTypeId > 0 && toolCfgId <= 0) {
            toolCfgId = ReadBestToolConfig(r, toolTypeId, action);
        }
        if (toolTypeId > 0) job.tool = toolTypeId;
        if (toolCfgId > 0) job.toolConfig = toolCfgId;

        // Primary tool-gathering path: BreakableItem.SetDamageRecord(hitPoint, damage, toolTypeId, toolCfgId,
        // WorldObjInteractType.InteractCollectTool). Preserves full tool efficiency bonuses (axe/pickaxe ↑).
        if (toolTypeId > 0 && toolCfgId > 0 && interactCollectTool_.has_value()) {
            const auto* setDamage = r.TryMethod(
                r.ClassOf(unit), "SetDamageRecord", "System.Void",
                {"UnityEngine.Vector3", "System.Int32", "System.Int32", "System.Int32", kWireInteractType});
            if (setDamage) {
                std::int32_t damage = job.damage;
                if (damage <= 0) damage = ReadToolDamage(r, toolCfgId);
                if (damage <= 0) damage = ReadActionDamage(r, action);
                if (damage <= 0) damage = ComputeStepDamage(r, unit);
                if (damage <= 0) damage = 1;
                job.damage = damage;

                if (job.hitsIssued == 0) {
                    const auto fullHp = TryGetUnitFullHp(r, unit);
                    if (fullHp > 0 && damage > 0) {
                        const auto needed = (fullHp + damage - 1) / damage;
                        job.maxHits = std::max(job.maxHits, std::clamp(needed + 10, 12, 40));
                    }
                }

                auto aim = job.position;
                auto dmg = damage;
                auto tType = toolTypeId;
                auto tCfg = toolCfgId;
                auto iType = *interactCollectTool_;
                r.Invoke(setDamage, unit, {&aim, &dmg, &tType, &tCfg, &iType});
                return HitResult::Delivered;
            }
        }

        // Fallback for non-tool breakables or builds without SetDamageRecord.
        const auto* destroy =
            r.TryMethod(r.ClassOf(unit), "OnDamageToDestroy", "System.Void", {"UnityEngine.Vector3"});
        if (!destroy) return HitResult::NotFound;
        auto aim = job.position;
        r.Invoke(destroy, unit, {&aim});
        return HitResult::Delivered;
    }

    HitResult DeliverNativeHit(rt::Runtime& r, NativeHitJob& job) noexcept {
        // Path 1 (Preferred): Resolve BreakableItem via HitCollectionAction.GetBreakableItem / GetBreakableItemByGuid.
        try {
            if (auto* interactMgr = r.Invoke(r.Method(kWorld, "get_InteractMgr", kInteractMgr, {}, true))) {
                auto* dict = r.Ref(
                    interactMgr, "m_AllWorldInteracts",
                    "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.World.WorldInteract.WorldInteractObject>");
                if (dict) {
                    rt::Object* obj = (job.sid > 0) ? LookupInteractBySid(r, dict, job.sid) : nullptr;
                    std::int32_t objSid = job.sid;
                    if (!obj && job.hasRealMapId && job.mapId > 0) {
                        for (auto* candidate : r.Items(dict, 4096u)) {
                            if (!candidate) continue;
                            try {
                                if (!r.PropertyValue<bool>(candidate, "IsEnabled")) continue;
                                const auto sid = r.Value<std::int32_t>(
                                    r.Invoke(r.Method(kInteractObj, "GetSID", "System.Int32"), candidate));
                                const auto resolved = ResolveInteractMapId(r, candidate, sid);
                                if (resolved.realMapId && resolved.id == job.mapId) {
                                    obj = candidate;
                                    objSid = sid;
                                    break;
                                }
                            } catch (...) {
                                continue;
                            }
                        }
                    }

                    if (obj) {
                        auto* action = r.Invoke(r.Method(kInteractObj, "GetAction", kInteractAction), obj);
                        if (action && r.TypeName(action).ends_with(".HitCollectionAction")) {
                            if (r.Read<std::int32_t>(action, "m_InteractAnimProcessID", "System.Int32") != -1) {
                                return HitResult::Busy;
                            }
                            std::array<std::int32_t, 2> ids{job.mapId, objSid};
                            for (std::size_t idx = 0u; idx < ids.size(); ++idx) {
                                const auto candidateId = ids[idx];
                                if (candidateId <= 0 || (idx == 1u && candidateId == ids[0])) continue;
                                for (const char* getter : {"GetBreakableItem", "GetBreakableItemByGuid"}) {
                                    const auto* getUnit =
                                        r.TryMethod(r.ClassOf(action), getter, kBreakableUnit, {"System.Int32"});
                                    if (!getUnit) continue;
                                    auto arg = candidateId;
                                    auto* unit = r.Invoke(getUnit, action, {&arg});
                                    if (!unit || IsUnitDisposed(r, unit)) continue;
                                    const auto hitRes = InvokeBreakableHit(r, unit, action, job);
                                    if (hitRes != HitResult::NotFound) return hitRes;
                                }
                            }
                        }
                    }
                }
            }
        } catch (...) {}

        // Path 2 (Fallback): Resolve BreakableItem unit directly from WorldMapMgr.GetWorldMapUnit(mapId).
        if (job.hasRealMapId && job.mapId > 0) {
            try {
                if (auto* mgr = r.Invoke(r.Method(kWorld, "get_WorldMapMgr", kWorldMapMgr, {}, true))) {
                    if (const auto* getUnit =
                            r.TryMethod(r.ClassOf(mgr), "GetWorldMapUnit", kWorldUnit, {"System.Int32"})) {
                        auto idArg = job.mapId;
                        if (auto* unit = r.Invoke(getUnit, mgr, {&idArg}); unit && !IsUnitDisposed(r, unit)) {
                            const auto hitRes = InvokeBreakableHit(r, unit, nullptr, job);
                            if (hitRes != HitResult::NotFound) return hitRes;
                        }
                    }
                }
            } catch (...) {}
        }

        return HitResult::NotFound;
    }

    void SendTryInteract(rt::Runtime& r, rt::Object* map, std::int32_t idOrConfig, std::int32_t entityId,
                         std::int32_t wireKind, std::int32_t tool, std::int32_t toolConfig, double now) {
        const auto* method = r.Method(
            kMap, "TryInteractObject", "System.Void",
            {"System.Int32", "System.Int32", "System.Boolean", kWireInteractType, "System.Boolean",
             "Azur.Gameplay.Core.Net.OnNetMsgCallback", "System.Int32", "System.Int32",
             "Protocal.Cs.ExtWorldContext", "System.UInt32", "System.UInt32"});

        auto task = std::make_unique<ReplyTask>();
        task->mapId = (entityId == 0) ? idOrConfig : 0;
        task->sentAt = now;
        task->inbox.Create(r);
        auto* cb = task->inbox.Callback(r);
        activeReplies_.push_back(std::move(task));

        auto p0 = idOrConfig;
        auto p1 = entityId;
        bool no = false;
        auto p3 = wireKind;
        auto p6 = tool;
        auto p7 = toolConfig;
        std::uint32_t zeroU = 0u;
        try {
            r.Invoke(method, map, {&p0, &p1, &no, &p3, &no, cb, &p6, &p7, nullptr, &zeroU, &zeroU});
        } catch (...) {
            if (entityId == 0 && idOrConfig > 0) mapCooldown_[idOrConfig] = now + 2.0;
        }
    }

    void PollReplies(rt::Runtime& r, double now) {
        for (auto it = activeReplies_.begin(); it != activeReplies_.end();) {
            auto& task = **it;
            const auto reply = task.inbox.Poll(r);
            if (reply) {
                const bool accepted = (reply->code == 0);
                if (task.mapId > 0) {
                    mapCooldown_[task.mapId] = now + (accepted ? 15.0 : 4.0);
                }
                task.inbox.Reset(r);
                it = activeReplies_.erase(it);
            } else if (now - task.sentAt > 12.0) {
                task.inbox.Reset(r);
                it = activeReplies_.erase(it);
            } else {
                ++it;
            }
        }
    }

    void StepPendingNativeHits(rt::Runtime& r, rt::Object* map, double now) {
        for (auto it = pendingNativeHits_.begin(); it != pendingNativeHits_.end();) {
            auto& job = it->second;
            try {
                if (job.hasRealMapId && job.mapId > 0 &&
                    (IsObjectComplete(r, map, job.mapId) || !IsObjectActive(r, map, job.mapId))) {
                    mapCooldown_[job.key] = now + 15.0;
                    it = pendingNativeHits_.erase(it);
                    continue;
                }
                if (now >= job.deadline || job.hitsIssued >= job.maxHits) {
                    mapCooldown_[job.key] = now + 3.0;
                    it = pendingNativeHits_.erase(it);
                    continue;
                }
                if (now >= job.nextHitAt) {
                    const auto res = DeliverNativeHit(r, job);
                    if (res == HitResult::Completed) {
                        mapCooldown_[job.key] = now + 15.0;
                        it = pendingNativeHits_.erase(it);
                        continue;
                    } else if (res == HitResult::Delivered) {
                        ++job.hitsIssued;
                        job.consecutiveMisses = 0;
                        job.nextHitAt = now + 0.30;
                    } else if (res == HitResult::Busy) {
                        job.nextHitAt = now + 0.15;
                    } else {
                        ++job.consecutiveMisses;
                        if (job.consecutiveMisses >= 4) {
                            mapCooldown_[job.key] = now + 3.0;
                            it = pendingNativeHits_.erase(it);
                            continue;
                        }
                        job.nextHitAt = now + 0.25;
                    }
                }
                ++it;
            } catch (...) {
                mapCooldown_[job.key] = now + 3.0;
                it = pendingNativeHits_.erase(it);
            }
        }
    }

    void PruneCooldowns(double now) {
        if (now < nextPrune_) return;
        nextPrune_ = now + 30.0;
        std::erase_if(mapCooldown_, [now](const auto& item) { return item.second <= now; });
        std::erase_if(looseCooldown_, [now](const auto& item) { return item.second <= now; });
    }

    void ResetScene(rt::Runtime& r) {
        for (auto& req : activeReplies_) {
            if (req) req->inbox.Reset(r);
        }
        activeReplies_.clear();
        pendingNativeHits_.clear();
        mapCooldown_.clear();
        looseCooldown_.clear();
        directNodes_.clear();
        breakableNodes_.clear();
        directGrid_.clear();
        breakableGrid_.clear();
        breakableById_.clear();
        scan_ = {};
        cacheReady_ = false;
        cacheBuiltAt_ = 0.0;
        nextPrune_ = 0.0;
        nextAutoGatherAt_ = 0.0;
        lastBurstAt_ = -1.0;
        lastBurstDispatched_ = 0u;
        lastBurstSwept_ = false;
    }

    rt::Cache cache_;
    bool enumsBound_{};
    std::int32_t city_{};
    std::int32_t interactNormal_{};
    std::optional<std::int32_t> interactCollectTool_;
    std::int32_t interactAttacked_{};
    std::int32_t btnClickReason_{};
    std::optional<std::int32_t> interactVoice_;
    std::optional<std::int32_t> interactBook_;

    std::map<std::string, std::int32_t, std::less<>> objectTypes_;
    std::unordered_map<std::int32_t, std::optional<BreakMeta>> spawnerMeta_;
    std::unordered_map<std::int32_t, std::int32_t> toolDamageCache_;
    std::vector<DirectNode> directNodes_;
    std::vector<BreakableNode> breakableNodes_;
    std::map<std::pair<int, int>, std::vector<std::size_t>> directGrid_;
    std::map<std::pair<int, int>, std::vector<std::size_t>> breakableGrid_;
    std::unordered_map<std::int32_t, std::size_t> breakableById_;
    ScanWork scan_;
    bool cacheReady_{};
    double cacheBuiltAt_{};
    double lastTime_{};
    double nextPrune_{};
    double nextAutoGatherAt_{};
    double lastBurstAt_{-1.0};
    std::size_t lastBurstDispatched_{};
    bool lastBurstSwept_{};

    std::unordered_map<std::int32_t, double> mapCooldown_;
    std::unordered_map<std::int32_t, double> looseCooldown_;
    std::vector<std::unique_ptr<ReplyTask>> activeReplies_;
    std::unordered_map<std::int32_t, NativeHitJob> pendingNativeHits_;
};

} // namespace one_press_gather

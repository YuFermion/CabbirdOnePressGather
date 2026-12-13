#pragma once

#include "il2cpp_runtime.hpp"
#include "settings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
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

struct NearbySummary {
    std::uint32_t totalInRange{};
    std::uint32_t hiddenFromNativePrompt{};
    GatherKind nearestKind{GatherKind::None};
    bool hasNativeOtherPrompt{};
};

struct InterceptedTarget {
    std::int32_t mapId{};
    std::int32_t sid{};
    rt::Vec3 position{};
    std::int32_t tool{};
    std::int32_t toolConfig{};
    std::int32_t steps{1};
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
    static constexpr const char* kInteractMgr = "Azur.Gameplay.World.WorldInteract.WorldInteractManager";
    static constexpr const char* kInteractObj = "Azur.Gameplay.World.WorldInteract.WorldInteractObject";
    static constexpr const char* kInteractHost = "Azur.Gameplay.World.WorldInteract.WorldInteractHost";
    static constexpr const char* kInteractAction = "Azur.Gameplay.World.WorldInteract.WorldInteractActionBase";
    static constexpr const char* kInteractData = "Azur.Gameplay.World.WorldInteract.WorldInteractData";
    static constexpr const char* kInvoker = "Azur.Gameplay.World.WorldInteract.WorldInteractActionInvoker";
    static constexpr const char* kPlayerStatus = "Azur.Gameplay.World.WorldInteract.PlayerInteractStatus";
    static constexpr const char* kInteractReason =
        "Azur.Gameplay.World.WorldInteract.WorldInteractActionInvoker.InteractReason";
    static constexpr const char* kObjectType = "Lens.Gameplay.Modules.Azur.EWorldObjectType";
    static constexpr const char* kWireInteractType = "Protocal.Cs.WorldObjInteractType";
    static constexpr const char* kEntityMgr = "Lens.Gameplay.Modules.BigWorld.EntityManager";
    static constexpr const char* kEntityHandle = "Lens.Gameplay.Modules.BigWorld.EntityHandle";
    static constexpr const char* kEntity = "Lens.Gameplay.Modules.BigWorld.Entity";
    static constexpr const char* kBaseData = "Lens.Gameplay.Modules.BigWorld.BaseData";
    static constexpr const char* kItemEntity = "Lens.Gameplay.Modules.BigWorld.ItemEntity";
    static constexpr const char* kWorldEntity = "Lens.Gameplay.Modules.BigWorld.WorldEntity";
    static constexpr const char* kBreakableUnit = "Azur.Gameplay.Units.World.BreakableItem";
    static constexpr const char* kWorldUnit = "Azur.Gameplay.Units.World.WorldUnit";
    static constexpr const char* kSimpleCollection = "Azur.Gameplay.World.WorldInteract.SimpleCollectionAction";
    static constexpr const char* kHitCollection = "Azur.Gameplay.World.WorldInteract.HitCollectionAction";
    static constexpr const char* kAstraxiomAction = "Azur.Gameplay.World.WorldInteract.PickupAstraxiomAction";
    static constexpr const char* kBookAction = "Azur.Gameplay.World.WorldInteract.PickUpBookAction";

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

            const auto mapId = ResolveInteractMapId(r, obj, sid);
            const auto pos = ReadInteractPos(r, obj);
            auto* world = r.Invoke(r.Method(kWorld, "get_Instance", kWorld, {}, true));
            const auto city = world ? r.PropertyValue<std::int32_t>(world, "CurWorldId") : 0;
            auto* service = r.Invoke(r.Method(kWorld, "get_service", kScene, {}, true));
            auto* map = service ? r.Ref(service, "map", kMap) : nullptr;

            std::int32_t tool = 0;
            std::int32_t steps = 3;
            if (map && city > 0 && mapId > 0) {
                if (const auto meta = ResolveBreakMetaForObject(r, map, city, mapId)) {
                    tool = meta->tool;
                    steps = meta->steps;
                }
            }

            std::int32_t toolConfig = 0;
            if (tool > 0) {
                const auto tools = ReadBestTools(r);
                if (tool >= 1 && tool <= 2) toolConfig = tools[static_cast<std::size_t>(tool)];
                // If the player lacks the required pickaxe/axe, let the game show its own tip.
                if (toolConfig <= 0) {
                    result.decision = ClickDecision::PassThroughGather;
                    return result;
                }
            }

            result.decision = ClickDecision::InterceptTool;
            result.target = {mapId, sid, pos, tool, toolConfig, steps};
            return result;
        } catch (...) {
            result.decision = ClickDecision::PassThroughOther;
            return result;
        }
    }

    // Per-frame Game tick: advances incremental scene scan, drives pending protocol/auto-hit tasks,
    // updates nearby HUD summary, and dispatches queued intercepts or gather-key presses.
    void Tick(const CabbirdIl2CppApiV2& api, const CabbirdUnityPlayerSnapshotV1& player,
              const Settings& settings, bool gatherKeyPressed,
              const std::vector<InterceptedTarget>& intercepted, std::int32_t skipNativeSid,
              bool nativeNonGatherJustRan, NearbySummary& outSummary, std::string& outWarning) {
        outSummary = {};
        if (!PlayerValid(player)) return;
        if (!settings.enabled && intercepted.empty() && activeReplies_.empty() &&
            pendingProtocol_.empty() && pendingNativeHits_.empty()) {
            cachedSummary_ = {};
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
        StepPendingProtocol(r, map, now);
        StepPendingNativeHits(r, map, now);

        const rt::Vec3 playerPos{
            static_cast<float>(player.position[0]),
            static_cast<float>(player.position[1]),
            static_cast<float>(player.position[2])};

        // 1. Dispatch any Type 3 targets intercepted by the TryTriggerButtonClick hook.
        if (settings.enabled && settings.includeType3Tool) {
            for (const auto& target : intercepted) {
                DispatchInterceptedTool(r, map, target, settings, now, outWarning);
            }
        }

        // 2. Refresh lightweight nearby summary (every ~120ms, or immediately on key press).
        const bool needScan = gatherKeyPressed ||
                              (settings.enabled && settings.showOverlayHint && now >= nextOverlayScan_);
        if (!needScan) {
            outSummary = cachedSummary_;
            return;
        }
        nextOverlayScan_ = now + 0.12;

        const auto interactScan = ScanInteracts(r, playerPos, settings.gatherRange);
        std::vector<Candidate> candidates;
        CollectCandidates(r, map, playerPos, settings, now, interactScan, skipNativeSid, candidates);

        // Compute overlay HUD summary from current candidates.
        NearbySummary summary{};
        summary.hasNativeOtherPrompt = interactScan.hasNativeOtherPrompt;
        for (const auto& c : candidates) {
            ++summary.totalInRange;
            if (!c.hasNativePrompt) ++summary.hiddenFromNativePrompt;
        }
        if (!candidates.empty()) summary.nearestKind = candidates.front().kind;
        cachedSummary_ = summary;
        outSummary = summary;

        // 3. If the player pressed the gather key, execute unified one-press gather!
        if (!gatherKeyPressed || !settings.enabled) return;
        if (settings.yieldToOtherPrompts && (nativeNonGatherJustRan || interactScan.hasNativeOtherPrompt)) {
            return;
        }

        const std::size_t budget =
            settings.gatherAllInRange ? static_cast<std::size_t>(settings.maxPerPress) : 1u;
        std::size_t dispatched{};
        const auto tools = ReadBestTools(r);

        for (const auto& candidate : candidates) {
            if (dispatched >= budget) break;
            // If the player pressed the vanilla F key while a native Type 1 prompt is already active,
            // the game itself handles that object natively; skip duplicating the exact same click.
            if (candidate.kind == GatherKind::Direct && candidate.hasNativePrompt &&
                settings.gatherKey == kDefaultGatherKey &&
                (skipNativeSid == 0 || candidate.sid == skipNativeSid)) {
                if (!settings.gatherAllInRange) ++dispatched;
                continue;
            }
            if (ExecuteCandidate(r, map, candidate, tools, settings, now, outWarning)) {
                ++dispatched;
            }
        }
    }

    // Must be called from the Game stop cleanup callback before Unload.
    void CleanupGame(const CabbirdIl2CppApiV2& api) noexcept {
        try {
            rt::Runtime r(api, &cache_);
            ResetScene(r);
        } catch (...) {}
        cache_.Clear();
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
        for (auto& [id, job] : pendingProtocol_) {
            (void)id;
            if (!job.stateReply.Release(il2cpp)) ok = false;
        }
        pendingProtocol_.clear();
        pendingNativeHits_.clear();
        return ok;
    }

private:
    struct BreakMeta {
        std::int32_t tool{};
        std::int32_t steps{1};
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

    struct ServerState {
        bool complete{};
        bool present{};
        std::uint32_t step{};
        std::uint32_t hp{};
    };

    struct InteractEntry {
        std::int32_t sid{};
        std::int32_t mapId{};
        rt::Vec3 position{};
        GatherKind kind{GatherKind::None};
        bool canTrigger{};
        bool animBusy{};
    };

    struct InteractScan {
        bool hasNativeOtherPrompt{};
        std::vector<InteractEntry> gatherEntries;
        std::unordered_map<std::int32_t, InteractEntry> byMapId;
    };

    struct Candidate {
        GatherKind kind{GatherKind::None};
        std::int32_t mapId{};
        std::int32_t sid{};
        std::int32_t entityId{};
        std::int32_t configId{};
        rt::Vec3 position{};
        double distanceSq{};
        std::int32_t tool{};
        std::int32_t steps{1};
        bool playable{};
        bool hasNativePrompt{};
        bool dynamic{};
    };

    struct ReplyTask {
        std::int32_t mapId{};
        rt::Vec3 position{};
        GatherKind kind{GatherKind::None};
        std::int32_t tool{};
        std::int32_t toolConfig{};
        std::int32_t steps{1};
        bool allowFallbackState{};
        double sentAt{};
        rt::ReplyInbox inbox;
    };

    struct ProtocolJob {
        std::int32_t mapId{};
        rt::Vec3 position{};
        std::int32_t tool{};
        std::int32_t toolConfig{};
        std::int32_t steps{1};
        double readyAt{};
        double startedAt{};
        double lastStateSentAt{};
        int stateRetries{};
        rt::ReplyInbox stateReply;
    };

    struct NativeHitJob {
        std::int32_t mapId{};
        std::int32_t sid{};
        rt::Vec3 position{};
        std::int32_t tool{};
        std::int32_t toolConfig{};
        std::int32_t maxHits{5};
        std::int32_t hitsIssued{};
        double nextHitAt{};
        double deadline{};
    };

    struct ScanWork {
        bool active{};
        bool buildingBreakable{};
        std::size_t typeIndex{};
        std::size_t idIndex{};
        std::vector<std::int32_t> currentIds;
        std::vector<DirectNode> nextDirect;
        std::vector<BreakableNode> nextBreakable;
        std::set<std::int32_t> seenDirect;
        std::set<std::int32_t> seenBreakable;
    };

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
        if (const auto* inLoading = r.TryMethod("Azur.Gameplay.Flows.GameFlow", "get_inLoading", "System.Boolean", {}, true)) {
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

    static rt::Vec3 ReadVector3(rt::Runtime& r, rt::Object* boxed) {
        rt::Require(boxed != nullptr, "Vector3 object is null");
        const auto vec = r.Value<rt::Vec3>(boxed, "UnityEngine.Vector3");
        rt::Require(ValidPos(vec), "Vector3 position is invalid");
        return vec;
    }

    static rt::Vec3 ReadInteractPos(rt::Runtime& r, rt::Object* obj) {
        return ReadVector3(r, r.Invoke(r.Method(kInteractObj, "GetWorldPosition", "UnityEngine.Vector3"), obj));
    }

    static std::int32_t ResolveInteractMapId(rt::Runtime& r, rt::Object* obj, std::int32_t fallbackSid) {
        if (auto* host = r.Invoke(r.Method(kInteractObj, "get_Host", kInteractHost), obj)) {
            if (auto* entity = r.Invoke(r.Method(kInteractHost, "GetWorldEntity", kWorldEntity), host)) {
                const auto guid = r.Value<std::int32_t>(
                    r.Invoke(r.Method(kWorldEntity, "GetWorldGuid", "System.Int32"), entity));
                if (guid > 0) return guid;
            }
        }
        return fallbackSid;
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

    static std::array<std::int32_t, 3> ReadBestTools(rt::Runtime& r) {
        std::array<std::int32_t, 3> tools{};
        const auto* getStore = r.TryMethod("Lens.Gameplay.UI.CollectionToolStore", "GetStore",
                                           "Lens.Gameplay.UI.CollectionToolStore", {}, true);
        if (!getStore) return tools;
        auto* store = r.Invoke(getStore);
        if (!store) return tools;
        const auto* getBest = r.TryMethod(r.ClassOf(store), "GetBestToolConfigId", "System.Int32", {"System.Int32"});
        if (!getBest) return tools;
        for (std::int32_t tool : {1, 2}) {
            auto arg = tool;
            tools[static_cast<std::size_t>(tool)] = r.Value<std::int32_t>(r.Invoke(getBest, store, {&arg}));
        }
        return tools;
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

    static ServerState ReadServerState(rt::Runtime& r, rt::Object* map, std::int32_t id) {
        auto arg = id;
        auto* data = r.Invoke(
            r.Method(kMap, "GetServerData", "Azur.Gameplay.World.Service.Map.ObjectServerData", {"System.Int32"}),
            map, {&arg});
        if (!data) return {IsObjectComplete(r, map, id), false, 0u, 0u};
        auto* state = r.FieldBox(data, "stateData", "Azur.Gameplay.World.Service.Map.CommonState.StateData");
        return {
            r.Read<bool>(data, "complete", "System.Boolean"),
            true,
            r.Read<std::uint32_t>(state, "step", "System.UInt32"),
            r.Read<std::uint32_t>(state, "curHp", "System.UInt32")};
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
        interactCollectTool_ = r.Enum(kWireInteractType, "InteractCollectTool");
        interactAttacked_ = r.Enum(kWireInteractType, "InteractAttacked");
        btnClickReason_ = r.Enum(kInteractReason, "BtnClick");
        protoWorldObjInteract_ = r.TryEnum("Protocal.ProtoID.CSProtoIDType", "CSProtoWorldObjInteract").value_or(0);
        netChannelMain_ = r.TryEnum("Lens.Framework.Managers.NetChannel", "Main").value_or(0);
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
        if (const auto it = breakableById_.find(mapId); it != breakableById_.end()) {
            const auto& node = breakableNodes_[it->second];
            return BreakMeta{node.tool, node.steps};
        }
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
    }

    void StartSceneScan(rt::Runtime& r, rt::Object* map) {
        scan_ = {};
        scan_.active = true;
        scan_.buildingBreakable = false;
        scan_.typeIndex = 0u;
        scan_.idIndex = 0u;

        // Also capture respawning KiboEggs from reborn positions if exposed.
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
                auto cityArg = city;
                auto typeArg = found->second;
                auto* list = r.Invoke(
                    r.Method(kMap, "GetObjectsIdByType", "System.Collections.Generic.List<System.Int32>",
                             {"System.Int32", kObjectType}),
                    map, {&cityArg, &typeArg});
                scan_.currentIds = r.Ints(list);
                if (scan_.currentIds.empty()) {
                    ++scan_.typeIndex;
                    continue;
                }
            }

            while (budget < kBudgetPerFrame && scan_.idIndex < scan_.currentIds.size()) {
                const auto id = scan_.currentIds[scan_.idIndex++];
                ++budget;
                if (id <= 0) continue;

                rt::Vec3 pos{};
                std::int32_t spawnerId{};
                bool foundPos = false;

                auto idArg = id;
                auto cityArg = city;
                auto* row = r.Invoke(
                    r.Method("Azur.Gameplay.Table.TDWorldmapTable", "GetData", "Azur.Gameplay.Table.TDWorldmap",
                             {"System.Int32", "System.Int32"}, true),
                    nullptr, {&idArg, &cityArg});
                if (row && r.PropertyValue<std::int32_t>(row, "id") == id &&
                    r.PropertyValue<std::int32_t>(row, "cityId") == city) {
                    pos = ReadVector3(r, r.GetProperty(row, "Position", "UnityEngine.Vector3"));
                    spawnerId = r.PropertyValue<std::int32_t>(row, "spawnerId");
                    foundPos = true;
                } else if (const auto* getDyn = r.TryMethod(kMap, "GetDynamicData",
                                                            "Azur.Gameplay.Table.WorldMapObjCfgData",
                                                            {"System.Int32"})) {
                    auto* dyn = r.Invoke(getDyn, map, {&idArg});
                    if (dyn && r.Read<std::int32_t>(dyn, "worldMapId", "System.Int32") == id &&
                        r.Read<std::int32_t>(dyn, "mapId", "System.Int32") == city) {
                        pos = ReadVector3(r, r.FieldBox(dyn, "pos", "UnityEngine.Vector3"));
                        spawnerId = r.Read<std::int32_t>(dyn, "spawnerId", "System.Int32");
                        foundPos = true;
                    }
                }
                if (!foundPos || !ValidPos(pos)) continue;

                if (isBreakable) {
                    if (!scan_.seenBreakable.insert(id).second) continue;
                    const auto meta = BreakMetaBySpawner(r, spawnerId);
                    if (!meta) continue;
                    scan_.nextBreakable.push_back({id, pos, meta->tool, meta->steps, isPlayable});
                } else {
                    if (!scan_.seenDirect.insert(id).second) continue;
                    scan_.nextDirect.push_back({id, pos, false});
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

        for (auto* obj : r.Items(dict, 4096u)) {
            if (!obj) continue;
            if (!r.PropertyValue<bool>(obj, "IsEnabled")) continue;
            const bool canTrigger = r.PropertyValue<bool>(obj, "CanTrigger");
            auto* action = r.Invoke(r.Method(kInteractObj, "GetAction", kInteractAction), obj);
            if (!action) continue;
            const auto actionName = r.TypeName(action);

            GatherKind kind = GatherKind::None;
            if (actionName == kSimpleCollection) {
                kind = GatherKind::Direct;
            } else if (actionName.ends_with(".HitCollectionAction")) {
                kind = GatherKind::Tool;
            } else {
                // Any enabled, currently triggerable non-gather interact (NPC, chest, waypoint, etc.)
                // flags yield-to-other-prompts so pressing F does not hijack dialogues or menus.
                if (canTrigger) scan.hasNativeOtherPrompt = true;
                continue;
            }

            const auto pos = ReadInteractPos(r, obj);
            if (DistanceSq(pos, playerPos) > rangeSq) continue;

            const auto sid = r.Value<std::int32_t>(r.Invoke(r.Method(kInteractObj, "GetSID", "System.Int32"), obj));
            const auto mapId = ResolveInteractMapId(r, obj, sid);
            const auto animProc = r.Read<std::int32_t>(action, "m_InteractAnimProcessID", "System.Int32");
            InteractEntry entry{sid, mapId, pos, kind, canTrigger, animProc != -1};
            scan.gatherEntries.push_back(entry);
            if (mapId > 0) scan.byMapId[mapId] = entry;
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

        const auto onCooldown = [&](std::int32_t mapId) {
            if (mapId <= 0) return false;
            if (pendingProtocol_.contains(mapId) || pendingNativeHits_.contains(mapId)) return true;
            const auto it = mapCooldown_.find(mapId);
            return it != mapCooldown_.end() && it->second > now;
        };

        // A. Live WorldInteractManager gatherable entries (Type 1 SimpleCollectionAction + Type 3 HitCollectionAction).
        for (const auto& entry : interacts.gatherEntries) {
            if (entry.animBusy) continue;
            if (entry.kind == GatherKind::Direct && !settings.includeType1Direct) continue;
            if (entry.kind == GatherKind::Tool && !settings.includeType3Tool) continue;
            if (entry.mapId > 0 && onCooldown(entry.mapId)) continue;
            if (entry.sid > 0 && skipNativeSid != 0 && entry.sid == skipNativeSid && settings.gatherAllInRange) {
                continue;
            }
            if (entry.mapId > 0 && IsObjectComplete(r, map, entry.mapId)) continue;

            Candidate c{};
            c.kind = entry.kind;
            c.mapId = entry.mapId;
            c.sid = entry.sid;
            c.position = entry.position;
            c.distanceSq = DistanceSq(entry.position, playerPos);
            c.hasNativePrompt = entry.canTrigger;
            if (entry.kind == GatherKind::Tool && entry.mapId > 0) {
                if (const auto meta = ResolveBreakMetaForObject(r, map, city_, entry.mapId)) {
                    c.tool = meta->tool;
                    c.steps = meta->steps;
                } else {
                    c.tool = 1;
                    c.steps = 3;
                }
            }
            if (entry.mapId > 0) seenMapIds.insert(entry.mapId);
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
                        c.position = node.position;
                        c.distanceSq = d2;
                        c.dynamic = node.dynamic;
                        if (const auto it = interacts.byMapId.find(node.id); it != interacts.byMapId.end()) {
                            c.sid = it->second.sid;
                            c.hasNativePrompt = it->second.canTrigger;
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
                        c.position = node.position;
                        c.distanceSq = d2;
                        c.tool = node.tool;
                        c.steps = node.steps;
                        c.playable = node.playable;
                        if (const auto it = interacts.byMapId.find(node.id); it != interacts.byMapId.end()) {
                            c.sid = it->second.sid;
                            c.hasNativePrompt = it->second.canTrigger;
                        }
                        seenMapIds.insert(node.id);
                        out.push_back(c);
                    }
                }
            }
        }

        // D. Live loaded BreakableItem units not yet covered by static cache (e.g. during initial scan).
        if ((settings.includeType2Attack || settings.includeType3Tool) && !cacheReady_) {
            CollectLiveWorldBreakables(r, map, playerPos, rangeSq, settings, now, seenMapIds, out);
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
                                    const Settings& settings, double now, std::set<std::int32_t>& seenMapIds,
                                    std::vector<Candidate>& out) {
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
            const auto objType = r.Read<std::int32_t>(unit, "ObjectType", kObjectType);
            const bool isBreak = (breakIt != objectTypes_.end() && objType == breakIt->second);
            const bool isPlay = (playIt != objectTypes_.end() && objType == playIt->second);
            if (!isBreak && !(isPlay && settings.includePlayableBreakable)) continue;

            const auto id = r.PropertyValue<std::int32_t>(unit, "WorldMapId");
            if (id <= 0 || seenMapIds.contains(id)) continue;
            if (pendingProtocol_.contains(id) || pendingNativeHits_.contains(id)) continue;
            if (const auto cd = mapCooldown_.find(id); cd != mapCooldown_.end() && cd->second > now) continue;

            rt::Object* posBox{};
            if (const auto* getPos = r.TryMethod(r.ClassOf(unit), "get_Position", "UnityEngine.Vector3")) {
                posBox = r.Invoke(getPos, unit);
            }
            if (!posBox) continue;
            const auto pos = ReadVector3(r, posBox);
            const double d2 = DistanceSq(pos, playerPos);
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
            c.position = pos;
            c.distanceSq = d2;
            c.tool = meta->tool;
            c.steps = meta->steps;
            c.playable = isPlay;
            seenMapIds.insert(id);
            out.push_back(c);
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
            if (!r.Value<bool>(r.Invoke(r.Method(kEntityHandle, "IsValid", "System.Boolean"), handle))) continue;
            auto* entity = r.Invoke(r.Method(kEntityHandle, "get_entity", kEntity), handle);
            if (!entity) continue;
            auto* data = r.Ref(entity, "data");
            if (!data || !r.Is(data, baseDataCls)) continue;

            const auto entityId = r.Read<std::int32_t>(data, "<entityId>k__BackingField", "System.Int32");
            const auto configId = r.Read<std::int32_t>(data, "<configId>k__BackingField", "System.Int32");
            if (entityId <= 0 || configId <= 0) continue;
            if (const auto cd = looseCooldown_.find(entityId); cd != looseCooldown_.end() && cd->second > now) continue;
            if (itemCls && r.Is(entity, itemCls) &&
                r.Read<std::int32_t>(data, "<registeredID>k__BackingField", "System.Int32") > 0) {
                continue;
            }
            const auto pos = ReadVector3(
                r, r.Invoke(r.Method(kBaseData, "GetPosition", "UnityEngine.Vector3"), data));
            const double d2 = DistanceSq(pos, playerPos);
            if (d2 > rangeSq) continue;

            Candidate c{};
            c.kind = GatherKind::LooseDrop;
            c.entityId = entityId;
            c.configId = configId;
            c.position = pos;
            c.distanceSq = d2;
            c.hasNativePrompt = false;
            out.push_back(c);
        }
    }

    void DispatchInterceptedTool(rt::Runtime& r, rt::Object* map, const InterceptedTarget& target,
                                 const Settings& settings, double now, std::string& outWarning) {
        if (target.mapId <= 0) return;
        if (pendingProtocol_.contains(target.mapId) || pendingNativeHits_.contains(target.mapId)) return;
        if (IsObjectComplete(r, map, target.mapId)) return;

        Candidate c{};
        c.kind = (target.tool == 0) ? GatherKind::Attack : GatherKind::Tool;
        c.mapId = target.mapId;
        c.sid = target.sid;
        c.position = target.position;
        c.tool = target.tool;
        c.steps = std::max<std::int32_t>(1, target.steps);

        std::array<std::int32_t, 3> tools{};
        if (target.tool >= 1 && target.tool <= 2) {
            tools[static_cast<std::size_t>(target.tool)] = target.toolConfig;
        }
        static_cast<void>(ExecuteCandidate(r, map, c, tools, settings, now, outWarning));
    }

    bool ExecuteCandidate(rt::Runtime& r, rt::Object* map, const Candidate& c,
                          const std::array<std::int32_t, 3>& tools, const Settings& settings, double now,
                          std::string& outWarning) {
        if (c.kind == GatherKind::LooseDrop) {
            looseCooldown_[c.entityId] = now + 2.0;
            SendTryInteract(r, map, c.configId, c.entityId, interactNormal_, 0, 0, c.position, GatherKind::LooseDrop,
                            1, false, now);
            return true;
        }

        if (c.kind == GatherKind::Direct) {
            mapCooldown_[c.mapId] = now + 2.5;
            if (c.sid > 0 && TryNativeInteractClick(r, c.sid)) return true;
            if (c.mapId > 0) {
                SendTryInteract(r, map, c.mapId, 0, interactNormal_, 0, 0, c.position, GatherKind::Direct, 1, false,
                                now);
                return true;
            }
            return false;
        }

        // Type 2 (Attack) and Type 3 (Tool)
        std::int32_t toolConfig = 0;
        if (c.tool > 0) {
            if (c.tool >= 1 && c.tool <= 2) toolConfig = tools[static_cast<std::size_t>(c.tool)];
            if (toolConfig <= 0) {
                outWarning = "Missing required gathering tool for type " + std::to_string(c.tool);
                mapCooldown_[c.mapId] = now + 3.0;
                return false;
            }
        }

        if (settings.instantToolMode) {
            return ExecuteInstantBreakable(r, map, c, toolConfig, now, outWarning);
        }
        return ExecuteNativeHitBreakable(r, map, c, toolConfig, now);
    }

    bool TryNativeInteractClick(rt::Runtime& r, std::int32_t sid) {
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
        auto reason = btnClickReason_;
        r.Invoke(r.Method(kInteractObj, "TriggerInteractEvt", "System.Void", {kInteractReason}), obj, {&reason});
        return true;
    }

    bool ExecuteInstantBreakable(rt::Runtime& r, rt::Object* map, const Candidate& c, std::int32_t toolConfig,
                                 double now, std::string& outWarning) {
        const auto state = ReadServerState(r, map, c.mapId);
        if (state.complete) {
            mapCooldown_[c.mapId] = now + 15.0;
            return false;
        }

        const std::int32_t wireKind = (c.tool == 0) ? interactAttacked_ : interactCollectTool_;
        const bool alreadyBroken =
            state.present && state.step >= static_cast<std::uint32_t>(c.steps) && state.hp == 0u;

        // Standard single-hit Type 2 BreakableItem can finish immediately via TryInteractObject(InteractAttacked).
        // If server requires a preceding state-zero packet (e.g. PlayableBreakableItem or multi-step),
        // the reply callback or explicit branch sends CSWorldMapObjInteract automatically.
        if (alreadyBroken || (c.tool == 0 && !c.playable && c.steps <= 1)) {
            mapCooldown_[c.mapId] = now + 4.0;
            SendTryInteract(r, map, c.mapId, 0, wireKind, c.tool, toolConfig, c.position, c.kind, c.steps,
                            c.tool == 0, now);
            return true;
        }

        // Send CSWorldMapObjInteract with step = allStep, curHp = 0, then complete on reply / state flip.
        try {
            ProtocolJob job{};
            job.mapId = c.mapId;
            job.position = c.position;
            job.tool = c.tool;
            job.toolConfig = toolConfig;
            job.steps = std::max<std::int32_t>(1, c.steps);
            job.startedAt = now;
            job.lastStateSentAt = now;
            job.readyAt = now + 0.30;
            job.stateReply.Create(r);

            SendBreakableStatePacket(r, job.mapId, job.position, wireKind, job.tool, job.toolConfig, job.steps,
                                     job.stateReply.Callback(r));
            mapCooldown_[c.mapId] = now + 6.0;
            pendingProtocol_.emplace(c.mapId, std::move(job));
            return true;
        } catch (const std::exception& e) {
            outWarning = std::string("Instant protocol unavailable, falling back to native auto-hit: ") + e.what();
            return ExecuteNativeHitBreakable(r, map, c, toolConfig, now);
        }
    }

    bool ExecuteNativeHitBreakable(rt::Runtime& r, rt::Object* map, const Candidate& c, std::int32_t toolConfig,
                                   double now) {
        NativeHitJob job{};
        job.mapId = c.mapId;
        job.sid = c.sid;
        job.position = c.position;
        job.tool = c.tool;
        job.toolConfig = toolConfig;
        job.maxHits = std::clamp(c.steps + 3, 2, 12);
        job.deadline = now + 6.0;

        if (DeliverNativeHit(r, job)) {
            job.hitsIssued = 1;
            job.nextHitAt = now + 0.30;
            mapCooldown_[c.mapId] = now + 4.0;
            pendingNativeHits_[c.mapId] = job;
            return true;
        }

        // If BreakableItem unit isn't loaded or doesn't expose OnDamageToDestroy, fall back for Type 2.
        if (c.tool == 0) {
            mapCooldown_[c.mapId] = now + 4.0;
            SendTryInteract(r, map, c.mapId, 0, interactAttacked_, 0, 0, c.position, c.kind, c.steps, true, now);
            return true;
        }
        return false;
    }

    bool DeliverNativeHit(rt::Runtime& r, const NativeHitJob& job) {
        // Path 1: Resolve BreakableItem unit directly from WorldMapMgr.GetWorldMapUnit(mapId).
        if (auto* mgr = r.Invoke(r.Method(kWorld, "get_WorldMapMgr", kWorldMapMgr, {}, true))) {
            if (const auto* getUnit = r.TryMethod(r.ClassOf(mgr), "GetWorldMapUnit", kWorldUnit, {"System.Int32"})) {
                auto idArg = job.mapId;
                if (auto* unit = r.Invoke(getUnit, mgr, {&idArg})) {
                    if (const auto* destroy =
                            r.TryMethod(r.ClassOf(unit), "OnDamageToDestroy", "System.Void", {"UnityEngine.Vector3"})) {
                        auto aim = job.position;
                        r.Invoke(destroy, unit, {&aim});
                        return true;
                    }
                }
            }
        }

        // Path 2: Resolve BreakableItem via HitCollectionAction.GetBreakableItem / GetBreakableItemByGuid.
        auto* interactMgr = r.Invoke(r.Method(kWorld, "get_InteractMgr", kInteractMgr, {}, true));
        if (!interactMgr) return false;
        auto* dict = r.Ref(
            interactMgr, "m_AllWorldInteracts",
            "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.World.WorldInteract.WorldInteractObject>");
        if (!dict) return false;

        rt::Object* obj = (job.sid > 0) ? LookupInteractBySid(r, dict, job.sid) : nullptr;
        if (!obj) {
            for (auto* candidate : r.Items(dict, 4096u)) {
                if (!candidate) continue;
                const auto sid =
                    r.Value<std::int32_t>(r.Invoke(r.Method(kInteractObj, "GetSID", "System.Int32"), candidate));
                if (ResolveInteractMapId(r, candidate, sid) == job.mapId) {
                    obj = candidate;
                    break;
                }
            }
        }
        if (!obj) return false;
        auto* action = r.Invoke(r.Method(kInteractObj, "GetAction", kInteractAction), obj);
        if (!action || !r.TypeName(action).ends_with(".HitCollectionAction")) return false;

        for (const auto candidateId : {job.mapId, job.sid}) {
            if (candidateId <= 0) continue;
            for (const char* getter : {"GetBreakableItem", "GetBreakableItemByGuid"}) {
                const auto* getUnit =
                    r.TryMethod(r.ClassOf(action), getter, kBreakableUnit, {"System.Int32"});
                if (!getUnit) continue;
                auto arg = candidateId;
                auto* unit = r.Invoke(getUnit, action, {&arg});
                if (!unit) continue;
                const auto* destroy =
                    r.TryMethod(r.ClassOf(unit), "OnDamageToDestroy", "System.Void", {"UnityEngine.Vector3"});
                if (!destroy) continue;
                auto aim = job.position;
                r.Invoke(destroy, unit, {&aim});
                return true;
            }
        }
        return false;
    }

    void SendBreakableStatePacket(rt::Runtime& r, std::int32_t mapId, const rt::Vec3& position,
                                  std::int32_t wireKind, std::int32_t tool, std::int32_t toolConfig,
                                  std::int32_t steps, rt::Object* callback) {
        rt::Require(protoWorldObjInteract_ > 0, "CSProtoWorldObjInteract enum unavailable");

        auto* request = r.New("Protocal.Cs.CSWorldMapObjInteract");
        auto* entry = r.New("Protocal.Cs.CSWorldMapObjInteract.WorldMapObjInteract");
        auto* object = r.New("Protocal.Cs.WorldObj");
        auto* state = r.New("Protocal.Cs.WorldObj.StateData");

        r.SetMember(object, "objId", r.Box<std::uint32_t>(static_cast<std::uint32_t>(mapId)));
        r.SetMember(state, "step", r.Box<std::uint32_t>(static_cast<std::uint32_t>(steps)));
        r.SetMember(state, "complete", r.Box<bool>(false));
        r.SetMember(state, "curHp", r.Box<std::uint32_t>(0u));
        r.SetMember(object, "state_data", state);
        r.SetMember(entry, "obj", object);

        auto pt = position;
        auto* serverPos = r.Invoke(
            r.Method("ProtoHelper", "ToServerPos", "Protocal.Cs.Position", {"UnityEngine.Vector3"}, true), nullptr,
            {&pt});
        rt::Require(serverPos != nullptr, "ProtoHelper.ToServerPos returned null");
        r.SetMember(entry, "pos", serverPos);
        r.SetMember(entry, "interactType", r.Box<std::uint32_t>(static_cast<std::uint32_t>(wireKind)));
        r.SetMember(entry, "toolType", r.Box<std::int32_t>(tool));
        r.SetMember(entry, "toolCfgId", r.Box<std::uint32_t>(static_cast<std::uint32_t>(toolConfig)));

        auto* objs = r.GetMember(request, "objs");
        rt::Require(objs != nullptr, "CSWorldMapObjInteract.objs list unavailable");
        r.Invoke(
            r.Method(r.ClassOf(objs), "Add", "System.Void",
                     {"Protocal.Cs.CSWorldMapObjInteract.WorldMapObjInteract"}),
            objs, {entry});

        auto code = protoWorldObjInteract_;
        auto channel = netChannelMain_;
        bool mask = false;
        r.Invoke(
            r.Method("Azur.Gameplay.Core.Net.NetManager", "SendMessage", "System.Void",
                     {"Protocal.ProtoID.CSProtoIDType", "ProtoBuf.IExtensible",
                      "Azur.Gameplay.Core.Net.OnNetMsgCallback", "System.Boolean",
                      "Lens.Framework.Managers.NetChannel"},
                     true),
            nullptr, {&code, request, callback, &mask, &channel});
    }

    void SendTryInteract(rt::Runtime& r, rt::Object* map, std::int32_t idOrConfig, std::int32_t entityId,
                         std::int32_t wireKind, std::int32_t tool, std::int32_t toolConfig,
                         const rt::Vec3& position, GatherKind kind, std::int32_t steps, bool allowFallbackState,
                         double now) {
        const auto* method = r.Method(
            kMap, "TryInteractObject", "System.Void",
            {"System.Int32", "System.Int32", "System.Boolean", kWireInteractType, "System.Boolean",
             "Azur.Gameplay.Core.Net.OnNetMsgCallback", "System.Int32", "System.Int32",
             "Protocal.Cs.ExtWorldContext", "System.UInt32", "System.UInt32"});

        auto task = std::make_unique<ReplyTask>();
        task->mapId = (entityId == 0) ? idOrConfig : 0;
        task->position = position;
        task->kind = kind;
        task->tool = tool;
        task->toolConfig = toolConfig;
        task->steps = steps;
        task->allowFallbackState = allowFallbackState;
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
        auto* service = r.Invoke(r.Method(kWorld, "get_service", kScene, {}, true));
        auto* map = service ? r.Ref(service, "map", kMap) : nullptr;
        for (auto it = activeReplies_.begin(); it != activeReplies_.end();) {
            auto& task = **it;
            const auto reply = task.inbox.Poll(r);
            if (reply) {
                const bool accepted = (reply->code == 0);
                if (task.mapId > 0) {
                    mapCooldown_[task.mapId] = now + (accepted ? 15.0 : 4.0);
                    // If a direct Type 2 InteractAttacked was rejected by server state check,
                    // follow up once with an explicit CSWorldMapObjInteract state-zero packet.
                    if (!accepted && task.allowFallbackState && map && !pendingProtocol_.contains(task.mapId) &&
                        !IsObjectComplete(r, map, task.mapId)) {
                        try {
                            ProtocolJob job{};
                            job.mapId = task.mapId;
                            job.position = task.position;
                            job.tool = task.tool;
                            job.toolConfig = task.toolConfig;
                            job.steps = std::max<std::int32_t>(1, task.steps);
                            job.startedAt = now;
                            job.lastStateSentAt = now;
                            job.readyAt = now + 0.30;
                            job.stateReply.Create(r);
                            SendBreakableStatePacket(r, job.mapId, job.position, interactAttacked_, 0, 0, job.steps,
                                                     job.stateReply.Callback(r));
                            pendingProtocol_.emplace(task.mapId, std::move(job));
                        } catch (...) {}
                    }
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

    void StepPendingProtocol(rt::Runtime& r, rt::Object* map, double now) {
        for (auto it = pendingProtocol_.begin(); it != pendingProtocol_.end();) {
            auto& job = it->second;
            const auto state = ReadServerState(r, map, job.mapId);
            if (state.complete) {
                mapCooldown_[job.mapId] = now + 15.0;
                job.stateReply.Reset(r);
                it = pendingProtocol_.erase(it);
                continue;
            }

            bool replyAccepted = false;
            if (const auto reply = job.stateReply.Poll(r)) {
                replyAccepted = (reply->code == 0);
                job.stateReply.Reset(r);
                if (!replyAccepted) {
                    // Server rejected state sync; give up cleanly rather than looping.
                    mapCooldown_[job.mapId] = now + 5.0;
                    it = pendingProtocol_.erase(it);
                    continue;
                }
            }

            const bool stateReady =
                state.present && state.step >= static_cast<std::uint32_t>(job.steps) && state.hp == 0u;
            if (replyAccepted || (now >= job.readyAt && stateReady)) {
                const auto wireKind = (job.tool == 0) ? interactAttacked_ : interactCollectTool_;
                const auto kind = (job.tool == 0) ? GatherKind::Attack : GatherKind::Tool;
                mapCooldown_[job.mapId] = now + 6.0;
                SendTryInteract(r, map, job.mapId, 0, wireKind, job.tool, job.toolConfig, job.position, kind,
                                job.steps, false, now);
                job.stateReply.Reset(r);
                it = pendingProtocol_.erase(it);
                continue;
            }

            if (now - job.startedAt > 6.0) {
                mapCooldown_[job.mapId] = now + 4.0;
                job.stateReply.Reset(r);
                it = pendingProtocol_.erase(it);
                continue;
            }

            if (now - job.lastStateSentAt >= 1.2 && job.stateRetries < 1) {
                try {
                    const auto wireKind = (job.tool == 0) ? interactAttacked_ : interactCollectTool_;
                    job.stateReply.Reset(r);
                    job.stateReply.Create(r);
                    SendBreakableStatePacket(r, job.mapId, job.position, wireKind, job.tool, job.toolConfig,
                                             job.steps, job.stateReply.Callback(r));
                    job.lastStateSentAt = now;
                    job.readyAt = now + 0.35;
                    ++job.stateRetries;
                } catch (...) {
                    job.stateReply.Reset(r);
                    it = pendingProtocol_.erase(it);
                    continue;
                }
            }
            ++it;
        }
    }

    void StepPendingNativeHits(rt::Runtime& r, rt::Object* map, double now) {
        for (auto it = pendingNativeHits_.begin(); it != pendingNativeHits_.end();) {
            auto& job = it->second;
            if (IsObjectComplete(r, map, job.mapId)) {
                mapCooldown_[job.mapId] = now + 15.0;
                it = pendingNativeHits_.erase(it);
                continue;
            }
            if (now >= job.deadline || job.hitsIssued >= job.maxHits) {
                mapCooldown_[job.mapId] = now + 3.0;
                it = pendingNativeHits_.erase(it);
                continue;
            }
            if (now >= job.nextHitAt) {
                static_cast<void>(DeliverNativeHit(r, job));
                ++job.hitsIssued;
                job.nextHitAt = now + 0.30;
            }
            ++it;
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
        for (auto& [id, job] : pendingProtocol_) {
            (void)id;
            job.stateReply.Reset(r);
        }
        pendingProtocol_.clear();
        pendingNativeHits_.clear();
        mapCooldown_.clear();
        looseCooldown_.clear();
        directNodes_.clear();
        breakableNodes_.clear();
        directGrid_.clear();
        breakableGrid_.clear();
        breakableById_.clear();
        scan_ = {};
        cachedSummary_ = {};
        cacheReady_ = false;
        cacheBuiltAt_ = 0.0;
        nextOverlayScan_ = 0.0;
        nextPrune_ = 0.0;
    }

    rt::Cache cache_;
    bool enumsBound_{};
    std::int32_t city_{};
    std::int32_t interactNormal_{};
    std::int32_t interactCollectTool_{};
    std::int32_t interactAttacked_{};
    std::int32_t btnClickReason_{};
    std::int32_t protoWorldObjInteract_{};
    std::int32_t netChannelMain_{};

    std::map<std::string, std::int32_t, std::less<>> objectTypes_;
    std::unordered_map<std::int32_t, std::optional<BreakMeta>> spawnerMeta_;
    std::vector<DirectNode> directNodes_;
    std::vector<BreakableNode> breakableNodes_;
    std::map<std::pair<int, int>, std::vector<std::size_t>> directGrid_;
    std::map<std::pair<int, int>, std::vector<std::size_t>> breakableGrid_;
    std::unordered_map<std::int32_t, std::size_t> breakableById_;
    ScanWork scan_;
    bool cacheReady_{};
    double cacheBuiltAt_{};
    double lastTime_{};
    double nextOverlayScan_{};
    double nextPrune_{};

    std::unordered_map<std::int32_t, double> mapCooldown_;
    std::unordered_map<std::int32_t, double> looseCooldown_;
    std::vector<std::unique_ptr<ReplyTask>> activeReplies_;
    std::unordered_map<std::int32_t, ProtocolJob> pendingProtocol_;
    std::unordered_map<std::int32_t, NativeHitJob> pendingNativeHits_;
    NearbySummary cachedSummary_{};
};

} // namespace one_press_gather

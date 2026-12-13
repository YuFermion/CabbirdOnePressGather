#include "gather_engine.hpp"
#include "plugin_metadata.hpp"
#include "settings.hpp"

#include <cabbird/sdk/cpp.hpp>
#include <cabbird/sdk/localization.hpp>
#include <cabbird/sdk/services/game_lifecycle.h>
#include <cabbird/sdk/services/unity_method_hook.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using cabbird::sdk::Ok;
using cabbird::sdk::StringView;
using cabbird::sdk::Succeeded;
using namespace one_press_gather;

CabbirdStatusV1 MakeStatus(std::uint32_t code) noexcept {
    return {code, 0u, {nullptr, 0u}};
}

#define HAS_UI_FIELD(table, field) \
    ((table) != nullptr && \
     (table)->struct_size >= offsetof(CabbirdUiServiceV1, field) + sizeof((table)->field) && \
     (table)->field != nullptr)

struct MethodHookSlot {
    CabbirdUnityMethodHookInfoV1 info{sizeof(info)};
    std::uintptr_t passthrough{};
    const CabbirdMethodInfoV1* method{};
    bool attempted{};
};

struct MethodHookLease final {
    const CabbirdUnityMethodHookServiceV1* service{};
    CabbirdGenerationHandleV1 lease{};

    MethodHookLease(const CabbirdUnityMethodHookServiceV1* hooks, CabbirdGenerationHandleV1 hookHandle) noexcept
        : service(hooks) {
        if (service && service->begin_callback && hookHandle.id != 0u) {
            if (!Succeeded(service->begin_callback(service->user, hookHandle, &lease))) {
                lease = {};
            }
        }
    }
    MethodHookLease(const MethodHookLease&) = delete;
    MethodHookLease& operator=(const MethodHookLease&) = delete;
    ~MethodHookLease() {
        if (service && service->end_callback && lease.id != 0u) {
            static_cast<void>(service->end_callback(service->user, lease));
        }
    }
    [[nodiscard]] explicit operator bool() const noexcept { return lease.id != 0u; }
};

struct Context {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}

    cabbird::sdk::Localizer text;
    SettingsStore store;
    Settings settings{};
    std::mutex settingsMutex;

    const CabbirdCoreServiceV1* core{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdInputServiceV1* input{};
    const CabbirdIl2CppServiceV2* il2cpp{};
    const CabbirdUnityPlayerServiceV1* player{};
    const CabbirdGameLifecycleServiceV1* lifecycle{};
    const CabbirdUnityMethodHookServiceV1* methodHooks{};

    CabbirdGenerationHandleV1 window{};
    CabbirdGenerationHandleV1 stopCleanup{};
    MethodHookSlot triggerHook{};

    GatherEngine engine;

    std::atomic<bool> running{};
    std::atomic<bool> capturingKey{};
    std::atomic<DWORD> gameThreadId{};

    std::mutex interceptMutex;
    std::vector<InterceptedTarget> interceptedQueue;
    std::atomic<std::int32_t> lastNativeGatherSid{};
    std::atomic<ULONGLONG> lastNativeGatherTick{};
    std::atomic<ULONGLONG> lastNativeOtherTick{};

    bool prevKeyDown{};
    std::uint64_t lastInputSequence{};
    std::uint64_t captureStartSequence{};

    std::mutex overlayMutex;
    NearbySummary overlaySummary{};

    std::mutex logMutex;
    std::string lastWarning;
};

std::atomic<Context*> g_active{};

void LogWarningOnce(Context& c, std::string_view message) noexcept {
    if (message.empty() || !c.core || !c.core->log) return;
    try {
        std::scoped_lock lock(c.logMutex);
        if (c.lastWarning == message) return;
        c.lastWarning = std::string(message);
        const std::string line = "One-Press Gather: " + c.lastWarning;
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(line));
    } catch (...) {}
}

bool KeyDownInSnapshot(const CabbirdInputSnapshotV1& sample, std::uint32_t vk) noexcept {
    if (vk == 0u || vk > 254u) return false;
    if (vk == 0x04u) return (sample.mouse_buttons & (1u << 2u)) != 0u;
    if (vk == 0x05u || vk == 0x06u) return (sample.mouse_buttons & (1u << (vk - 2u))) != 0u;
    return (sample.keys[vk / 8u] & (1u << (vk % 8u))) != 0u;
}

std::string FormatKeyName(const cabbird::sdk::Localizer& text, std::uint32_t vk) {
    if (vk == 0u) return text.Text("settings.key_unbound", "Unbound");
    if (vk == 0x04u || vk == 0x05u || vk == 0x06u) {
        const auto num = std::to_string(vk - 1u);
        const std::string_view args[]{num};
        return text.Format("key.mouse", "Mouse {0}", args);
    }
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) {
        return std::string(1u, static_cast<char>(vk));
    }
    if (vk >= 0x70u && vk <= 0x87u) {
        return "F" + std::to_string(vk - 0x70u + 1u);
    }
    const auto num = std::to_string(vk);
    const std::string_view args[]{num};
    return text.Format("key.code", "Key {0}", args);
}

struct ClickInspectPayload {
    Context* context{};
    rt::Object* manager{};
    std::int32_t sid{};
    Settings settings{};
    ClickInspection result{};
};

CabbirdStatusV1 CABBIRD_CALL InspectClickRuntime(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& payload = *static_cast<ClickInspectPayload*>(raw);
    if (!api || !payload.context) return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
    payload.result =
        payload.context->engine.InspectButtonClick(*api, payload.manager, payload.sid, payload.settings);
    return Ok();
}

using TryTriggerFn = bool(CABBIRD_CALL*)(rt::Object*, std::int32_t, const CabbirdMethodInfoV1*);

bool CABBIRD_CALL TryTriggerButtonClickDetour(rt::Object* self, std::int32_t sid,
                                              const CabbirdMethodInfoV1* method) noexcept {
    auto* c = g_active.load(std::memory_order_acquire);
    if (!c) return false;
    const auto original = reinterpret_cast<TryTriggerFn>(c->triggerHook.passthrough);
    if (!original) return false;

    const MethodHookLease lease(c->methodHooks, c->triggerHook.info.handle);
    if (!lease) return original(self, sid, method);

    const bool matchesMethod =
        (c->triggerHook.info.flags & CABBIRD_UNITY_METHOD_HOOK_V1_INTERPRETED) == 0u ||
        (method != nullptr && method == c->triggerHook.method);
    if (!matchesMethod || !c->running.load(std::memory_order_acquire) ||
        GetCurrentThreadId() != c->gameThreadId.load(std::memory_order_acquire)) {
        return original(self, sid, method);
    }

    Settings snapshot{};
    {
        std::scoped_lock lock(c->settingsMutex);
        snapshot = c->settings;
    }
    if (!snapshot.enabled) return original(self, sid, method);

    ClickInspectPayload payload{c, self, sid, snapshot, {}};
    if (c->methodHooks->with_runtime &&
        Succeeded(c->methodHooks->with_runtime(c->methodHooks->user, lease.lease, InspectClickRuntime, &payload))) {
        const auto nowTick = GetTickCount64();
        if (payload.result.decision == ClickDecision::InterceptTool && payload.result.target.mapId > 0) {
            try {
                std::scoped_lock lock(c->interceptMutex);
                if (c->interceptedQueue.size() < 16u) {
                    c->interceptedQueue.push_back(payload.result.target);
                }
            } catch (...) {}
            c->lastNativeGatherSid.store(sid, std::memory_order_release);
            c->lastNativeGatherTick.store(nowTick, std::memory_order_release);
            return true;
        }
        const bool handled = original(self, sid, method);
        if (handled) {
            if (payload.result.decision == ClickDecision::PassThroughGather) {
                c->lastNativeGatherSid.store(sid, std::memory_order_release);
                c->lastNativeGatherTick.store(nowTick, std::memory_order_release);
            } else {
                c->lastNativeOtherTick.store(nowTick, std::memory_order_release);
            }
        }
        return handled;
    }

    return original(self, sid, method);
}

void ReleaseMethodHook(Context& c) noexcept {
    if (c.methodHooks && c.methodHooks->release && c.triggerHook.info.handle.id != 0u) {
        static_cast<void>(c.methodHooks->release(c.methodHooks->user, c.triggerHook.info.handle));
    }
    c.triggerHook.info = {sizeof(c.triggerHook.info)};
    c.triggerHook.passthrough = 0u;
    c.triggerHook.method = nullptr;
}

void SyncMethodHook(Context& c, const CabbirdIl2CppApiV2& api, const Settings& settings) noexcept {
    if (!c.methodHooks || !c.methodHooks->create || !c.methodHooks->release || !c.methodHooks->begin_callback ||
        !c.methodHooks->end_callback || !c.methodHooks->with_runtime) {
        return;
    }
    const bool wantHook = settings.enabled != 0 && settings.interceptNativePrompt != 0 && settings.includeType3Tool != 0;
    if (!wantHook) {
        if (c.triggerHook.info.handle.id != 0u) ReleaseMethodHook(c);
        c.triggerHook.attempted = false;
        return;
    }
    if (c.triggerHook.info.handle.id != 0u) {
        if (c.methodHooks->refresh &&
            !Succeeded(c.methodHooks->refresh(c.methodHooks->user, c.triggerHook.info.handle))) {
            ReleaseMethodHook(c);
            c.triggerHook.attempted = true;
            LogWarningOnce(c, "TryTriggerButtonClick hook dispatch ownership changed; falling back to key polling");
        }
        return;
    }
    if (c.triggerHook.attempted) return;
    c.triggerHook.attempted = true;

    try {
        rt::Runtime r(api);
        const auto* method = r.TryMethod(GatherEngine::kInteractMgr, "TryTriggerButtonClick", "System.Boolean",
                                         {"System.Int32"}, false);
        if (!method) {
            LogWarningOnce(c, "WorldInteractManager.TryTriggerButtonClick unavailable; using key listener fallback");
            return;
        }
        const CabbirdStringViewV1 paramTypes[]{StringView("System.Int32")};
        CabbirdUnityMethodHookRequestV1 req{sizeof(req)};
        req.method = {sizeof(req.method), CABBIRD_UNITY_METHOD_V1_INSTANCE, StringView("GameAssembly.dll"),
                      StringView(GatherEngine::kInteractMgr), StringView("TryTriggerButtonClick"),
                      StringView("System.Boolean"), paramTypes, 1u};
        req.detour = reinterpret_cast<void*>(&TryTriggerButtonClickDetour);
        req.passthrough = &c.triggerHook.passthrough;
        req.label = StringView("io.github.yufermion.one-press-gather.try-trigger");
        c.triggerHook.method = method;

        const auto status = c.methodHooks->create(c.methodHooks->user, &req, &c.triggerHook.info);
        if (!Succeeded(status) || c.triggerHook.info.handle.id == 0u || c.triggerHook.passthrough == 0u) {
            c.triggerHook.info = {sizeof(c.triggerHook.info)};
            c.triggerHook.passthrough = 0u;
            c.triggerHook.method = nullptr;
            LogWarningOnce(c, "TryTriggerButtonClick hook unavailable on this build; using key listener fallback");
        }
    } catch (...) {
        c.triggerHook.info = {sizeof(c.triggerHook.info)};
        c.triggerHook.passthrough = 0u;
        c.triggerHook.method = nullptr;
    }
}

struct TickPayload {
    Context* context{};
    Settings settings{};
    CabbirdUnityPlayerSnapshotV1 player{sizeof(player)};
    bool keyPressed{};
    std::vector<InterceptedTarget> intercepted;
    std::int32_t skipNativeSid{};
    bool nativeOtherJustRan{};
};

CabbirdStatusV1 CABBIRD_CALL RunGameTick(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& payload = *static_cast<TickPayload*>(raw);
    auto& c = *payload.context;
    try {
        if (!api || api->struct_size < sizeof(*api) || api->api_version != 2u) {
            return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
        }
        SyncMethodHook(c, *api, payload.settings);

        NearbySummary summary{};
        std::string warning;
        c.engine.Tick(*api, payload.player, payload.settings, payload.keyPressed, payload.intercepted,
                      payload.skipNativeSid, payload.nativeOtherJustRan, summary, warning);
        {
            std::scoped_lock lock(c.overlayMutex);
            c.overlaySummary = summary;
        }
        if (!warning.empty()) LogWarningOnce(c, warning);
        return Ok();
    } catch (const std::exception& e) {
        LogWarningOnce(c, e.what());
        return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
    } catch (...) {
        LogWarningOnce(c, "Unexpected game runtime failure");
        return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
    }
}

CabbirdStatusV1 CABBIRD_CALL RunCleanupGame(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    if (api && api->struct_size >= sizeof(*api) && api->api_version == 2u) {
        c.engine.CleanupGame(*api);
    }
    return Ok();
}

CabbirdStatusV1 CABBIRD_CALL OnGameStopCleanup(void* raw) noexcept {
    auto& c = *static_cast<Context*>(raw);
    c.running.store(false, std::memory_order_release);
    if (c.il2cpp && c.il2cpp->with_runtime_v2) {
        static_cast<void>(c.il2cpp->with_runtime_v2(c.il2cpp->user, RunCleanupGame, &c));
    }
    return Ok();
}

bool PollGatherKeyRisingEdge(Context& c, std::uint32_t gatherKey) noexcept {
    if (gatherKey == 0u || !c.input || !c.input->snapshot || c.capturingKey.load(std::memory_order_acquire)) {
        c.prevKeyDown = false;
        return false;
    }
    CabbirdInputSnapshotV1 sample{sizeof(sample)};
    if (!Succeeded(c.input->snapshot(c.input->user, &sample))) {
        c.prevKeyDown = false;
        return false;
    }
    if (sample.sequence == c.lastInputSequence) return false;
    c.lastInputSequence = sample.sequence;

    const std::uint32_t captureMask =
        (gatherKey >= 4u && gatherKey <= 6u)
            ? CABBIRD_INPUT_CAPTURE_V1_MOUSE
            : (CABBIRD_INPUT_CAPTURE_V1_KEYBOARD | CABBIRD_INPUT_CAPTURE_V1_TEXT);
    if ((sample.capture_flags & captureMask) != 0u) {
        c.prevKeyDown = false;
        return false;
    }
    const bool down = (sample.modifiers == 0u) && KeyDownInSnapshot(sample, gatherKey);
    const bool pressed = down && !c.prevKeyDown;
    c.prevKeyDown = down;
    return pressed;
}

void DrawOverlayHint(Context& c, const CabbirdUiServiceV1* ui, const Settings& settings) noexcept {
    if (!settings.enabled || !settings.showOverlayHint || settings.gatherKey == 0u ||
        c.capturingKey.load(std::memory_order_acquire)) {
        return;
    }
    if (!HAS_UI_FIELD(ui, overlay_viewport_size) || !HAS_UI_FIELD(ui, overlay_measure_text) ||
        !HAS_UI_FIELD(ui, overlay_text) || !HAS_UI_FIELD(ui, overlay_rect_filled)) {
        return;
    }

    NearbySummary summary{};
    {
        std::scoped_lock lock(c.overlayMutex);
        summary = c.overlaySummary;
    }
    if (summary.hiddenFromNativePrompt == 0u || summary.hasNativeOtherPrompt) return;

    float vw{}, vh{};
    ui->overlay_viewport_size(ui->user, &vw, &vh);
    if (vw < 320.0f || vh < 240.0f) return;

    const auto keyText = FormatKeyName(c.text, settings.gatherKey);
    std::string label;
    if (summary.hiddenFromNativePrompt == 1u) {
        std::string kindText;
        switch (summary.nearestKind) {
        case GatherKind::Direct:
            kindText = c.text.Text("overlay.kind_direct", "Direct gatherable");
            break;
        case GatherKind::Attack:
            kindText = c.text.Text("overlay.kind_attack", "Attack-breakable");
            break;
        case GatherKind::Tool:
            kindText = c.text.Text("overlay.kind_tool", "Ore / Wood");
            break;
        case GatherKind::LooseDrop:
            kindText = c.text.Text("overlay.kind_loose", "Loose drop");
            break;
        default:
            kindText = c.text.Text("overlay.kind_attack", "Attack-breakable");
            break;
        }
        const std::string_view args[]{keyText, kindText};
        label = c.text.Format("overlay.prompt_single", "[{0}] One-press gather: {1}", args);
    } else {
        const auto countText = std::to_string(summary.hiddenFromNativePrompt);
        const std::string_view args[]{keyText, countText};
        label = c.text.Format("overlay.prompt_multi", "[{0}] Nearby gatherables: {1}", args);
    }

    float tw{}, th{};
    ui->overlay_measure_text(ui->user, StringView(label), 0.0f, &tw, &th);
    if (tw <= 0.0f || th <= 0.0f) return;

    constexpr float kPadX = 14.0f;
    constexpr float kPadY = 8.0f;
    const float boxW = tw + kPadX * 2.0f;
    const float boxH = th + kPadY * 2.0f;
    const float x = vw * 0.62f;
    const float y = vh * 0.56f;
    const float rounding = boxH * 0.5f;

    if (HAS_UI_FIELD(ui, overlay_glass)) {
        CabbirdUiGlassStyleV1 style{sizeof(style)};
        style.variant = CABBIRD_UI_GLASS_V1_REGULAR;
        style.tint_rgba = CABBIRD_RGBA_V1(22, 32, 46, 175);
        style.rounding = rounding;
        style.scale = 1.0f;
        style.opacity = 0.94f;
        style.refraction_scale = 1.0f;
        ui->overlay_glass(ui->user, x, y, boxW, boxH, &style);
    } else {
        ui->overlay_rect_filled(ui->user, x, y, boxW, boxH, CABBIRD_RGBA_V1(18, 26, 38, 200), rounding);
    }
    ui->overlay_text(ui->user, x + kPadX, y + kPadY, StringView(label),
                     CABBIRD_RGBA_V1(242, 248, 255, 255), 0.0f);
}

void HandleKeyCapture(Context& c, Settings& settings) noexcept {
    if (!c.capturingKey.load(std::memory_order_acquire) || !c.input || !c.input->snapshot ||
        !c.input->was_pressed) {
        return;
    }
    CabbirdInputSnapshotV1 sample{sizeof(sample)};
    if (!Succeeded(c.input->snapshot(c.input->user, &sample)) || sample.sequence == c.captureStartSequence) {
        return;
    }
    for (std::uint32_t vk = 4u; vk <= 254u; ++vk) {
        if (vk == 7u) continue;
        std::int32_t pressed{};
        if (!Succeeded(c.input->was_pressed(c.input->user, vk, &pressed)) || pressed == 0) continue;
        if (vk == 0x1Bu) {
            c.capturingKey.store(false, std::memory_order_release);
            return;
        }
        if (vk == 0x08u || vk == 0x2Eu) {
            settings.gatherKey = 0u;
            c.capturingKey.store(false, std::memory_order_release);
            return;
        }
        if (IsValidBindKey(vk)) {
            settings.gatherKey = vk;
            c.capturingKey.store(false, std::memory_order_release);
            return;
        }
    }
    c.captureStartSequence = sample.sequence;
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return MakeStatus(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        const cabbird::sdk::Host services(host);
        c->core = services.Query<CabbirdCoreServiceV1>(CABBIRD_CORE_SERVICE_V1_ID).get();
        c->ui = services.Query<CabbirdUiServiceV1>(CABBIRD_UI_SERVICE_V1_ID).get();
        c->windows = services.Query<CabbirdWindowServiceV1>(CABBIRD_WINDOW_SERVICE_V1_ID).get();
        c->input = services.Query<CabbirdInputServiceV1>(CABBIRD_INPUT_SERVICE_V1_ID).get();
        c->il2cpp = services.Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID, 2u).get();
        c->player = services.Query<CabbirdUnityPlayerServiceV1>(CABBIRD_UNITY_PLAYER_SERVICE_V1_ID).get();
        c->lifecycle = services.Query<CabbirdGameLifecycleServiceV1>(CABBIRD_GAME_LIFECYCLE_SERVICE_V1_ID).get();
        c->methodHooks =
            services.Query<CabbirdUnityMethodHookServiceV1>(CABBIRD_UNITY_METHOD_HOOK_SERVICE_V1_ID).get();

        if (!c->core || !c->ui || !c->windows || !c->windows->register_window || !c->windows->release_window ||
            !c->windows->state || !c->windows->begin || !c->windows->end || !c->input || !c->input->snapshot ||
            !c->il2cpp || c->il2cpp->struct_size < sizeof(CabbirdIl2CppServiceV2) || !c->il2cpp->with_runtime_v2 ||
            !c->player || !c->player->snapshot || !c->lifecycle || !c->lifecycle->register_stop_cleanup ||
            !c->lifecycle->unregister_stop_cleanup) {
            return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
        }

        c->store.Bind(host, c->settings);
        const auto reg = c->lifecycle->register_stop_cleanup(c->lifecycle->user, OnGameStopCleanup, c.get(),
                                                             &c->stopCleanup);
        if (!Succeeded(reg)) return reg;

        *output = c.release();
        return Ok();
    } catch (...) {
        return MakeStatus(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        const auto title = c.text.Text("window.title", "One-Press Gather");
        CabbirdWindowSpecV1 spec{sizeof(spec)};
        spec.id = StringView(plugin_metadata::id);
        spec.title = StringView(title);
        spec.initial_width = 410.0f;
        spec.initial_height = 460.0f;
        spec.minimum_width = 340.0f;
        spec.minimum_height = 300.0f;
        spec.default_open = 1;
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (!Succeeded(status)) return status;

        g_active.store(&c, std::memory_order_release);
        c.running.store(true, std::memory_order_release);
        return Ok();
    } catch (...) {
        return MakeStatus(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false, std::memory_order_release);
        c.capturingKey.store(false, std::memory_order_release);

        ReleaseMethodHook(c);

        CabbirdStatusV1 result = Ok();
        if (c.stopCleanup.id != 0u) {
            const auto released = c.lifecycle->unregister_stop_cleanup(c.lifecycle->user, c.stopCleanup);
            if (Succeeded(released) || released.code == CABBIRD_STATUS_V1_NOT_FOUND) c.stopCleanup = {};
            else result = released;
        }

        if (!c.engine.ReleaseHandlesLifecycle(c.il2cpp)) {
            result = MakeStatus(CABBIRD_STATUS_V1_FAILED);
        }
        if (!c.store.Stop()) {
            LogWarningOnce(c, "Failed to flush settings on stop");
        }
        if (c.window.id != 0u) {
            const auto released = c.windows->release_window(c.windows->user, c.window);
            if (Succeeded(released) || released.code == CABBIRD_STATUS_V1_NOT_FOUND) c.window = {};
            else result = released;
        }
        return result;
    } catch (...) {
        return MakeStatus(CABBIRD_STATUS_V1_FAILED);
    }
}

void CABBIRD_CALL Unload(void* raw) noexcept {
    g_active.store(nullptr, std::memory_order_release);
    try {
        delete static_cast<Context*>(raw);
    } catch (...) {}
}

void CABBIRD_CALL Update(void* raw, double) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!c.running.load(std::memory_order_acquire)) return;
        c.gameThreadId.store(GetCurrentThreadId(), std::memory_order_release);

        Settings settings{};
        {
            std::scoped_lock lock(c.settingsMutex);
            settings = c.settings;
        }

        const bool keyPressed = settings.enabled ? PollGatherKeyRisingEdge(c, settings.gatherKey) : false;

        std::vector<InterceptedTarget> intercepted;
        {
            std::scoped_lock lock(c.interceptMutex);
            intercepted.swap(c.interceptedQueue);
        }

        CabbirdUnityPlayerSnapshotV1 playerSnap{sizeof(playerSnap)};
        if (!Succeeded(c.player->snapshot(c.player->user, &playerSnap)) ||
            (playerSnap.flags & CABBIRD_UNITY_PLAYER_V1_VALID) == 0u) {
            std::scoped_lock lock(c.overlayMutex);
            c.overlaySummary = {};
            return;
        }

        const auto nowTick = GetTickCount64();
        const bool recentGather = (nowTick - c.lastNativeGatherTick.load(std::memory_order_acquire)) < 120u;
        const bool recentOther = (nowTick - c.lastNativeOtherTick.load(std::memory_order_acquire)) < 180u;
        const std::int32_t skipSid = recentGather ? c.lastNativeGatherSid.load(std::memory_order_acquire) : 0;

        TickPayload payload{};
        payload.context = &c;
        payload.settings = settings;
        payload.player = playerSnap;
        payload.keyPressed = keyPressed;
        payload.intercepted = std::move(intercepted);
        payload.skipNativeSid = skipSid;
        payload.nativeOtherJustRan = recentOther;

        static_cast<void>(c.il2cpp->with_runtime_v2(c.il2cpp->user, RunGameTick, &payload));
    } catch (...) {}
}

void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!ui || !HAS_UI_FIELD(ui, text) || !HAS_UI_FIELD(ui, checkbox) || !HAS_UI_FIELD(ui, slider_float) ||
            !HAS_UI_FIELD(ui, button) || !HAS_UI_FIELD(ui, separator)) {
            return;
        }

        Settings settingsCopy{};
        {
            std::scoped_lock lock(c.settingsMutex);
            settingsCopy = c.settings;
        }

        // 1. Settings window (only when open).
        if (c.window.id != 0u) {
            CabbirdWindowStateV1 state{sizeof(state)};
            if (Succeeded(c.windows->state(c.windows->user, c.window, &state)) && state.open != 0) {
                std::int32_t visible{};
                if (Succeeded(c.windows->begin(c.windows->user, c.window, 0u, &visible))) {
                    struct EndWin {
                        const CabbirdWindowServiceV1* windows;
                        CabbirdGenerationHandleV1 handle;
                        ~EndWin() { static_cast<void>(windows->end(windows->user, handle)); }
                    } endWin{c.windows, c.window};

                    if (visible != 0) {
                        std::scoped_lock lock(c.settingsMutex);
                        const Settings before = c.settings;

                        ui->checkbox(ui->user,
                                     StringView(c.text.Label("settings.enabled", "Enable unified one-press gather",
                                                             "opg.enabled")),
                                     &c.settings.enabled);

                        // Keybind row
                        ui->text(ui->user, StringView(c.text.Text("settings.gather_key", "Gather key")));
                        if (HAS_UI_FIELD(ui, same_line)) {
                            ui->same_line(ui->user, 0.0f, -1.0f);
                        }
                        const bool listening = c.capturingKey.load(std::memory_order_acquire);
                        const std::string keyBtn =
                            (listening ? c.text.Text("settings.key_listening", "Press a key (Esc cancels)")
                                       : FormatKeyName(c.text, c.settings.gatherKey)) +
                            "###opg.bind";
                        if (ui->button(ui->user, StringView(keyBtn), 0.0f, 0.0f) != 0) {
                            if (listening) {
                                c.capturingKey.store(false, std::memory_order_release);
                            } else {
                                CabbirdInputSnapshotV1 sample{sizeof(sample)};
                                if (Succeeded(c.input->snapshot(c.input->user, &sample))) {
                                    c.captureStartSequence = sample.sequence;
                                    c.capturingKey.store(true, std::memory_order_release);
                                }
                            }
                        }
                        if (HAS_UI_FIELD(ui, same_line)) {
                            ui->same_line(ui->user, 0.0f, -1.0f);
                        }
                        if (ui->button(ui->user,
                                       StringView(c.text.Label("settings.key_reset", "Reset F", "opg.reset")),
                                       0.0f, 0.0f) != 0) {
                            c.capturingKey.store(false, std::memory_order_release);
                            c.settings.gatherKey = kDefaultGatherKey;
                        }
                        HandleKeyCapture(c, c.settings);

                        ui->slider_float(
                            ui->user,
                            StringView(c.text.Label("settings.range", "Gather range (m)", "opg.range")),
                            &c.settings.gatherRange, kMinGatherRange, kMaxGatherRange);
                        ui->checkbox(
                            ui->user,
                            StringView(c.text.Label("settings.gather_all", "Gather all targets in range per press",
                                                    "opg.all")),
                            &c.settings.gatherAllInRange);
                        if (c.settings.gatherAllInRange != 0 && HAS_UI_FIELD(ui, input_uint32)) {
                            auto limit = c.settings.maxPerPress;
                            if (ui->input_uint32(
                                    ui->user,
                                    StringView(c.text.Label("settings.max_per_press", "Max targets per press",
                                                            "opg.max")),
                                    &limit, 1u, 1u) != 0) {
                                c.settings.maxPerPress = std::clamp(limit, kMinMaxPerPress, kMaxMaxPerPress);
                            }
                        }

                        ui->separator(ui->user);
                        ui->text(ui->user,
                                 StringView(c.text.Text("settings.section_types", "Unified collectible types")));
                        ui->checkbox(
                            ui->user,
                            StringView(c.text.Label("settings.type1_direct",
                                                    "Type 1: Direct gatherables (shrubs, herbs)", "opg.t1")),
                            &c.settings.includeType1Direct);
                        ui->checkbox(
                            ui->user,
                            StringView(c.text.Label("settings.type1_loose", "Also pick up nearby loose drops",
                                                    "opg.loose")),
                            &c.settings.includeLooseDrops);
                        ui->checkbox(
                            ui->user,
                            StringView(c.text.Label("settings.type2_attack",
                                                    "Type 2: Attack-breakable gatherables", "opg.t2")),
                            &c.settings.includeType2Attack);
                        ui->checkbox(
                            ui->user,
                            StringView(c.text.Label("settings.type2_playable",
                                                    "Include puzzle breakables", "opg.playable")),
                            &c.settings.includePlayableBreakable);
                        ui->checkbox(
                            ui->user,
                            StringView(c.text.Label("settings.type3_tool",
                                                    "Type 3: Tool nodes (pickaxe / axe)", "opg.t3")),
                            &c.settings.includeType3Tool);

                        ui->separator(ui->user);
                        ui->text(ui->user,
                                 StringView(c.text.Text("settings.section_behavior", "Execution & safety")));
                        ui->checkbox(
                            ui->user,
                            StringView(c.text.Label("settings.instant_mode",
                                                    "Instant completion (skip 3-hit swing)", "opg.instant")),
                            &c.settings.instantToolMode);
                        ui->checkbox(
                            ui->user,
                            StringView(c.text.Label("settings.intercept_prompt",
                                                    "Intercept native tool prompt (avoid swing lock)",
                                                    "opg.intercept")),
                            &c.settings.interceptNativePrompt);
                        ui->checkbox(
                            ui->user,
                            StringView(c.text.Label("settings.yield_other",
                                                    "Yield when NPC / chest / waypoint prompt is active",
                                                    "opg.yield")),
                            &c.settings.yieldToOtherPrompts);
                        ui->checkbox(
                            ui->user,
                            StringView(c.text.Label("settings.overlay_hint",
                                                    "Show HUD prompt for attack-breakable nodes",
                                                    "opg.overlay")),
                            &c.settings.showOverlayHint);

                        Sanitize(c.settings);
                        if (c.settings != before) {
                            static_cast<void>(c.store.QueueSave(c.settings));
                        }
                        settingsCopy = c.settings;
                    } else {
                        c.capturingKey.store(false, std::memory_order_release);
                    }
                }
            } else {
                c.capturingKey.store(false, std::memory_order_release);
            }
        }

        // 2. Optional HUD overlay pill (drawn even while settings window is closed via ui-overlay capability).
        DrawOverlayHint(c, ui, settingsCopy);
    } catch (...) {}
}

} // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(
    CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor)) {
        return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0u, {nullptr, 0u}};
    }
    *descriptor = {sizeof(*descriptor),
                   CABBIRD_PLUGIN_API_V1_MAJOR,
                   CABBIRD_PLUGIN_API_V1_MINOR,
                   StringView(plugin_metadata::id),
                   StringView(plugin_metadata::name),
                   StringView(plugin_metadata::author),
                   StringView(plugin_metadata::version),
                   Load,
                   Start,
                   Stop,
                   Unload,
                   Update,
                   Draw};
    return Ok();
}

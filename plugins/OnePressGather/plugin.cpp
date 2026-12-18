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
    CabbirdGenerationHandleV1 hotkeyPrimary{};
    CabbirdGenerationHandleV1 hotkeyShift{};
    MethodHookSlot triggerHook{};

    GatherEngine engine;

    std::atomic<bool> running{};
    std::atomic<bool> capturingKey{};
    std::atomic<DWORD> gameThreadId{};

    std::atomic<std::uint32_t> pendingHotkeyPresses{};
    std::atomic<std::uint64_t> lastHotkeySequence{};
    std::atomic<std::uint64_t> suppressKeySequence{};
    std::atomic<bool> hotkeyConflict{};
    std::atomic<bool> hotkeyUnavailable{};
    std::atomic<bool> hotkeysDirty{true};
    std::uint32_t registeredHotkeyKey{};
    bool hotkeysSynced{};

    std::mutex interceptMutex;
    std::vector<InterceptedTarget> interceptedQueue;
    std::atomic<bool> nativeGatherPending{};
    std::atomic<std::int32_t> lastNativeGatherSid{};
    std::atomic<ULONGLONG> lastNativeGatherTick{};
    std::atomic<ULONGLONG> lastNativeOtherTick{};

    bool prevKeyDown{};
    std::uint64_t lastInputSequence{};
    std::uint64_t captureStartSequence{};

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

void CABBIRD_CALL OnGatherHotkeyPressed(void* raw, CabbirdGenerationHandleV1,
                                        const CabbirdInputSnapshotV1* sample) noexcept {
    auto* c = static_cast<Context*>(raw);
    if (!c || !sample) return;
    if (!c->running.load(std::memory_order_acquire) || c->capturingKey.load(std::memory_order_acquire)) {
        return;
    }
    const auto seq = sample->sequence;
    if (seq != 0u && seq == c->suppressKeySequence.load(std::memory_order_acquire)) {
        return;
    }
    auto prev = c->lastHotkeySequence.load(std::memory_order_acquire);
    while (seq == 0u || seq > prev) {
        if (seq == 0u || c->lastHotkeySequence.compare_exchange_weak(prev, seq, std::memory_order_acq_rel)) {
            c->pendingHotkeyPresses.fetch_add(1u, std::memory_order_acq_rel);
            return;
        }
    }
}

bool ReleaseHotkeyHandle(const CabbirdInputServiceV1* input, CabbirdGenerationHandleV1& handle,
                         CabbirdStatusV1* outError = nullptr) noexcept {
    if (handle.id == 0u) return true;
    if (!input || !input->release_hotkey) {
        handle = {};
        return true;
    }
    const auto status = input->release_hotkey(input->user, handle);
    if (Succeeded(status) || status.code == CABBIRD_STATUS_V1_NOT_FOUND) {
        handle = {};
        return true;
    }
    if (outError) *outError = status;
    return false;
}

bool ReleaseHotkeys(Context& c, CabbirdStatusV1* outError = nullptr) noexcept {
    const bool okPrimary = ReleaseHotkeyHandle(c.input, c.hotkeyPrimary, outError);
    const bool okShift = ReleaseHotkeyHandle(c.input, c.hotkeyShift, outError);
    return okPrimary && okShift;
}

void SyncHotkeys(Context& c, const Settings& settings) noexcept {
    const std::uint32_t desiredKey = (settings.enabled != 0) ? settings.gatherKey : 0u;
    const bool dirty = c.hotkeysDirty.exchange(false, std::memory_order_acq_rel);
    if (!dirty && c.hotkeysSynced && c.registeredHotkeyKey == desiredKey) {
        return;
    }

    if (!ReleaseHotkeys(c)) {
        c.hotkeysDirty.store(true, std::memory_order_release);
        return;
    }

    c.registeredHotkeyKey = desiredKey;
    c.hotkeysSynced = true;
    c.hotkeyConflict.store(false, std::memory_order_release);
    c.hotkeyUnavailable.store(false, std::memory_order_release);
    c.pendingHotkeyPresses.store(0u, std::memory_order_release);

    if (desiredKey == 0u) return;

    if (!c.input || c.input->struct_size < sizeof(CabbirdInputServiceV1) || !c.input->register_hotkey ||
        !c.input->release_hotkey) {
        c.hotkeyUnavailable.store(true, std::memory_order_release);
        return;
    }

    CabbirdHotkeySpecV1 primarySpec{
        sizeof(primarySpec), CABBIRD_INPUT_MODIFIER_V1_NONE, desiredKey, CABBIRD_HOTKEY_V1_NONE,
        StringView("one-press-gather.trigger")};
    CabbirdGenerationHandleV1 primaryHandle{};
    const auto status =
        c.input->register_hotkey(c.input->user, &primarySpec, OnGatherHotkeyPressed, &c, &primaryHandle);
    if (Succeeded(status) && primaryHandle.id != 0u) {
        c.hotkeyPrimary = primaryHandle;

        // Best-effort Shift companion so pressing the gather key while sprinting (holding Shift) also triggers.
        CabbirdHotkeySpecV1 shiftSpec{
            sizeof(shiftSpec), CABBIRD_INPUT_MODIFIER_V1_SHIFT, desiredKey, CABBIRD_HOTKEY_V1_NONE,
            StringView("one-press-gather.trigger.shift")};
        CabbirdGenerationHandleV1 shiftHandle{};
        if (Succeeded(c.input->register_hotkey(c.input->user, &shiftSpec, OnGatherHotkeyPressed, &c, &shiftHandle)) &&
            shiftHandle.id != 0u) {
            c.hotkeyShift = shiftHandle;
        }
        return;
    }

    if (status.code == CABBIRD_STATUS_V1_UNAVAILABLE) {
        c.hotkeyUnavailable.store(true, std::memory_order_release);
        return;
    }

    // Per cabbird.input contract, do not bypass a registration conflict with polling.
    c.hotkeyConflict.store(true, std::memory_order_release);
    LogWarningOnce(c, "Gather hotkey conflicts with another binding; rebind the gather key in settings");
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
        if (payload.result.decision == ClickDecision::InterceptTool &&
            (payload.result.target.mapId > 0 || payload.result.target.sid > 0)) {
            try {
                std::scoped_lock lock(c->interceptMutex);
                if (c->interceptedQueue.size() < 16u) {
                    c->interceptedQueue.push_back(payload.result.target);
                }
            } catch (...) {}
            c->lastNativeGatherSid.store(sid, std::memory_order_release);
            c->lastNativeGatherTick.store(nowTick, std::memory_order_release);
            c->nativeGatherPending.store(true, std::memory_order_release);
            return true;
        }
        const bool handled = original(self, sid, method);
        if (handled) {
            if (payload.result.decision == ClickDecision::PassThroughGather) {
                c->lastNativeGatherSid.store(sid, std::memory_order_release);
                c->lastNativeGatherTick.store(nowTick, std::memory_order_release);
                c->nativeGatherPending.store(true, std::memory_order_release);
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
            LogWarningOnce(c, "TryTriggerButtonClick hook dispatch ownership changed; falling back to hotkey trigger");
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
            LogWarningOnce(c, "WorldInteractManager.TryTriggerButtonClick unavailable; using hotkey trigger only");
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
            LogWarningOnce(c, "TryTriggerButtonClick hook unavailable on this build; using hotkey trigger only");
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
    bool nativeGatherTriggered{};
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

        std::string warning;
        c.engine.Tick(*api, payload.player, payload.settings, payload.keyPressed, payload.nativeGatherTriggered,
                      payload.intercepted, payload.skipNativeSid, payload.nativeOtherJustRan, warning);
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

// Fallback only when cabbird.input register_hotkey is unavailable on the host.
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

    if (sample.sequence != 0u && sample.sequence == c.suppressKeySequence.load(std::memory_order_acquire)) {
        c.prevKeyDown = KeyDownInSnapshot(sample, gatherKey);
        return false;
    }

    const std::uint32_t captureMask =
        (gatherKey >= 4u && gatherKey <= 6u)
            ? CABBIRD_INPUT_CAPTURE_V1_MOUSE
            : (CABBIRD_INPUT_CAPTURE_V1_KEYBOARD | CABBIRD_INPUT_CAPTURE_V1_TEXT);
    if ((sample.capture_flags & captureMask) != 0u) {
        c.prevKeyDown = false;
        return false;
    }

    const bool allowedMods =
        (sample.modifiers == CABBIRD_INPUT_MODIFIER_V1_NONE) ||
        (sample.modifiers == CABBIRD_INPUT_MODIFIER_V1_SHIFT);
    bool wasPressed = false;
    if (allowedMods && c.input->was_pressed) {
        std::int32_t edge{};
        if (Succeeded(c.input->was_pressed(c.input->user, gatherKey, &edge)) && edge != 0) {
            wasPressed = true;
        }
    }
    const bool down = allowedMods && KeyDownInSnapshot(sample, gatherKey);
    const bool pressed = wasPressed || (down && !c.prevKeyDown);
    c.prevKeyDown = down;
    return pressed;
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
        c.suppressKeySequence.store(sample.sequence, std::memory_order_release);
        if (vk == 0x1Bu) {
            c.capturingKey.store(false, std::memory_order_release);
            return;
        }
        if (vk == 0x08u || vk == 0x2Eu) {
            settings.gatherKey = 0u;
            c.hotkeysDirty.store(true, std::memory_order_release);
            c.capturingKey.store(false, std::memory_order_release);
            return;
        }
        if (IsValidBindKey(vk)) {
            settings.gatherKey = vk;
            c.hotkeysDirty.store(true, std::memory_order_release);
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
        spec.initial_height = 380.0f;
        spec.minimum_width = 340.0f;
        spec.minimum_height = 280.0f;
        spec.default_open = 1;
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (!Succeeded(status)) return status;

        c.hotkeysDirty.store(true, std::memory_order_release);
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
        if (!ReleaseHotkeys(c, &result)) {
            LogWarningOnce(c, "Failed to release gather hotkey on stop");
        }
        c.hotkeysSynced = false;
        c.registeredHotkeyKey = 0u;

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

        SyncHotkeys(c, settings);

        bool keyPressed = false;
        if (!settings.enabled) {
            static_cast<void>(c.pendingHotkeyPresses.exchange(0u, std::memory_order_acq_rel));
            c.prevKeyDown = false;
        } else if (c.hotkeyUnavailable.load(std::memory_order_acquire)) {
            keyPressed = PollGatherKeyRisingEdge(c, settings.gatherKey);
        } else {
            keyPressed = c.pendingHotkeyPresses.exchange(0u, std::memory_order_acq_rel) > 0u;
        }

        const bool nativeGatherTriggered = c.nativeGatherPending.exchange(false, std::memory_order_acq_rel);

        std::vector<InterceptedTarget> intercepted;
        {
            std::scoped_lock lock(c.interceptMutex);
            intercepted.swap(c.interceptedQueue);
        }

        CabbirdUnityPlayerSnapshotV1 playerSnap{sizeof(playerSnap)};
        if (!Succeeded(c.player->snapshot(c.player->user, &playerSnap)) ||
            (playerSnap.flags & CABBIRD_UNITY_PLAYER_V1_VALID) == 0u) {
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
        payload.nativeGatherTriggered = nativeGatherTriggered;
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
            !HAS_UI_FIELD(ui, button) || !HAS_UI_FIELD(ui, separator) || c.window.id == 0u) {
            return;
        }

        CabbirdWindowStateV1 state{sizeof(state)};
        if (!Succeeded(c.windows->state(c.windows->user, c.window, &state)) || state.open == 0) {
            c.capturingKey.store(false, std::memory_order_release);
            return;
        }
        std::int32_t visible{};
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0u, &visible))) {
            return;
        }
        struct EndWin {
            const CabbirdWindowServiceV1* windows;
            CabbirdGenerationHandleV1 handle;
            ~EndWin() { static_cast<void>(windows->end(windows->user, handle)); }
        } endWin{c.windows, c.window};

        if (visible == 0) {
            c.capturingKey.store(false, std::memory_order_release);
            return;
        }

        std::scoped_lock lock(c.settingsMutex);
        const Settings before = c.settings;

        ui->checkbox(ui->user,
                     StringView(c.text.Label("settings.enabled", "Enable unified one-press gather", "opg.enabled")),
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
        if (ui->button(ui->user, StringView(c.text.Label("settings.key_reset", "Reset F", "opg.reset")), 0.0f,
                       0.0f) != 0) {
            c.capturingKey.store(false, std::memory_order_release);
            c.settings.gatherKey = kDefaultGatherKey;
            c.hotkeysDirty.store(true, std::memory_order_release);
        }
        HandleKeyCapture(c, c.settings);

        if (c.settings.enabled != 0 && c.settings.gatherKey != 0u &&
            c.hotkeyConflict.load(std::memory_order_acquire)) {
            ui->text(ui->user,
                     StringView(c.text.Text("settings.key_conflict",
                                            "Hotkey conflicts with another binding; rebind the gather key")));
        }

        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.auto_pass", "Auto-gather when passing by (no key needed)", "opg.autopass")),
            &c.settings.autoGatherOnPassBy);

        ui->slider_float(ui->user, StringView(c.text.Label("settings.range", "Gather range (m)", "opg.range")),
                         &c.settings.gatherRange, kMinGatherRange, kMaxGatherRange);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.gather_all", "Gather all targets in range per press", "opg.all")),
            &c.settings.gatherAllInRange);
        if (c.settings.gatherAllInRange != 0 && HAS_UI_FIELD(ui, input_uint32)) {
            auto limit = c.settings.maxPerPress;
            if (ui->input_uint32(
                    ui->user, StringView(c.text.Label("settings.max_per_press", "Max targets per press", "opg.max")),
                    &limit, 1u, 1u) != 0) {
                c.settings.maxPerPress = std::clamp(limit, kMinMaxPerPress, kMaxMaxPerPress);
            }
        }

        ui->separator(ui->user);
        ui->text(ui->user, StringView(c.text.Text("settings.section_types", "Unified collectible types")));
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.type1_direct", "Direct gatherables (shrubs, herbs)", "opg.t1")),
            &c.settings.includeType1Direct);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.type1_loose", "Also pick up nearby loose drops", "opg.loose")),
            &c.settings.includeLooseDrops);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.type3_tool", "Tool nodes (pickaxe / axe)", "opg.t3")),
            &c.settings.includeType3Tool);

        ui->separator(ui->user);
        ui->text(ui->user, StringView(c.text.Text("settings.section_behavior", "Execution & safety")));
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.intercept_prompt",
                                    "Intercept native tool prompt (skip swing lock)", "opg.intercept")),
            &c.settings.interceptNativePrompt);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.yield_other",
                                    "Yield when NPC / chest / waypoint prompt is active", "opg.yield")),
            &c.settings.yieldToOtherPrompts);

        Sanitize(c.settings);
        if (c.settings != before) {
            if (c.settings.enabled != before.enabled || c.settings.gatherKey != before.gatherKey) {
                c.hotkeysDirty.store(true, std::memory_order_release);
            }
            static_cast<void>(c.store.QueueSave(c.settings));
        }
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

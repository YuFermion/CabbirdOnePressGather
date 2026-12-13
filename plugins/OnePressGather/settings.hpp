#pragma once

#include <cabbird/sdk/config_save_queue.hpp>
#include <cabbird/sdk/cpp.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace one_press_gather {

inline constexpr float kMinGatherRange = 1.0f;
inline constexpr float kMaxGatherRange = 25.0f;
inline constexpr std::uint32_t kDefaultGatherKey = 0x46u; // VK 'F'
inline constexpr std::uint32_t kMinMaxPerPress = 1u;
inline constexpr std::uint32_t kMaxMaxPerPress = 12u;
inline constexpr char kConfigSchemaId[] = "one-press-gather-settings";
inline constexpr std::uint32_t kConfigSchemaVersion = 1u;

struct Settings {
    int enabled{1};
    std::uint32_t gatherKey{kDefaultGatherKey};
    float gatherRange{6.0f};
    int gatherAllInRange{0};
    std::uint32_t maxPerPress{6u};

    int includeType1Direct{1};
    int includeLooseDrops{1};
    int includeType2Attack{1};
    int includePlayableBreakable{0};
    int includeType3Tool{1};

    int instantToolMode{1};
    int interceptNativePrompt{1};
    int yieldToOtherPrompts{1};
    int showOverlayHint{1};

    bool operator==(const Settings&) const = default;
};

inline bool IsToggle(int v) noexcept { return v == 0 || v == 1; }

inline bool IsValidBindKey(std::uint32_t vk) noexcept {
    if (vk == 0u) return true; // unbound allowed
    if (vk > 254u) return false;
    if (vk == 0x01u || vk == 0x02u || vk == 0x03u || vk == 0x07u || vk == 0x08u || vk == 0x1Bu || vk == 0x2Eu) {
        return false;
    }
    if (vk == 0x10u || vk == 0x11u || vk == 0x12u || vk == 0x5Bu || vk == 0x5Cu ||
        (vk >= 0xA0u && vk <= 0xA5u) || vk == 0x14u || vk == 0x90u || vk == 0x91u) {
        return false;
    }
    return true;
}

inline void Sanitize(Settings& s) noexcept {
    s.enabled = s.enabled ? 1 : 0;
    if (!IsValidBindKey(s.gatherKey)) s.gatherKey = kDefaultGatherKey;
    if (!std::isfinite(s.gatherRange)) s.gatherRange = 6.0f;
    s.gatherRange = std::clamp(s.gatherRange, kMinGatherRange, kMaxGatherRange);
    s.gatherAllInRange = s.gatherAllInRange ? 1 : 0;
    s.maxPerPress = std::clamp(s.maxPerPress, kMinMaxPerPress, kMaxMaxPerPress);

    s.includeType1Direct = s.includeType1Direct ? 1 : 0;
    s.includeLooseDrops = s.includeLooseDrops ? 1 : 0;
    s.includeType2Attack = s.includeType2Attack ? 1 : 0;
    s.includePlayableBreakable = s.includePlayableBreakable ? 1 : 0;
    s.includeType3Tool = s.includeType3Tool ? 1 : 0;

    s.instantToolMode = s.instantToolMode ? 1 : 0;
    s.interceptNativePrompt = s.interceptNativePrompt ? 1 : 0;
    s.yieldToOtherPrompts = s.yieldToOtherPrompts ? 1 : 0;
    s.showOverlayHint = s.showOverlayHint ? 1 : 0;
}

inline std::string_view ConfigSchemaJson() noexcept {
    return R"({
  "type": "object",
  "additionalProperties": false,
  "properties": {
    "enabled": { "type": "integer", "minimum": 0, "maximum": 1 },
    "gatherKey": { "type": "integer", "minimum": 0, "maximum": 254 },
    "gatherRange": { "type": "number", "minimum": 1, "maximum": 25 },
    "gatherAllInRange": { "type": "integer", "minimum": 0, "maximum": 1 },
    "maxPerPress": { "type": "integer", "minimum": 1, "maximum": 12 },
    "includeType1Direct": { "type": "integer", "minimum": 0, "maximum": 1 },
    "includeLooseDrops": { "type": "integer", "minimum": 0, "maximum": 1 },
    "includeType2Attack": { "type": "integer", "minimum": 0, "maximum": 1 },
    "includePlayableBreakable": { "type": "integer", "minimum": 0, "maximum": 1 },
    "includeType3Tool": { "type": "integer", "minimum": 0, "maximum": 1 },
    "instantToolMode": { "type": "integer", "minimum": 0, "maximum": 1 },
    "interceptNativePrompt": { "type": "integer", "minimum": 0, "maximum": 1 },
    "yieldToOtherPrompts": { "type": "integer", "minimum": 0, "maximum": 1 },
    "showOverlayHint": { "type": "integer", "minimum": 0, "maximum": 1 }
  },
  "required": [
    "enabled",
    "gatherKey",
    "gatherRange",
    "gatherAllInRange",
    "maxPerPress",
    "includeType1Direct",
    "includeLooseDrops",
    "includeType2Attack",
    "includePlayableBreakable",
    "includeType3Tool",
    "instantToolMode",
    "interceptNativePrompt",
    "yieldToOtherPrompts",
    "showOverlayHint"
  ]
})";
}

inline std::string SerializeSettings(const Settings& raw) {
    Settings s = raw;
    Sanitize(s);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(2);
    out << "{"
        << "\"enabled\":" << s.enabled << ","
        << "\"gatherKey\":" << s.gatherKey << ","
        << "\"gatherRange\":" << s.gatherRange << ","
        << "\"gatherAllInRange\":" << s.gatherAllInRange << ","
        << "\"maxPerPress\":" << s.maxPerPress << ","
        << "\"includeType1Direct\":" << s.includeType1Direct << ","
        << "\"includeLooseDrops\":" << s.includeLooseDrops << ","
        << "\"includeType2Attack\":" << s.includeType2Attack << ","
        << "\"includePlayableBreakable\":" << s.includePlayableBreakable << ","
        << "\"includeType3Tool\":" << s.includeType3Tool << ","
        << "\"instantToolMode\":" << s.instantToolMode << ","
        << "\"interceptNativePrompt\":" << s.interceptNativePrompt << ","
        << "\"yieldToOtherPrompts\":" << s.yieldToOtherPrompts << ","
        << "\"showOverlayHint\":" << s.showOverlayHint
        << "}";
    return out.str();
}

class JsonHandle final {
public:
    JsonHandle(const CabbirdJsonServiceV1* json, CabbirdGenerationHandleV1 handle = {}) noexcept
        : json_(json), handle_(handle) {}
    JsonHandle(const JsonHandle&) = delete;
    JsonHandle& operator=(const JsonHandle&) = delete;
    ~JsonHandle() {
        if (json_ && json_->release && handle_.id != 0u) {
            static_cast<void>(json_->release(json_->user, handle_));
        }
    }
    [[nodiscard]] CabbirdGenerationHandleV1 Get() const noexcept { return handle_; }
    [[nodiscard]] explicit operator bool() const noexcept { return handle_.id != 0u; }

private:
    const CabbirdJsonServiceV1* json_{};
    CabbirdGenerationHandleV1 handle_{};
};

inline bool ParseSettings(const CabbirdJsonServiceV1* json, std::string_view document, Settings& out) noexcept {
    if (!json || json->struct_size < sizeof(CabbirdJsonServiceV1) || !json->parse || !json->release ||
        !json->kind || !json->object_find || !json->number_value) {
        return false;
    }
    CabbirdGenerationHandleV1 root_raw{};
    if (!cabbird::sdk::Succeeded(json->parse(json->user, cabbird::sdk::StringView(document), &root_raw))) {
        return false;
    }
    JsonHandle root(json, root_raw);
    std::uint32_t root_kind{};
    if (!cabbird::sdk::Succeeded(json->kind(json->user, root.Get(), &root_kind)) ||
        root_kind != CABBIRD_JSON_V1_OBJECT) {
        return false;
    }

    Settings loaded = out;
    const auto read_number = [&](std::string_view key, double& dest) -> bool {
        CabbirdGenerationHandleV1 child_raw{};
        if (!cabbird::sdk::Succeeded(
                json->object_find(json->user, root.Get(), cabbird::sdk::StringView(key), &child_raw))) {
            return false;
        }
        JsonHandle child(json, child_raw);
        std::uint32_t child_kind{};
        if (!cabbird::sdk::Succeeded(json->kind(json->user, child.Get(), &child_kind)) ||
            child_kind != CABBIRD_JSON_V1_NUMBER) {
            return false;
        }
        double value{};
        if (!cabbird::sdk::Succeeded(json->number_value(json->user, child.Get(), &value)) ||
            !std::isfinite(value)) {
            return false;
        }
        dest = value;
        return true;
    };

    const auto read_toggle = [&](std::string_view key, int& dest) {
        double v{};
        if (read_number(key, v)) dest = (v >= 0.5) ? 1 : 0;
    };

    double num{};
    read_toggle("enabled", loaded.enabled);
    if (read_number("gatherKey", num) && num >= 0.0 && num <= 254.0) {
        loaded.gatherKey = static_cast<std::uint32_t>(std::llround(num));
    }
    if (read_number("gatherRange", num)) {
        loaded.gatherRange = static_cast<float>(num);
    }
    read_toggle("gatherAllInRange", loaded.gatherAllInRange);
    if (read_number("maxPerPress", num) && num >= 1.0 && num <= 12.0) {
        loaded.maxPerPress = static_cast<std::uint32_t>(std::llround(num));
    }
    read_toggle("includeType1Direct", loaded.includeType1Direct);
    read_toggle("includeLooseDrops", loaded.includeLooseDrops);
    read_toggle("includeType2Attack", loaded.includeType2Attack);
    read_toggle("includePlayableBreakable", loaded.includePlayableBreakable);
    read_toggle("includeType3Tool", loaded.includeType3Tool);
    read_toggle("instantToolMode", loaded.instantToolMode);
    read_toggle("interceptNativePrompt", loaded.interceptNativePrompt);
    read_toggle("yieldToOtherPrompts", loaded.yieldToOtherPrompts);
    read_toggle("showOverlayHint", loaded.showOverlayHint);

    Sanitize(loaded);
    out = loaded;
    return true;
}

class SettingsStore final {
public:
    void Bind(const CabbirdHostApiV1* host, Settings& settings) noexcept {
        Reset();
        const cabbird::sdk::Host services(host);
        const auto cfg = services.Query<CabbirdConfigServiceV1>(
            CABBIRD_CONFIG_SERVICE_V1_ID, CABBIRD_CONFIG_SERVICE_V1_VERSION);
        const auto json = services.Query<CabbirdJsonServiceV1>(
            CABBIRD_JSON_SERVICE_V1_ID, CABBIRD_JSON_SERVICE_V1_VERSION);
        if (!cfg || cfg->struct_size < sizeof(CabbirdConfigServiceV1) || !cfg->register_schema ||
            !cfg->unregister_schema || !cfg->read || !cfg->write_atomic) {
            return;
        }
        config_ = cfg.get();
        json_ = json.get();

        const auto schema = ConfigSchemaJson();
        const CabbirdByteSpanV1 schema_bytes{
            reinterpret_cast<const std::uint8_t*>(schema.data()), schema.size()};
        if (!cabbird::sdk::Succeeded(config_->register_schema(
                config_->user, cabbird::sdk::StringView(kConfigSchemaId), kConfigSchemaVersion,
                schema_bytes, &schema_handle_))) {
            config_ = nullptr;
            json_ = nullptr;
            schema_handle_ = {};
            return;
        }
        queue_.Bind(host, config_, kConfigSchemaId, kConfigSchemaVersion);

        // Two-call read protocol for persisted JSON settings.
        std::vector<std::uint8_t> buffer(1024u);
        std::uint32_t stored_version{};
        std::size_t size = buffer.size();
        auto status = config_->read(config_->user, cabbird::sdk::StringView(kConfigSchemaId),
                                    &stored_version, {buffer.data(), buffer.size()}, &size);
        if (status.code == CABBIRD_STATUS_V1_BUFFER_TOO_SMALL && size > 0u && size <= 65536u) {
            buffer.resize(size);
            status = config_->read(config_->user, cabbird::sdk::StringView(kConfigSchemaId),
                                   &stored_version, {buffer.data(), buffer.size()}, &size);
        }
        if (cabbird::sdk::Succeeded(status) && size > 0u && size <= buffer.size()) {
            const std::string_view text(reinterpret_cast<const char*>(buffer.data()), size);
            static_cast<void>(ParseSettings(json_, text, settings));
        }
    }

    bool QueueSave(const Settings& settings) noexcept {
        if (!config_) return true;
        try {
            return queue_.Queue(SerializeSettings(settings));
        } catch (...) {
            return false;
        }
    }

    bool Stop() noexcept {
        bool ok = true;
        if (config_) {
            ok = queue_.Flush();
            if (schema_handle_.id != 0u && config_->unregister_schema) {
                const auto released = config_->unregister_schema(config_->user, schema_handle_);
                if (!cabbird::sdk::Succeeded(released) && released.code != CABBIRD_STATUS_V1_NOT_FOUND) {
                    ok = false;
                }
            }
        }
        Reset();
        return ok;
    }

private:
    void Reset() noexcept {
        queue_.Reset();
        config_ = nullptr;
        json_ = nullptr;
        schema_handle_ = {};
    }

    const CabbirdConfigServiceV1* config_{};
    const CabbirdJsonServiceV1* json_{};
    CabbirdGenerationHandleV1 schema_handle_{};
    cabbird::sdk::ConfigSaveQueue queue_;
};

} // namespace one_press_gather

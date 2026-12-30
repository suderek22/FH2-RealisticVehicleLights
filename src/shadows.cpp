#include <windows.h>
#include <fh2mod.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>

namespace {

using Address = std::uintptr_t;
constexpr Address setup_site = 0x130837C;
constexpr Address draw_site = 0x11324DF;
constexpr unsigned char setup_code[]{0x0F, 0xB6, 0xD3, 0xE8, 0x4C, 0xA4, 0xDE, 0xFF};
constexpr unsigned char draw_code[]{0x80, 0xBD, 0x58, 0x03, 0x00, 0x00, 0x00, 0x0F,
                                    0x84, 0xBD, 0x01, 0x00, 0x00, 0x41, 0x8B, 0xFC};
constexpr Address beam_stride = 0x40;
constexpr Address preset_stride = 0xC0;
constexpr std::uint32_t max_records = 65536;
constexpr Address first_queued_flag = 0x1F20;
constexpr Address queue_stride = 0xD0;
constexpr std::uint32_t queue_slots = 4;
constexpr Address generator_vtable = 0x2E82B88;
// Caster byte at slot+0xC8 becomes bit 2 of the slot's draw mask (game+0x11325B1),
// which draws TrackPresentation11: roads, terrain, buildings, trees and barriers.
// The cull job already registers each queued slot as pass 13+i (game+0x135BF30).
constexpr Address world_caster_flag = 0x1F28 + 0x10;
// The visibility filter (game+0x13541B0) drops objects with flag bit 8 (obj+0xB8) from every view
// except passes 6..12, the sun cascades. Buildings, pillars and terrain cast through such
// cascade-only proxy meshes, so the range is widened to 6..16 to include spot passes 13..16.
constexpr Address proxy_site = 0x13541B0;
constexpr unsigned char proxy_code[]{0x8D, 0x46, 0xFA, 0x83, 0xF8, 0x06, 0x76, 0x18};
constexpr unsigned char proxy_patch_code[]{0x8D, 0x46, 0xFA, 0x83, 0xF8, 0x0A, 0x76, 0x18};

const FH2ModApi* api;
FH2Mod* mod;
Address game_base;
std::atomic<bool> enabled{false};
std::atomic<bool> world_occlusion{true};
std::atomic<bool> world_flags_written{false};
std::atomic<bool> layout_error{false};
std::atomic<bool> headlights_found{false};
std::atomic<FH2Hook*> proxy_patch{nullptr};
wchar_t ini_path[MAX_PATH];

struct Records {
    Address begin;
    Address end;

    bool valid(Address stride) const {
        return end >= begin && (end - begin) % stride == 0 && (end - begin) / stride <= max_records;
    }

    bool contains(Address address, Address stride) const {
        return address >= begin && address < end && (address - begin) % stride == 0;
    }
};

template <typename T>
T load(Address at) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(at), sizeof(value));
    return value;
}

enum class Eligibility { empty, active, invalid };

// Preset (0xC0): name at +0x10, then the parsed light block at +0x40: range at +0x60, shadow type
// at +0x70 and the projected-texture std::string at +0x78 (game+0x10BACE0 copies it;
// game+0x10F576F tests +0x70).
constexpr Address range = 0x60;
constexpr Address shadow_type = 0x70;
constexpr Address projector = 0x78;
constexpr std::uint32_t shadow_map = 2;
constexpr float min_headlight_range = 5.0f;

bool headlight_projector(Address preset) {
    const auto size = load<std::uint64_t>(preset + projector + 0x10);
    const auto capacity = load<std::uint64_t>(preset + projector + 0x18);
    if (size < 9 || size > 260 || capacity < size) return false;
    const auto text = capacity < 16 ? preset + projector : load<Address>(preset + projector);
    constexpr char needle[] = "headlight";
    for (std::uint64_t at = 0; at + 9 <= size; ++at) {
        std::uint64_t i = 0;
        while (i < 9 && (load<char>(text + at + i) | 0x20) == needle[i]) ++i;
        if (i == 9) return true;
    }
    return false;
}

Eligibility active_shadow_spot(Address system) {
    __try {
        const auto beams = load<Records>(system);
        const auto presets = load<Records>(system + 0x38);
        if (!beams.valid(beam_stride) || !presets.valid(preset_stride)) return Eligibility::invalid;
        auto item = load<Address>(system + 0x28);
        if (!item) return Eligibility::empty;
        if (!beams.contains(item, beam_stride)) return Eligibility::invalid;
        const auto last = load<Address>(item);
        const auto preset_count = (presets.end - presets.begin) / preset_stride;
        const auto count = (beams.end - beams.begin) / beam_stride;
        auto result = Eligibility::empty;
        for (Address i = 0; i < count; ++i) {
            if (!beams.contains(item, beam_stride)) return Eligibility::invalid;
            const auto index = load<std::uint32_t>(item + 0x30);
            if (index < preset_count && load<float>(item + 0x10) > 0.0f) {
                const auto preset = presets.begin + index * preset_stride;
                auto* type = reinterpret_cast<std::uint32_t*>(preset + shadow_type);
                const bool headlight_range = load<float>(preset + range) >= min_headlight_range;
                if (*type != shadow_map && headlight_range && headlight_projector(preset)) {
                    // Every car using a headlight projector qualifies, so no car file needs tag 10.
                    *type = shadow_map;
                    if (!headlights_found.exchange(true)) {
                        api->log(mod, "Headlight projectors found; their spots now request shadow maps.");
                    }
                } else if (*type == shadow_map && !headlight_range && headlight_projector(preset)) {
                    // BetterBlinkers clones a headlamp preset for its short indicator beams.
                    *type = 0;
                }
                if (*type == shadow_map) result = Eligibility::active;
            }
            if (item == last) return result;
            item = load<Address>(item + 8);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return Eligibility::invalid;
    }
    return Eligibility::invalid;
}

void report_layout_error() {
    if (!layout_error.exchange(true)) {
        api->log(mod, "Experimental shadows were disabled because the renderer layout did not match.");
    }
}

void select_shadows(FH2Context* context, void*) {
    if (!enabled.load() || layout_error.load() || (context->rbx & 0xFF)) return;
    switch (active_shadow_spot(context->rcx)) {
    case Eligibility::active:
        // BL controls both allocation and the subsequent queue call.
        context->rbx |= 1;
        break;
    case Eligibility::invalid:
        report_layout_error();
        break;
    case Eligibility::empty:
        break;
    }
}

void set_world_casters(Address generator, bool on) {
    for (std::uint32_t i = 0; i < queue_slots; ++i) {
        *reinterpret_cast<std::uint8_t*>(generator + world_caster_flag + i * queue_stride) = on ? 1 : 0;
    }
}

void draw_shadows(FH2Context* context, void*) {
    if (layout_error.load()) return;
    const bool active = enabled.load();
    const bool world = active && world_occlusion.load();
    if (!active && !world_flags_written.load()) return;
    bool invalid = false;
    __try {
        if (load<Address>(context->r14) != game_base + generator_vtable) {
            invalid = true;
        } else if (world || world_flags_written.load()) {
            // Restores the stock cars-only mask once the feature is switched off.
            set_world_casters(context->r14, world);
            world_flags_written = world;
        }
        for (std::uint32_t i = 0; active && !invalid && i < queue_slots; ++i) {
            if (load<std::uint8_t>(context->r14 + first_queued_flag + i * queue_stride)) {
                // This copy of the pass argument is local to the current draw.
                *reinterpret_cast<std::uint8_t*>(context->rbp + 0x358) = 1;
                break;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invalid = true;
    }
    if (invalid) report_layout_error();
}

template <std::size_t N>
bool matches(Address site, const unsigned char (&bytes)[N]) {
    __try {
        return std::memcmp(reinterpret_cast<const void*>(site), bytes, N) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

DWORD WINAPI install(LPVOID) {
    const auto base = reinterpret_cast<Address>(api->wait_for_code(INFINITE));
    game_base = base;
    if (!base || !matches(base + setup_site, setup_code) || !matches(base + draw_site, draw_code)) {
        api->log(mod, "Experimental shadow hooks were not installed: game bytes did not match.");
        return 0;
    }
    const auto setup = api->hook_instruction(mod, "Allocate spot shadow maps",
        reinterpret_cast<void*>(base + setup_site), select_shadows, nullptr);
    const auto draw = api->hook_instruction(mod, "Draw queued spot shadow maps",
        reinterpret_cast<void*>(base + draw_site), draw_shadows, nullptr);
    if (!setup || !draw || !api->enable_hooks(mod, draw) || !api->enable_hooks(mod, setup)) {
        if (draw) api->disable_hooks(mod, draw);
        if (setup) api->disable_hooks(mod, setup);
        api->log(mod, "Experimental shadow hooks could not be installed as a pair.");
        return 0;
    }
    api->log(mod, "Headlight shadow hooks are ready.");
    if (const auto patch = api->patch_bytes(mod, "Spot shadows draw world shadow proxies",
            reinterpret_cast<void*>(base + proxy_site), proxy_code, proxy_patch_code, sizeof(proxy_code))) {
        proxy_patch = patch;
        if (world_occlusion.load()) api->enable_hooks(mod, patch);
    } else {
        api->log(mod, "World shadow proxies were not added to headlight shadows: game bytes did not match.");
    }
    return 0;
}

void save(const wchar_t* key, int value) {
    if (!ini_path[0]) return;
    const wchar_t text[2]{value ? L'1' : L'0', 0};
    WritePrivateProfileStringW(L"Shadows", key, text, ini_path);
}

void toggle(void*, const char*, int value) {
    enabled = value != 0;
    save(L"Enabled", value);
}

void toggle_world(void*, const char*, int value) {
    world_occlusion = value != 0;
    if (const auto patch = proxy_patch.load()) {
        if (value) api->enable_hooks(mod, patch);
        else api->disable_hooks(mod, patch);
    }
    save(L"WorldOcclusion", value);
}

void locate_ini() {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&locate_ini), &self)) return;
    const auto length = GetModuleFileNameW(self, ini_path, MAX_PATH);
    if (!length || length >= MAX_PATH - 8) {
        ini_path[0] = 0;
        return;
    }
    auto* dot = wcsrchr(ini_path, L'.');
    if (!dot) dot = ini_path + length;
    wcscpy_s(dot, MAX_PATH - (dot - ini_path), L".ini");
}

} // namespace

FH2MOD_EXPORT int fh2mod_init(const FH2ModApi* platform) {
    if (!platform || platform->api_version < 9 ||
        platform->size < offsetof(FH2ModApi, hook_instruction) + sizeof(platform->hook_instruction) ||
        !platform->register_mod || !platform->log || !platform->add_setting ||
        !platform->wait_for_code || !platform->hook_instruction ||
        !platform->enable_hooks || !platform->disable_hooks || !platform->patch_bytes) return 0;

    api = platform;
    FH2ModInfo info{};
    info.size = sizeof(info);
    info.name = "FH2 Realistic Vehicle Lights";
    info.version = RVL_VERSION;
    info.platform_version = "2.8.0";
    info.description = "Native headlight shadow maps from cars and world geometry.";
    info.offline_only = 1;
    mod = api->register_mod(&info);
    if (!mod) return 0;

    locate_ini();
    if (ini_path[0]) {
        enabled = GetPrivateProfileIntW(L"Shadows", L"Enabled", 0, ini_path) != 0;
        world_occlusion = GetPrivateProfileIntW(L"Shadows", L"WorldOcclusion", 1, ini_path) != 0;
    }

    FH2Setting setting{};
    setting.size = sizeof(setting);
    setting.key = "CarShadows";
    setting.label = "Headlight shadows";
    setting.description = "Every headlight with a headlight projector gets a native shadow map (nearest four lamps).";
    setting.value = enabled.load() ? 1 : 0;
    setting.on_change = toggle;
    FH2Setting world{};
    world.size = sizeof(world);
    world.key = "WorldOcclusion";
    world.label = "Headlight world occlusion";
    world.description = "Buildings, terrain, trees and barriers also block headlights. Costs more GPU time.";
    world.value = world_occlusion.load() ? 1 : 0;
    world.on_change = toggle_world;
    if (!api->add_setting(mod, &setting) || !api->add_setting(mod, &world)) {
        api->log(mod, "Headlight shadows were disabled because the settings rows could not be added.");
        enabled = false;
        return 0;
    }
    if (const auto thread = CreateThread(nullptr, 0, install, nullptr, 0, nullptr)) {
        CloseHandle(thread);
    } else {
        api->log(mod, "Experimental shadows were disabled because the install thread could not start.");
    }
    return 0;
}

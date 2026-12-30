#include <windows.h>
#include <fh2mod.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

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

const FH2ModApi* api;
FH2Mod* mod;
std::atomic<bool> enabled{false};
std::atomic<bool> layout_error{false};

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
        for (Address i = 0; i < count; ++i) {
            if (!beams.contains(item, beam_stride)) return Eligibility::invalid;
            const auto index = load<std::uint32_t>(item + 0x30);
            if (index < preset_count && load<float>(item + 0x10) > 0.0f &&
                load<std::uint32_t>(presets.begin + index * preset_stride + 0x70) == 2) {
                return Eligibility::active;
            }
            if (item == last) return Eligibility::empty;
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

void draw_shadows(FH2Context* context, void*) {
    if (!enabled.load() || layout_error.load()) return;
    bool invalid = false;
    __try {
        for (std::uint32_t i = 0; i < queue_slots; ++i) {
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
    api->log(mod, "Experimental car shadow hooks are ready; enable them in the Mods menu.");
    return 0;
}

void toggle(void*, const char*, int value) {
    enabled = value != 0;
}

} // namespace

FH2MOD_EXPORT int fh2mod_init(const FH2ModApi* platform) {
    if (!platform || platform->api_version < 9 ||
        platform->size < offsetof(FH2ModApi, hook_instruction) + sizeof(platform->hook_instruction) ||
        !platform->register_mod || !platform->log || !platform->add_setting ||
        !platform->wait_for_code || !platform->hook_instruction ||
        !platform->enable_hooks || !platform->disable_hooks) return 0;

    api = platform;
    FH2ModInfo info{};
    info.size = sizeof(info);
    info.name = "FH2 Realistic Vehicle Lights";
    info.version = RVL_VERSION;
    info.platform_version = "2.8.0";
    info.description = "Experimental native spotlight shadows from car geometry.";
    info.offline_only = 1;
    mod = api->register_mod(&info);
    if (!mod) return 0;

    FH2Setting setting{};
    setting.size = sizeof(setting);
    setting.key = "CarShadows";
    setting.label = "Experimental car shadows";
    setting.description = "Session only. Draw native car shadows for shadow-enabled spotlights.";
    setting.on_change = toggle;
    if (!api->add_setting(mod, &setting)) {
        api->log(mod, "Experimental shadows were disabled because the settings row could not be added.");
        return 0;
    }
    if (const auto thread = CreateThread(nullptr, 0, install, nullptr, 0, nullptr)) {
        CloseHandle(thread);
    } else {
        api->log(mod, "Experimental shadows were disabled because the install thread could not start.");
    }
    return 0;
}

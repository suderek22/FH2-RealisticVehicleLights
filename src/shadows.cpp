#include <windows.h>
#include <fh2mod.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <unordered_map>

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
// TrackPresentation11's shadow draw (game+0x13A6A40) renders the terrain heightfield through
// game+0x13A11B0 only for passes 10..12; widening it to 10..16 adds the spot passes 13..16.
// The camera cull (game+0x1335FC5..0x13361D2) gives a queued slot its pass 13+i, frustum and
// instance lists only if the slot's queued byte (slot+0xB0) is set when the cull runs. The shadow
// draw clears that byte, and the cull runs before the headlights queue again, so world objects
// never reached the spot lists. The four tests read the slot's world caster byte (slot+0xC8)
// instead, which draw_shadows keeps at 1 for the slots drawn in the previous frame.
constexpr Address cull_sites[queue_slots]{0x1335FC5, 0x1336066, 0x133611C, 0x13361D2};
constexpr Address generator_global = 0x36609A0;
constexpr Address terrain_site = 0x13A6BCB;
constexpr unsigned char terrain_code[]{0x41, 0x8D, 0x45, 0xF6, 0x83, 0xF8, 0x02};
constexpr unsigned char terrain_patch_code[]{0x41, 0x8D, 0x45, 0xF6, 0x83, 0xF8, 0x06};
// Diagnostics: the track draw entry after its sub-draws (pass in r13d, terrain switch at
// [rsp+0xE0]) and the per-instance list walk of game+0x13A4F80 (list at r14, track at rbp).
constexpr Address track_draw_site = 0x13A6BB8;
constexpr unsigned char track_draw_code[]{0x80, 0xBC, 0x24, 0xE0, 0x00, 0x00, 0x00, 0x00};
constexpr Address instance_list_site = 0x13A5034;
constexpr unsigned char instance_list_code[]{0x49, 0x8B, 0x8E, 0xE8, 0x98, 0x01, 0x00};
constexpr Address instance_draw_site = 0x13A50A8;
constexpr unsigned char instance_draw_code[]{0x49, 0x8B, 0x86, 0xE0, 0x98, 0x01, 0x00};
constexpr Address instance_lists = 0x198E0;
constexpr std::uint32_t first_pass = 6;
constexpr std::uint32_t last_pass = 16;
constexpr std::uint32_t first_spot_pass = 13;
// Instanced groups (trees, rocks, lamp posts, signs, intact props) are culled per pass and sub-list
// by their own virtual test (vtable +0x30, game+0x1875220). The pass picks a cull type from the
// table at game+0x2F59DE0 (two object classes per pass); the headlight passes 13..16 use type 7
// for class 0 and 9 (never) for class 1, and the assets have no type-7 band, so the instance list
// (obj+0xD8+(pass*7+sub)*4, filled by the cull and drawn by game+0x1870CD0) always stayed empty.
// The table is also read when an object loads (game+0x18664A7) to give each pass with a band its
// own list, so it is patched at startup. Each band holds LOD items with distance windows; the
// sun near-cascade band (type 4) only has the near LODs, which kept the range short.
constexpr Address type_table = 0x2F59DE0;
constexpr Address type_site = type_table + first_spot_pass * 8;
constexpr unsigned char type_code[]{
    7, 0, 0, 0, 9, 0, 0, 0, 7, 0, 0, 0, 9, 0, 0, 0, 7, 0, 0, 0, 9, 0, 0, 0, 7, 0, 0, 0, 9, 0, 0, 0};
// The frame's view list (game+0x135BE94) starts with a few of passes 0..5 taken round-robin from
// {0,4,2,1,3,5}: the reflection cube faces (type 1), which keep small props only a few metres out.
// Pass 18 is the main camera (type 2 for both classes). GroupCullBand picks the band the headlight
// passes borrow: 2 = main camera (default), 1 = reflections, 0 = pass 17, 4 = sun near cascade.
constexpr int camera_cull_type = 2;
constexpr int reflection_cull_type = 1;
constexpr int sun_cull_type = 4;
constexpr std::uint32_t camera_pass = 18;
int group_cull_type = camera_cull_type;
// The test's LOD byte is stored at group + 0x5C + pass * 7 + sub (rsi = group, r13 = pass,
// al = result, [rdi+0xA0] = cull context, views at context + 0x560, 0xC0 each, eye at +0xA0).
constexpr Address group_site = 0x135582B;
constexpr unsigned char group_code[]{0x42, 0x88, 0x44, 0x31, 0x5C};
// Just before that test (rcx = group, rdx = view, r9d = pass): remembers which view is a headlight.
constexpr Address scale_site = 0x135581A;
constexpr unsigned char scale_code[]{0x48, 0x8B, 0xCE, 0x41, 0xFF, 0x50, 0x30};
// Inside the test, before the instance culls (rsi = view): xmm6 and xmm7 hold the squared distances
// from the light to the group's bounds, checked against each instance's LOD limits. The test's own
// scale argument is skipped for instances flagged at +0x28 (most trees and props), so the range is
// applied to the distances instead: values above 1 pick finer LODs than the camera draws. The hook
// also feeds the distance diagnostics.
constexpr Address range_site = 0x1875370;
constexpr unsigned char range_code[]{0xC5, 0xFA, 0x11, 0x74, 0x24, 0x38, 0xC5, 0xFA, 0x11, 0x7C, 0x24, 0x30};
constexpr float default_group_range = 1.0f;
// Before each headlight shadow map is drawn: rbp + 0x110 is the frame's own copy of the slot's
// projection, used only to render the map (lighting reads the slot). Scaling its depth offset term
// stores every caster as if it were a few percent further away, a depth bias that grows with
// distance and removes the striped self-shadowing on lit trunks and ground.
constexpr Address bias_site = 0x1132664;
constexpr unsigned char bias_code[]{0x4C, 0x8D, 0x8D, 0x10, 0x01, 0x00, 0x00};
constexpr float default_depth_bias = 0.025f;
// The spot shadow map array is (re)built at game+0x10F27D0 (rcx = map manager) from 1 << [rcx+0x3D8]
// (10 = 1024 px, set by the constructor at game+0x10B54EC). Raising the exponent just before it is
// read makes the game release and recreate its maps at the new size, as it does on a count change.
constexpr Address map_size_site = 0x10F2807;
constexpr unsigned char map_size_code[]{0x8B, 0x89, 0xD8, 0x03, 0x00, 0x00};
constexpr std::uint32_t default_map_shift = 11;
// Group kinds 2, 3 and 5 lose their sun shadows first at lower quality (game+0x135549D): the
// small, prop-like groups that only cast in the props mode.
// Kind 1 (procedural placement meshes: chairs, flower pots and other clutter) only gets headlight
// lists with the main camera band, so it belongs to the props mode as well.
constexpr bool prop_group(std::uint32_t kind) {
    return kind == 1 || kind == 2 || kind == 3 || kind == 5;
}
// Objects with flag bit 44 (props, signs, smashables) are distance-culled from the camera and
// dropped from every other pass at game+0x1354379, where al = flags >> 44, r15 = object
// (radius +0xC8, centre +0xCC) and [r10] = pass views (0xC0 each, eye at +0xA0, z negated).
constexpr Address prop_site = 0x1354379;
constexpr unsigned char prop_code[]{0xA8, 0x01, 0x74, 0x20, 0x83, 0xFE, 0x14};
// Right after the flags load at game+0x135421E (mov rax, rdx; shr rax, 0x29): objects with bit 41
// or 43 are dropped from every pass except the camera (with bit 44) and passes 20/21, which cache
// the static sun shadows. Intact lamp posts, signs, chairs and other smashables carry them, so they
// had sun shadows but no headlight shadows until physics took them over near the car.
constexpr Address cached_site = 0x1354222;
constexpr unsigned char cached_code[]{0x48, 0x8B, 0xC2, 0x48, 0xC1, 0xE8, 0x29};
constexpr std::uint64_t cached_bits = (std::uint64_t{1} << 41) | (std::uint64_t{1} << 43);
constexpr float default_prop_distance = 100.0f;
// Diagnostics at the start of the group cull (game+0x187525D: rdi = object, rcx = pass, r10 = sub-list,
// r13d = set A list): which lists and bands each group kind has in the camera and headlight passes.
constexpr Address lists_site = 0x187525D;
constexpr unsigned char lists_code[]{0x46, 0x8B, 0xBC, 0x8F, 0x38, 0x04, 0x00, 0x00};
// Track object filter: lea eax,[rsi-0xD]; cmp eax,3 (spot flag test) and vmulss xmm4,xmm7,xmm10 (LOD test).
constexpr Address object_flags_site = 0x135439D;
constexpr unsigned char object_flags_code[]{0x8D, 0x46, 0xF3, 0x83, 0xF8, 0x03};
constexpr Address object_lod_site = 0x135455F;
constexpr unsigned char object_lod_code[]{0xC4, 0xC1, 0x42, 0x59, 0xE2};
constexpr Address subcat_table = 0x2F59E90;

enum Mode : int { mode_off, mode_cars, mode_world, mode_props };

const FH2ModApi* api;
FH2Mod* mod;
Address game_base;
std::atomic<bool> enabled{false};
std::atomic<bool> world_occlusion{true};
std::atomic<FH2Hook*> terrain_patch{nullptr};
std::atomic<float> halogen_scale{0.75f};
// NativeShadows=0 (read at startup) installs none of the shadow hooks or patches, leaving the
// spot shadow pipeline stock for other shadow mods; only the halogen dimming hook is installed.
bool native_shadows = true;
std::atomic<bool> diagnostics{false};
std::atomic<bool> world_flags_written{false};
std::atomic<bool> layout_error{false};
std::atomic<bool> headlights_found{false};
std::atomic<FH2Hook*> proxy_patch{nullptr};
std::atomic<FH2Hook*> cull_patches[queue_slots]{};
std::atomic<bool> generator_checked{false};
std::atomic<bool> prop_occlusion{false};
std::atomic<FH2Hook*> group_hook{nullptr};
std::atomic<FH2Hook*> prop_hook{nullptr};
std::atomic<FH2Hook*> cached_hook{nullptr};
std::atomic<FH2Hook*> scale_hook{nullptr};
std::atomic<FH2Hook*> range_hook{nullptr};
std::atomic<FH2Hook*> diagnostic_hooks[6]{};
float prop_distance = default_prop_distance;
float group_range = default_group_range;
constexpr std::uint32_t prop_group_kind = 2;
constexpr float default_prop_group_range = 3.0f;
float prop_group_range = default_prop_group_range;
float depth_bias = default_depth_bias;
std::uint32_t map_shift = default_map_shift;
std::atomic<bool> map_size_logged{false};
thread_local Address spot_view;
thread_local std::uint32_t tested_kind = 7;
thread_local float tested_near = -1.0f;
FH2Hook* type_patch;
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

// Warm (halogen) headlamps are scaled down; bluish xenon and LED lamps keep their stock power.
// Each preset remembers its stock power and the value written, so the scale is applied once and
// a reloaded car (new values at a reused address) starts again from its own stock power.
constexpr Address colour = 0x50;
constexpr Address power = 0x64;
constexpr float xenon_blue_ratio = 0.8f;

struct Dimmed {
    float stock;
    float written;
};
std::unordered_map<Address, Dimmed> dimmed;

void dim_halogen(Address preset) {
    const float red = load<float>(preset + colour);
    const float blue = load<float>(preset + colour + 8);
    if (!(red > 0.0f) || blue >= red * xenon_blue_ratio) return;
    auto* value = reinterpret_cast<float*>(preset + power);
    auto [entry, added] = dimmed.try_emplace(preset, Dimmed{*value, *value});
    if (!added && *value != entry->second.written) entry->second.stock = *value;
    entry->second.written = entry->second.stock * halogen_scale.load();
    if (*value != entry->second.written) *value = entry->second.written;
}

// Preset (0xC0): name at +0x10, then the parsed light block at +0x40: range at +0x60, shadow type
// at +0x70 and the projected-texture std::string at +0x78 (game+0x10BACE0 copies it;
// game+0x10F576F tests +0x70).
constexpr Address range = 0x60;
constexpr Address shadow_type = 0x70;
constexpr Address projector = 0x78;
constexpr std::uint32_t shadow_map = 2;
constexpr float min_headlight_range = 5.0f;
std::unordered_map<Address, std::uint32_t> shadowed;
std::atomic<bool> maps_kept{false};

void raise_shadow_type(Address preset, std::uint32_t* type) {
    shadowed[preset] = *type;
    *type = shadow_map;
    maps_kept = true;
}

// A lit spot keeps the type it was created with, so a preset raised earlier stays at type 2 while
// shadows are off; its map is still allocated and drawn, just without casters (see draw_shadows).
bool kept_shadow_map(Address preset, const std::uint32_t* type) {
    const auto raised = shadowed.find(preset);
    if (raised == shadowed.end()) return false;
    if (*type == shadow_map) return true;
    shadowed.erase(raised);
    return false;
}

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

Eligibility active_shadow_spot(Address system, bool shadows) {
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
                const bool headlamp = headlight_projector(preset);
                if (headlight_range && headlamp) dim_halogen(preset);
                if (!native_shadows) {
                    // Shadow types stay as the game (or another shadow mod) set them.
                } else if (*type == shadow_map && !headlight_range && headlamp) {
                    // BetterBlinkers clones a headlamp preset for its short indicator beams.
                    *type = 0;
                } else if (!shadows) {
                    if (kept_shadow_map(preset, type)) result = Eligibility::active;
                } else if (*type != shadow_map && headlight_range && headlamp) {
                    // Every car using a headlight projector qualifies, so no car file needs tag 10.
                    raise_shadow_type(preset, type);
                    if (!headlights_found.exchange(true)) {
                        api->log(mod, "Headlight projectors found; their spots now request shadow maps.");
                    }
                }
                if (native_shadows && shadows && *type == shadow_map) result = Eligibility::active;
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
    const bool shadows = enabled.load();
    if (layout_error.load()) return;
    switch (active_shadow_spot(context->rcx, shadows)) {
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
        const auto slot = i * queue_stride;
        const bool queued = load<std::uint8_t>(generator + first_queued_flag + slot) != 0;
        *reinterpret_cast<std::uint8_t*>(generator + world_caster_flag + slot) = on && queued ? 1 : 0;
    }
}

// Caster bytes per queue slot (+0xC8 world, +0xC9 cars, +0xCA, +0xCB); the slot constructor
// (game+0x111F5B0) sets them to 0, 1, 0, 0 once, so they are saved before blanking.
constexpr Address caster_flags = world_caster_flag;
std::uint32_t saved_casters[queue_slots];
bool casters_blanked;

void blank_casters(Address generator, bool blank) {
    if (!blank && !casters_blanked) return;
    for (std::uint32_t i = 0; i < queue_slots; ++i) {
        auto* flags = reinterpret_cast<std::uint32_t*>(generator + caster_flags + i * queue_stride);
        if (!blank) *flags = saved_casters[i] & ~0xFFu;
        else {
            if (!casters_blanked) saved_casters[i] = *flags;
            *flags = 0;
        }
    }
    casters_blanked = blank;
}

void draw_shadows(FH2Context* context, void*) {
    if (layout_error.load()) return;
    const bool active = enabled.load();
    const bool world = active && world_occlusion.load();
    const bool kept = !active && maps_kept.load();
    if (!active && !kept && !world_flags_written.load() && !casters_blanked) return;
    bool invalid = false;
    __try {
        invalid = load<Address>(context->r14) != game_base + generator_vtable;
        if (!invalid && world && !generator_checked.exchange(true) &&
            load<Address>(game_base + generator_global) != context->r14) {
            api->log(mod, "The camera cull uses another shadow generator; world shadows may stay empty.");
        }
        if (!invalid) {
            // Shadows off: the maps of the headlights raised earlier are still drawn so the spots
            // stay lit, but with no casters they are empty.
            blank_casters(context->r14, kept);
            if (kept) {
                world_flags_written = false;
            } else if (world || world_flags_written.load()) {
                // Restores the stock cars-only mask once the feature is switched off.
                set_world_casters(context->r14, world);
                world_flags_written = world;
            }
        }
        for (std::uint32_t i = 0; (active || kept) && !invalid && i < queue_slots; ++i) {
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

struct PassCounts {
    std::uint32_t draws;
    std::uint32_t terrain;
    std::uint32_t listed;
    std::uint32_t drawn;
    std::uint32_t groups;
    std::uint32_t dropped;
    std::uint32_t props;
};
PassCounts counts[last_pass + 1];
ULONGLONG next_report;
std::uint32_t reports;
void log_group_kinds();
void log_group_range();
void log_group_lists();
void log_objects();
void log_cached();
void log_planes();
void log_bias();
std::atomic<std::uint32_t> biased_maps;
std::atomic<std::uint32_t> unbiased_maps;
std::atomic<float> last_offset;
std::uint32_t list_pass(const FH2Context* context) {
    const auto offset = context->r14 - context->rbp;
    return offset % 0x18 ? 0 : static_cast<std::uint32_t>(offset / 0x18 / 7);
}

void count_track_draw(FH2Context* context, void*) {
    if (!diagnostics.load()) return;
    const auto pass = static_cast<std::uint32_t>(context->r13);
    if (pass >= first_pass && pass <= last_pass) {
        ++counts[pass].draws;
        if (load<std::uint8_t>(context->rsp + 0xE0)) ++counts[pass].terrain;
    }
    const auto now = GetTickCount64();
    if (!next_report) next_report = now + 5000;
    if (now < next_report) return;
    next_report = now + 5000;
    char line[640];
    int length = std::snprintf(line, sizeof(line),
        "World shadow draws per 5 s (pass: draws/terrain/listed/drawn/groups/dropped/props):");
    for (auto p = first_pass; p <= last_pass && length > 0 && length < static_cast<int>(sizeof(line)); ++p) {
        const auto& c = counts[p];
        length += std::snprintf(line + length, sizeof(line) - length, " %u:%u/%u/%u/%u/%u/%u/%u", p, c.draws,
            c.terrain, c.listed, c.drawn, c.groups, c.dropped, c.props);
    }
    api->log(mod, line);
    std::memset(counts, 0, sizeof(counts));
    ++reports;
    if (reports == 2 || reports == 12) {
        log_group_kinds();
        log_group_range();
        log_group_lists();
        log_objects();
        log_cached();
        log_planes();
    }
    if (reports == 2) log_bias();
    // Twelve reports (a minute) are enough to diagnose a scene without flooding the log.
    if (reports >= 12) diagnostics = false;
}

void count_instance_list(FH2Context* context, void*) {
    if (!diagnostics.load()) return;
    const auto pass = list_pass(context);
    if (pass < first_pass || pass > last_pass) return;
    const auto begin = load<Address>(context->r14 + instance_lists);
    const auto end = load<Address>(context->r14 + instance_lists + 8);
    if (end > begin) counts[pass].listed += static_cast<std::uint32_t>((end - begin) / 0x18);
}

void count_instance_draw(FH2Context* context, void*) {
    if (!diagnostics.load()) return;
    const auto pass = list_pass(context);
    if (pass >= first_pass && pass <= last_pass) ++counts[pass].drawn;
}

bool spot_pass(std::uint64_t pass) {
    return pass >= first_spot_pass && pass < first_spot_pass + queue_slots;
}

struct GroupKind {
    std::atomic<std::uint64_t> key;
    std::atomic<std::uint32_t> seen;
    std::atomic<std::uint32_t> native;
    std::atomic<std::uint32_t> dropped;
    std::atomic<std::uint32_t> reach;
};
GroupKind group_kinds[16];

// Metres the group's spot-pass distance band reaches (record +0x18 holds the squared limit).
std::uint32_t band_reach(Address group, std::uint32_t kind) {
    const auto object = load<Address>(group + (kind == 1 ? 0x128 : 0x100));
    if (!object) return 0;
    const auto set = object + 0x18;
    const auto type = load<std::int32_t>(game_base + type_table + load<std::int32_t>(object + 0x10) * 4 +
        first_spot_pass * 8);
    if (type < 0 || type >= 9) return 0;
    const auto band = load<std::int32_t>(set + ((type + 6) * 3 + 1) * 4);
    if (band < 0) return 0;
    return static_cast<std::uint32_t>(std::sqrt(load<float>(load<Address>(set + 0x30) + band * 32 + 0x18)));
}

void note_group(Address group, std::uint32_t kind, bool native, bool dropped) {
    const auto key = (load<Address>(group) - game_base) << 8 | kind;
    for (auto& entry : group_kinds) {
        auto current = entry.key.load();
        if (current == 0 && entry.key.compare_exchange_strong(current, key)) current = key;
        if (current != key) continue;
        ++entry.seen;
        if (native) ++entry.native;
        if (dropped) ++entry.dropped;
        if (native) {
            const auto reach = band_reach(group, kind);
            if (reach > entry.reach.load()) entry.reach = reach;
        }
        return;
    }
}

// The headlight views' frustum planes (view + 0x00, six float4 planes, n.p + w <= 0 inside, eye at
// +0xA0 as stored) cull every set B instance (game+0x1875B48: lamp posts, signs, chairs, pots). The
// log showed the game builds them as a wedge only about 2 degrees wide around the beam axis, ending at
// 50 m, so small objects only touched it within a few metres of the lamp. Trees are tested as whole
// groups and track objects elsewhere, which is why they cast far. In the world modes the four side
// planes are turned out to a cone of spot_half_angle and the far plane is moved to the prop range.
// The rebuild is idempotent, so the many cull threads sharing a view all write the same values.
constexpr float spot_half_angle = 0.96f; // 55 degrees
struct PlaneNote {
    std::atomic<bool> taken{false};
    float planes[24];
    float eye[3];
};
PlaneNote plane_notes[2];
std::atomic<std::uint32_t> views_widened;
std::atomic<float> wedge_before{-1.0f};
std::atomic<float> far_before{-1.0f};

float plane_distance(const float* plane, const float* p) {
    return plane[0] * p[0] + plane[1] * p[1] + plane[2] * p[2] + plane[3];
}

void note_planes(Address view, int slot) {
    auto& note = plane_notes[slot];
    if (note.taken.exchange(true)) return;
    std::memcpy(note.planes, reinterpret_cast<const void*>(view), sizeof(note.planes));
    std::memcpy(note.eye, reinterpret_cast<const void*>(view + 0xA0), sizeof(note.eye));
}

void widen_spot_frustum(Address view) {
    auto* planes = reinterpret_cast<float*>(view);
    const float* eye = reinterpret_cast<const float*>(view + 0xA0);
    // The far plane is the one the eye is deepest inside of; its normal is the beam axis.
    int far_index = -1;
    float far_distance = -1.0f;
    for (int i = 0; i < 6; ++i) {
        const float* p = planes + i * 4;
        const float length = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        if (length < 1e-4f) return;
        const float d = -plane_distance(p, eye) / length;
        if (d > far_distance) {
            far_distance = d;
            far_index = i;
        }
    }
    if (far_index < 0 || far_distance < 1.0f) return;
    float* far_plane = planes + far_index * 4;
    const float far_length =
        std::sqrt(far_plane[0] * far_plane[0] + far_plane[1] * far_plane[1] + far_plane[2] * far_plane[2]);
    const float f[3]{far_plane[0] / far_length, far_plane[1] / far_length, far_plane[2] / far_length};
    const float c = std::cos(spot_half_angle);
    const float s = std::sin(spot_half_angle);
    float tightest = 2.0f;
    float sides[4][4];
    int count = 0;
    for (int i = 0; i < 6; ++i) {
        if (i == far_index) continue;
        const float* p = planes + i * 4;
        const float length = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        const float along = (p[0] * f[0] + p[1] * f[1] + p[2] * f[2]) / length;
        if (along < -0.99f) continue; // the near plane
        if (count == 4) return;
        // The plane's outward direction across the beam, and its current half angle.
        float u[3]{p[0] / length - along * f[0], p[1] / length - along * f[1], p[2] / length - along * f[2]};
        const float u_length = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
        if (u_length < 1e-3f) return;
        for (auto& x : u) x /= u_length;
        tightest = std::fmin(tightest, -along);
        auto* side = sides[count];
        side[0] = u[0] * c - f[0] * s;
        side[1] = u[1] * c - f[1] * s;
        side[2] = u[2] * c - f[2] * s;
        side[3] = -(side[0] * eye[0] + side[1] * eye[1] + side[2] * eye[2]);
        ++count;
    }
    if (count != 4) return;
    const float target = prop_distance > 150.0f ? prop_distance : 150.0f;
    const bool narrow = tightest < s - 0.01f;
    const bool short_far = far_distance < target - 0.5f;
    if (!narrow && !short_far) return;
    if (diagnostics.load()) {
        wedge_before = std::asin(std::fmin(tightest, 1.0f)) * 57.2958f;
        far_before = far_distance;
        ++views_widened;
    }
    if (narrow) {
        int k = 0;
        for (int i = 0; i < 6; ++i) {
            if (i == far_index) continue;
            float* p = planes + i * 4;
            const float length = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
            if ((p[0] * f[0] + p[1] * f[1] + p[2] * f[2]) / length < -0.99f) continue;
            std::memcpy(p, sides[k++], sizeof(sides[0]));
        }
    }
    if (short_far) {
        far_plane[0] = f[0];
        far_plane[1] = f[1];
        far_plane[2] = f[2];
        far_plane[3] = -(f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2]) - target;
    }
}
void log_planes() {
    static const char* const names[2]{"camera", "headlight"};
    for (int slot = 0; slot < 2; ++slot) {
        auto& note = plane_notes[slot];
        if (!note.taken.load()) continue;
        char line[640];
        int length = std::snprintf(line, sizeof(line), "View planes %s, eye %.1f %.1f %.1f, eye distance (z, -z):",
            names[slot], note.eye[0], note.eye[1], note.eye[2]);
        const float eye_z[3]{note.eye[0], note.eye[1], note.eye[2]};
        const float eye_nz[3]{note.eye[0], note.eye[1], -note.eye[2]};
        for (int i = 0; i < 6 && length > 0 && length < static_cast<int>(sizeof(line)); ++i) {
            const float* p = note.planes + i * 4;
            length += std::snprintf(line + length, sizeof(line) - length, " [%.2f %.2f %.2f %.1f: %.1f/%.1f]", p[0],
                p[1], p[2], p[3], plane_distance(p, eye_z), plane_distance(p, eye_nz));
        }
        api->log(mod, line);
        note.taken = false;
    }
    char line[160];
    std::snprintf(line, sizeof(line),
        "Headlight culling cones widened: %u (last one was %.1f deg half angle, far plane %.1f m)",
        views_widened.load(), wedge_before.load(), far_before.load());
    api->log(mod, line);
}

void note_spot_view(FH2Context* context, void*) {
    const auto pass = static_cast<std::uint32_t>(context->r9);
    spot_view = spot_pass(pass) ? context->rdx : 0;
    tested_near = -1.0f;
    tested_kind = 7;
    if (!spot_view && !diagnostics.load()) return;
    __try {
        tested_kind = load<std::uint32_t>(context->rsi + 0x38) & 7;
        if (diagnostics.load() && (spot_view || pass == camera_pass)) note_planes(context->rdx, spot_view ? 1 : 0);
        if (spot_view && world_occlusion.load()) widen_spot_frustum(spot_view);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

struct ListStats {
    std::atomic<std::uint32_t> tests, list_a, list_b, band_a, band_b, skipped, reach_a, reach_b;
};
ListStats list_stats[8][2];

void raise(std::atomic<std::uint32_t>& reach, float squared) {
    const auto metres = static_cast<std::uint32_t>(std::sqrt(squared > 0.0f ? squared : 0.0f));
    if (metres > reach.load()) reach = metres;
}

void count_group_lists(FH2Context* context, void*) {
    if (!diagnostics.load()) return;
    const auto pass = static_cast<std::uint32_t>(context->rcx);
    const int view = pass == camera_pass ? 0 : spot_pass(pass) ? 1 : -1;
    if (view < 0) return;
    __try {
        auto& stats = list_stats[tested_kind][view];
        const auto object = context->rdi;
        const auto sub = static_cast<std::uint32_t>(context->r10);
        const auto index = pass * 7 + sub;
        ++stats.tests;
        if (load<std::int32_t>(object + 0xD8 + index * 4) >= 0) ++stats.list_a;
        if (load<std::int32_t>(object + 0x438 + index * 4) >= 0) ++stats.list_b;
        const auto type =
            load<std::int32_t>(game_base + type_table + (load<std::int32_t>(object + 0x10) + pass * 2) * 4);
        const auto subcat = load<std::int32_t>(game_base + subcat_table + sub * 4);
        if (type < 0 || type >= 9 || subcat < 0 || subcat >= 3) {
            ++stats.skipped;
            return;
        }
        const auto band_a = load<std::int32_t>(object + 0x18 + ((type + 6) * 3 + subcat) * 4);
        if (band_a >= 0) {
            ++stats.band_a;
            raise(stats.reach_a, load<float>(load<Address>(object + 0x48) + band_a * 32 + 0x18));
        }
        const auto band_b = load<std::int32_t>(object + 0x398 + 0x28 + (type * 3 + subcat) * 4);
        if (band_b >= 0) {
            ++stats.band_b;
            raise(stats.reach_b, load<float>(load<Address>(object + 0x398 + 0x10) + band_b * 32 + 0x18));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void log_group_lists() {
    for (std::uint32_t kind = 0; kind < 8; ++kind) {
        const auto& cam = list_stats[kind][0];
        const auto& spot = list_stats[kind][1];
        if (!cam.tests.load() && !spot.tests.load()) continue;
        char line[320];
        std::snprintf(line, sizeof(line),
            "Group lists kind %u (tests/list A/list B/band A/band B/skipped, reach A/B m): camera %u/%u/%u/%u/%u/%u, "
            "%u/%u | headlight %u/%u/%u/%u/%u/%u, %u/%u",
            kind, cam.tests.load(), cam.list_a.load(), cam.list_b.load(), cam.band_a.load(), cam.band_b.load(),
            cam.skipped.load(), cam.reach_a.load(), cam.reach_b.load(), spot.tests.load(), spot.list_a.load(),
            spot.list_b.load(), spot.band_a.load(), spot.band_b.load(), spot.skipped.load(), spot.reach_a.load(),
            spot.reach_b.load());
        api->log(mod, line);
    }
}

// Diagnostics: how far (metres from the headlight to the group's bounds) the groups were that
// reached the instance culls, and how many of them got a caster.
constexpr float bucket_limits[]{25.0f, 50.0f, 100.0f, 200.0f};
constexpr int bucket_count = 5;
std::atomic<std::uint32_t> reached[bucket_count];
std::atomic<std::uint32_t> passed[bucket_count];

int bucket(float metres) {
    int b = 0;
    while (b < bucket_count - 1 && metres >= bucket_limits[b]) ++b;
    return b;
}

// Diagnostics for single (track) objects such as intact lamp posts and signs: per distance from
// the pass eye, how many reached the spot flag test (game+0x135439D), lacked the spot flag (bit 2),
// reached the LOD test (game+0x135455F) and were beyond their last LOD distance (word +0xF6).
struct ObjectStats {
    std::atomic<std::uint32_t> arrived[bucket_count], unflagged[bucket_count], tested[bucket_count],
        beyond[bucket_count], last_lod;
};
ObjectStats object_stats[2][2];

float object_distance(const FH2Context* context) {
    const auto view = load<Address>(context->r10) + context->rsi * 0xC0;
    const auto object = context->r15;
    const float dx = load<float>(view + 0xA0) - load<float>(object + 0xCC);
    const float dy = load<float>(view + 0xA4) - load<float>(object + 0xD0);
    const float dz = -load<float>(view + 0xA8) - load<float>(object + 0xD4);
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

ObjectStats* object_entry(const FH2Context* context) {
    const auto pass = static_cast<std::uint32_t>(context->rsi);
    const int view = pass == camera_pass ? 0 : spot_pass(pass) ? 1 : -1;
    if (view < 0) return nullptr;
    const bool prop = (load<std::uint64_t>(context->r13) >> 44) & 1;
    return &object_stats[view][prop];
}

void count_object_flags(FH2Context* context, void*) {
    if (!diagnostics.load()) return;
    __try {
        auto* stats = object_entry(context);
        if (!stats) return;
        const int b = bucket(object_distance(context));
        ++stats->arrived[b];
        if (spot_pass(context->rsi) && !(context->rdx & 4)) ++stats->unflagged[b];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void count_object_lod(FH2Context* context, void*) {
    if (!diagnostics.load()) return;
    __try {
        auto* stats = object_entry(context);
        if (!stats) return;
        const int b = bucket(object_distance(context));
        ++stats->tested[b];
        const float last = load<std::uint16_t>(context->r15 + 0xF6);
        if (context->xmm[7].f[0] * context->xmm[10].f[0] >= last * last) ++stats->beyond[b];
        if (static_cast<std::uint32_t>(last) > stats->last_lod.load()) stats->last_lod = static_cast<std::uint32_t>(last);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void log_objects() {
    static const char* const names[2][2]{{"camera other", "camera prop"}, {"headlight other", "headlight prop"}};
    for (int view = 0; view < 2; ++view) {
        for (int prop = 0; prop < 2; ++prop) {
            const auto& s = object_stats[view][prop];
            char line[480];
            int length = std::snprintf(line, sizeof(line),
                "Track objects %s (<25/<50/<100/<200/more m, arrived/no spot flag/LOD tested/beyond last LOD), "
                "last LOD up to %u m:",
                names[view][prop], s.last_lod.load());
            for (int b = 0; b < bucket_count && length > 0 && length < static_cast<int>(sizeof(line)); ++b) {
                length += std::snprintf(line + length, sizeof(line) - length, " %u/%u/%u/%u",
                    s.arrived[b].load(), s.unflagged[b].load(), s.tested[b].load(), s.beyond[b].load());
            }
            api->log(mod, line);
        }
    }
}


// The first few objects' LOD windows (metres) in the band the headlight passes now use.
constexpr int band_dumps = 16;
std::atomic<int> band_dumps_taken{0};
constexpr int band_line_size = 640;
char band_lines[band_dumps][band_line_size];
std::atomic<bool> band_line_ready[band_dumps];
std::atomic<std::int64_t> band_keys[band_dumps];

void dump_band(Address object, std::uint32_t type, std::uint32_t subcat) {
    const auto cls = load<std::int32_t>(object + 0x10);
    const auto band_a = load<std::int32_t>(object + 0x18 + ((type + 6) * 3 + subcat) * 4);
    std::int64_t key = (std::int64_t{tested_kind} << 48) | (std::int64_t{cls} << 40) | (std::int64_t{subcat} << 32) | 1;
    if (band_a >= 0) {
        const auto rec = load<Address>(object + 0x18 + 0x30) + band_a * 32;
        key |= static_cast<std::int64_t>((load<Address>(rec + 8) - load<Address>(rec)) / 0x38) << 24;
        key |= static_cast<std::int64_t>(std::sqrt(load<float>(rec + 0x18))) & 0xFFFFFF;
    }
    for (const auto& seen : band_keys) {
        if (seen.load() == key) return;
    }
    const int slot = band_dumps_taken.fetch_add(1);
    if (slot >= band_dumps) return;
    band_keys[slot] = key;
    char* line = band_lines[slot];
    int length = std::snprintf(line, band_line_size, "Group band: kind %u class %d type %u subcat %u", tested_kind, cls, type, subcat);
    for (int set_index = 0; set_index < 2; ++set_index) {
        const auto set = object + (set_index ? 0x398 : 0x18);
        // Set B keeps its band indices at +0x28 (type * 3 + subcat) and its records at +0x10.
        const auto band = set_index ? load<std::int32_t>(set + 0x28 + (type * 3 + subcat) * 4)
                                    : load<std::int32_t>(set + ((type + 6) * 3 + subcat) * 4);
        if (length > 0 && length < band_line_size) length += std::snprintf(line + length, band_line_size - length, " | set %c", "AB"[set_index]);
        if (band < 0) continue;
        const auto rec = load<Address>(set + (set_index ? 0x10 : 0x30)) + band * 32;
        const auto items = load<Address>(rec);
        const auto count = set_index ? 0 : (load<Address>(rec + 8) - items) / 0x38;
        if (length > 0 && length < band_line_size) {
            length += std::snprintf(line + length, band_line_size - length, " %.0f..%.0f m:", std::sqrt(load<float>(rec + 0x1C)),
                std::sqrt(load<float>(rec + 0x18)));
        }
        for (Address i = 0; i < count && i < 6; ++i) {
            const auto item = load<Address>(load<Address>(items + i * 0x38 + 8) + 0x40);
            if (length <= 0 || length >= band_line_size) break;
            length += std::snprintf(line + length, band_line_size - length, " [%.0f..%.0f%s]", std::sqrt(load<float>(item + 0x10)),
                std::sqrt(load<float>(item + 0x14)), load<std::uint8_t>(item + 0x28) ? " f" : "");
        }
    }
    // How far each pass type's bands reach for this group: shows which type keeps it longest.
    if (length > 0 && length < band_line_size) length += std::snprintf(line + length, band_line_size - length, " | reach A/B m by type:");
    for (const std::uint32_t t : {0u, 1u, 2u, 4u, 5u}) {
        float reach[2]{-1.0f, -1.0f};
        for (int set_index = 0; set_index < 2; ++set_index) {
            const auto set = object + (set_index ? 0x398 : 0x18);
            const auto band = set_index ? load<std::int32_t>(set + 0x28 + (t * 3 + subcat) * 4)
                                        : load<std::int32_t>(set + ((t + 6) * 3 + subcat) * 4);
            if (band < 0) continue;
            reach[set_index] =
                std::sqrt(load<float>(load<Address>(set + (set_index ? 0x10 : 0x30)) + band * 32 + 0x18));
        }
        if (length <= 0 || length >= band_line_size) break;
        length += std::snprintf(line + length, band_line_size - length, " %u:%.0f/%.0f", t, reach[0], reach[1]);
    }
    band_line_ready[slot] = true;
}

void widen_group_range(FH2Context* context, void*) {
    if (!spot_view || context->rsi != spot_view) return;
    if (diagnostics.load()) {
        tested_near = std::sqrt(context->xmm[7].f[0]);
        ++reached[bucket(tested_near)];
        __try {
            if (band_dumps_taken.load() < band_dumps) {
                dump_band(context->rdi, static_cast<std::uint32_t>(context->r12),
                    static_cast<std::uint32_t>(context->rbp));
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    // Kind 2 groups (lamp posts, signs) only have a 50 m band in the game data, trees 100 m.
    const float range = tested_kind == prop_group_kind ? prop_group_range : group_range;
    if (range == 1.0f) return;
    const float shrink = 1.0f / (range * range);
    context->xmm[6].f[0] *= shrink;
    context->xmm[7].f[0] *= shrink;
}

void log_group_range() {
    char line[320];
    int length = std::snprintf(line, sizeof(line),
        "Headlight group culls by distance (<25/<50/<100/<200/more m, reached/passed):");
    for (int b = 0; b < bucket_count && length > 0 && length < static_cast<int>(sizeof(line)); ++b) {
        length += std::snprintf(line + length, sizeof(line) - length, " %u/%u", reached[b].load(), passed[b].load());
    }
    api->log(mod, line);
    for (int i = 0; i < band_dumps; ++i) {
        if (band_line_ready[i].exchange(false)) api->log(mod, band_lines[i]);
    }
}

void bias_shadow_depth(FH2Context* context, void*) {
    if (depth_bias <= 0.0f) return;
    __try {
        auto* m = reinterpret_cast<float*>(context->rbp + 0x110);
        // A perspective projection has w = +-z: the 1 sits at [2][3] (row vectors) or [3][2]
        // (column vectors), and the other of the two is the depth offset term.
        if (std::fabs(m[15]) > 1e-4f) {
            ++unbiased_maps;
            return;
        }
        float* offset = nullptr;
        if (std::fabs(std::fabs(m[11]) - 1.0f) < 1e-4f) offset = &m[14];
        else if (std::fabs(std::fabs(m[14]) - 1.0f) < 1e-4f) offset = &m[11];
        if (!offset) {
            ++unbiased_maps;
            return;
        }
        last_offset = *offset;
        ++biased_maps;
        *offset /= 1.0f + depth_bias;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void size_shadow_maps(FH2Context* context, void*) {
    __try {
        auto* shift = reinterpret_cast<std::uint32_t*>(context->rcx + 0x3D8);
        const auto stock = *shift;
        if (stock < 8 || stock > 13) return;
        *shift = map_shift;
        if (!map_size_logged.exchange(true)) {
            char line[128];
            std::snprintf(line, sizeof(line), "Headlight shadow maps: %u px (stock %u px).", 1u << map_shift,
                1u << stock);
            api->log(mod, line);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void log_bias() {
    char line[160];
    std::snprintf(line, sizeof(line), "Shadow depth bias %.3f: %u maps biased, %u skipped (depth offset %.4f).",
        depth_bias, biased_maps.load(), unbiased_maps.load(), last_offset.load());
    api->log(mod, line);
}

bool group_in_reach(Address group, Address view, float reach) {
    using Bounds = const float* (*)(Address);
    const auto bounds = reinterpret_cast<Bounds>(load<Address>(load<Address>(group) + 8))(group);
    if (!bounds) return false;
    float distance = 0.0f;
    float radius = 0.0f;
    for (int axis = 0; axis < 3; ++axis) {
        const float centre = (bounds[axis] + bounds[axis + 4]) * 0.5f;
        const float half = (bounds[axis + 4] - bounds[axis]) * 0.5f;
        const float d = load<float>(view + 0xA0 + axis * 4) - centre;
        distance += d * d;
        radius += half * half;
    }
    const float limit = reach + std::sqrt(radius);
    return distance <= limit * limit;
}

void gate_group(FH2Context* context, void*) {
    const auto pass = context->r13;
    if (!spot_pass(pass)) return;
    const auto group = context->rsi;
    __try {
        const auto kind = load<std::uint32_t>(group + 0x38);
        const bool native = (context->rax & 0xFF) != 0;
        bool dropped = false;
        // Class 1 objects never cast sun shadows; they only cast headlight shadows as props.
        const auto object = load<Address>(group + (kind == 1 ? 0x128 : 0x100));
        const bool prop = prop_group(kind) || (object && load<std::int32_t>(object + 0x10) == 1);
        if (native && prop) {
            const auto view = load<Address>(context->rdi + 0xA0) + 0x560 + pass * 0xC0;
            if (!prop_occlusion.load() || !group_in_reach(group, view, prop_distance)) {
                context->rax &= ~std::uint64_t{0xFF};
                dropped = true;
            }
        }
        if (diagnostics.load()) {
            if (context->rax & 0xFF) ++counts[pass].groups;
            if (dropped) ++counts[pass].dropped;
            note_group(group, kind, native, dropped);
            if (native && tested_near >= 0.0f) ++passed[bucket(tested_near)];
        }
        tested_near = -1.0f;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void log_group_kinds() {
    char line[768];
    int length = std::snprintf(line, sizeof(line), "Shadow groups (vtable/kind: seen/native/dropped/reach m):");
    for (const auto& entry : group_kinds) {
        const auto key = entry.key.load();
        if (!key || length <= 0 || length >= static_cast<int>(sizeof(line))) continue;
        length += std::snprintf(line + length, sizeof(line) - length, " %llx/%u: %u/%u/%u/%u",
            static_cast<unsigned long long>(key >> 8), static_cast<unsigned>(key & 0xFF), entry.seen.load(),
            entry.native.load(), entry.dropped.load(), entry.reach.load());
    }
    api->log(mod, line);
}

void keep_near_props(FH2Context* context, void*) {
    if (!(context->rax & 1) || !prop_occlusion.load() || !spot_pass(context->rsi)) return;
    const auto view = load<Address>(context->r10) + context->rsi * 0xC0;
    const auto object = context->r15;
    const float dx = load<float>(view + 0xA0) - load<float>(object + 0xCC);
    const float dy = load<float>(view + 0xA4) - load<float>(object + 0xD0);
    const float dz = -load<float>(view + 0xA8) - load<float>(object + 0xD4);
    const float reach = prop_distance + load<float>(object + 0xC8);
    if (dx * dx + dy * dy + dz * dz > reach * reach) return;
    // Clearing bit 44 here lets the object continue to the spot pass's other filters.
    context->rax &= ~std::uint64_t{1};
    if (diagnostics.load()) ++counts[context->rsi].props;
}

std::atomic<std::uint32_t> cached_seen[bucket_count];
std::atomic<std::uint32_t> cached_kept[bucket_count];

void keep_cached_casters(FH2Context* context, void*) {
    if (!(context->rdx & cached_bits) || !prop_occlusion.load() || !spot_pass(context->rsi)) return;
    __try {
        const float distance = object_distance(context);
        const bool in_range = distance <= prop_distance + load<float>(context->r15 + 0xC8);
        if (diagnostics.load()) {
            const int b = bucket(distance);
            ++cached_seen[b];
            if (in_range) ++cached_kept[b];
        }
        // Only the register copy changes: the camera and sun passes still read the stored flags.
        if (in_range) context->rdx &= ~cached_bits;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void log_cached() {
    char line[256];
    int length = std::snprintf(line, sizeof(line),
        "Headlight static-shadow casters (<25/<50/<100/<200/more m, seen/kept):");
    for (int b = 0; b < bucket_count && length > 0 && length < static_cast<int>(sizeof(line)); ++b) {
        length += std::snprintf(line + length, sizeof(line) - length, " %u/%u", cached_seen[b].load(),
            cached_kept[b].load());
    }
    api->log(mod, line);
}

void hook_diagnostic(Address base, Address site, const unsigned char* code, std::size_t size, const char* name,
    FH2InstructionFn fn, std::atomic<FH2Hook*>& slot) {
    if (std::memcmp(reinterpret_cast<const void*>(base + site), code, size) != 0) {
        api->log(mod, "A world shadow diagnostic was skipped: game bytes did not match.");
        return;
    }
    slot = api->hook_instruction(mod, name, reinterpret_cast<void*>(base + site), fn, nullptr);
}

void toggle(FH2Hook* patch, bool on) {
    if (!patch) return;
    if (on) api->enable_hooks(mod, patch);
    else api->disable_hooks(mod, patch);
}

void apply_world(bool on) {
    for (const auto& patch : cull_patches) toggle(patch.load(), on);
    toggle(proxy_patch.load(), on);
    toggle(terrain_patch.load(), on);
    toggle(group_hook.load(), on);
    toggle(scale_hook.load(), on);
    toggle(range_hook.load(), on);
    toggle(prop_hook.load(), on && prop_occlusion.load());
    toggle(cached_hook.load(), on && prop_occlusion.load());
    for (const auto& hook : diagnostic_hooks) toggle(hook.load(), on);
}

FH2Hook* hook_spot_filter(Address base, Address site, const unsigned char* code, std::size_t size,
    const char* name, FH2InstructionFn fn) {
    if (std::memcmp(reinterpret_cast<const void*>(base + site), code, size) != 0) return nullptr;
    return api->hook_instruction(mod, name, reinterpret_cast<void*>(base + site), fn, nullptr);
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
    if (!native_shadows) {
        // Only the hook that dims halogen presets; it leaves the shadow flag (rbx) untouched.
        if (!base || !matches(base + setup_site, setup_code)) {
            api->log(mod, "Halogen dimming was not installed: game bytes did not match.");
            return 0;
        }
        const auto dim = api->hook_instruction(mod, "Dim halogen headlamps",
            reinterpret_cast<void*>(base + setup_site), select_shadows, nullptr);
        if (!dim || !api->enable_hooks(mod, dim)) {
            api->log(mod, "Halogen dimming could not be installed.");
            return 0;
        }
        api->log(mod, "Native headlight shadows are off (NativeShadows=0): no shadow hooks or patches installed.");
        return 0;
    }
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
    for (std::uint32_t i = 0; i < queue_slots; ++i) {
        // cmp byte ptr [rdi+disp32], 0 with disp32 moved from slot+0xB0 to slot+0xC8.
        const auto queued = static_cast<std::uint32_t>(first_queued_flag + i * queue_stride);
        const auto caster = static_cast<std::uint32_t>(world_caster_flag + i * queue_stride);
        unsigned char expect[7]{0x80, 0xBF, 0, 0, 0, 0, 0x00};
        unsigned char patched[7]{0x80, 0xBF, 0, 0, 0, 0, 0x00};
        std::memcpy(expect + 2, &queued, 4);
        std::memcpy(patched + 2, &caster, 4);
        cull_patches[i] = api->patch_bytes(mod, "Spot shadow cull keeps the drawn headlights",
            reinterpret_cast<void*>(base + cull_sites[i]), expect, patched, sizeof(expect));
        if (!cull_patches[i].load()) {
            api->log(mod, "A headlight slot was not added to the world shadow cull: game bytes did not match.");
        }
    }
    if (const auto patch = api->patch_bytes(mod, "Spot shadows draw world shadow proxies",
            reinterpret_cast<void*>(base + proxy_site), proxy_code, proxy_patch_code, sizeof(proxy_code))) {
        proxy_patch = patch;
    } else {
        api->log(mod, "World shadow proxies were not added to headlight shadows: game bytes did not match.");
    }
    if (const auto patch = api->patch_bytes(mod, "Spot shadows draw the terrain",
            reinterpret_cast<void*>(base + terrain_site), terrain_code, terrain_patch_code, sizeof(terrain_code))) {
        terrain_patch = patch;
    } else {
        api->log(mod, "Terrain was not added to headlight shadows: game bytes did not match.");
    }
    // Applied at startup in every mode: lists are only made for objects that load while it is set,
    // and the headlight passes are only culled in the world modes.
    unsigned char type_patch_code[sizeof(type_code)];
    std::memcpy(type_patch_code, type_code, sizeof(type_code));
    for (std::size_t at = 0; at < sizeof(type_code); at += 4) {
        const bool class0 = at % 8 == 0;
        type_patch_code[at] = static_cast<unsigned char>(
            class0 || group_cull_type != sun_cull_type ? group_cull_type : 9);
    }
    type_patch = api->patch_bytes(mod, "Spot shadows cull instanced groups with the camera LOD band",
        reinterpret_cast<void*>(base + type_site), type_code, type_patch_code, sizeof(type_code));
    if (type_patch) api->enable_hooks(mod, type_patch);
    else api->log(mod, "Trees will not block headlights: the group cull table did not match.");
    group_hook = hook_spot_filter(base, group_site, group_code, sizeof(group_code),
        "Spot shadows keep grouped props to the props mode", gate_group);
    if (!group_hook.load()) {
        api->log(mod, "Trees may not block headlights: the instanced group test could not be hooked.");
    }
    prop_hook = hook_spot_filter(base, prop_site, prop_code, sizeof(prop_code),
        "Spot shadows draw nearby props", keep_near_props);
    if (!prop_hook.load()) api->log(mod, "Props will not block headlights: the prop filter could not be hooked.");
    cached_hook = hook_spot_filter(base, cached_site, cached_code, sizeof(cached_code),
        "Spot shadows draw static sun-shadow casters", keep_cached_casters);
    if (!cached_hook.load()) {
        api->log(mod, "Lamp posts, signs and chairs will not block headlights: the filter could not be hooked.");
    }
    scale_hook = hook_spot_filter(base, scale_site, scale_code, sizeof(scale_code),
        "Spot shadows find the headlight views", note_spot_view);
    range_hook = hook_spot_filter(base, range_site, range_code, sizeof(range_code),
        "Spot shadows widen the instanced group range", widen_group_range);
    if (!scale_hook.load() || !range_hook.load()) {
        api->log(mod, "Grouped props keep their short headlight shadow range.");
    }
    if (const auto bias = hook_spot_filter(base, bias_site, bias_code, sizeof(bias_code),
            "Spot shadow maps get a depth bias", bias_shadow_depth)) {
        api->enable_hooks(mod, bias);
    } else {
        api->log(mod, "Headlight shadow maps keep their stock depth bias: game bytes did not match.");
    }
    if (map_shift != 10) {
        if (const auto size = hook_spot_filter(base, map_size_site, map_size_code, sizeof(map_size_code),
                "Spot shadow map resolution", size_shadow_maps)) {
            api->enable_hooks(mod, size);
        } else {
            api->log(mod, "Headlight shadow maps keep their stock 1024 px size: game bytes did not match.");
        }
    }
    hook_diagnostic(base, track_draw_site, track_draw_code, sizeof(track_draw_code),
        "Count world shadow draws", count_track_draw, diagnostic_hooks[0]);
    hook_diagnostic(base, instance_list_site, instance_list_code, sizeof(instance_list_code),
        "Count world shadow instance lists", count_instance_list, diagnostic_hooks[1]);
    hook_diagnostic(base, instance_draw_site, instance_draw_code, sizeof(instance_draw_code),
        "Count drawn world shadow instances", count_instance_draw, diagnostic_hooks[2]);
    hook_diagnostic(base, lists_site, lists_code, sizeof(lists_code),
        "Count instanced group lists", count_group_lists, diagnostic_hooks[3]);
    hook_diagnostic(base, object_flags_site, object_flags_code, sizeof(object_flags_code),
        "Count track objects at the spot flag test", count_object_flags, diagnostic_hooks[4]);
    hook_diagnostic(base, object_lod_site, object_lod_code, sizeof(object_lod_code),
        "Count track objects at the LOD test", count_object_lod, diagnostic_hooks[5]);
    apply_world(enabled.load() && world_occlusion.load());
    return 0;
}

void save_mode(int mode) {
    if (!ini_path[0]) return;
    const wchar_t text[2]{static_cast<wchar_t>(L'0' + mode), 0};
    WritePrivateProfileStringW(L"Shadows", L"Mode", text, ini_path);
}

void set_mode(int mode) {
    const bool was_world = enabled.load() && world_occlusion.load();
    enabled = mode != mode_off;
    world_occlusion = mode >= mode_world;
    prop_occlusion = mode == mode_props;
    if (mode >= mode_world && !was_world) {
        // A minute of counts each time a world mode is chosen, also from the MODS page.
        std::memset(counts, 0, sizeof(counts));
        next_report = 0;
        reports = 0;
        for (int b = 0; b < bucket_count; ++b) reached[b] = passed[b] = 0;
        for (auto& view : object_stats) {
            for (auto& s : view) {
                for (int b = 0; b < bucket_count; ++b) {
                    s.arrived[b] = s.unflagged[b] = s.tested[b] = s.beyond[b] = 0;
                }
                s.last_lod = 0;
            }
        }
        for (int b = 0; b < bucket_count; ++b) cached_seen[b] = cached_kept[b] = 0;
        for (auto& kind : list_stats) {
            for (auto& s : kind) {
                s.tests = s.list_a = s.list_b = s.band_a = s.band_b = s.skipped = s.reach_a = s.reach_b = 0;
            }
        }
        diagnostics = true;
    }
    apply_world(mode >= mode_world);
}

void choose_mode(void*, const char*, int value) {
    const int mode = value < mode_off || value > mode_props ? mode_cars : value;
    set_mode(mode);
    save_mode(mode);
}

void slide_halogen(void*, const char*, float value) {
    halogen_scale = value;
    if (!ini_path[0]) return;
    wchar_t text[16];
    swprintf(text, 16, L"%.2f", value);
    WritePrivateProfileStringW(L"Beams", L"HalogenIntensity", text, ini_path);
}

bool install_beams() {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&install_beams), &self)) {
        api->log(mod, "Could not locate the module containing the embedded headlight beams.");
        return false;
    }
    constexpr const char* paths[]{
        "Cars\\_library\\Textures\\headlight_projections\\swatches\\"
        "headlight_beam_projection_xenon_b_l_4202d3c1-b286-4003-8494-ec3aa9919883.swatchbin",
        "Cars\\_library\\Textures\\headlight_projections\\swatches\\"
        "headlight_beam_projection_xenon_b_r_2c315b0c-e147-4372-b697-3415c3110a18.swatchbin",
    };
    bool installed = true;
    for (unsigned index = 0; index < 2; ++index) {
        const auto resource = FindResourceW(self, MAKEINTRESOURCEW(101 + index), MAKEINTRESOURCEW(10));
        const auto loaded = resource ? LoadResource(self, resource) : nullptr;
        const auto data = loaded ? LockResource(loaded) : nullptr;
        const auto size = resource ? SizeofResource(self, resource) : 0;
        if (!data || !size) {
            api->log(mod, "An embedded headlight beam texture could not be loaded.");
            installed = false;
        } else if (!api->set_file(mod, paths[index], data, size)) {
            api->log(mod, "A headlight beam override could not be installed; see the platform file log for its path and cause.");
            installed = false;
        }
    }
    if (installed) api->log(mod, "Both embedded European headlight beams are installed through mediaoverride.");
    return installed;
}

void toggle_native(void*, const char*, int value) {
    if (ini_path[0]) WritePrivateProfileStringW(L"Shadows", L"NativeShadows", value ? L"1" : L"0", ini_path);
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
        !platform->enable_hooks || !platform->disable_hooks || !platform->patch_bytes || !platform->set_file) return 0;

    api = platform;
    FH2ModInfo info{};
    info.size = sizeof(info);
    info.name = "FH2 Realistic Vehicle Lights";
    info.version = RVL_VERSION;
    info.github_repo = "suderek22/FH2-RealisticVehicleLights";
    info.check_updates = 1;
    info.platform_version = "2.8.0";
    info.description = "European low beams for every car, dimmer halogen lamps and native headlight shadows "
                       "from cars and world geometry.";
    mod = api->register_mod(&info);
    if (!mod) return 0;

    if (!install_beams()) {
        api->log(mod, "Beam installation is incomplete; native lighting hooks were not installed.");
        return 0;
    }

    locate_ini();
    int mode = mode_cars;
    if (ini_path[0]) {
        mode = static_cast<int>(GetPrivateProfileIntW(L"Shadows", L"Mode", -1, ini_path));
        if (mode < mode_off || mode > mode_props) {
            // Older ini files had two switches instead of a mode.
            const bool cars = GetPrivateProfileIntW(L"Shadows", L"Enabled", 1, ini_path) != 0;
            const bool world = GetPrivateProfileIntW(L"Shadows", L"WorldOcclusion", 0, ini_path) != 0;
            mode = !cars ? mode_off : world ? mode_world : mode_cars;
        }
        wchar_t text[16]{};
        // Read at startup only: 0 leaves the spot shadow pipeline to other shadow mods.
        native_shadows = GetPrivateProfileIntW(L"Shadows", L"NativeShadows", 1, ini_path) != 0;
        WritePrivateProfileStringW(L"Shadows", L"NativeShadows", native_shadows ? L"1" : L"0", ini_path);
        GetPrivateProfileStringW(L"Beams", L"HalogenIntensity", L"0.75", text, 16, ini_path);
        const float scale = static_cast<float>(_wtof(text));
        halogen_scale = scale >= 0.3f && scale <= 1.0f ? scale : 0.75f;
        // Only in the ini: how far from each headlight props still cast shadows (Mode=3).
        if (!GetPrivateProfileStringW(L"Shadows", L"PropShadowDistance", L"", text, 16, ini_path)) {
            WritePrivateProfileStringW(L"Shadows", L"PropShadowDistance", L"100", ini_path);
        } else {
            const float distance = static_cast<float>(_wtof(text));
            prop_distance = distance >= 10.0f && distance <= 1000.0f ? distance : default_prop_distance;
        }
        // Only in the ini: multiplies how far instanced trees and props cast headlight shadows.
        if (!GetPrivateProfileStringW(L"Shadows", L"GroupShadowRange", L"", text, 16, ini_path)) {
            WritePrivateProfileStringW(L"Shadows", L"GroupShadowRange", L"1.0", ini_path);
        } else {
            const float range = static_cast<float>(_wtof(text));
            group_range = range >= 0.5f && range <= 8.0f ? range : default_group_range;
        }
        // Only in the ini: the same for lamp posts and signs, whose stock band ends at 50 m.
        if (!GetPrivateProfileStringW(L"Shadows", L"PropGroupShadowRange", L"", text, 16, ini_path)) {
            WritePrivateProfileStringW(L"Shadows", L"PropGroupShadowRange", L"3.0", ini_path);
        } else {
            const float range = static_cast<float>(_wtof(text));
            prop_group_range = range >= 0.5f && range <= 8.0f ? range : default_prop_group_range;
        }
        // Only in the ini, read at startup: 2 = main camera LODs (default), 1 = reflections,
        // 0 = pass 17, 4 = sun shadow LODs. GroupCullType held the reflection band by mistake.
        WritePrivateProfileStringW(L"Shadows", L"GroupCullType", nullptr, ini_path);
        const auto cull_type = static_cast<int>(GetPrivateProfileIntW(L"Shadows", L"GroupCullBand", -1, ini_path));
        if (cull_type == 0 || cull_type == reflection_cull_type || cull_type == camera_cull_type ||
            cull_type == sun_cull_type) {
            group_cull_type = cull_type;
        } else {
            WritePrivateProfileStringW(L"Shadows", L"GroupCullBand", L"2", ini_path);
        }
        // Only in the ini: how much further than they are casters are stored in the shadow maps.
        if (!GetPrivateProfileStringW(L"Shadows", L"ShadowDepthBias", L"", text, 16, ini_path)) {
            WritePrivateProfileStringW(L"Shadows", L"ShadowDepthBias", L"0.025", ini_path);
        } else {
            const float bias = static_cast<float>(_wtof(text));
            depth_bias = bias >= 0.0f && bias <= 0.2f ? bias : default_depth_bias;
        }
        // Only in the ini, read at startup: headlight shadow map size (1024 stock, 2048 or 4096).
        switch (GetPrivateProfileIntW(L"Shadows", L"ShadowMapSize", 0, ini_path)) {
        case 1024: map_shift = 10; break;
        case 2048: map_shift = 11; break;
        case 4096: map_shift = 12; break;
        default: WritePrivateProfileStringW(L"Shadows", L"ShadowMapSize", L"2048", ini_path); break;
        }
    }
    set_mode(native_shadows ? mode : mode_off);

    FH2Setting native{};
    native.size = sizeof(native);
    native.key = "NativeShadows";
    native.label = "Native headlight shadows";
    native.description = "Off: this mod installs no shadow hooks at all, so another shadow mod (such as RT "
                         "shadows) can handle headlight shadows. Beams and halogen dimming stay. Restart the game "
                         "to apply.";
    native.value = native_shadows ? 1 : 0;
    native.needs_restart = 1;
    native.on_change = toggle_native;

    static const char* const modes[]{"Off", "Cars only", "Cars and world", "Cars, world and props"};
    FH2Setting setting{};
    setting.size = sizeof(setting);
    setting.key = "ShadowMode";
    setting.label = "Headlight shadows";
    setting.description = "Off: beams without shadows; Cars only: cars and traffic block headlights; Cars and "
                          "world: buildings, terrain, trees and barriers too; Cars, world and props: also "
                          "signs, fences and smashables near the car (costs the most GPU time).";
    setting.value = mode;
    setting.on_change = choose_mode;
    setting.kind = FH2_SETTING_CHOICE;
    setting.choices = modes;
    setting.choice_count = 4;
    FH2Setting halogen{};
    halogen.size = sizeof(halogen);
    halogen.key = "HalogenIntensity";
    halogen.label = "Halogen headlight brightness";
    halogen.description = "Brightness of warm (halogen) headlamps; xenon and LED lamps are left as they are.";
    halogen.kind = FH2_SETTING_SLIDER;
    halogen.min = 0.3f;
    halogen.max = 1.0f;
    halogen.step = 0.05f;
    halogen.slider_value = halogen_scale.load();
    halogen.display_scale = 100.0f;
    halogen.on_slide = slide_halogen;
    if (!api->add_setting(mod, &native) || (native_shadows && !api->add_setting(mod, &setting)) ||
        !api->add_setting(mod, &halogen)) {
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

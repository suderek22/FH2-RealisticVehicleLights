#include "../src/shadows.cpp"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

int calls = 0;
int rejected_call = -1;
bool content_matches = true;
std::vector<std::string> logs;

void capture_log(FH2Mod*, const char* message) {
    logs.emplace_back(message);
}

int capture_file(FH2Mod*, const char* path, const void* data, size_t size) {
    const int index = calls++;
    const char side = index == 0 ? 'l' : 'r';
    const std::string asset = std::string(RVL_ASSET_DIR) + "\\headlight_" + side + ".swatchbin";
    std::ifstream file(asset, std::ios::binary);
    const std::vector<char> expected{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const std::string expected_path = std::string(
        "Cars\\_library\\Textures\\headlight_projections\\swatches\\headlight_beam_projection_xenon_b_") +
        side + "_" + (index == 0 ? "4202d3c1-b286-4003-8494-ec3aa9919883" :
                                  "2c315b0c-e147-4372-b697-3415c3110a18") + ".swatchbin";
    content_matches = content_matches && !expected.empty() && expected.size() == size &&
        expected_path == path && std::memcmp(expected.data(), data, size) == 0;
    return index != rejected_call;
}

bool check(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "%s\n", message);
    return condition;
}

} // namespace

int main() {
    FH2ModApi fake{};
    fake.log = capture_log;
    fake.set_file = capture_file;
    api = &fake;
    bool passed = true;
    for (const bool native : {true, false}) {
        native_shadows = native;
        calls = 0;
        logs.clear();
        passed &= check(install_beams() && calls == 2 && content_matches,
                        "Both embedded textures must match the assets and install even with native shadows off.");
        passed &= check(logs.size() == 1 && logs[0].find("Both embedded") != std::string::npos,
                        "Successful installation must be logged.");
    }
    for (const int rejection : {0, 1}) {
        calls = 0;
        logs.clear();
        rejected_call = rejection;
        passed &= check(!install_beams() && calls == 2, "A rejected override must report installation failure.");
        passed &= check(logs.size() == 1 && logs[0].find("could not be installed") != std::string::npos,
                        "A rejected override must not log success.");
    }
    return passed ? 0 : 1;
}

/*
 * RedstoneTweaksRepro - clean-room reproduction of "Redstone Tweaks"
 * 0.1.2-beta (Zitsuin), a preload-native mod for Minecraft Bedrock
 * on Android (LeviLauncher / preloader-android).
 *
 * Reproduced from static analysis of libRedstoneTweaks.so only
 * (symbol table, strings, disassembly). The original binary was
 * never executed. See ANALYSIS.md for the recovered specification
 * and for the parts that are approximated rather than identical.
 *
 * What it does: five independently toggleable in-world overlays
 *   1. Redstone Dust   - signal strength 0-15 as a number
 *   2. Repeater        - delay (1-4 or native 0-3), facing aware
 *   3. Display Fill    - composter / cauldron fill level
 *                       (number / textured number / fill bar)
 *   4. Daylight        - daylight detector signal 0-15, side faces
 *   5. Note Block      - note value 0-24 + instrument initial,
 *                       optional powered indicator
 * each with position/rotation/size/color/rainbow/shadow settings,
 * persisted to config/redstonetweaks.cfg (legacy redstone.cfg /
 * repeater.cfg are migrated once, then renamed to *.migrated).
 */
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "pl/Mod.hpp"
#include "pl/ModMenu.hpp"
#include "pl/memory/Hook.hpp"
#include "pl/memory/Signature.hpp"

namespace fs = std::filesystem;
using namespace std::string_view_literals;

namespace {

// ------------------------------------------------------------------
// Small value types (names/shapes recovered from the symbol table)
// ------------------------------------------------------------------
struct Vec3 {
    float x{}, y{}, z{};
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
};
struct BlockPos {
    int x{}, y{}, z{};
    bool operator==(const BlockPos&) const = default;
};
struct PixelRect {
    float x0{}, y0{}, x1{}, y1{};
};
struct TextureUVRect {
    float u0{}, v0{}, u1{}, v1{};
    bool valid{};
};
struct FillTint {
    float r{1.f}, g{1.f}, b{1.f};
    bool has{};
};

enum class OverlayKind : uint8_t {
    Redstone = 0,
    Repeater = 1,
    Daylight = 2,
    Note = 3,
    Fill = 4,
};

struct LiveOverlayEntry {
    BlockPos pos{};
    OverlayKind kind{OverlayKind::Redstone};
    int value{};       // signal / delay / level / note
    int aux{};         // repeater facing, or fill max level
    std::string label; // note label "%02u%c", empty otherwise
    FillTint tint{};   // cauldron contents tint
    uint8_t fillKind{}; // 0 composter, 1 cauldron (kind == Fill)
    bool powered{};     // note block powered state
};

// ------------------------------------------------------------------
// Settings. Field set and defaults recovered from set*Defaults()
// and the .data initialisers. All modules share the common block;
// module-specific extras live next to it.
// ------------------------------------------------------------------
struct ModuleSettings {
    std::atomic<bool> enabled{false};
    std::atomic<bool> rainbow{false};
    std::atomic<bool> customColor{false};
    std::atomic<bool> showShadow{true};
    std::atomic<bool> position{false}; // "Position & Rotation" group toggle
    std::atomic<int> radiusH{16};
    std::atomic<int> radiusV{8};
    std::atomic<int> offsetX{0};
    std::atomic<int> offsetY{0};
    std::atomic<int> offsetZ{0};
    std::atomic<int> rotationX{0};
    std::atomic<int> rotationY{0};
    std::atomic<int> rotationZ{0};
    std::atomic<int> scale{27}; // "Number Size (%)" / "Size (%)"
    std::atomic<int> colorR{255};
    std::atomic<int> colorG{255};
    std::atomic<int> colorB{255};
    std::atomic<int> brightness{100};
};

ModuleSettings gRedstone, gRepeater, gFill, gDaylight, gNote;

// Redstone extras
std::atomic<bool> onlyPowered{false};
std::atomic<int> redstoneDirection{0}; // 0=N 1=E 2=S 3=W
// Repeater extras
std::atomic<bool> repeaterCountZeroBased{true};
// Fill extras
std::atomic<bool> showComposter{true};
std::atomic<bool> showCauldron{true};
std::atomic<int> fillDisplayMode{2}; // 0 number 1 textured 2 fill bar
// Note extras
std::atomic<bool> notePowerIndicator{false};
std::atomic<bool> notePowerIndicatorPosition{false};
std::atomic<bool> noteAllFaces{false};
std::atomic<int> notePowerIndicatorOffsetX{32};
std::atomic<int> notePowerIndicatorOffsetY{34};
std::atomic<int> notePowerIndicatorOffsetZ{0};
std::atomic<int> notePowerIndicatorRotationX{0};
std::atomic<int> notePowerIndicatorRotationY{0};
std::atomic<int> notePowerIndicatorRotationZ{0};
std::atomic<int> notePowerIndicatorSize{100};
// [Experiments]
std::atomic<int> numberLodDistanceBlocks{11};
std::atomic<int> shadowMaxDistanceBlocks{6};
std::atomic<int> rainbowCyclePeriodMs{700};

void setCommonDefaults(ModuleSettings& s, int scale, int offsetX, int offsetY,
                       int offsetZ) {
    s.enabled = false;
    s.rainbow = false;
    s.customColor = false;
    s.showShadow = true;
    s.position = false;
    s.radiusH = 16;
    s.radiusV = 8;
    s.offsetX = offsetX;
    s.offsetY = offsetY;
    s.offsetZ = offsetZ;
    s.rotationX = s.rotationY = s.rotationZ = 0;
    s.scale = scale;
    s.colorR = s.colorG = s.colorB = 255;
    s.brightness = 100;
}
void setRedstoneDefaults() {
    setCommonDefaults(gRedstone, 27, 0, 2, 0);
    onlyPowered = false;
    redstoneDirection = 0;
}
void setRepeaterDefaults() {
    setCommonDefaults(gRepeater, 27, -31, -89, 28);
    repeaterCountZeroBased = true;
}
void setFillDefaults() {
    setCommonDefaults(gFill, 18, 0, 10, 0);
    showComposter = true;
    showCauldron = true;
    fillDisplayMode = 2;
}
void setDaylightDefaults() { setCommonDefaults(gDaylight, 26, 0, -31, 0); }
void setNoteDefaults() {
    setCommonDefaults(gNote, 24, -22, 31, 0);
    notePowerIndicator = false;
    notePowerIndicatorPosition = false;
    noteAllFaces = false;
    notePowerIndicatorOffsetX = 32;
    notePowerIndicatorOffsetY = 34;
    notePowerIndicatorOffsetZ = 0;
    notePowerIndicatorRotationX = notePowerIndicatorRotationY =
        notePowerIndicatorRotationZ = 0;
    notePowerIndicatorSize = 100;
}

// ------------------------------------------------------------------
// Config file: config/redstonetweaks.cfg, INI-like sections.
// ------------------------------------------------------------------
fs::path settingsPath, legacyRedstoneSettingsPath, legacyRepeaterSettingsPath;
fs::path diagnosticsPath;
std::vector<std::string> diagnostics;
void diag(std::string line) { diagnostics.push_back(std::move(line)); }
void writeDiagnostics() {
    if (diagnosticsPath.empty()) return;
    std::error_code ec;
    fs::create_directories(diagnosticsPath.parent_path(), ec);
    std::ofstream out(diagnosticsPath, std::ios::trunc);
    if (!out) return;
    out << "# RedstoneTweaks reproduction diagnostics\n"
           "# Target: Minecraft Bedrock 26.71 (Android 1.26.71.1), "
           "LeviLauncher-Android v1.7.8+, preloader-android 0.2.3\n";
    for (const auto& line : diagnostics) out << line << '\n';
}
// Append a runtime sanity line (struct offsets may have shifted in
// 26.71; these lines show whether the old offsets still look sane).
void appendDiagnostics(const std::string& line) {
    if (diagnosticsPath.empty()) return;
    std::ofstream out(diagnosticsPath, std::ios::app);
    if (out) out << line << '\n';
}

bool parseBool(std::string_view v) { return v == "true" || v == "1"; }
int parseInt(std::string_view v, int fallback) {
    try {
        return std::stoi(std::string(v));
    } catch (...) {
        return fallback;
    }
}

bool applyCommonSetting(ModuleSettings& s, std::string_view key,
                        std::string_view value, std::string_view scaleKey) {
    if (key == "enabled") s.enabled = parseBool(value);
    else if (key == "radiusH") s.radiusH = parseInt(value, s.radiusH);
    else if (key == "radiusV") s.radiusV = parseInt(value, s.radiusV);
    else if (key == "position") s.position = parseBool(value);
    else if (key == "offsetX") s.offsetX = parseInt(value, s.offsetX);
    else if (key == "offsetY") s.offsetY = parseInt(value, s.offsetY);
    else if (key == "offsetZ") s.offsetZ = parseInt(value, s.offsetZ);
    else if (key == "rotationX") s.rotationX = parseInt(value, s.rotationX);
    else if (key == "rotationY") s.rotationY = parseInt(value, s.rotationY);
    else if (key == "rotationZ") s.rotationZ = parseInt(value, s.rotationZ);
    else if (key == scaleKey) s.scale = parseInt(value, s.scale);
    else if (key == "customColor") s.customColor = parseBool(value);
    else if (key == "rgb") s.rainbow = parseBool(value);
    else if (key == "colorR") s.colorR = parseInt(value, s.colorR);
    else if (key == "colorG") s.colorG = parseInt(value, s.colorG);
    else if (key == "colorB") s.colorB = parseInt(value, s.colorB);
    else if (key == "brightness") s.brightness = parseInt(value, s.brightness);
    else if (key == "showShadow") s.showShadow = parseBool(value);
    else return false;
    return true;
}

void applyRedstoneSetting(std::string_view k, std::string_view v) {
    if (applyCommonSetting(gRedstone, k, v, "numberScale")) return;
    if (k == "onlyPowered") onlyPowered = parseBool(v);
    else if (k == "direction") redstoneDirection = parseInt(v, 0);
}
void applyRepeaterSetting(std::string_view k, std::string_view v) {
    if (applyCommonSetting(gRepeater, k, v, "numberScale")) return;
    if (k == "countZeroBased") repeaterCountZeroBased = parseBool(v);
}
void applyFillSetting(std::string_view k, std::string_view v) {
    if (applyCommonSetting(gFill, k, v, "size")) return;
    if (k == "showComposter") showComposter = parseBool(v);
    else if (k == "showCauldron") showCauldron = parseBool(v);
    else if (k == "displayMode") fillDisplayMode = parseInt(v, 2);
}
void applyDaylightSetting(std::string_view k, std::string_view v) {
    applyCommonSetting(gDaylight, k, v, "numberScale");
}
void applyNoteSetting(std::string_view k, std::string_view v) {
    if (applyCommonSetting(gNote, k, v, "size")) return;
    if (k == "powerIndicator") notePowerIndicator = parseBool(v);
    else if (k == "powerIndicatorPosition")
        notePowerIndicatorPosition = parseBool(v);
    else if (k == "allFaces" || k == "powerIndicatorAllFaces")
        noteAllFaces = parseBool(v);
    else if (k == "powerIndicatorOffsetX")
        notePowerIndicatorOffsetX = parseInt(v, 32);
    else if (k == "powerIndicatorOffsetY")
        notePowerIndicatorOffsetY = parseInt(v, 34);
    else if (k == "powerIndicatorOffsetZ")
        notePowerIndicatorOffsetZ = parseInt(v, 0);
    else if (k == "powerIndicatorRotationX")
        notePowerIndicatorRotationX = parseInt(v, 0);
    else if (k == "powerIndicatorRotationY")
        notePowerIndicatorRotationY = parseInt(v, 0);
    else if (k == "powerIndicatorRotationZ")
        notePowerIndicatorRotationZ = parseInt(v, 0);
    else if (k == "powerIndicatorSize")
        notePowerIndicatorSize = parseInt(v, 100);
}

const char* boolStr(bool b) { return b ? "true" : "false"; }

void writeCommonSettings(std::ofstream& out, const ModuleSettings& s,
                         const char* scaleKey) {
    out << "enabled=" << boolStr(s.enabled) << '\n'
        << "radiusH=" << s.radiusH << '\n'
        << "radiusV=" << s.radiusV << '\n'
        << "position=" << boolStr(s.position) << '\n'
        << "offsetX=" << s.offsetX << '\n'
        << "offsetY=" << s.offsetY << '\n'
        << "offsetZ=" << s.offsetZ << '\n'
        << "rotationX=" << s.rotationX << '\n'
        << "rotationY=" << s.rotationY << '\n'
        << "rotationZ=" << s.rotationZ << '\n'
        << scaleKey << '=' << s.scale << '\n'
        << "customColor=" << boolStr(s.customColor) << '\n'
        << "rgb=" << boolStr(s.rainbow) << '\n'
        << "colorR=" << s.colorR << '\n'
        << "colorG=" << s.colorG << '\n'
        << "colorB=" << s.colorB << '\n'
        << "brightness=" << s.brightness << '\n'
        << "showShadow=" << boolStr(s.showShadow) << '\n';
}

void saveUnifiedSettings() {
    if (settingsPath.empty()) return;
    std::error_code ec;
    fs::create_directories(settingsPath.parent_path(), ec);
    std::ofstream out(settingsPath, std::ios::trunc);
    if (!out) return;
    out << "# RedstoneTweaks settings\n"
           "# WARNING: Change these settings only if you know what you "
           "are doing.\n";
    out << "[RedstoneDust]\n";
    writeCommonSettings(out, gRedstone, "numberScale");
    out << "onlyPowered=" << boolStr(onlyPowered) << '\n'
        << "direction=" << redstoneDirection << "\n\n";
    out << "[Repeater]\n";
    writeCommonSettings(out, gRepeater, "numberScale");
    out << "countZeroBased=" << boolStr(repeaterCountZeroBased) << "\n\n";
    out << "[DisplayFillLevel]\n";
    writeCommonSettings(out, gFill, "size");
    out << "showComposter=" << boolStr(showComposter) << '\n'
        << "showCauldron=" << boolStr(showCauldron) << '\n'
        << "displayMode=" << fillDisplayMode << "\n\n";
    out << "[DaylightDetector]\n";
    writeCommonSettings(out, gDaylight, "numberScale");
    out << '\n';
    out << "[NoteBlock]\n";
    writeCommonSettings(out, gNote, "size");
    out << "powerIndicator=" << boolStr(notePowerIndicator) << '\n'
        << "powerIndicatorPosition=" << boolStr(notePowerIndicatorPosition)
        << '\n'
        << "powerIndicatorOffsetX=" << notePowerIndicatorOffsetX << '\n'
        << "powerIndicatorOffsetY=" << notePowerIndicatorOffsetY << '\n'
        << "powerIndicatorOffsetZ=" << notePowerIndicatorOffsetZ << '\n'
        << "powerIndicatorRotationX=" << notePowerIndicatorRotationX << '\n'
        << "powerIndicatorRotationY=" << notePowerIndicatorRotationY << '\n'
        << "powerIndicatorRotationZ=" << notePowerIndicatorRotationZ << '\n'
        << "powerIndicatorSize=" << notePowerIndicatorSize << '\n'
        << "allFaces=" << boolStr(noteAllFaces) << "\n\n";
    out << "[Experiments]\n"
        << "lodDistance=" << numberLodDistanceBlocks << '\n'
        << "shadowDistance=" << shadowMaxDistanceBlocks << '\n'
        << "rgbSpeed=" << rainbowCyclePeriodMs << '\n';
}

bool loadLegacySettingsFile(const fs::path& path, bool repeater) {
    if (path.empty()) return false;
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        if (repeater)
            applyRepeaterSetting(std::string_view(line).substr(0, eq),
                                 std::string_view(line).substr(eq + 1));
        else
            applyRedstoneSetting(std::string_view(line).substr(0, eq),
                                 std::string_view(line).substr(eq + 1));
    }
    return true;
}

void loadUnifiedSettings() {
    std::ifstream in(settingsPath);
    if (!in) return;
    std::string line, section;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = line;
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string_view key = std::string_view(line).substr(0, eq);
        std::string_view value = std::string_view(line).substr(eq + 1);
        try {
            if (section == "[RedstoneDust]") applyRedstoneSetting(key, value);
            else if (section == "[Repeater]") applyRepeaterSetting(key, value);
            else if (section == "[DisplayFillLevel]")
                applyFillSetting(key, value);
            else if (section == "[DaylightDetector]")
                applyDaylightSetting(key, value);
            else if (section == "[NoteBlock]") applyNoteSetting(key, value);
            else if (section == "[Experiments]") {
                if (key == "lodDistance")
                    numberLodDistanceBlocks = parseInt(value, 11);
                else if (key == "shadowDistance")
                    shadowMaxDistanceBlocks = parseInt(value, 6);
                else if (key == "rgbSpeed")
                    rainbowCyclePeriodMs = parseInt(value, 700);
            }
        } catch (...) {
        }
    }
}

// ------------------------------------------------------------------
// Native game interface (signatures updated for Minecraft Bedrock
// 26.71 / Android 1.26.71.1, verified unique against that binary;
// all resolved in libminecraftpe.so)
// ------------------------------------------------------------------
constexpr const char* kModule = "libminecraftpe.so";
constexpr const char* kSigTick =
    "E8 0F 19 FC FD 7B 01 A9 FC 6F 02 A9 FA 67 03 A9 F8 5F 04 A9 "
    "F6 57 05 A9 F4 4F 06 A9 FD 43 00 91 FF C3 09 D1 54 D0 3B D5 "
    "F3 03 00 AA 88 16 40 F9 A8 03 1E F8 08 E0 79 39 ? ? ? ? 68 CA 4C B9";
// LevelRendererCamera::render in 26.71 (identified via vtable +
// profiling strings; medium confidence - see ANALYSIS.md).
constexpr const char* kSigRender =
    "EB 2B B8 6D E9 23 01 6D FD 7B 02 A9 FC 6F 03 A9 FA 67 04 A9 "
    "F8 5F 05 A9 F6 57 06 A9 F4 4F 07 A9 FD 83 00 91 FF C3 13 D1 "
    "48 D0 3B D5 F6 03 03 AA F3 03 02 AA E8 17 00 F9 FB 03 01 AA "
    "F4 03 00 AA 08 15 40 F9 A8 83 1C F8 ? ? ? ? ? ? 07 91 "
    "08 FD DF 08 E1 1B 00 F9 ? ? ? ? ? ? ? ?";
// 26.71: thin wrapper keeping the old (tess, material, mode, flags)
// register layout; the real begin() also takes a hidden sret pointer
// in x8 (see TessBeginFn below).
constexpr const char* kSigTessBegin =
    "E4 03 03 2A E3 03 02 AA E2 03 01 AA E1 03 1F 2A ? ? ? ? "
    "08 10 40 39 3F 00 00 72 09 01 1F 32 20 11 88 1A C0 03 5F D6";
constexpr const char* kSigTessColor =
    "E8 6F A8 52 0C 50 49 39 04 01 27 1E 00 08 24 1E 21 08 24 1E "
    "42 08 24 1E 63 08 24 1E 08 00 38 1E 29 00 38 1E 4A 00 38 1E "
    "6B 00 38 1E ? ? ? ? 6B 7D AB 0A EC 1F 80 52 4A 7D AA 0A 29 7D A9 0A";
constexpr const char* kSigTessVertex =
    "FF C3 02 D1 EA 1B 00 FD E9 23 04 6D FD 7B 05 A9 FC 6F 06 A9 "
    "FA 67 07 A9 F8 5F 08 A9 F6 57 09 A9 F4 4F 0A A9 FD 43 01 91 "
    "5B D0 3B D5 68 17 40 F9 E8 17 00 F9 08 90 42 B9 09 94 42 B9 "
    "1F 01 09 6B";
constexpr const char* kSigRenderMesh =
    "FD 7B BC A9 FC 5F 01 A9 F6 57 02 A9 F4 4F 03 A9 FD 03 00 91 "
    "FF C3 09 D1 57 D0 3B D5 F6 03 00 AA E0 03 01 AA E8 16 40 F9 "
    "F4 03 03 AA F5 03 02 AA F3 03 01 AA A8 83 1F F8";
constexpr const char* kSigGetBlock =
    "FF 03 01 D1 FD 7B 01 A9 F6 57 02 A9 F4 4F 03 A9 FD 43 00 91 "
    "56 D0 3B D5 C8 16 40 F9 E8 07 00 F9 28 04 40 B9 09 84 C0 79 "
    "1F 01 09 6B ? ? ? ? 09 80 C0 79 F3 03 00 AA 1F 01 09 6B ? ? ? ?";
constexpr const char* kSigNotePostTune =
    "FD 7B BD A9 F5 0B 00 F9 F4 4F 02 A9 FD 03 00 91 F4 03 01 AA "
    "F5 03 00 AA E0 03 01 AA E1 03 02 AA F3 03 02 AA 1B 00 00 94 "
    "08 3C 00 12 1F 01 04 71 A2 00 00 54";
constexpr const char* kSigNotePowered =
    "08 CC 43 39 08 79 1E 12 1F 05 00 71 E0 17 9F 1A C0 03 5F D6";
constexpr const char* kSigBlockStateScan =
    "15 34 40 F9 02 60 42 79 AB DA 40 F9 CB 03 00 B5";
// Face-up signature: fixed prologue, 144 single-'?' wildcard bytes,
// fixed tail (26.71: tail call target wildcarded).
std::string faceUpSignature() {
    std::string s =
        "FF 83 07 D1 EF 3B 15 6D ED 33 16 6D EB 2B 17 6D E9 23 18 6D "
        "FD 7B 19 A9 ";
    for (int i = 0; i < 144; ++i) s += "? ";
    s += "E0 03 13 AA 21 00 80 52 ? ? ? ?";
    return s;
}

using TickFn = void (*)(void* localPlayer);
using RenderFn = void (*)(void*, void*, void*);
using RenderMeshFn = void (*)(void*, void*, void*, char*);
using FaceUpFn = void (*)(void*, void*, const void*, const void*, const void*);
using PostTuneFn = void (*

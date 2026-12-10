#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "sha256.h"

#if defined(_WIN32)
#define HB_EXPORT extern "C" __declspec(dllexport)
#else
#define HB_EXPORT extern "C" __attribute__((visibility("default")))
#endif

// AMX Mod X SDK module interface v4 with 32-bit Pawn cells.
struct tagAMX;
using Cell = std::int32_t;
struct NativeInfo { const char* name; Cell (*function)(tagAMX*, Cell*); };
struct ModuleInfo {
    const char* name;
    const char* author;
    const char* version;
    int reload;
    const char* logtag;
    const char* library;
    const char* libclass;
};

namespace {
constexpr std::size_t MaxFile = 64 * 1024 * 1024;
constexpr std::uint32_t Header = 244;
constexpr std::uint32_t Sequence = 176;
constexpr std::uint32_t GoldSrcHitboxes = 128;
using Bytes = std::vector<unsigned char>;
char* (*buildPath)(char*, std::size_t, const char*, ...);
char* (*getString)(tagAMX*, Cell, int, int*);

std::uint32_t u32(const unsigned char* p) {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
           std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}

float f32(const unsigned char* p) {
    auto bits = u32(p);
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

bool span(std::size_t at, std::size_t count, std::size_t width, std::size_t end, std::size_t first = Header) {
    return at >= first && at <= end && count <= (end - at) / width;
}

Bytes readModel(const std::string& relative) {
    char path[1024]{};
    if (!buildPath(path, sizeof path, "%s", relative.c_str())) return {};
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    const auto length = stream.tellg();
    if (length < 76 || length > std::streamoff(MaxFile)) return {};
    Bytes bytes(static_cast<std::size_t>(length));
    stream.seekg(0);
    if (!stream.read(reinterpret_cast<char*>(bytes.data()), length)) return {};
    if (u32(bytes.data() + 4) != 10 || u32(bytes.data() + 72) != bytes.size()) return {};
    return bytes;
}

bool simpleName(const std::string& name) {
    return !name.empty() && name.size() <= 62 &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == std::string::npos;
}

bool groupPath(const std::string& name) {
    if (name.rfind("models/", 0) != 0 || name.size() < 12 || name.substr(name.size() - 4) != ".mdl") return false;
    const auto path = name.substr(7, name.size() - 11);
    return path.find("//") == std::string::npos && path.front() != '/' && path.back() != '/' &&
        path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-/") == std::string::npos;
}

bool validSkeleton(const Bytes& model, std::size_t end, std::uint32_t bones) {
    const auto offset = u32(&model[144]);
    const auto count = u32(&model[156]);
    const auto boxes = u32(&model[160]);
    if (!bones || bones > 128 || count < 2 || count > GoldSrcHitboxes ||
        !span(offset, bones, 112, end) || !span(boxes, count, 32, end)) return false;
    for (std::uint32_t i = 0; i < bones; ++i) {
        const auto* bone = &model[offset + i * 112];
        const auto parent = u32(bone + 32);
        if (parent != UINT32_MAX && parent >= i) return false;
        for (int j = 0; j < 12; ++j) if (!std::isfinite(f32(bone + 64 + j * 4))) return false;
    }
    bool head = false, body = false;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto* box = &model[boxes + i * 32];
        const auto hitgroup = u32(box + 4);
        if (u32(box) >= bones || hitgroup > 8) return false;
        head |= hitgroup == 1;
        body |= hitgroup == 2 || hitgroup == 3;
        for (int axis = 0; axis < 3; ++axis) {
            const auto lo = f32(box + 8 + axis * 4);
            const auto hi = f32(box + 20 + axis * 4);
            if (!std::isfinite(lo) || !std::isfinite(hi) || lo > hi) return false;
        }
    }
    return head && body;
}

// Digest the main MDL followed by the external animation groups in header order.
Cell inspect(tagAMX* amx, Cell* args) {
    if (args[0] != 3 * sizeof(Cell)) return 0;
    int size = 0, hashSize = 0;
    const char* name = getString(amx, args[1], 0, &size);
    const char* pin = getString(amx, args[2], 1, &hashSize);
    if (!name || !pin || size < 1 || size > 62 || hashSize != 64) return 0;
    try {
        const std::string modelName(name, size), digest(pin, hashSize);
        if (!simpleName(modelName) || digest.find_first_not_of("0123456789abcdef") != std::string::npos) return 0;
        const auto model = readModel("models/player/" + modelName + "/" + modelName + ".mdl");
        if (model.size() < Header || std::memcmp(model.data(), "IDST", 4)) return 0;

        const auto tex = u32(&model[184]);
        const std::size_t end = tex ? u32(&model[188]) : model.size();
        const auto bones = u32(&model[140]);
        const auto seqCount = u32(&model[164]);
        const auto seqStart = u32(&model[168]);
        const auto groupCount = u32(&model[172]);
        const auto groupStart = u32(&model[176]);
        // Server blending can index sequences by number and uses the animation table directly.
        if (end > model.size() || seqCount < 111 || seqCount > 2048 || !groupCount || groupCount > 32 ||
            !span(seqStart, seqCount, Sequence, end) || !span(groupStart, groupCount, 104, end) ||
            !validSkeleton(model, end, bones)) return 0;
        SHA256 hash;
        hash.add(model.data(), model.size());
        std::vector<std::size_t> groupEnds(groupCount, end);
        for (std::uint32_t i = 1; i < groupCount; ++i) {
            const auto* path = reinterpret_cast<const char*>(&model[groupStart + i * 104 + 32]);
            const auto* nul = static_cast<const char*>(std::memchr(path, 0, 64));
            if (!nul) return 0;
            const std::string relative(path, nul);
            if (!groupPath(relative)) return 0;
            const auto group = readModel(relative);
            if (group.empty() || std::memcmp(group.data(), "IDSQ", 4)) return 0;
            groupEnds[i] = group.size();
            hash.add(group.data(), group.size());
        }
        for (std::uint32_t i = 0; i < seqCount; ++i) {
            const auto* seq = &model[seqStart + i * Sequence];
            const auto group = u32(seq + 156);
            const auto blends = u32(seq + 120);
            const auto frames = u32(seq + 56);
            if (group >= groupCount || (blends != 1 && blends != 2 && blends != 4 && blends != 9) ||
                !frames || frames > 4096 || !span(u32(seq + 124), bones * blends, 12, groupEnds[group], group ? 76 : Header))
                return 0;
        }
        if (digest != hash.getHash()) return 0;
        const auto sequence = args[3];
        return sequence >= 0 && static_cast<std::uint32_t>(sequence) < seqCount ? static_cast<Cell>(seqCount) : 0;
    } catch (...) {
        return 0;
    }
}
} // namespace

HB_EXPORT int AMXX_Query(int* version, ModuleInfo* info) {
    if (!version || !info) return 2;
    if (*version != 4) {
        *version = 4;
        return 1;
    }
    *info = {"SPARTA Hitboxes Public", "SPARTA", "1.1.0", 0, "SPARTA_HBP", "sparta_hitboxes_public", ""};
    return 0;
}

HB_EXPORT int AMXX_Attach(void* (*request)(const char*)) {
    if (!request) return 2;
    buildPath = reinterpret_cast<decltype(buildPath)>(request("BuildPathnameR"));
    getString = reinterpret_cast<decltype(getString)>(request("GetAmxString"));
    const auto add = reinterpret_cast<int (*)(const NativeInfo*)>(request("AddNatives"));
    static const NativeInfo natives[] = {{"sparta_hbp_inspect", inspect}, {nullptr, nullptr}};
    return buildPath && getString && add && add(natives) ? 0 : 3;
}

HB_EXPORT int AMXX_CheckGame(const char* mod) { return mod && std::strcmp(mod, "cstrike") == 0 ? 0 : 1; }

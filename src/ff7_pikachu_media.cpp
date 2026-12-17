/* Launcher-side preparation for the Pikachu package (ff7.pikachu). The player
 * selects only their Super Smash Bros. 64 (USA v1.0) ROM; the battle model and
 * menu portrait are re-derived from it, plus the FFVII disc already selected on
 * the main page, by the linked converter (src/ff7_pikachu_convert.c). No worker
 * process, no Python, and nothing ROM-derived ships with the game. Outputs are
 * deterministic, so the manifest pins their size and SHA-256 and the normal
 * resolver verifies them before the character's activation mounts them. */
#include "mod_packages.h"
#include "mod_plugins.h"
#include "disc_path.h"
#include "iso_reader.h"
#include "psx_sha256.h"
extern "C" {
#include "ff7_pikachu_convert.h"
}
#include <array>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace PSXRecompV4;

constexpr const char* kRomInput = "smash-rom";
constexpr const char* kBattleModel = "battle-model";
constexpr const char* kPortrait = "portrait";
constexpr const char* kCacheDir = "ff7-pikachu";
constexpr uint64_t kRomSize = 16777216;

std::string utf8_path(const fs::path& path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::string hex(const uint8_t* hash) {
    std::ostringstream out;
    for (int i = 0; i < 32; ++i) out << std::hex << std::setw(2) << std::setfill('0') << unsigned(hash[i]);
    return out.str();
}

std::string sha256(const uint8_t* bytes, size_t size) {
    psx_sha256_ctx ctx; uint8_t hash[32];
    psx_sha256_init(&ctx); psx_sha256_update(&ctx, bytes, size); psx_sha256_final(&ctx, hash);
    return hex(hash);
}

std::vector<uint8_t> read_all(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open " + utf8_path(path));
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return bytes;
}

/* .v64 swaps each halfword, .n64 each word; the identity is the .z64 order. */
void normalize_n64(std::vector<uint8_t>& rom) {
    if (rom.size() < 4 || rom.size() % 4) throw std::runtime_error("The Smash 64 ROM has an invalid size");
    if (rom[0] == 0x80 && rom[1] == 0x37) return;
    if (rom[0] == 0x37 && rom[1] == 0x80) {
        for (size_t i = 0; i < rom.size(); i += 2) std::swap(rom[i], rom[i + 1]);
    } else if (rom[0] == 0x40 && rom[1] == 0x12) {
        for (size_t i = 0; i < rom.size(); i += 4) { std::swap(rom[i], rom[i + 3]); std::swap(rom[i + 1], rom[i + 2]); }
    } else {
        throw std::runtime_error("The selected file is not an N64 ROM");
    }
}

const ModResource* declared(const ModPrepareContext& context, const std::string& id) {
    for (const auto& r : context.package.resources)
        if (r.feature_id == context.feature_id && r.id == id) return &r;
    return nullptr;
}

/* Cache entries are content-addressed by the ROM and disc file they came from;
 * a file is reused only if it still matches the manifest's pinned identity. */
bool matches_pin(const ModPrepareContext& context, const std::string& id, const fs::path& path) {
    const ModResource* r = declared(context, id);
    std::error_code ec;
    if (!r || !fs::is_regular_file(path, ec) || fs::file_size(path, ec) != r->size) return false;
    auto bytes = read_all(path);
    return sha256(bytes.data(), bytes.size()) == r->sha256;
}

void write_atomic(const fs::path& path, const uint8_t* bytes, size_t size) {
    auto temporary = path; temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes), std::streamsize(size));
        if (!out) throw std::runtime_error("Cannot write " + utf8_path(temporary));
    }
    std::error_code ec; fs::remove(path, ec); fs::rename(temporary, path);
}

std::vector<uint8_t> disc_file(const fs::path& disc, const char* name) {
    if (disc.empty()) throw std::runtime_error("Select the Final Fantasy VII disc on the main page first");
    PS1::ISOReader reader;
    if (!reader.Open(resolve_disc_path(disc).mount.string()))
        throw std::runtime_error("Cannot open the Final Fantasy VII disc");
    const size_t size = reader.GetFileSize(name);
    std::vector<uint8_t> bytes(size);
    if (!size || reader.ReadFile(name, bytes.data(), size) != size)
        throw std::runtime_error(std::string("Cannot read ") + name + " from the Final Fantasy VII disc");
    return bytes;
}

struct Paths { fs::path directory, battle, portrait; };

Paths cache_paths(const ModPrepareContext& context, const std::string& key) {
    Paths p;
    p.directory = context.cache_root / kCacheDir / key;
    p.battle = p.directory / "battle-model.m2";
    p.portrait = p.directory / "portrait.m2";
    return p;
}

/* Key: manifest pins of both outputs, so a converter change (new pins) never
 * reuses an older conversion. ROM identity is pinned by the input resource. */
std::string cache_key(const ModPrepareContext& context) {
    const ModResource* b = declared(context, kBattleModel);
    const ModResource* p = declared(context, kPortrait);
    if (!b || !p) throw std::runtime_error("The Pikachu package is missing its prepared resources");
    return b->sha256.substr(0, 16) + "-" + p->sha256.substr(0, 16);
}

bool probe(const ModPrepareContext& context, std::map<std::string, fs::path>& outputs, std::string& error) {
    try {
        auto p = cache_paths(context, cache_key(context));
        if (!matches_pin(context, kBattleModel, p.battle) || !matches_pin(context, kPortrait, p.portrait)) return false;
        outputs[kBattleModel] = p.battle;
        outputs[kPortrait] = p.portrait;
        return true;
    } catch (const std::exception& ex) { error = ex.what(); return false; }
}

bool prepare(const ModPrepareContext& context, std::map<std::string, fs::path>& outputs, std::string& error) {
    try {
        if (probe(context, outputs, error)) return true;
        error.clear();
        auto input = context.inputs.find(kRomInput);
        if (input == context.inputs.end() || input->second.empty())
            throw std::runtime_error("Select your Super Smash Bros. (USA) ROM for Pikachu in Mods");
        auto rom = read_all(input->second);
        normalize_n64(rom);
        const ModResource* pin = declared(context, kRomInput);
        if (rom.size() != kRomSize || !pin || sha256(rom.data(), rom.size()) != pin->sha256)
            throw std::runtime_error("This is not the Super Smash Bros. (USA) v1.0 ROM");
        auto sefiros = disc_file(context.disc_path, "ENEMY6/SEFIROS.LZS");

        FF7PikachuOutputs converted{};
        char message[256] = "";
        /* Returns 0 on success (see ff7_pikachu_convert.h). */
        if (ff7_pikachu_convert(rom.data(), rom.size(), sefiros.data(), sefiros.size(),
                                &converted, message, sizeof message) != 0)
            throw std::runtime_error(std::string("Pikachu conversion failed: ") + message);
        struct Free { FF7PikachuOutputs* o; ~Free() { ff7_pikachu_outputs_free(o); } } release{&converted};

        auto p = cache_paths(context, cache_key(context));
        fs::create_directories(p.directory);
        write_atomic(p.battle, converted.battle_m2, converted.battle_m2_size);
        write_atomic(p.portrait, converted.portrait_m2, converted.portrait_m2_size);
        if (!matches_pin(context, kBattleModel, p.battle) || !matches_pin(context, kPortrait, p.portrait))
            throw std::runtime_error("Pikachu conversion produced unexpected data (converter and manifest disagree)");
        outputs[kBattleModel] = p.battle;
        outputs[kPortrait] = p.portrait;
        return true;
    } catch (const std::exception& ex) { error = ex.what(); return false; }
}

PSX_MOD_CONSTRUCTOR(register_ff7_pikachu_media) {
    mod_register_media_preparer("ff7.pikachu", prepare, probe);
}
}  // namespace

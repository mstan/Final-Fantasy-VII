/* Narrow disc catalog for the SCUS-94163 data loader. The catalog is metadata
 * only. No game image or initialized RAM is retained in the executable. */
#include "ff7_seamless.h"
#include "mod_plugins.h"
#include "mod_resident.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace {
enum class FileClass { Program, Field, Battle, Map, World, Magic };
struct CatalogEntry {
    FileClass kind;
    uint32_t lba;
    PSXResidentFile source;
};
#include "ff7_seamless_catalog.inc"

/* No source pointers from a mounted disc survive a switch. The engine owns
 * the pack. Retain just its handle and the catalog indices of its members. */
struct FileSet {
    PSXResidentFile files[std::size(catalog)];
    uint32_t indices[std::size(catalog)];
    uint32_t count;
    const PSXResidentPack *pack;

    void append(uint32_t id) {
        files[count] = catalog[id].source;
        indices[count++] = id;
    }

    PSXResidentSpec spec(const char *format) const {
        PSXResidentSpec result{};
        result.struct_size = sizeof result;
        result.title = "FinalFantasyVII";
        result.format = format;
        result.policy = PSX_RESIDENT_ALLOW_MODIFIED;
        result.files = files;
        result.file_count = count;
        return result;
    }

    bool lookup(uint32_t lba, uint32_t bytes, FF7SeamlessSpan& span) const {
        uint32_t index;
        if (!pack) return false;
        const auto *data = psx_resident_find_lba(pack, lba, bytes, &index);
        if (!data || index >= count) return false;
        const uint32_t id = indices[index];
        const auto kind = catalog[id].kind;
        FF7LoaderContext context = FF7_PROGRAM;
        if (kind == FileClass::Field || kind == FileClass::Map) context = FF7_FIELD;
        if (kind == FileClass::Battle || kind == FileClass::Magic) context = FF7_BATTLE;
        if (kind == FileClass::World) context = FF7_WORLD;
        span = {data, id, context};
        return true;
    }
};

FileSet resident, demand;
int disc_index = -1, serial_disc = 0;

// The roster is installed after plan activation. Identify the variant from
// the effective image even in a single-image session or a disc override.
int identify_disc() {
    uint32_t lba, size;
    if (psx_mod_disc_file_extent("SCUS_941.63", &lba, &size)) return 1;
    if (psx_mod_disc_file_extent("SCUS_941.64", &lba, &size)) return 2;
    if (psx_mod_disc_file_extent("SCUS_941.65", &lba, &size)) return 3;
    return 0;
}
}

extern "C" void ff7_seamless_prepare(void) {
    disc_index = psx_mod_mounted_disc();
    serial_disc = identify_disc();
    resident.pack = demand.pack = nullptr;
    resident.count = demand.count = 0;
    if (!serial_disc) return;
    for (uint32_t i = 0; i < std::size(catalog); ++i) {
        const auto kind = catalog[i].kind;
        if (kind == FileClass::Program || kind == FileClass::Field || kind == FileClass::Battle) {
            resident.append(i);
        } else {
            demand.append(i);
            auto& source = demand.files[demand.count - 1];
            if (serial_disc > 1 && std::strcmp(source.path, "FIELD/TUNNEL_6.MIM") == 0)
                source.stock_sha256 = tunnel_later_hash;
        }
    }
    const auto spec = resident.spec("scus94163-battle-v1");
    resident.pack = psx_resident_prepare(&spec);
    if (!resident.pack) return;
    psx_mod_counter_add("ff7.seamless.modified", psx_resident_modified_files(resident.pack));
    const auto lazy = demand.spec("scus94163-data-v1");
    demand.pack = psx_resident_prepare_on_demand(&lazy, 64u * 1024u * 1024u);
}

extern "C" int ff7_seamless_lookup(uint32_t lba, uint32_t bytes, FF7SeamlessSpan *span) {
    if (!span || !bytes || lba == UINT32_MAX) return 0;
    const int mounted = psx_mod_mounted_disc();
    if (disc_index != mounted) {
        // Reuse the activation packs when the initial roster appears.
        // The engine checks disc identity when adopting the mounted index.
        if (disc_index == 0 && mounted == serial_disc && resident.pack && demand.pack)
            disc_index = mounted;
        else
            ff7_seamless_prepare();
    }
    if (!resident.pack) return 0;
    return resident.lookup(lba, bytes, *span) || demand.lookup(lba, bytes, *span);
}

extern "C" int ff7_seamless_code_matches(void) {
    // The coroutine's saved registers in the text section change on every
    // chunk. Check code on both sides plus the request dispatch table.
    static const PSXResidentRange ranges[] = {
        {0x800339FCu, 0x80034CF0u}, {0x80034D18u, 0x80034F80u},
        {0x8004A634u, 0x8004A688u}
    };
    return psx_resident_guest_ranges_match(ranges, std::size(ranges), loader_hash);
}

/* For diagnostics only. The stock layout never authorizes a read: relocated
 * resources must be resolved against the effective mounted disc. */
extern "C" uint32_t ff7_seamless_file(uint32_t lba, uint32_t bytes) {
    const auto next = std::upper_bound(std::begin(catalog), std::end(catalog), lba,
        [](uint32_t target, const CatalogEntry& entry) { return target < entry.lba; });
    if (next == std::begin(catalog)) return UINT32_MAX;
    const auto& entry = next[-1];
    const uint32_t sectors = (entry.source.stock_size + 2047u) / 2048u;
    const uint32_t skip = lba - entry.lba;
    if (skip >= sectors || !bytes || bytes > (sectors - skip) * 2048u) return UINT32_MAX;
    return static_cast<uint32_t>(&entry - catalog);
}

#include "formats.h"
#include "i18n.h"
#include <cstdio>
#include <cstring>
#include <map>
#ifdef __SWITCH__
#include <switch.h>
extern "C" u32 __nx_applet_exit_mode;
#endif

namespace fx {
// Display-name (.nro title) lookups happen on every listing/stat, so cache
// parses keyed by path+size+mtime (bounded; cleared wholesale when full).
// Main-thread only: the thumbnail worker and launch path parse directly.
struct NroMetaCacheEntry { long long size = 0, mtime = 0; bool ok = false; NroMeta meta; };
bool nroMetaCached(const string& path, long long size, long long mtime, NroMeta& out) {
    static std::map<string, NroMetaCacheEntry> cache;
    auto it = cache.find(path);
    if (it != cache.end() && it->second.size == size && it->second.mtime == mtime) {
        out = it->second.meta;
        return it->second.ok;
    }
    bool ok = nroParseMeta(path, out);
    if (cache.size() > 512) cache.clear();
    cache[path] = NroMetaCacheEntry{size, mtime, ok, out};
    return ok;
}

// ================= .nro metadata & launch =================
// Layout (libnx <switch/nro.h>): NroStart + NroHeader at offset 0, then at
// header.size an NroAssetHeader { icon, nacp, romfs } describing the sections
// that follow it. The nacp's first language entry holds title/author and
// display_version sits at a fixed offset in NacpStruct. Icon bytes are raw
// JPEG/PNG, loaded lazily via the stored offset/size (same approach as
// Sphaira's nro.cpp).
static string nacpStr(const char* buf, size_t cap) {
    size_t n = 0;
    while (n < cap && buf[n] != '\0') n++;
    return string(buf, n);
}

struct NroFileHead { NroStart start; NroHeader header; };

bool nroParseMeta(const string& path, NroMeta& out) {
    out = NroMeta{};
#ifdef __SWITCH__
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    NroFileHead data{};
    bool ok = fread(&data, sizeof(data), 1, f) == 1 && data.header.magic == NROHEADER_MAGIC;
    if (ok) {
        out.is32bit = ((data.start.unused >> 24) & 0xFF) == 0xEA; // A32 branch vs A64
        if (fseek(f, (long)data.header.size, SEEK_SET) == 0) {
            NroAssetHeader asset{};
            if (fread(&asset, sizeof(asset), 1, f) == 1 && asset.magic == NROASSETHEADER_MAGIC) {
                out.valid = true;
                out.iconOffset = (unsigned long long)data.header.size + asset.icon.offset;
                out.iconSize = (unsigned long long)asset.icon.size;
                if (asset.nacp.offset > 0 && asset.nacp.size >= sizeof(NacpLanguageEntry) &&
                    fseek(f, (long)(data.header.size + asset.nacp.offset), SEEK_SET) == 0) {
                    NacpLanguageEntry lang{};
                    if (fread(&lang, sizeof(lang), 1, f) == 1) {
                        out.name = nacpStr(lang.name, sizeof(lang.name));
                        out.author = nacpStr(lang.author, sizeof(lang.author));
                    }
                    size_t verOff = (size_t)data.header.size + (size_t)asset.nacp.offset +
                                    offsetof(NacpStruct, display_version);
                    if (fseek(f, (long)verOff, SEEK_SET) == 0) {
                        char ver[0x10]{};
                        if (fread(ver, 1, sizeof(ver) - 1, f) > 0) out.version = nacpStr(ver, sizeof(ver));
                    }
                }
            }
        }
    }
    fclose(f);
    return ok;
#else
    (void)path; (void)out;
    return false;
#endif
}

bool nroReadIcon(const string& path, const NroMeta& meta, vector<unsigned char>& out) {
    out.clear();
    if (!meta.valid || meta.iconSize == 0 || meta.iconSize > 1024 * 1024) return false;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    bool ok = false;
    if (fseek(f, (long)meta.iconOffset, SEEK_SET) == 0) {
        out.resize((size_t)meta.iconSize);
        ok = fread(out.data(), 1, out.size(), f) == out.size();
        if (!ok) out.clear();
    }
    fclose(f);
    return ok;
}

bool nroLaunch(const string& path, string& err) {
#ifdef __SWITCH__
    if (!envHasNextLoad()) {
        err = tr("Launching apps needs the hbmenu loader environment");
        return false;
    }
    string p = path;
    if (p.compare(0, 5, "sdmc:") != 0) p = "sdmc:" + p;
    // argv[0] is the quoted path itself (hbloader convention, as in Sphaira).
    string args = p.find(' ') != string::npos ? "\"" + p + "\"" : p;
    Result rc = envSetNextLoad(p.c_str(), args.c_str());
    if (R_FAILED(rc)) {
        char buf[64];
        snprintf(buf, sizeof(buf), "Launch failed (0x%X)", (unsigned)rc);
        err = buf;
        return false;
    }
    // Hand control to the loader on exit instead of popping to HOME.
    ::__nx_applet_exit_mode = 0;
    return true;
#else
    (void)path;
    err = tr("Launching is only available on console");
    return false;
#endif
}


} // namespace fx

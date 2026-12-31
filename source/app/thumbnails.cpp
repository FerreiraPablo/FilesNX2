#include "app.h"
#include "connection.h"
#include "ftp_client.h"
#include "audio.h"
#include "formats.h"
#include "i18n.h"
#include <SDL_image.h>
#include "stb_image.h" // declarations only (implementation lives in ui/viewers/viewer_image.cpp)
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>
#include <sys/stat.h>

namespace fx {

using namespace platform;
using namespace platform::connections;

// ---------------- thumbnails ----------------
TexPtr App::thumbFor(const Entry& e, const Loc& loc) {
    (void)loc;
    bool wantImg = e.kind == EntryKind::Image;
    bool wantNro = e.kind == EntryKind::App && extOf(e.name) == "nro";
    if (e.dir || !(wantImg || wantNro)) return nullptr;
    std::string key = e.path + "@" + std::to_string(e.size) + "@" + std::to_string(e.mtime);
    auto it = thumbCache_.find(key);
    if (it != thumbCache_.end()) return it->second;
    if (thumbBad_.count(key) || thumbQueued_.count(key)) return nullptr;
    {
        std::lock_guard<std::mutex> lk(thumbMutex_);
        if (thumbWorkQ_.size() < 220) {
            thumbQueued_.insert(key);
            thumbWorkQ_.push_back(e);
            thumbQueue_ = thumbWorkQ_; // keep size reflection for perf log (approx)
        }
    }
    return nullptr;
}

void App::thumbWorkerLoop() {
    while (!thumbStop_) {
        Entry e;
        bool have = false;
        {
            std::lock_guard<std::mutex> lk(thumbMutex_);
            if (!thumbWorkQ_.empty()) {
                e = thumbWorkQ_.front();
                thumbWorkQ_.erase(thumbWorkQ_.begin());
                have = true;
            }
        }
        if (!have) {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }
        std::string key = e.path + "@" + std::to_string(e.size) + "@" + std::to_string(e.mtime);
        TexPtr tex;
        try {
            int tw = 0, th = 0, tc = 0;
            if (e.kind == EntryKind::App && extOf(e.name) == "nro") {
                // Embedded .nro icon (raw JPEG/PNG in the asset section).
                NroMeta meta;
                vector<unsigned char> icon;
                if (nroParseMeta(e.path, meta) && nroReadIcon(e.path, meta, icon) &&
                    stbi_info_from_memory(icon.data(), (int)icon.size(), &tw, &th, &tc) && (long long)tw * th <= 16000000LL) {
                    unsigned char* data = stbi_load_from_memory(icon.data(), (int)icon.size(), &tw, &th, &tc, 4);
                    if (data) {
                        tex = rend_.scaleToFit(rend_.makeTexture(tw, th, data), 320);
                        free(data);
                    }
                }
            } else if (stbi_info(e.path.c_str(), &tw, &th, &tc) && (long long)tw * th <= 16000000LL) {
                unsigned char* data = stbi_load(e.path.c_str(), &tw, &th, &tc, 4);
                if (data) {
                    tex = rend_.scaleToFit(rend_.makeTexture(tw, th, data), 320);
                    free(data);
                }
            }
        } catch (...) {
            tex.reset();
        }
        {
            std::lock_guard<std::mutex> lk(thumbMutex_);
            thumbResults_.push_back({key, tex});
        }
    }
}

void App::processThumbQueue() {
    // Harvest results from the single thumbnail worker thread.
    std::vector<ThumbResult> results;
    {
        std::lock_guard<std::mutex> lk(thumbMutex_);
        results.swap(thumbResults_);
        thumbQueue_ = thumbWorkQ_;
    }
    for (auto& res : results) {
        thumbQueued_.erase(res.key);
        if (res.tex) {
            thumbCache_[res.key] = res.tex;
            thumbOrder_.push_back(res.key);
            if (thumbCache_.size() > 160 && !thumbOrder_.empty()) {
                std::string victim = thumbOrder_.front();
                thumbOrder_.erase(thumbOrder_.begin());
                thumbCache_.erase(victim);
            }
        } else {
            thumbBad_.insert(res.key);
        }
    }
}

} // namespace fx

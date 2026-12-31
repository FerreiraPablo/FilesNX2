#pragma once
#include "audio.h"
#include <cstdio>
#include <cstring>

namespace fx {

// Internal contracts shared between media translation units (not public API).

// ---- Tag/metadata parsing (audio_tags.cpp) ----
struct FlacInfo {
    int rate = 0, channels = 0, bps = 0;
    long long totalSamples = 0;
};
bool parseId3(const string& path, AudioMeta& meta);
bool parseFlacMeta(const string& path, AudioMeta& meta, FlacInfo& info);
bool parseFlacPicture(const unsigned char* p, size_t len, vector<unsigned char>& cover);
vector<unsigned char> base64Decode(const string& in);

// ---- Per-decoder probes + factories (decoder_*.cpp) ----
bool probeMp3File(const char* path);
bool probeOggFile(const char* path);
bool probeFlacFile(const char* path);
bool probeWavFile(const char* path);
std::unique_ptr<IAudioDecoder> createMp3Decoder();
std::unique_ptr<IAudioDecoder> createOggDecoder();
std::unique_ptr<IAudioDecoder> createFlacDecoder();
std::unique_ptr<IAudioDecoder> createWavDecoder();

// Magic-byte probe helper for decoder TUs.
inline bool probeMagic(const char* path, const unsigned char* magic, size_t mlen, size_t off = 0) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    bool ok = false;
    if (fseek(f, (long)off, SEEK_SET) == 0) {
        unsigned char buf[16];
        if (fread(buf, 1, mlen, f) == mlen) ok = memcmp(buf, magic, mlen) == 0;
    }
    fclose(f);
    return ok;
}

} // namespace fx

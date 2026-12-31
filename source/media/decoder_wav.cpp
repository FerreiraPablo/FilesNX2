#include "audio_internal.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fx {

class WavDecoder : public IAudioDecoder {
public:
    bool open(const string& path, string& err) override {
        f_ = fopen(path.c_str(), "rb");
        if (!f_) { err = "Could not open WAV"; return false; }
        unsigned char riff[12];
        if (fread(riff, 1, 12, f_) != 12 || memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0) {
            err = "Not a WAV file"; close(); return false;
        }
        bool haveFmt = false, haveData = false;
        for (;;) {
            unsigned char ch[8];
            if (fread(ch, 1, 8, f_) != 8) break;
            uint32_t sz = (uint32_t)ch[4] | ((uint32_t)ch[5] << 8) | ((uint32_t)ch[6] << 16) | ((uint32_t)ch[7] << 24);
            if (!memcmp(ch, "fmt ", 4)) {
                unsigned char fmt[40];
                size_t rd = fread(fmt, 1, std::min<size_t>(sz, sizeof(fmt)), f_);
                if (sz > rd) fseek(f_, (long)(sz - rd), SEEK_CUR);
                if (sz % 2) fseek(f_, 1, SEEK_CUR);
                formatTag_ = fmt[0] | (fmt[1] << 8);
                channels_ = fmt[2] | (fmt[3] << 8);
                rate_ = (int)((uint32_t)fmt[4] | ((uint32_t)fmt[5] << 8) | ((uint32_t)fmt[6] << 16) | ((uint32_t)fmt[7] << 24));
                bits_ = fmt[14] | (fmt[15] << 8);
                haveFmt = true;
            } else if (!memcmp(ch, "data", 4)) {
                dataOff_ = ftell(f_);
                dataLen_ = sz;
                haveData = true;
                break;
            } else {
                fseek(f_, (long)sz + (sz % 2), SEEK_CUR);
            }
        }
        if (!haveFmt || !haveData || channels_ <= 0 || rate_ <= 0) { err = "Bad WAV header"; close(); return false; }
        blockAlign_ = channels_ * ((bits_ + 7) / 8);
        if (blockAlign_ <= 0) { err = "Bad WAV layout"; close(); return false; }
        duration_ = (double)(dataLen_ / (uint32_t)blockAlign_) / (double)rate_;
        fseek(f_, dataOff_, SEEK_SET);
        return true;
    }
    int sampleRate() const override { return rate_; }
    int channels() const override { return channels_; }
    double duration() const override { return duration_; }
    bool readPcm(int16_t* out, int maxFrames, int& framesRead) override {
        framesRead = 0;
        long pos = ftell(f_);
        if (pos < 0 || (uint32_t)pos >= dataOff_ + (long)dataLen_) return false;
        size_t wantFrames = std::min<size_t>((size_t)maxFrames, (dataOff_ + (long)dataLen_ - (size_t)pos) / (size_t)blockAlign_);
        if (wantFrames == 0) return false;
        vector<unsigned char> raw(wantFrames * (size_t)blockAlign_);
        size_t rd = fread(raw.data(), 1, raw.size(), f_);
        size_t frames = rd / (size_t)blockAlign_;
        for (size_t i = 0; i < frames * (size_t)channels_; i++) {
            const unsigned char* p = &raw[i * (bits_ / 8 > 0 ? bits_ / 8 : 1) * (size_t)channels_ * 0 + (i / channels_) * blockAlign_ + (i % channels_) * ((bits_ + 7) / 8)];
            int16_t v = 0;
            if (formatTag_ == 3 && bits_ == 32) {
                float fv; memcpy(&fv, p, 4);
                if (fv > 1.0f) fv = 1.0f; if (fv < -1.0f) fv = -1.0f;
                v = (int16_t)(fv * 32767.0f);
            } else if (bits_ == 8) {
                v = (int16_t)(((int)p[0] - 128) << 8);
            } else if (bits_ == 16) {
                v = (int16_t)(p[0] | (p[1] << 8));
            } else if (bits_ == 24) {
                int32_t s = p[0] | (p[1] << 8) | (p[2] << 16);
                if (s & 0x800000) s |= ~0xFFFFFF;
                v = (int16_t)(s >> 8);
            } else if (bits_ == 32) {
                int32_t s; memcpy(&s, p, 4);
                v = (int16_t)(s >> 16);
            }
            out[i] = v;
        }
        framesRead = (int)frames;
        return framesRead > 0;
    }
    double seek(double sec) override {
        long long frame = (long long)(sec * rate_);
        long long maxFrame = blockAlign_ > 0 ? (long long)(dataLen_ / (uint32_t)blockAlign_) : 0;
        if (frame < 0) frame = 0;
        if (frame > maxFrame) frame = maxFrame;
        fseek(f_, (long)(dataOff_ + frame * blockAlign_), SEEK_SET);
        return rate_ > 0 ? (double)frame / (double)rate_ : sec;
    }
    void close() override { if (f_) { fclose(f_); f_ = nullptr; } }
private:
    FILE* f_ = nullptr;
    int formatTag_ = 1, channels_ = 0, rate_ = 0, bits_ = 16, blockAlign_ = 0;
    long dataOff_ = 0;
    uint32_t dataLen_ = 0;
    double duration_ = 0;
};

bool probeWavFile(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    unsigned char b[12];
    bool ok = fread(b, 1, 12, f) == 12 && memcmp(b, "RIFF", 4) == 0 && memcmp(b + 8, "WAVE", 4) == 0;
    fclose(f);
    return ok;
}

std::unique_ptr<IAudioDecoder> createWavDecoder() { return std::unique_ptr<IAudioDecoder>(new WavDecoder); }

} // namespace fx

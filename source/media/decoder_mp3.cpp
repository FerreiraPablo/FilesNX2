#include "audio_internal.h"
#include <mpg123.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fx {

class Mp3Decoder : public IAudioDecoder {
public:
    bool open(const string& path, string& err) override {
        parseId3(path, meta_);
        static bool mpgInited = false;
        if (!mpgInited) { mpg123_init(); mpgInited = true; }
        static bool encLogged = false;
        if (!encLogged) {
            encLogged = true;
            const int* list = nullptr; size_t num = 0;
            mpg123_encodings(&list, &num);
            char b[160] = "audio: mpg123 supported encodings:";
            for (size_t i = 0; list && i < num && i < 10; i++) {
                char t[16]; snprintf(t, sizeof(t), " %d", list[i]);
                strncat(b, t, sizeof(b) - strlen(b) - 1);
            }
            bootLog(b);
        }
        int e = 0;
        h_ = mpg123_new(nullptr, &e);
        if (!h_) { err = string("mpg123 new failed: ") + mpg123_plain_strerror(e); bootLog(("audio: mp3 new failed err=" + err).c_str()); return false; }
        if (mpg123_open(h_, path.c_str()) != MPG123_OK) {
            err = string("Could not open MP3: ") + mpg123_plain_strerror(e);
            bootLog(("audio: mp3 open failed err=" + err).c_str());
            close();
            return false;
        }
        // No format restriction: this build may not offer s16 output, and
        // restricting formats made every read fail with MPG123_ERR. Decode
        // in mpg123's negotiated format and convert to s16 ourselves.
        unsigned char scratch[16384];
        size_t doneBytes = 0;
        for (int i = 0; i < 8 && doneBytes == 0; i++) {
            int rc = mpg123_read(h_, scratch, sizeof(scratch), &doneBytes);
            char b[96];
            snprintf(b, sizeof(b), "audio: mp3 prime try=%d rc=%d bytes=%zu", i, rc, doneBytes);
            bootLog(b);
            if (rc != MPG123_OK && rc != MPG123_NEW_FORMAT && rc != MPG123_DONE) break;
        }
        refreshFormat();
        if (rate_ <= 0) { rate_ = 44100; channels_ = 2; enc_ = MPG123_ENC_SIGNED_16; encBytes_ = 2; }
        {
            char b[128];
            snprintf(b, sizeof(b), "audio: mp3 format rate=%d ch=%d enc=%d encBytes=%d primeBytes=%zu", rate_, channels_, enc_, encBytes_, doneBytes);
            bootLog(b);
        }
        {
            int ns = (int)(doneBytes / (size_t)std::max(1, encBytes_));
            pending_.resize((size_t)ns);
            if (ns > 0) convertRaw(scratch, ns, pending_.data());
        }
        // Duration via a throwaway handle: scanning the playback handle
        // breaks subsequent reads, and its xing-derived length is wrong on
        // tagged files.
        off_t len = mpg123_length(h_);
        {
            int e2 = 0;
            if (mpg123_handle* th = mpg123_new(nullptr, &e2)) {
                if (mpg123_open(th, path.c_str()) == MPG123_OK) {
                    mpg123_scan(th);
                    off_t slen = mpg123_length(th);
                    if (slen > 0) len = slen;
                }
                mpg123_delete(th);
            }
        }
        duration_ = (len > 0 && rate_ > 0) ? (double)len / (double)rate_ : 0;
        return true;
    }
    int sampleRate() const override { return rate_; }
    int channels() const override { return channels_; }
    double duration() const override { return duration_; }
    bool readPcm(int16_t* out, int maxFrames, int& framesRead) override {
        framesRead = 0;
        int cap = maxFrames * channels_;
        int filled = 0;
        while (filled < cap) {
            if (pendPos_ < pending_.size()) {
                size_t take = std::min(pending_.size() - pendPos_, (size_t)(cap - filled));
                memcpy(out + filled, pending_.data() + pendPos_, take * sizeof(int16_t));
                pendPos_ += take; filled += (int)take;
                if (pendPos_ >= pending_.size()) { pending_.clear(); pendPos_ = 0; }
                continue;
            }
            unsigned char raw[32768];
            int wantSamples = std::min(cap - filled, (int)(sizeof(raw) / (size_t)std::max(1, encBytes_)));
            size_t wantBytes = (size_t)wantSamples * (size_t)encBytes_;
            size_t doneBytes = 0;
            int rc = mpg123_read(h_, raw, wantBytes, &doneBytes);
            lastRc_ = rc;
            if (rc == MPG123_NEW_FORMAT) refreshFormat();
            int n = encBytes_ > 0 ? (int)(doneBytes / (size_t)encBytes_) : 0;
            if (n <= 0) {
                if (rc == MPG123_NEW_FORMAT && ++newFmtRetries_ < 8) continue;
                break;
            }
            newFmtRetries_ = 0;
            convertRaw(raw, n, out + filled);
            filled += n;
            if (rc == MPG123_DONE) break;
        }
        framesRead = channels_ > 0 ? filled / channels_ : 0;
        if (framesRead == 0 && !zeroLogged_) {
            zeroLogged_ = true;
            char b[160];
            snprintf(b, sizeof(b), "audio: mp3 read 0 frames rc=%d (%s) retries=%d",
                     lastRc_, mpg123_plain_strerror(lastRc_), newFmtRetries_);
            bootLog(b);
        }
        return framesRead > 0;
    }
    double seek(double sec) override {
        pending_.clear(); pendPos_ = 0;
        if (!h_) return 0;
        off_t frame = (off_t)(sec * rate_);
        off_t actual = mpg123_seek_frame(h_, frame, SEEK_SET);
        if (actual < 0) actual = frame;
        return rate_ > 0 ? (double)actual / (double)rate_ : sec;
    }
    void close() override {
        if (h_) { mpg123_delete(h_); h_ = nullptr; }
        pending_.clear(); pendPos_ = 0;
    }
private:
    void refreshFormat() {
        long rate = 0; int ch = 0, enc = 0;
        if (mpg123_getformat(h_, &rate, &ch, &enc) == MPG123_OK && rate > 0 && ch > 0) {
            rate_ = (int)rate; channels_ = ch; enc_ = enc;
            int eb = mpg123_encsize(enc);
            encBytes_ = eb > 0 ? eb : 2;
        }
    }
    static int16_t clamp16f(float v) {
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        return (int16_t)(v * 32767.0f);
    }
    void convertRaw(const unsigned char* raw, int samples, int16_t* out) {
        switch (enc_) {
            case MPG123_ENC_FLOAT_32:
                for (int i = 0; i < samples; i++) { float v; memcpy(&v, raw + (size_t)i * 4, 4); out[i] = clamp16f(v); }
                break;
            case MPG123_ENC_FLOAT_64:
                for (int i = 0; i < samples; i++) { double v; memcpy(&v, raw + (size_t)i * 8, 8); out[i] = clamp16f((float)v); }
                break;
            case MPG123_ENC_SIGNED_32:
                for (int i = 0; i < samples; i++) { int32_t v; memcpy(&v, raw + (size_t)i * 4, 4); out[i] = (int16_t)(v >> 16); }
                break;
            case MPG123_ENC_UNSIGNED_32:
                for (int i = 0; i < samples; i++) { uint32_t v; memcpy(&v, raw + (size_t)i * 4, 4); out[i] = (int16_t)(((int64_t)v - 2147483648LL) >> 16); }
                break;
            case MPG123_ENC_SIGNED_24:
                for (int i = 0; i < samples; i++) {
                    const unsigned char* p = raw + (size_t)i * 3;
                    int32_t v = p[0] | (p[1] << 8) | (p[2] << 16);
                    if (v & 0x800000) v |= ~0xFFFFFF;
                    out[i] = (int16_t)(v >> 8);
                }
                break;
            case MPG123_ENC_UNSIGNED_24:
                for (int i = 0; i < samples; i++) {
                    const unsigned char* p = raw + (size_t)i * 3;
                    int32_t v = (int32_t)(p[0] | (p[1] << 8) | (p[2] << 16)) - 8388608;
                    out[i] = (int16_t)(v >> 8);
                }
                break;
            case MPG123_ENC_UNSIGNED_16:
                for (int i = 0; i < samples; i++) { uint16_t v; memcpy(&v, raw + (size_t)i * 2, 2); out[i] = (int16_t)((int32_t)v - 32768); }
                break;
            case MPG123_ENC_SIGNED_8:
                for (int i = 0; i < samples; i++) out[i] = (int16_t)(((int8_t)raw[i]) << 8);
                break;
            case MPG123_ENC_UNSIGNED_8:
                for (int i = 0; i < samples; i++) out[i] = (int16_t)(((int)raw[i] - 128) << 8);
                break;
            default: // MPG123_ENC_SIGNED_16 and anything unexpected: raw s16
                memcpy(out, raw, (size_t)samples * 2);
                break;
        }
    }
    mpg123_handle* h_ = nullptr;
    int newFmtRetries_ = 0;
    int lastRc_ = 0;
    bool zeroLogged_ = false;
    int rate_ = 0, channels_ = 2, enc_ = MPG123_ENC_SIGNED_16, encBytes_ = 2;
    double duration_ = 0;
    std::vector<int16_t> pending_;
    size_t pendPos_ = 0;
};

bool probeMp3File(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    unsigned char b[3];
    bool ok = fread(b, 1, 3, f) == 3 && (memcmp(b, "ID3", 3) == 0 || (b[0] == 0xFF && (b[1] & 0xE0) == 0xE0));
    fclose(f);
    return ok;
}

std::unique_ptr<IAudioDecoder> createMp3Decoder() { return std::unique_ptr<IAudioDecoder>(new Mp3Decoder); }

} // namespace fx

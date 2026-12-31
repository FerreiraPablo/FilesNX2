#include "audio.h"
#include <SDL.h>
#include <mpg123.h>
#include <vorbis/vorbisfile.h>
#include <FLAC/stream_decoder.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

namespace fx {

// ================= shared tag helpers =================

static void appendUtf8(string& out, uint32_t cp) {
    if (cp < 0x80) out += (char)cp;
    else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
    else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
}

static string trimNul(string s) {
    while (!s.empty() && (s.back() == '\0' || s.back() == ' ')) s.pop_back();
    size_t b = 0;
    while (b < s.size() && s[b] == ' ') b++;
    return s.substr(b);
}

// Decode an ID3 text frame payload (first byte = encoding) to UTF-8.
static string decodeId3Text(const unsigned char* p, size_t len) {
    if (len < 1) return "";
    int enc = p[0];
    p++; len--;
    string out;
    if (enc == 3) { // UTF-8
        out.assign((const char*)p, len);
    } else if (enc == 0) { // Latin-1
        for (size_t i = 0; i < len; i++) appendUtf8(out, p[i]);
    } else { // 1 = UTF-16 with BOM, 2 = UTF-16BE
        bool le = false;
        if (enc == 1 && len >= 2 && p[0] == 0xFF && p[1] == 0xFE) { le = true; p += 2; len -= 2; }
        else if (enc == 1 && len >= 2 && p[0] == 0xFE && p[1] == 0xFF) { p += 2; len -= 2; }
        for (size_t i = 0; i + 1 < len; i += 2) {
            uint32_t cu = le ? (uint32_t)p[i] | ((uint32_t)p[i + 1] << 8)
                             : ((uint32_t)p[i] << 8) | (uint32_t)p[i + 1];
            if (cu == 0) break;
            if (cu >= 0xD800 && cu <= 0xDBFF && i + 3 < len) {
                uint32_t lo = le ? (uint32_t)p[i + 2] | ((uint32_t)p[i + 3] << 8)
                                 : ((uint32_t)p[i + 2] << 8) | (uint32_t)p[i + 3];
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    appendUtf8(out, 0x10000 + ((cu - 0xD800) << 10) + (lo - 0xDC00));
                    i += 2;
                    continue;
                }
            }
            appendUtf8(out, cu);
        }
    }
    return trimNul(out);
}

static uint32_t be32(const unsigned char* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

// FLAC PICTURE block payload -> cover image bytes.
static bool parseFlacPicture(const unsigned char* p, size_t len, vector<unsigned char>& cover) {
    if (len < 32) return false;
    size_t o = 4; // picture type
    auto takeLen = [&]() -> uint32_t { return be32(p + o); };
    (void)takeLen;
    o += 4; // mime length + data
    uint32_t mimeLen = be32(p + o - 4);
    o += mimeLen;
    if (o + 4 > len) return false;
    uint32_t descLen = be32(p + o); o += 4 + descLen;
    if (o + 16 > len) return false;
    o += 16; // width,height,depth,colors
    if (o + 4 > len) return false;
    uint32_t dataLen = be32(p + o); o += 4;
    if (dataLen == 0 || o + dataLen > len || dataLen > 4 * 1024 * 1024) return false;
    cover.assign(p + o, p + o + dataLen);
    return true;
}

// Vorbis comment payload (FLAC block / raw): fills title/artist/album/year.
static void parseVorbisComment(const unsigned char* p, size_t len, AudioMeta& meta) {
    auto rd32le = [&](size_t off) -> uint32_t {
        return (uint32_t)p[off] | ((uint32_t)p[off + 1] << 8) | ((uint32_t)p[off + 2] << 16) | ((uint32_t)p[off + 3] << 24);
    };
    if (len < 8) return;
    size_t o = 0;
    uint32_t vendorLen = rd32le(o); o += 4 + vendorLen;
    if (o + 4 > len) return;
    uint32_t count = rd32le(o); o += 4;
    for (uint32_t i = 0; i < count && o + 4 <= len; i++) {
        uint32_t slen = rd32le(o); o += 4;
        if (o + slen > len) break;
        string kv((const char*)p + o, slen);
        o += slen;
        size_t eq = kv.find('=');
        if (eq == string::npos) continue;
        string key = toLower(kv.substr(0, eq));
        string val = kv.substr(eq + 1);
        if (key == "title") meta.title = val;
        else if (key == "artist") meta.artist = val;
        else if (key == "album") meta.album = val;
        else if (key == "date" || key == "year") {
            meta.year = val.size() >= 4 ? val.substr(0, 4) : val;
        }
    }
}

static vector<unsigned char> base64Decode(const string& in) {
    static const string tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    vector<unsigned char> out;
    int val = 0, valb = -8;
    for (char c : in) {
        size_t idx = tbl.find(c);
        if (idx == string::npos) {
            if (c == '=') break;
            continue;
        }
        val = (val << 6) | (int)idx;
        valb += 6;
        if (valb >= 0) {
            out.push_back((unsigned char)((val >> valb) & 0xFF));
            val &= (1 << valb) - 1;
            valb -= 8;
        }
    }
    return out;
}

// ---- ID3v2 (MP3) ----
static bool parseId3(const string& path, AudioMeta& meta) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    unsigned char hdr[10];
    bool ok = false;
    if (fread(hdr, 1, 10, f) == 10 && memcmp(hdr, "ID3", 3) == 0) {
        int ver = hdr[3];
        uint32_t tagSize = ((uint32_t)(hdr[6] & 0x7F) << 21) | ((uint32_t)(hdr[7] & 0x7F) << 14) |
                           ((uint32_t)(hdr[8] & 0x7F) << 7) | (uint32_t)(hdr[9] & 0x7F);
        if (tagSize > 16 * 1024 * 1024) tagSize = 16 * 1024 * 1024;
        vector<unsigned char> tag(tagSize);
        if (fread(tag.data(), 1, tagSize, f) == tagSize) {
            ok = true;
            size_t o = 0;
            while (o + 10 <= tag.size()) {
                if (tag[o] == 0) break;
                char id[5] = {0};
                memcpy(id, &tag[o], 4);
                uint32_t fsize;
                size_t headerLen = 10;
                if (ver >= 4) {
                    fsize = ((uint32_t)(tag[o + 4] & 0x7F) << 21) | ((uint32_t)(tag[o + 5] & 0x7F) << 14) |
                            ((uint32_t)(tag[o + 6] & 0x7F) << 7) | (uint32_t)(tag[o + 7] & 0x7F);
                } else if (ver == 3) {
                    fsize = be32(&tag[o + 4]);
                } else if (ver == 2) {
                    fsize = ((uint32_t)tag[o + 3] << 16) | ((uint32_t)tag[o + 4] << 8) | tag[o + 5];
                    headerLen = 6;
                } else break;
                const unsigned char* pay = &tag[o + headerLen];
                size_t plen = std::min<size_t>(fsize, tag.size() - (o + headerLen));
                string sid(id);
                if (sid == "TIT2" || sid == "TT2") { if (meta.title.empty()) meta.title = decodeId3Text(pay, plen); }
                else if (sid == "TPE1" || sid == "TP1") { if (meta.artist.empty()) meta.artist = decodeId3Text(pay, plen); }
                else if (sid == "TALB" || sid == "TAL") { if (meta.album.empty()) meta.album = decodeId3Text(pay, plen); }
                else if (sid == "TYER" || sid == "TYE" || sid == "TDRC") {
                    if (meta.year.empty()) {
                        string y = decodeId3Text(pay, plen);
                        meta.year = y.size() >= 4 ? y.substr(0, 4) : y;
                    }
                } else if (sid == "APIC" && meta.cover.empty() && plen > 4) {
                    int enc = pay[0];
                    size_t q = 1;
                    // mime type (null-terminated; UTF-16 uses double-null)
                    while (q < plen && pay[q] != 0) q++;
                    q += (enc == 1 || enc == 2) ? 2 : 1;
                    if (q < plen) {
                        q++; // picture type
                        // description (terminated like mime)
                        if (enc == 1 || enc == 2) {
                            while (q + 1 < plen && !(pay[q] == 0 && pay[q + 1] == 0)) q += 2;
                            q += 2;
                        } else {
                            while (q < plen && pay[q] != 0) q++;
                            q += 1;
                        }
                        if (q < plen && plen - q <= 4 * 1024 * 1024)
                            meta.cover.assign(pay + q, pay + plen);
                    }
                }
                if (headerLen + fsize == 0) break;
                o += headerLen + fsize;
            }
        }
    }
    fclose(f);
    return ok;
}

// ---- FLAC metadata blocks (also yields streaminfo for the decoder) ----
struct FlacInfo {
    int rate = 0, channels = 0, bps = 0;
    long long totalSamples = 0;
};
static bool parseFlacMeta(const string& path, AudioMeta& meta, FlacInfo& info) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    bool ok = false;
    unsigned char magic[4];
    if (fread(magic, 1, 4, f) == 4 && memcmp(magic, "fLaC", 4) == 0) {
        ok = true;
        for (;;) {
            unsigned char bh[4];
            if (fread(bh, 1, 4, f) != 4) break;
            bool last = (bh[0] & 0x80) != 0;
            int type = bh[0] & 0x7F;
            uint32_t len = ((uint32_t)bh[1] << 16) | ((uint32_t)bh[2] << 8) | bh[3];
            if (type == 0 && len >= 18) {
                unsigned char si[18];
                if (fread(si, 1, 18, f) == 18) {
                    info.rate = ((int)si[10] << 12) | ((int)si[11] << 4) | (si[12] >> 4);
                    info.channels = ((si[12] >> 1) & 7) + 1;
                    info.bps = (((si[12] & 1) << 4) | (si[13] >> 4)) + 1;
                    info.totalSamples = ((long long)(si[13] & 0xF) << 32) | ((long long)si[14] << 24) |
                                        ((long long)si[15] << 16) | ((long long)si[16] << 8) | si[17];
                }
                if (len > 18) fseek(f, (long)(len - 18), SEEK_CUR);
            } else if (type == 4) {
                vector<unsigned char> buf(len);
                if (fread(buf.data(), 1, len, f) == len) parseVorbisComment(buf.data(), len, meta);
            } else if (type == 6) {
                vector<unsigned char> buf(len);
                if (fread(buf.data(), 1, len, f) == len && meta.cover.empty())
                    parseFlacPicture(buf.data(), len, meta.cover);
            } else {
                if (fseek(f, (long)len, SEEK_CUR) != 0) break;
            }
            if (last) break;
        }
    }
    fclose(f);
    return ok;
}

// ================= decoders =================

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

class OggDecoder : public IAudioDecoder {
public:
    bool open(const string& path, string& err) override {
        if (ov_fopen(path.c_str(), &vf_) != 0) { err = "Could not open OGG"; return false; }
        vorbis_info* vi = ov_info(&vf_, -1);
        if (vi) { rate_ = (int)vi->rate; channels_ = (int)vi->channels; }
        double tot = ov_time_total(&vf_, -1);
        duration_ = tot > 0 ? tot : 0;
        bool okFmt = rate_ > 0 && channels_ > 0;
        if (vorbis_comment* vc = ov_comment(&vf_, -1)) {
            for (int i = 0; i < vc->comments; i++) {
                string kv(vc->user_comments[i], vc->comment_lengths[i]);
                size_t eq = kv.find('=');
                if (eq == string::npos) continue;
                string key = toLower(kv.substr(0, eq));
                string val = kv.substr(eq + 1);
                if (key == "title") meta_.title = val;
                else if (key == "artist") meta_.artist = val;
                else if (key == "album") meta_.album = val;
                else if (key == "date" || key == "year") meta_.year = val.size() >= 4 ? val.substr(0, 4) : val;
                else if (key == "metadata_block_picture" && meta_.cover.empty()) {
                    vector<unsigned char> raw = base64Decode(val);
                    if (!raw.empty()) parseFlacPicture(raw.data(), raw.size(), meta_.cover);
                }
            }
        }
        if (!okFmt) { ov_clear(&vf_); return false; }
        return true;
    }
    int sampleRate() const override { return rate_; }
    int channels() const override { return channels_; }
    double duration() const override { return duration_; }
    bool readPcm(int16_t* out, int maxFrames, int& framesRead) override {
        framesRead = 0;
        int want = maxFrames * channels_ * 2;
        int filled = 0;
        int guard = 0;
        while (filled < want && guard++ < 64) {
            long r = ov_read(&vf_, (char*)out + filled * 2, (want - filled) * 2, 0, 2, 1, nullptr);
            if (r == 0) break;       // EOF
            if (r < 0) continue;     // recoverable hole/error: keep reading
            filled += (int)r / 2;
        }
        framesRead = channels_ > 0 ? filled / channels_ : 0;
        return framesRead > 0;
    }
    double seek(double sec) override {
        double a = ov_time_seek(&vf_, sec);
        return a < 0 ? sec : a;
    }
    void close() override { ov_clear(&vf_); }
private:
    OggVorbis_File vf_{};
    int rate_ = 0, channels_ = 2;
    double duration_ = 0;
};

class FlacDecoder : public IAudioDecoder {
public:
    bool open(const string& path, string& err) override {
        FlacInfo info;
        parseFlacMeta(path, meta_, info);
        rate_ = info.rate; channels_ = info.channels; bps_ = info.bps;
        if (info.totalSamples > 0 && rate_ > 0) duration_ = (double)info.totalSamples / (double)rate_;
        f_ = fopen(path.c_str(), "rb");
        if (!f_) { err = "Could not open FLAC"; return false; }
        dec_ = FLAC__stream_decoder_new();
        if (!dec_) { err = "FLAC decoder init failed"; close(); return false; }
        // (no metadata callbacks registered: tags are parsed separately)
        if (FLAC__stream_decoder_init_stream(dec_, readCb, seekCb, tellCb, lengthCb, eofCb, writeCb, nullptr, errorCb, this) != FLAC__STREAM_DECODER_INIT_STATUS_OK) {
            err = "FLAC decoder init failed";
            close();
            return false;
        }
        if (!FLAC__stream_decoder_process_until_end_of_metadata(dec_)) {
            err = "Could not read FLAC stream";
            bootLog("audio: flac metadata processing failed");
            close();
            return false;
        }
        {
            char b[128];
            snprintf(b, sizeof(b), "audio: flac open rate=%d ch=%d bps=%d totalSamples=%lld state=%d",
                     rate_, channels_, bps_, (long long)info.totalSamples,
                     (int)FLAC__stream_decoder_get_state(dec_));
            bootLog(b);
        }
        if (duration_ <= 0 && rate_ > 0) {
            // STREAMINFO total can be 0 in some files: probe the end position.
            if (FLAC__stream_decoder_seek_absolute(dec_, (FLAC__uint64)-1)) {
                FLAC__uint64 pos = 0;
                if (FLAC__stream_decoder_get_decode_position(dec_, &pos) && pos > 0)
                    duration_ = (double)pos / (double)rate_;
            }
            FLAC__stream_decoder_flush(dec_);
            FLAC__stream_decoder_seek_absolute(dec_, 0);
            eos_ = false;
        }
        return rate_ > 0 && channels_ > 0;
    }
    int sampleRate() const override { return rate_; }
    int channels() const override { return channels_; }
    double duration() const override { return duration_; }
    bool readPcm(int16_t* out, int maxFrames, int& framesRead) override {
        framesRead = 0;
        int cap = maxFrames * channels_;
        // Decode ahead until the pending buffer covers this request (the
        // write callback aborts past a cap, which just pauses decoding
        // until the next readPcm resumes it), or the stream ends.
        while ((int)pend_.size() - (int)pendPos_ < cap && !eos_) {
            size_t before = pend_.size();
            bool okc = FLAC__stream_decoder_process_until_end_of_stream(dec_);
            if (FLAC__stream_decoder_get_state(dec_) == FLAC__STREAM_DECODER_END_OF_STREAM) eos_ = true;
            if (!okc && !eos_) {
                char b[96];
                snprintf(b, sizeof(b), "audio: flac decode-until-end false state=%d writes=%d pend=%zu",
                         (int)FLAC__stream_decoder_get_state(dec_), writeCalls_, pend_.size());
                bootLog(b);
            }
            if (pend_.size() == before) break; // no progress (cap abort or error)
        }
        int avail = (int)pend_.size() - (int)pendPos_;
        if (avail <= 0 && !eosLogged_) {
            eosLogged_ = true;
            char b[128];
            snprintf(b, sizeof(b), "audio: flac read produced 0 frames state=%d eos=%d",
                     (int)FLAC__stream_decoder_get_state(dec_), eos_ ? 1 : 0);
            bootLog(b);
        }
        int take = std::min(avail, cap);
        if (take > 0) memcpy(out, pend_.data() + pendPos_, (size_t)take * sizeof(int16_t));
        pendPos_ += (size_t)take;
        if (pendPos_ >= pend_.size()) { pend_.clear(); pendPos_ = 0; }
        framesRead = channels_ > 0 ? take / channels_ : 0;
        return framesRead > 0;
    }
    double seek(double sec) override {
        pend_.clear(); pendPos_ = 0; eos_ = false;
        long long frame = (long long)(sec * rate_);
        if (frame < 0) frame = 0;
        FLAC__stream_decoder_flush(dec_);
        if (!FLAC__stream_decoder_seek_absolute(dec_, (FLAC__uint64)frame)) return sec;
        return rate_ > 0 ? (double)frame / (double)rate_ : sec;
    }
    void close() override {
        if (dec_) { FLAC__stream_decoder_delete(dec_); dec_ = nullptr; }
        if (f_) { fclose(f_); f_ = nullptr; }
        pend_.clear(); pendPos_ = 0;
    }
private:
    int16_t conv(int32_t v) const {
        int shift = bps_ - 16;
        int32_t s = shift > 0 ? (v >> shift) : (v << (-shift));
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        return (int16_t)s;
    }
    static FLAC__StreamDecoderReadStatus readCb(const FLAC__StreamDecoder*, FLAC__byte buffer[], size_t* bytes, void* client) {
        auto* d = (FlacDecoder*)client;
        size_t r = fread(buffer, 1, *bytes, d->f_);
        *bytes = r;
        return r == 0 ? (feof(d->f_) ? FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM : FLAC__STREAM_DECODER_READ_STATUS_ABORT) : FLAC__STREAM_DECODER_READ_STATUS_CONTINUE;
    }
    static FLAC__StreamDecoderSeekStatus seekCb(const FLAC__StreamDecoder*, FLAC__uint64 offset, void* client) {
        auto* d = (FlacDecoder*)client;
        return fseek(d->f_, (long)offset, SEEK_SET) == 0 ? FLAC__STREAM_DECODER_SEEK_STATUS_OK : FLAC__STREAM_DECODER_SEEK_STATUS_ERROR;
    }
    static FLAC__StreamDecoderTellStatus tellCb(const FLAC__StreamDecoder*, FLAC__uint64* offset, void* client) {
        auto* d = (FlacDecoder*)client;
        long p = ftell(d->f_);
        if (p < 0) return FLAC__STREAM_DECODER_TELL_STATUS_ERROR;
        *offset = (FLAC__uint64)p;
        return FLAC__STREAM_DECODER_TELL_STATUS_OK;
    }
    static FLAC__StreamDecoderLengthStatus lengthCb(const FLAC__StreamDecoder*, FLAC__uint64* length, void* client) {
        auto* d = (FlacDecoder*)client;
        long cur = ftell(d->f_);
        if (fseek(d->f_, 0, SEEK_END) != 0) return FLAC__STREAM_DECODER_LENGTH_STATUS_ERROR;
        long end = ftell(d->f_);
        fseek(d->f_, cur, SEEK_SET);
        *length = end > 0 ? (FLAC__uint64)end : 0;
        return FLAC__STREAM_DECODER_LENGTH_STATUS_OK;
    }
    static FLAC__bool eofCb(const FLAC__StreamDecoder*, void* client) {
        return feof(((FlacDecoder*)client)->f_) != 0;
    }
    static FLAC__StreamDecoderWriteStatus writeCb(const FLAC__StreamDecoder*, const FLAC__Frame* frame, const int32_t* const buffer[], void* client) {
        auto* d = (FlacDecoder*)client;
        if (!frame || !buffer) return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
        if (++d->writeCalls_ == 1) {
            char b[96];
            snprintf(b, sizeof(b), "audio: flac first write blocksize=%u ch=%d", frame->header.blocksize, frame->header.channels);
            bootLog(b);
        }
        // Pause decoding when the pending buffer is well ahead of playback.
        if (d->pend_.size() - d->pendPos_ > 1u << 20) return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
        // deinterleave to s16 (decoder delivers planar per-channel buffers)
        size_t frames = frame->header.blocksize;
        size_t need = frames * (size_t)d->channels_;
        size_t base = d->pend_.size();
        d->pend_.resize(base + need);
        for (size_t i = 0; i < frames; i++)
            for (int ch = 0; ch < d->channels_; ch++)
                d->pend_[base + (size_t)i * d->channels_ + ch] = d->conv(buffer[ch][i]);
        return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
    }
    static void errorCb(const FLAC__StreamDecoder*, FLAC__StreamDecoderErrorStatus, void*) {}
    FILE* f_ = nullptr;
    FLAC__StreamDecoder* dec_ = nullptr;
    int rate_ = 0, channels_ = 2, bps_ = 16;
    double duration_ = 0;
    bool eos_ = false;
    bool eosLogged_ = false;
    int writeCalls_ = 0;
    std::vector<int16_t> pend_;
    size_t pendPos_ = 0;
};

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

// ================= factory registry (magic-byte probes) =================

static bool probeMagic(const char* path, const unsigned char* magic, size_t mlen, size_t off = 0) {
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
static bool probeMp3(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    unsigned char b[3];
    bool ok = fread(b, 1, 3, f) == 3 && (memcmp(b, "ID3", 3) == 0 || (b[0] == 0xFF && (b[1] & 0xE0) == 0xE0));
    fclose(f);
    return ok;
}
static bool probeOgg(const char* path) { return probeMagic(path, (const unsigned char*)"OggS", 4); }
static bool probeFlac(const char* path) { return probeMagic(path, (const unsigned char*)"fLaC", 4); }
static bool probeWav(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    unsigned char b[12];
    bool ok = fread(b, 1, 12, f) == 12 && memcmp(b, "RIFF", 4) == 0 && memcmp(b + 8, "WAVE", 4) == 0;
    fclose(f);
    return ok;
}

struct DecoderFactory {
    const char* id;
    bool (*probe)(const char* path);
    IAudioDecoder* (*create)();
};
static const DecoderFactory kDecoderFactories[] = {
    {"flac", probeFlac, []() -> IAudioDecoder* { return new FlacDecoder; }},
    {"ogg", probeOgg, []() -> IAudioDecoder* { return new OggDecoder; }},
    {"wav", probeWav, []() -> IAudioDecoder* { return new WavDecoder; }},
    {"mp3", probeMp3, []() -> IAudioDecoder* { return new Mp3Decoder; }},
};

std::unique_ptr<IAudioDecoder> createAudioDecoder(const string& path) {
    for (auto& fct : kDecoderFactories)
        if (fct.probe(path.c_str())) return std::unique_ptr<IAudioDecoder>(fct.create());
    return nullptr;
}

bool audioIsSupportedFile(const string& path) {
    for (auto& fct : kDecoderFactories)
        if (fct.probe(path.c_str())) return true;
    return false;
}

// ================= playback engine =================

struct AudioEngine {
    SDL_AudioDeviceID dev = 0;
    int rate = 0, channels = 0;
    std::unique_ptr<IAudioDecoder> dec;
    AudioMeta meta;
    double duration = 0;
    std::thread th;
    std::mutex m;
    std::condition_variable cv;
    std::atomic<bool> quit{false}, paused{true}, seekPending{false}, finished{false};
    std::atomic<float> volume{1.0f};
    std::atomic<long long> fedFrames{0};
    double seekSec = 0;
    bool loaded = false;
    bool sdlReady = false;
};
static AudioEngine& eng() { static AudioEngine e; return e; }

static void engineLoop() {
    AudioEngine& e = eng();
    vector<int16_t> buf(16384);
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(e.m);
            e.cv.wait(lk, [&] { return e.quit.load() || e.seekPending.load() || (e.dec && !e.paused.load()); });
        }
        if (e.quit.load()) return;
        if (e.seekPending.load()) {
            double actual = e.dec ? e.dec->seek(e.seekSec) : e.seekSec;
            if (e.dev) SDL_ClearQueuedAudio(e.dev);
            e.fedFrames.store((long long)(actual * e.rate));
            e.seekPending.store(false);
            e.finished.store(false);
            continue;
        }
        if (!e.dec || e.paused.load()) continue;
        int frames = 0;
        bool ok = e.dec->readPcm(buf.data(), 4096, frames);
        if (!ok || frames <= 0) {
            // Decoder EOF: wait for the queued audio to drain before
            // reporting finished (else progress stalls ~1s short and
            // auto-advance cuts the tail).
            if (e.dev && SDL_GetQueuedAudioSize(e.dev) > 0 && !e.quit.load() && !e.seekPending.load()) {
                SDL_Delay(20);
                continue;
            }
            e.finished.store(true);
            e.paused.store(true);
            continue;
        }
        // Pace: don't let the device queue grow past ~1 second.
        while (!e.quit.load() && !e.seekPending.load() && !e.paused.load() && e.dev &&
               SDL_GetQueuedAudioSize(e.dev) > (Uint32)(e.rate * e.channels * 2))
            SDL_Delay(15);
        if (e.quit.load()) return;
        if (e.seekPending.load() || e.paused.load() || !e.dec) continue;
        float vol = e.volume.load();
        if (vol != 1.0f) {
            int total = frames * e.channels;
            for (int i = 0; i < total; i++) {
                int v = (int)(buf[i] * vol);
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                buf[i] = (int16_t)v;
            }
        }
        if (e.dev && SDL_QueueAudio(e.dev, buf.data(), (Uint32)(frames * e.channels * 2)) == 0)
            e.fedFrames.fetch_add(frames);
    }
}

static void engineStopThread() {
    AudioEngine& e = eng();
    if (e.th.joinable()) {
        e.quit.store(true);
        e.cv.notify_all();
        e.th.join();
    }
    e.quit.store(false);
}

bool audioEngineInit(string& err) {
    AudioEngine& e = eng();
    if (e.sdlReady) return true;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        err = string("Audio init failed: ") + SDL_GetError();
        return false;
    }
    e.sdlReady = true;
    return true;
}

bool audioLoad(const string& path, bool autoplay, string& err) {
    AudioEngine& e = eng();
    if (!audioEngineInit(err)) return false;
    audioStop();
    auto dec = createAudioDecoder(path);
    if (!dec) { err = "Unsupported audio format"; return false; }
    if (!dec->open(path, err) || dec->sampleRate() <= 0 || dec->channels() <= 0) {
        if (err.empty()) err = "Could not open audio file";
        return false;
    }
    SDL_AudioSpec want{}, got{};
    want.freq = dec->sampleRate();
    want.format = AUDIO_S16SYS;
    want.channels = (Uint8)dec->channels();
    want.samples = 1024;
    want.callback = nullptr;
    e.dev = SDL_OpenAudioDevice(nullptr, 0, &want, &got, 0);
    if (!e.dev) {
        err = string("Audio device open failed: ") + SDL_GetError();
        dec->close();
        return false;
    }
    e.rate = got.freq;
    e.channels = got.channels;
    e.dec = std::move(dec);
    e.meta = e.dec->meta();
    e.duration = e.dec->duration();
    e.fedFrames.store(0);
    e.finished.store(false);
    e.seekPending.store(false);
    e.paused.store(!autoplay);
    e.quit.store(false);
    e.loaded = true;
    {
        char b[128];
        snprintf(b, sizeof(b), "audio: loaded rate=%d ch=%d dur=%.1fs title=%.40s", e.rate, e.channels, e.duration, e.meta.title.c_str());
        bootLog(b);
    }
    e.th = std::thread(engineLoop);
    SDL_PauseAudioDevice(e.dev, autoplay ? 0 : 1);
    return true;
}

void audioPlay() {
    AudioEngine& e = eng();
    if (!e.loaded || !e.dec) return;
    if (e.finished.load()) { audioSeek(0); }
    e.paused.store(false);
    if (e.dev) SDL_PauseAudioDevice(e.dev, 0);
    e.cv.notify_all();
}
void audioPause() {
    AudioEngine& e = eng();
    e.paused.store(true);
    if (e.dev) SDL_PauseAudioDevice(e.dev, 1);
}
void audioTogglePlay() {
    AudioEngine& e = eng();
    if (!e.loaded || !e.dec) return;
    if (e.paused.load() || e.finished.load()) audioPlay();
    else audioPause();
}
bool audioIsPlaying() {
    AudioEngine& e = eng();
    return e.loaded && e.dec && !e.paused.load() && !e.finished.load();
}
void audioSeek(double sec) {
    AudioEngine& e = eng();
    if (!e.loaded || !e.dec) return;
    if (sec < 0) sec = 0;
    if (e.duration > 0 && sec > e.duration) sec = e.duration;
    {
        std::lock_guard<std::mutex> lk(e.m);
        e.seekSec = sec;
    }
    if (e.finished.load()) { // seeking out of the ended state resumes play
        e.finished.store(false);
        e.paused.store(false);
        if (e.dev) SDL_PauseAudioDevice(e.dev, 0);
    }
    e.seekPending.store(true);
    e.cv.notify_all();
}
void audioSetVolume(float frac) {
    AudioEngine& e = eng();
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    e.volume.store(frac); // applied to samples in the decode loop (SDL2 has no device volume API)
}

double audioPosition() {
    AudioEngine& e = eng();
    if (!e.loaded || e.rate <= 0) return 0;
    long long queued = 0;
    if (e.dev && e.channels > 0) queued = SDL_GetQueuedAudioSize(e.dev) / (e.channels * 2);
    long long f = e.fedFrames.load() - queued;
    if (f < 0) f = 0;
    double s = (double)f / (double)e.rate;
    if (e.duration > 0 && s > e.duration) s = e.duration;
    return s;
}
double audioDuration() { return eng().duration; }
bool audioConsumeFinished() { return eng().finished.exchange(false); }
const AudioMeta& audioCurrentMeta() { return eng().meta; }

void audioStop() {
    AudioEngine& e = eng();
    engineStopThread();
    if (e.dec) { e.dec->close(); e.dec.reset(); }
    if (e.dev) { SDL_CloseAudioDevice(e.dev); e.dev = 0; }
    e.loaded = false;
    e.duration = 0;
    e.fedFrames.store(0);
    e.finished.store(false);
    e.meta = AudioMeta{};
}

void audioShutdown() {
    audioStop();
    AudioEngine& e = eng();
    if (e.sdlReady) { SDL_QuitSubSystem(SDL_INIT_AUDIO); e.sdlReady = false; }
}

} // namespace fx

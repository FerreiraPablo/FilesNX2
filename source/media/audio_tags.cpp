#include "audio_internal.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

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
bool parseFlacPicture(const unsigned char* p, size_t len, vector<unsigned char>& cover) {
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

vector<unsigned char> base64Decode(const string& in) {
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
bool parseId3(const string& path, AudioMeta& meta) {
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
bool parseFlacMeta(const string& path, AudioMeta& meta, FlacInfo& info) {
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

} // namespace fx

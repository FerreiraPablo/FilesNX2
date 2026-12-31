#include "core.h"
#include "i18n.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <dirent.h>
#include <mutex>
#include <unistd.h>

namespace fx {

// ---------------- SHA-256 ----------------
static const uint32_t kK[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};
#define ROD(x,n) (((x)>>(n))|((x)<<(32-(n))))
static void shaBlock(uint32_t h[8], const uint8_t* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i*4]<<24)|((uint32_t)p[i*4+1]<<16)|((uint32_t)p[i*4+2]<<8)|p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROD(w[i-15],7)^ROD(w[i-15],18)^(w[i-15]>>3);
        uint32_t s1 = ROD(w[i-2],17)^ROD(w[i-2],19)^(w[i-2]>>10);
        w[i] = w[i-16]+s0+w[i-7]+s1;
    }
    uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ROD(e,6)^ROD(e,11)^ROD(e,25);
        uint32_t ch = (e&f)^(~e&g);
        uint32_t t1 = hh+S1+ch+kK[i]+w[i];
        uint32_t S0 = ROD(a,2)^ROD(a,13)^ROD(a,22);
        uint32_t mj = S0+((a&b)^(a&c)^(b&c));
        hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+mj;
    }
    h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=hh;
}
#undef ROD
void Sha256::init() {
    h[0]=0x6a09e667;h[1]=0xbb67ae85;h[2]=0x3c6ef372;h[3]=0xa54ff53a;
    h[4]=0x510e527f;h[5]=0x9b05688c;h[6]=0x1f83d9ab;h[7]=0x5be0cd19;
    len = 0; bufLen = 0;
}
void Sha256::update(const void* data, size_t n) {
    const uint8_t* p = (const uint8_t*)data;
    len += n;
    while (n) {
        size_t take = 64 - bufLen; if (take > n) take = n;
        memcpy(buf + bufLen, p, take); bufLen += take; p += take; n -= take;
        if (bufLen == 64) { shaBlock(h, buf); bufLen = 0; }
    }
}
void Sha256::finish(uint8_t out[32]) {
    uint64_t bits = len * 8;
    uint8_t pad = 0x80; update(&pad, 1); // careful: update() bumps len; use raw instead below
    // NOTE: the update above changed len accounting; recompute padding manually:
    // Simpler path: we already appended 0x80 via update (len now wrong by +1 temp).
    // Adjust: bits were precomputed, fine.
    uint8_t zero = 0;
    while (bufLen != 56) {
        // feed zero without len confusion: use update (len irrelevant now)
        size_t before = bufLen;
        update(&zero, 1);
        if (bufLen == before) break;
    }
    uint8_t lb[8];
    for (int i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (56 - i*8));
    // append length bytes raw
    for (int i = 0; i < 8; i++) { buf[bufLen++] = lb[i]; if (bufLen == 64) { shaBlock(h, buf); bufLen = 0; } }
    for (int i = 0; i < 8; i++) { out[i*4]=(uint8_t)(h[i]>>24); out[i*4+1]=(uint8_t)(h[i]>>16); out[i*4+2]=(uint8_t)(h[i]>>8); out[i*4+3]=(uint8_t)h[i]; }
}
void sha256Of(const void* data, size_t n, uint8_t out[32]) {
    Sha256 s; s.init(); if (n) s.update(data, n); s.finish(out);
}
string hexEncode(const uint8_t* data, size_t n) {
    static const char* H = "0123456789abcdef";
    string s; s.reserve(n*2);
    for (size_t i = 0; i < n; i++) { s += H[data[i]>>4]; s += H[data[i]&15]; }
    return s;
}
bool hexDecode(const string& hex, vector<uint8_t>& out) {
    out.clear();
    if (hex.size() % 2) return false;
    auto val = [](char c) -> int {
        if (c>='0'&&c<='9') return c-'0';
        if (c>='a'&&c<='f') return c-'a'+10;
        if (c>='A'&&c<='F') return c-'A'+10;
        return -1;
    };
    for (size_t i = 0; i < hex.size(); i += 2) {
        int a = val(hex[i]), b = val(hex[i+1]);
        if (a < 0 || b < 0) return false;
        out.push_back((uint8_t)((a<<4)|b));
    }
    return true;
}
void xorKeystream(const uint8_t key[32], const uint8_t* in, size_t n, uint8_t* out) {
    uint8_t block[32]; size_t done = 0; uint32_t ctr = 0;
    while (done < n) {
        Sha256 s; s.init(); s.update(key, 32);
        uint8_t cb[4] = {(uint8_t)(ctr>>24),(uint8_t)(ctr>>16),(uint8_t)(ctr>>8),(uint8_t)ctr};
        s.update(cb, 4); s.finish(block);
        size_t take = (n - done < 32) ? (n - done) : 32;
        for (size_t i = 0; i < take; i++) out[done+i] = in[done+i] ^ block[i];
        done += take; ctr++;
    }
}

} // namespace fx

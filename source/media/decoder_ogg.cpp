#include "audio_internal.h"
#include <vorbis/vorbisfile.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fx {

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

bool probeOggFile(const char* path) { return probeMagic(path, (const unsigned char*)"OggS", 4); }
std::unique_ptr<IAudioDecoder> createOggDecoder() { return std::unique_ptr<IAudioDecoder>(new OggDecoder); }

} // namespace fx

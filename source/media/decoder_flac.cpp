#include "audio_internal.h"
#include <FLAC/stream_decoder.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fx {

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

bool probeFlacFile(const char* path) { return probeMagic(path, (const unsigned char*)"fLaC", 4); }
std::unique_ptr<IAudioDecoder> createFlacDecoder() { return std::unique_ptr<IAudioDecoder>(new FlacDecoder); }

} // namespace fx

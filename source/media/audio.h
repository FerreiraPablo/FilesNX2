#pragma once
#include "core.h"
#include <memory>

namespace fx {

// ---- Track metadata (filled by decoders from embedded tags) ----
struct AudioMeta {
    string title, artist, album, year;
    vector<unsigned char> cover; // raw JPEG/PNG bytes (may be empty)
};

// ---- Decoder abstraction ----
// One implementation per format family. Factories are probed by magic bytes
// (not extension), so new formats register a factory + decoder class and the
// engine/UI never change.
class IAudioDecoder {
public:
    virtual ~IAudioDecoder() = default;
    // Opens the file, fills meta(). Returns false with err set on failure.
    virtual bool open(const string& path, string& err) = 0;
    virtual int sampleRate() const = 0;
    virtual int channels() const = 0;
    virtual double duration() const = 0; // seconds, <= 0 if unknown
    // Reads up to maxFrames interleaved s16 frames. Returns false at EOF.
    virtual bool readPcm(int16_t* out, int maxFrames, int& framesRead) = 0;
    // Seeks to a position in seconds; returns actual position reached.
    virtual double seek(double sec) = 0;
    virtual void close() = 0;
    const AudioMeta& meta() const { return meta_; }
protected:
    AudioMeta meta_;
};

// Creates a decoder for the file at path by probing its magic bytes, or
// nullptr when no registered decoder recognizes it.
std::unique_ptr<IAudioDecoder> createAudioDecoder(const string& path);
bool audioIsSupportedFile(const string& path); // probe only (no decode open)

// ---- Playback engine (single stream, decode thread -> SDL audio queue) ----
bool audioEngineInit(string& err);
bool audioLoad(const string& path, bool autoplay, string& err);
void audioPlay();
void audioPause();
void audioTogglePlay();
bool audioIsPlaying();
void audioSeek(double sec);
void audioSetVolume(float frac); // 0..1
double audioPosition();   // seconds (0 when nothing loaded)
double audioDuration();   // seconds (0 when unknown/nothing loaded)
bool audioConsumeFinished(); // true once when the track ended naturally
const AudioMeta& audioCurrentMeta();
void audioStop();    // stop + unload (thread joined, device closed)
void audioShutdown(); // audioStop + quit audio subsystem (app shutdown)

} // namespace fx

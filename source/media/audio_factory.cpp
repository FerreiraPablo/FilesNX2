#include "audio_internal.h"

// Decoder factory registry: probed by magic bytes (not extension).
// Adding a format = decoder TU (probe + create in audio_internal.h) + one row.

namespace fx {
namespace {

struct DecoderFactory {
    const char* id;
    bool (*probe)(const char* path);
    std::unique_ptr<IAudioDecoder> (*create)();
};

const DecoderFactory kDecoderFactories[] = {
    {"flac", probeFlacFile, createFlacDecoder},
    {"ogg", probeOggFile, createOggDecoder},
    {"wav", probeWavFile, createWavDecoder},
    {"mp3", probeMp3File, createMp3Decoder},
};

} // namespace

std::unique_ptr<IAudioDecoder> createAudioDecoder(const string& path) {
    for (auto& fct : kDecoderFactories)
        if (fct.probe(path.c_str())) return fct.create();
    return nullptr;
}

bool audioIsSupportedFile(const string& path) {
    for (auto& fct : kDecoderFactories)
        if (fct.probe(path.c_str())) return true;
    return false;
}

} // namespace fx

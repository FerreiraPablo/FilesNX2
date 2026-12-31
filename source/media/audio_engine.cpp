#include "audio.h"
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

namespace fx {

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

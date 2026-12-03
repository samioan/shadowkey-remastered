#include "audio/audio_engine.h"

// The XAudio2/COM backend below is Windows-only; everywhere else (the
// Vita port) uses the SDL2 mixer backend at the bottom of this file.
// The public interface is identical either way -- see audio_engine.h.
#ifdef _WIN32

#include <windows.h>

#include <xaudio2.h>

#include <cstdio>
#include <vector>

namespace sk {

struct AudioEngine::Impl {
    bool comInitialized = false;
    IXAudio2* engine = nullptr;
    IXAudio2MasteringVoice* mastering = nullptr;
    IXAudio2SourceVoice* musicVoice = nullptr;
    std::vector<IXAudio2SourceVoice*> sfxVoices;
    // Real Options-screen slider values, 0-100 (see the header). Both
    // start at full so audio behaves exactly as before until the player
    // actually moves a slider.
    int sfxVolumePercent = 100;
    int musicVolumePercent = 100;
    // M51: the real music-fade state machine (audio/sound_mixing.h) plus
    // the volume the last PlayMusic() asked for, which is what the fade
    // scales and what UnFadeMusic() restores to.
    MusicFade fade;
    int musicRequestedVolume = kDefaultSoundVolume;
    int musicCurrentVolume = kDefaultSoundVolume;
    int fadeAccumulatorMs = 0;

    void ApplyMusicGain() {
        if (!musicVoice) return;
        musicVoice->SetVolume(VoiceGain(musicVolumePercent, musicCurrentVolume));
    }

    IXAudio2SourceVoice* CreateVoiceFor(const Sound& sound) {
        WAVEFORMATEX fmt = {};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = static_cast<WORD>(sound.channels);
        fmt.nSamplesPerSec = static_cast<DWORD>(sound.sampleRate);
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = static_cast<WORD>(fmt.nChannels * fmt.wBitsPerSample / 8);
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
        IXAudio2SourceVoice* voice = nullptr;
        if (FAILED(engine->CreateSourceVoice(&voice, &fmt))) return nullptr;
        return voice;
    }
};

AudioEngine::AudioEngine() : impl_(new Impl()) {}

AudioEngine::~AudioEngine() {
    StopMusic();
    for (IXAudio2SourceVoice* v : impl_->sfxVoices) v->DestroyVoice();
    if (impl_->mastering) impl_->mastering->DestroyVoice();
    if (impl_->engine) impl_->engine->Release();
    if (impl_->comInitialized) CoUninitialize();
    delete impl_;
}

bool AudioEngine::Init() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // S_OK/S_FALSE: we hold a real COM reference, must CoUninitialize() to
    // balance it. RPC_E_CHANGED_MODE: COM was already initialized on this
    // thread under a different concurrency model by someone else -- we
    // hold no reference, must NOT call CoUninitialize() ourselves.
    impl_->comInitialized = (hr == S_OK || hr == S_FALSE);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        std::printf("AudioEngine: CoInitializeEx failed (0x%08lx)\n", static_cast<unsigned long>(hr));
        return false;
    }
    if (FAILED(XAudio2Create(&impl_->engine, 0, XAUDIO2_DEFAULT_PROCESSOR))) {
        std::printf("AudioEngine: XAudio2Create failed -- no audio device?\n");
        return false;
    }
    if (FAILED(impl_->engine->CreateMasteringVoice(&impl_->mastering))) {
        std::printf("AudioEngine: CreateMasteringVoice failed\n");
        return false;
    }
    return true;
}

void AudioEngine::PlaySfx(const Sound& sound, int volume, int repeats) {
    if (!impl_->engine || sound.empty() || repeats <= 0) return;
    // The engine's mix loop stops after eight playing voices, so a ninth
    // concurrent sound is inaudible. Reap finished voices first so the
    // cap counts what is actually sounding.
    Update();
    if (static_cast<int>(impl_->sfxVoices.size()) >= kMaxSimultaneousVoices) return;
    IXAudio2SourceVoice* voice = impl_->CreateVoiceFor(sound);
    if (!voice) return;
    XAUDIO2_BUFFER buf = {};
    buf.AudioBytes = static_cast<UINT32>(sound.samples.size() * sizeof(int16_t));
    buf.pAudioData = reinterpret_cast<const BYTE*>(sound.samples.data());
    buf.Flags = XAUDIO2_END_OF_STREAM;
    // A repeat count, not a loop flag -- the real queue writes it into
    // the sound object's own `repeats` byte. 255 means "until something
    // stops it", which is how both the music path and an entity-attached
    // ambient arm themselves.
    if (repeats >= kRepeatForever) {
        buf.LoopCount = XAUDIO2_LOOP_INFINITE;
    } else if (repeats > 1) {
        buf.LoopCount = static_cast<UINT32>(repeats - 1);
    }
    voice->SubmitSourceBuffer(&buf);
    voice->SetVolume(VoiceGain(impl_->sfxVolumePercent, volume));
    voice->Start();
    impl_->sfxVoices.push_back(voice);
}

void AudioEngine::PlayMusic(const Sound& sound, int volume, int repeats) {
    if (!impl_->engine || sound.empty()) return;
    StopMusic();
    IXAudio2SourceVoice* voice = impl_->CreateVoiceFor(sound);
    if (!voice) return;
    XAUDIO2_BUFFER buf = {};
    buf.AudioBytes = static_cast<UINT32>(sound.samples.size() * sizeof(int16_t));
    buf.pAudioData = reinterpret_cast<const BYTE*>(sound.samples.data());
    if (repeats >= kRepeatForever) {
        buf.LoopCount = XAUDIO2_LOOP_INFINITE;
    } else if (repeats > 1) {
        buf.LoopCount = static_cast<UINT32>(repeats - 1);
    }
    voice->SubmitSourceBuffer(&buf);
    impl_->musicRequestedVolume = volume;
    impl_->musicCurrentVolume = volume;
    impl_->fade.Reset();
    impl_->musicVoice = voice;
    impl_->ApplyMusicGain();
    voice->Start();
}

void AudioEngine::FadeMusic() { impl_->fade.Fade(impl_->musicCurrentVolume); }

void AudioEngine::UnFadeMusic() { impl_->fade.UnFade(); }

bool AudioEngine::musicFading() const {
    return impl_->fade.fadingOut() || impl_->fade.fadingIn();
}

void AudioEngine::TickMusicFade(int deltaMs) {
    if (!impl_->fade.fadingOut() && !impl_->fade.fadingIn()) return;
    // One step per mixing buffer in the original. This port advances by
    // however many buffer-times have elapsed, so the fade takes the same
    // wall-clock time it does on the device regardless of frame rate.
    constexpr int kBufferMs = kMixBufferSamples * 1000 / kSampleRateHz;  // 32
    impl_->fadeAccumulatorMs += deltaMs;
    while (impl_->fadeAccumulatorMs >= kBufferMs) {
        impl_->fadeAccumulatorMs -= kBufferMs;
        impl_->musicCurrentVolume = impl_->fade.Step(impl_->musicCurrentVolume);
        if (!impl_->fade.fadingOut() && !impl_->fade.fadingIn()) break;
    }
    impl_->ApplyMusicGain();
}

void AudioEngine::SetSfxVolumePercent(int percent) {
    impl_->sfxVolumePercent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
}

void AudioEngine::SetMusicVolumePercent(int percent) {
    impl_->musicVolumePercent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
    // Re-gain an already-looping track so a music slider is audible while
    // it's being dragged, not only on the next PlayMusic().
    impl_->ApplyMusicGain();
}

int AudioEngine::sfxVolumePercent() const { return impl_->sfxVolumePercent; }
int AudioEngine::musicVolumePercent() const { return impl_->musicVolumePercent; }

void AudioEngine::StopMusic() {
    if (!impl_->musicVoice) return;
    impl_->musicVoice->Stop();
    impl_->musicVoice->DestroyVoice();
    impl_->musicVoice = nullptr;
}

void AudioEngine::Update() {
    for (auto it = impl_->sfxVoices.begin(); it != impl_->sfxVoices.end();) {
        XAUDIO2_VOICE_STATE state;
        (*it)->GetState(&state);
        if (state.BuffersQueued == 0) {
            (*it)->DestroyVoice();
            it = impl_->sfxVoices.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace sk

#else  // !_WIN32 -- the SDL2 backend (Vita port)

// One SDL2 audio device, opened by Init(), pulls buffers from a callback
// that mixes every playing voice itself: same one-shot/looping/repeat
// semantics and the same kMaxSimultaneousVoices cap as the XAudio2 path,
// with per-voice linear resampling (the real sounds are 8 kHz, the device
// is whatever SDL gave us) and mono->stereo upmix. XAudio2 used to do all
// of that for free; here it is ~80 lines.

#include <SDL2/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace sk {

namespace {

// One playing voice. `sound` must outlive playback -- same contract as the
// XAudio2 path (every real Sound comes from sound_archive.h's decode
// cache, which lives for the whole session). `pos` is a fractional
// position in *source* frames; `repeats` is the engine's own repeat count
// (kRepeatForever = 255 loops until something stops it).
struct SdlVoice {
    const Sound* sound = nullptr;
    double pos = 0.0;
    float gain = 1.0f;
    int repeats = 1;
    bool done = false;
};

}  // namespace

struct AudioEngine::Impl {
    SDL_AudioDeviceID dev = 0;
    int outRate = 44100;
    int outChannels = 2;
    std::vector<SdlVoice> sfx;
    SdlVoice music;
    bool hasMusic = false;
    std::vector<int32_t> acc;  // mix accumulator, resized on the audio thread
    int sfxVolumePercent = 100;
    int musicVolumePercent = 100;
    MusicFade fade;
    int musicRequestedVolume = kDefaultSoundVolume;
    int musicCurrentVolume = kDefaultSoundVolume;
    int fadeAccumulatorMs = 0;

    void ApplyMusicGain() {
        // The music voice's gain is the pair of knobs the XAudio2 path fed
        // to SetVolume(): the music master slider and the fade's current
        // step, through the engine's own curve.
        music.gain = VoiceGain(musicVolumePercent, musicCurrentVolume);
    }

    // The audio callback runs on SDL's own thread; every mutation of the
    // voice lists goes through the device lock (no-op before Init(), when
    // there is no callback to race with yet).
    void Lock() {
        if (dev) SDL_LockAudioDevice(dev);
    }
    void Unlock() {
        if (dev) SDL_UnlockAudioDevice(dev);
    }

    static void SDLCALL MixTrampoline(void* userdata, Uint8* stream, int len) {
        static_cast<Impl*>(userdata)->Mix(stream, len);
    }

    void Mix(Uint8* stream, int len) {
        const int frames = len / (outChannels * 2);
        if (frames <= 0) return;
        acc.assign(static_cast<size_t>(frames) * outChannels, 0);

        auto mixVoice = [&](SdlVoice& v) {
            if (!v.sound || v.done) return;
            const Sound& s = *v.sound;
            const int ch = s.channels;
            const int total = static_cast<int>(s.samples.size() / static_cast<size_t>(ch));
            if (total <= 0) return;
            const double step = static_cast<double>(s.sampleRate) / outRate;
            for (int f = 0; f < frames && !v.done; ++f) {
                if (v.pos >= total) {
                    if (v.repeats >= kRepeatForever) {
                        v.pos -= total;
                    } else if (v.repeats > 1) {
                        --v.repeats;
                        v.pos = 0.0;
                    } else {
                        v.done = true;
                        break;
                    }
                }
                const int i0 = static_cast<int>(v.pos);
                const int i1 = (i0 + 1 < total) ? i0 + 1 : i0;
                const double t = v.pos - i0;
                const int16_t* a = &s.samples[static_cast<size_t>(i0) * ch];
                const int16_t* b = &s.samples[static_cast<size_t>(i1) * ch];
                int32_t* dst = &acc[static_cast<size_t>(f) * outChannels];
                for (int c = 0; c < outChannels; ++c) {
                    // Mono plays on every output channel; stereo keeps its
                    // own layout (an extra channel beyond the source takes
                    // the source's last one rather than dropping it).
                    const int sc = (ch == 1) ? 0 : (c < ch ? c : ch - 1);
                    const double sa = a[sc];
                    const double sb = b[sc];
                    dst[c] += static_cast<int32_t>((sa + (sb - sa) * t) * v.gain);
                }
                v.pos += step;
            }
        };

        for (SdlVoice& v : sfx) mixVoice(v);
        if (hasMusic) mixVoice(music);

        int16_t* out = reinterpret_cast<int16_t*>(stream);
        const size_t n = acc.size();
        for (size_t i = 0; i < n; ++i) {
            int32_t x = acc[i];
            if (x > 32767) x = 32767;
            if (x < -32768) x = -32768;
            out[i] = static_cast<int16_t>(x);
        }

        // Finished one-shots drop out here too, so a voice slot never
        // stays occupied past its last sample between Update() calls.
        sfx.erase(std::remove_if(sfx.begin(), sfx.end(),
                                 [](const SdlVoice& v) { return v.done; }),
                  sfx.end());
        if (hasMusic && music.done) {
            hasMusic = false;
            music = SdlVoice{};
        }
    }
};

AudioEngine::AudioEngine() : impl_(new Impl()) {}

AudioEngine::~AudioEngine() {
    if (impl_->dev) {
        SDL_CloseAudioDevice(impl_->dev);
        impl_->dev = 0;
    }
    delete impl_;
}

bool AudioEngine::Init() {
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        std::printf("AudioEngine: SDL audio init failed: %s\n", SDL_GetError());
        return false;
    }
    SDL_AudioSpec want{};
    SDL_AudioSpec have{};
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    want.callback = Impl::MixTrampoline;
    want.userdata = impl_;
    // The device starts paused; outRate/outChannels are read by the
    // callback, so they are set before unpausing below.
    impl_->dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have,
                                     SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (!impl_->dev) {
        std::printf("AudioEngine: SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
        return false;
    }
    impl_->outRate = have.freq;
    impl_->outChannels = have.channels;
    SDL_PauseAudioDevice(impl_->dev, 0);
    return true;
}

void AudioEngine::PlaySfx(const Sound& sound, int volume, int repeats) {
    if (!impl_->dev || sound.empty() || repeats <= 0) return;
    impl_->Lock();
    // Reap finished voices first so the engine's eight-voice cap counts
    // what is actually sounding (same order as the XAudio2 path).
    impl_->sfx.erase(std::remove_if(impl_->sfx.begin(), impl_->sfx.end(),
                                    [](const SdlVoice& v) { return v.done; }),
                     impl_->sfx.end());
    if (static_cast<int>(impl_->sfx.size()) < kMaxSimultaneousVoices) {
        SdlVoice v;
        v.sound = &sound;
        v.gain = VoiceGain(impl_->sfxVolumePercent, volume);
        v.repeats = repeats;
        impl_->sfx.push_back(v);
    }
    impl_->Unlock();
}

void AudioEngine::PlayMusic(const Sound& sound, int volume, int repeats) {
    if (!impl_->dev || sound.empty()) return;
    impl_->Lock();
    impl_->music = SdlVoice{};
    impl_->music.sound = &sound;
    impl_->music.repeats = repeats;
    impl_->musicRequestedVolume = volume;
    impl_->musicCurrentVolume = volume;
    impl_->fade.Reset();
    impl_->hasMusic = true;
    impl_->ApplyMusicGain();
    impl_->Unlock();
}

void AudioEngine::StopMusic() {
    impl_->Lock();
    impl_->hasMusic = false;
    impl_->music = SdlVoice{};
    impl_->Unlock();
}

void AudioEngine::FadeMusic() {
    impl_->Lock();
    impl_->fade.Fade(impl_->musicCurrentVolume);
    impl_->Unlock();
}

void AudioEngine::UnFadeMusic() {
    impl_->Lock();
    impl_->fade.UnFade();
    impl_->Unlock();
}

bool AudioEngine::musicFading() const {
    return impl_->fade.fadingOut() || impl_->fade.fadingIn();
}

void AudioEngine::TickMusicFade(int deltaMs) {
    if (!impl_->fade.fadingOut() && !impl_->fade.fadingIn()) return;
    // One step per mixing buffer in the original (see the XAudio2 path).
    constexpr int kBufferMs = kMixBufferSamples * 1000 / kSampleRateHz;  // 32
    impl_->Lock();
    impl_->fadeAccumulatorMs += deltaMs;
    while (impl_->fadeAccumulatorMs >= kBufferMs) {
        impl_->fadeAccumulatorMs -= kBufferMs;
        impl_->musicCurrentVolume = impl_->fade.Step(impl_->musicCurrentVolume);
        if (!impl_->fade.fadingOut() && !impl_->fade.fadingIn()) break;
    }
    impl_->ApplyMusicGain();
    impl_->Unlock();
}

void AudioEngine::SetSfxVolumePercent(int percent) {
    impl_->Lock();
    impl_->sfxVolumePercent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
    impl_->Unlock();
}

void AudioEngine::SetMusicVolumePercent(int percent) {
    impl_->Lock();
    impl_->musicVolumePercent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
    // Re-gain the already-playing track so the slider is audible while it
    // is being dragged, not only on the next PlayMusic().
    impl_->ApplyMusicGain();
    impl_->Unlock();
}

int AudioEngine::sfxVolumePercent() const { return impl_->sfxVolumePercent; }
int AudioEngine::musicVolumePercent() const { return impl_->musicVolumePercent; }

void AudioEngine::Update() {
    impl_->Lock();
    impl_->sfx.erase(std::remove_if(impl_->sfx.begin(), impl_->sfx.end(),
                                    [](const SdlVoice& v) { return v.done; }),
                     impl_->sfx.end());
    impl_->Unlock();
}

}  // namespace sk

#endif  // _WIN32

// SPDX-License-Identifier: GPL-3.0-or-later
// Linux audio output on SDL3 (PipeWire, PulseAudio or ALSA). It takes the place of audio_xaudio2.cpp and
// audio_devices.cpp, so it keeps their entry points: make_xaudio2_sink() is "the system sink" here.
#include <SDL3/SDL.h>

#include <nxrt/audio_sink.h>
#include <nxrt/config.h>
#include <nxrt/log.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>

namespace nxrt::audio {
namespace {

constexpr uint32_t kMaxQueuedFrames = 60 * 1024;   // beyond this write() drops (the XAudio2 sink's limit)

bool audio_ready() {
    static const bool ok = SDL_InitSubSystem(SDL_INIT_AUDIO);
    return ok;
}

std::wstring widen(const char* s) {
    std::wstring out;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) out.push_back(static_cast<wchar_t>(*p));
    return out;
}

std::string lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// [audio] device: "default" (or empty), else the first playback device whose name contains the text.
SDL_AudioDeviceID pick_device(const std::string& want) {
    if (want.empty() || lower_ascii(want) == "default") return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    SDL_AudioDeviceID chosen = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    int n = 0;
    if (SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n)) {
        const std::string needle = lower_ascii(want);
        for (int i = 0; i < n; ++i) {
            const char* name = SDL_GetAudioDeviceName(ids[i]);
            if (name && lower_ascii(name).find(needle) != std::string::npos) {
                chosen = ids[i];
                break;
            }
        }
        SDL_free(ids);
    }
    if (chosen == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) NXLOG_W("audio", "sdl: [audio] device = %s matches no output device; using the default", want.c_str());
    return chosen;
}

class SdlSink final : public AudioSink {
public:
    ~SdlSink() override { close(); }

    bool open(uint32_t sample_rate, uint32_t channels) override {
        close();
        if (channels != 2 && channels != 6) {
            NXLOG_W("audio", "sdl: %u channels not supported (2 or 6)", channels);
            return false;
        }
        const SDL_AudioSpec spec{SDL_AUDIO_S16LE, static_cast<int>(channels), static_cast<int>(sample_rate)};
        const SDL_AudioDeviceID dev = pick_device(config_get_str("audio", "device", "default"));
        SDL_AudioStream* s = SDL_OpenAudioDeviceStream(dev, &spec, nullptr, nullptr);
        if (!s) {
            NXLOG_W("audio", "sdl: cannot open an output device (%s)", SDL_GetError());
            return false;
        }
        SDL_SetAudioStreamGain(s, effective_volume());
        SDL_ResumeAudioStreamDevice(s);
        std::lock_guard<std::mutex> lk(mu_);
        stream_ = s;
        channels_ = channels;
        rate_ = sample_rate;
        started_ = false;
        starved_ = false;
        played_ = 0;
        NXLOG_I("audio", "sdl: opened %u Hz, %u channels (%s)", sample_rate, channels, SDL_GetCurrentAudioDriver());
        return true;
    }

    void close() override {
        if (!stream_) return;
        NXLOG_I("audio", "%s", format_stats(name(), stats()).c_str());
        std::lock_guard<std::mutex> lk(mu_);
        SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
    }

    uint32_t write(const int16_t* pcm, uint32_t frames) override {
        written_ += frames;
        uint32_t accepted = 0;
        if (pcm && frames) {
            for (int ms = 0;; ++ms) {
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    if (!stream_) break;
                    const uint32_t q = queued_locked();
                    if (q + frames <= kMaxQueuedFrames) {
                        if (started_ && q == 0 && !starved_) ++underruns_;
                        starved_ = false;
                        const float volume = effective_volume();
                        SDL_SetAudioStreamGain(stream_, volume);
                        if (SDL_PutAudioStreamData(stream_, pcm, static_cast<int>(frames * channels_ * 2))) {
                            accepted = frames;
                            started_ = true;
                            const uint32_t now = q + frames;
                            peak_ = std::max(peak_, now);
                            played_ += frames;
                            if (q > 0 && played_ > rate_ / 2 + now) low_ = std::min(low_, q);
                        }
                        break;
                    }
                }
                if (ms >= 5) break;   // a full queue: wait a little before dropping the batch
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        accepted_ += accepted;
        dropped_ += frames - accepted;
        return accepted;
    }

    uint32_t queued_frames() override {
        std::lock_guard<std::mutex> lk(mu_);
        return stream_ ? queued_locked() : 0;
    }
    bool has_device_clock() const override { return true; }
    const char* name() const override { return "sdl"; }

    SinkStats stats() override {
        std::lock_guard<std::mutex> lk(mu_);
        SinkStats s;
        s.frames_written = written_;
        s.frames_accepted = accepted_;
        s.frames_dropped = dropped_;
        s.underruns = underruns_;
        s.queued_peak_frames = peak_;
        s.queued_peak = peak_ / 1024;
        s.queued_low_frames = low_ == 0xffffffffu ? 0 : low_;
        s.sample_rate = rate_;
        return s;
    }

private:
    uint32_t queued_locked() {
        const int bytes = SDL_GetAudioStreamQueued(stream_);
        return bytes > 0 && channels_ ? static_cast<uint32_t>(bytes) / (channels_ * 2) : 0;
    }

    std::mutex mu_;
    SDL_AudioStream* stream_ = nullptr;
    uint32_t channels_ = 0, rate_ = 48000;
    bool started_ = false, starved_ = false;
    uint64_t played_ = 0;
    std::atomic<uint64_t> written_{0}, accepted_{0}, dropped_{0};
    uint64_t underruns_ = 0;
    uint32_t peak_ = 0, low_ = 0xffffffffu;
};

}  // namespace

std::shared_ptr<AudioSink> make_xaudio2_sink() {
    if (!audio_ready()) {
        NXLOG_W("audio", "sdl: no audio subsystem (%s)", SDL_GetError());
        return nullptr;
    }
    return std::make_shared<SdlSink>();
}

std::vector<OutputDevice> list_output_devices() {
    std::vector<OutputDevice> out;
    if (!audio_ready()) return out;
    int n = 0;
    if (SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n)) {
        for (int i = 0; i < n; ++i) {
            const char* name = SDL_GetAudioDeviceName(ids[i]);
            if (!name) continue;
            out.push_back({widen(name), name, false});
        }
        SDL_free(ids);
    }
    return out;
}

}  // namespace nxrt::audio

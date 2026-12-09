#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#include "click_sound.h"
#include "../core/log.h"
#include "../modules/module.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <vector>

namespace wraith::click_sound {
namespace {
constexpr int kRate = 48000;
constexpr size_t kRingSize = kRate;
constexpr float kPi = 3.14159265f;

struct Resonance {
    float freq;
    float decay_ms;
    float gain;
};

struct Profile {
    float loud_low;
    float loud_high;
    float hold_low;
    float hold_high;
    float tap;
    float rattle;
    float alt_pitch;
    float alt_loud;
};

const Resonance kShell[] = {
    {170.0f, 18.0f, 0.08f},
    {430.0f, 7.0f, 0.12f},
    {1450.0f, 5.5f, 0.35f},
    {2650.0f, 3.5f, 0.7f},
    {3900.0f, 2.6f, 1.0f},
    {5600.0f, 1.8f, 0.75f},
    {7800.0f, 1.2f, 0.45f},
    {10400.0f, 0.8f, 0.25f},
};

const std::vector<Resonance> kFinger = {
    {320.0f, 6.0f, 1.0f},
    {780.0f, 4.0f, 0.6f},
    {1600.0f, 2.0f, 0.25f},
};

const std::vector<Resonance> kRattle = {
    {110.0f, 18.0f, 1.0f},
    {190.0f, 10.0f, 0.5f},
    {2800.0f, 0.6f, 0.2f},
};

const Profile kProfiles[] = {
    {0.75f, 0.9f, 0.35f, 0.55f, 0.3f, 0.0f, 1.0f, 1.0f},
    {0.5f, 0.75f, 0.18f, 0.32f, 0.75f, 0.0f, 0.94f, 0.8f},
    {0.85f, 1.0f, 0.22f, 0.38f, 0.0f, 0.5f, 1.0f, 1.0f},
};

std::vector<Resonance> mouse;
std::mutex ring_lock;
std::vector<float> ring(kRingSize);
size_t read_pos = 0;
ma_device device;
bool started = false;
bool failed = false;

void on_audio(ma_device*, void* output, const void*, ma_uint32 frames) {
    float* out = static_cast<float*>(output);
    std::lock_guard<std::mutex> guard(ring_lock);

    for(ma_uint32 i = 0; i < frames; i++) {
        out[i] = ring[read_pos];
        ring[read_pos] = 0.0f;
        read_pos = (read_pos + 1) % kRingSize;
    }
}

bool start() {
    if(started || failed) {
        return started;
    }

    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = 1;
    config.sampleRate = kRate;
    config.dataCallback = on_audio;
    config.performanceProfile = ma_performance_profile_low_latency;
    started = ma_device_init(nullptr, &config, &device) == MA_SUCCESS && ma_device_start(&device) == MA_SUCCESS;
    failed = !started;

    if(failed) {
        wraith_log << "[Wraith] Click sounds: no audio device" << std::endl;
    }

    return started;
}

void resonate(const std::vector<float>& in, std::vector<float>& out, const Resonance& mode) {
    float w = 2.0f * kPi * mode.freq / kRate;
    float r = std::exp(-1.0f / (mode.decay_ms * 0.001f * kRate));
    float a1 = 2.0f * r * std::cos(w);
    float a2 = -r * r;
    float scale = mode.gain * std::sin(w);
    float y1 = 0.0f;
    float y2 = 0.0f;

    for(size_t i = 0; i < in.size(); i++) {
        float y = a1 * y1 + a2 * y2 + in[i] * scale;
        out[i] += y;
        y2 = y1;
        y1 = y;
    }
}

std::vector<float> excitation(float length_ms, float burst_ms, float decay_ms) {
    std::vector<float> excite(static_cast<size_t>(kRate * length_ms * 0.001f), 0.0f);
    size_t burst = static_cast<size_t>(kRate * burst_ms * 0.001f);

    for(size_t i = 0; i < burst; i++) {
        excite[i] = random_between(-1.0f, 1.0f) * std::exp(-static_cast<float>(i) / (kRate * decay_ms * 0.001f));
    }

    return excite;
}

std::vector<float> ring_through(const std::vector<float>& excite, const std::vector<Resonance>& modes, float direct) {
    std::vector<float> out(excite.size(), 0.0f);

    for(const Resonance& mode : modes) {
        resonate(excite, out, {mode.freq * random_between(0.975f, 1.025f), mode.decay_ms, mode.gain * random_between(0.8f, 1.2f)});
    }

    float peak = 0.0f;
    float smooth = 0.0f;

    for(size_t i = 0; i < out.size(); i++) {
        smooth += (out[i] + excite[i] * direct - smooth) * 0.7f;
        out[i] = smooth;
        peak = std::max(peak, std::abs(smooth));
    }

    for(float& sample : out) {
        sample = peak > 0.0f ? sample / peak : 0.0f;
    }

    return out;
}

std::vector<float> snap(float pitch, float brightness) {
    std::vector<float> excite = excitation(30.0f, 1.5f, 0.25f);
    size_t burst = static_cast<size_t>(kRate * 0.0015f);
    size_t bounce = static_cast<size_t>(kRate * random_between(0.00025f, 0.0007f));

    for(size_t i = 0; i < burst; i++) {
        excite[i + bounce] += excite[i] * 0.45f;
    }

    excite[0] += 1.0f;
    excite[bounce] += 0.5f;
    std::vector<Resonance> modes;

    for(const Resonance& mode : mouse) {
        modes.push_back({mode.freq * pitch, mode.decay_ms, mode.freq > 3000.0f ? mode.gain * brightness : mode.gain});
    }

    return ring_through(excite, modes, 0.25f * brightness);
}

void mix(const std::vector<float>& samples, float gain, float delay_ms) {
    size_t delay = static_cast<size_t>(std::max(delay_ms, 0.0f) * 0.001f * kRate);
    std::lock_guard<std::mutex> guard(ring_lock);

    for(size_t i = 0; i < samples.size(); i++) {
        ring[(read_pos + delay + i) % kRingSize] += samples[i] * gain * 0.35f;
    }
}
}

void play(Style style, float gap_ms, int index) {
    if(!start()) {
        return;
    }

    if(mouse.empty()) {
        for(const Resonance& mode : kShell) {
            mouse.push_back({mode.freq * random_between(0.92f, 1.08f), mode.decay_ms * random_between(0.85f, 1.15f), mode.gain});
        }
    }

    const Profile& profile = kProfiles[static_cast<int>(style)];
    bool second_finger = index % 2 == 1;
    float loud = random_between(profile.loud_low, profile.loud_high) * (second_finger ? profile.alt_loud : 1.0f);
    float pitch = second_finger ? profile.alt_pitch : 1.0f;
    float hold = std::clamp(gap_ms * random_between(profile.hold_low, profile.hold_high), 15.0f, 90.0f);
    float lead = profile.tap > 0.0f ? random_between(1.5f, 4.0f) : 0.0f;

    if(profile.tap > 0.0f) {
        mix(ring_through(excitation(20.0f, 3.0f, 0.8f), kFinger, 0.05f), loud * profile.tap * random_between(0.8f, 1.2f), 0.0f);
    }

    mix(snap(pitch, 1.0f), loud, lead);
    mix(snap(pitch * 1.07f, 0.6f), loud * random_between(0.4f, 0.55f), lead + hold);

    if(profile.rattle > 0.0f && random_between(0.0f, 1.0f) < 0.7f) {
        mix(ring_through(excitation(60.0f, 20.0f, 6.0f), kRattle, 0.15f), loud * profile.rattle * random_between(0.6f, 1.2f), random_between(0.0f, 3.0f));
    }
}
}

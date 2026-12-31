#ifndef LIFESCREEN_AUDIO_DSP_ENGINE_H
#define LIFESCREEN_AUDIO_DSP_ENGINE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

namespace ls_dsp {

float db_to_linear(float db);
float linear_to_db(float lin);
float time_to_coeff(float time_ms, float sample_rate);
float soft_limit(float x);

struct BiquadSection {
    float b0 = 1.0f;
    float b1 = 0.0f;
    float b2 = 0.0f;
    float a1 = 0.0f;
    float a2 = 0.0f;
    float z1[2] = { 0.0f, 0.0f };
    float z2[2] = { 0.0f, 0.0f };

    static BiquadSection make_high_pass(float cutoff_hz, float q, float sample_rate);
    float process_sample(float x, size_t ch);
    void reset();
};

struct HighPass {
    BiquadSection stage1;
    BiquadSection stage2;
    bool enabled = true;

    static HighPass make(float sample_rate, float cutoff_hz);
    void process_buffer(float* samples, size_t len, uint32_t channels);
    void reset();
};

struct NoiseGate {
    float threshold_lin = 0.01f;
    float close_threshold_lin = 0.005f;
    float floor_gain = 0.01f;
    float attack_coeff = 0.9f;
    float release_coeff = 0.99f;
    uint32_t hold_samples = 1920;
    uint32_t hold_counter = 0;
    float envelope = 0.0f;
    float gain_smooth = 1.0f;
    float noise_floor_est = 0.0005f;
    float sub_strength = 0.5f;
    bool enabled = false;

    static NoiseGate make(float sample_rate, float threshold_db, float floor_db);
    void configure_from_strength(float sample_rate, float strength, bool en);
    void process_buffer(float* samples, size_t len, uint32_t channels);
    void reset();
};

struct AiBarkDenoiser {
    static constexpr size_t FFT_N = 512;
    static constexpr size_t HOP = 256;
    static constexpr size_t NUM_BANDS = 16;

    float window[FFT_N];
    float in_ring_l[FFT_N];
    float in_ring_r[FFT_N];
    float out_accum_l[FFT_N];
    float out_accum_r[FFT_N];
    float out_ready_l[HOP];
    float out_ready_r[HOP];
    size_t hop_pos = 0;
    bool primed = false;

    float noise_psd[NUM_BANDS];
    float prev_post_psd[NUM_BANDS];
    float smooth_gain[NUM_BANDS];
    float speech_prob_smooth = 0.0f;
    uint32_t warmup_frames = 0;
    float strength = 0.65f;
    bool enabled = false;

    AiBarkDenoiser();
    void configure(float s, bool en);
    void process_frame_pair(bool stereo);
    void process_buffer(float* samples, size_t len, uint32_t channels);
};

struct Compressor {
    float threshold_db = -20.0f;
    float ratio = 3.5f;
    float knee_width_db = 6.0f;
    float makeup_gain_lin = 1.0f;
    float attack_coeff = 0.9f;
    float release_coeff = 0.99f;
    float env_db = 0.0f;
    bool enabled = false;

    static Compressor make(float sample_rate, float threshold_db, float ratio);
    void update_makeup_gain();
    void configure_from_amount(float sample_rate, float amount, bool en);
    void process_buffer(float* samples, size_t len, uint32_t channels);
    void reset();
};

struct VoiceChain {
    float sample_rate = 48000.0f;
    HighPass high_pass;
    AiBarkDenoiser ai_denoiser;
    NoiseGate noise_gate;
    Compressor compressor;
    uint32_t ns_mode = 0;
    float gain_linear = 1.0f;
    float volume_multiplier = 1.0f;

    VoiceChain(float sr = 48000.0f);
    void configure_mic_chain_ex(
        float sr,
        bool noise_suppression,
        uint32_t mode,
        float ns_strength,
        bool compressor_enabled,
        float comp_amount,
        float gain_db,
        float volume
    );
    void process_buffer(float* samples, size_t len, uint32_t channels);
};

struct SystemChain {
    float sample_rate = 48000.0f;
    HighPass high_pass;
    Compressor compressor;
    float gain_linear = 1.0f;
    float volume_multiplier = 1.0f;

    SystemChain(float sr = 48000.0f);
    void configure_system_chain(
        float sr,
        bool clarity_hp,
        bool compressor_enabled,
        float comp_amount,
        float gain_db,
        float volume
    );
    void process_buffer(float* samples, size_t len, uint32_t channels);
};

}

extern "C" {
void lifescreen_dsp_test_mic_process(
    float* samples,
    uint32_t frame_count,
    uint32_t channels,
    float sample_rate,
    bool noise_suppression,
    float ns_strength,
    bool compressor,
    float comp_amount,
    float gain_db,
    float volume
);

void lifescreen_dsp_test_mic_process_ex(
    float* samples,
    uint32_t frame_count,
    uint32_t channels,
    float sample_rate,
    bool noise_suppression,
    uint32_t ns_mode,
    float ns_strength,
    bool compressor,
    float comp_amount,
    float gain_db,
    float volume
);
}

#endif

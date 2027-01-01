#ifndef LIFESCREEN_AUDIO_DSP_ENGINE_H
#define LIFESCREEN_AUDIO_DSP_ENGINE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float b0, b1, b2, a1, a2;
    float z1_0, z1_1, z2_0, z2_1;
} BloodBiquad;

typedef struct {
    BloodBiquad s1;
    BloodBiquad s2;
    uint32_t enabled;
} BloodHighPass;

typedef struct {
    float threshold_lin;
    float close_threshold_lin;
    float floor_gain;
    float attack_coeff;
    float release_coeff;
    uint32_t hold_samples;
    uint32_t hold_counter;
    float envelope;
    float gain_smooth;
    float noise_floor_est;
    float sub_strength;
    uint32_t enabled;
} BloodNoiseGate;

typedef struct {
    float threshold_db;
    float ratio;
    float knee_width_db;
    float makeup_gain_lin;
    float attack_coeff;
    float release_coeff;
    float env_db;
    uint32_t enabled;
} BloodCompressor;

typedef struct {
    float window[512];
    float in_ring_l[512];
    float in_ring_r[512];
    float out_accum_l[512];
    float out_accum_r[512];
    float out_ready_l[256];
    float out_ready_r[256];
    float noise_psd[16];
    float prev_post_psd[16];
    float smooth_gain[16];
    uint32_t hop_pos;
    uint32_t primed;
    float speech_prob_smooth;
    uint32_t warmup_frames;
    float strength;
    uint32_t enabled;
} BloodAiBark;

typedef struct {
    float sample_rate;
    uint32_t ns_mode;
    float gain_linear;
    float volume_multiplier;
    BloodHighPass high_pass;
    BloodNoiseGate noise_gate;
    BloodCompressor compressor;
    BloodAiBark ai_denoiser;
} BloodVoiceState;

typedef struct {
    float sample_rate;
    float gain_linear;
    float volume_multiplier;
    BloodHighPass high_pass;
    BloodCompressor compressor;
} BloodSystemState;

void blood_dsp_voice_init(BloodVoiceState* st, float sr);
void blood_dsp_voice_configure(BloodVoiceState* st, float sr, bool ns, uint32_t ns_mode, float ns_strength, bool comp, float comp_amount, float gain_db, float volume);
void blood_dsp_voice_process(BloodVoiceState* st, float* samples, size_t len, uint32_t channels);

void blood_dsp_sys_init(BloodSystemState* st, float sr);
void blood_dsp_sys_configure(BloodSystemState* st, float sr, bool clarity_hp, bool comp, float comp_amount, float gain_db, float volume);
void blood_dsp_sys_process(BloodSystemState* st, float* samples, size_t len, uint32_t channels);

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

#ifdef __cplusplus
}
#endif

#endif

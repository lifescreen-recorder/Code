#include "audio_dsp_engine.h"
#include <cmath>
#include <cstring>
#include <algorithm>

namespace ls_dsp {

static constexpr float kPi = 3.14159265358979323846f;

template <typename T>
static inline T clamp_val(T v, T lo, T hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

float db_to_linear(float db) {
    if (db <= -96.0f) return 0.0f;
    return std::pow(10.0f, db / 20.0f);
}

float linear_to_db(float lin) {
    if (lin <= 1.0e-5f) return -100.0f;
    return 20.0f * std::log10(lin);
}

float time_to_coeff(float time_ms, float sample_rate) {
    if (time_ms <= 0.01f || sample_rate <= 0.0f) return 0.0f;
    float samples = (time_ms * 0.001f) * sample_rate;
    return std::exp(-1.0f / samples);
}

float soft_limit(float x) {
    float ax = std::fabs(x);
    if (ax <= 0.85f) return x;
    float sign = (x >= 0.0f) ? 1.0f : -1.0f;
    float excess = ax - 0.85f;
    return sign * (0.85f + 0.15f * (excess / (0.15f + excess)));
}

BiquadSection BiquadSection::make_high_pass(float cutoff_hz, float q, float sample_rate) {
    float sr = (sample_rate > 1000.0f) ? sample_rate : 48000.0f;
    float fc = clamp_val(cutoff_hz, 20.0f, sr * 0.45f);
    float w0 = 2.0f * kPi * fc / sr;
    float cos_w0 = std::cos(w0);
    float sin_w0 = std::sin(w0);
    float alpha = sin_w0 / (2.0f * std::max(q, 0.1f));
    float a0 = 1.0f + alpha;
    float inv_a0 = 1.0f / a0;
    float half_one_plus_cos = (1.0f + cos_w0) * 0.5f;

    BiquadSection sec;
    sec.b0 = half_one_plus_cos * inv_a0;
    sec.b1 = -(1.0f + cos_w0) * inv_a0;
    sec.b2 = half_one_plus_cos * inv_a0;
    sec.a1 = (-2.0f * cos_w0) * inv_a0;
    sec.a2 = (1.0f - alpha) * inv_a0;
    return sec;
}

float BiquadSection::process_sample(float x, size_t ch) {
    float y = b0 * x + z1[ch];
    z1[ch] = b1 * x - a1 * y + z2[ch];
    z2[ch] = b2 * x - a2 * y;
    return y;
}

void BiquadSection::reset() {
    z1[0] = 0.0f; z1[1] = 0.0f;
    z2[0] = 0.0f; z2[1] = 0.0f;
}

HighPass HighPass::make(float sample_rate, float cutoff_hz) {
    HighPass hp;
    hp.stage1 = BiquadSection::make_high_pass(cutoff_hz, 0.54119610f, sample_rate);
    hp.stage2 = BiquadSection::make_high_pass(cutoff_hz, 1.3065630f, sample_rate);
    hp.enabled = true;
    return hp;
}

void HighPass::process_buffer(float* samples, size_t len, uint32_t channels) {
    if (!enabled || channels == 0 || !samples) return;
    size_t ch_count = std::min<size_t>(channels, 2);
    size_t stride = channels;
    for (size_t i = 0; i + stride <= len; i += stride) {
        for (size_t ch = 0; ch < ch_count; ch++) {
            float s1 = stage1.process_sample(samples[i + ch], ch);
            samples[i + ch] = stage2.process_sample(s1, ch);
        }
    }
}

void HighPass::reset() {
    stage1.reset();
    stage2.reset();
}

NoiseGate NoiseGate::make(float sample_rate, float threshold_db, float floor_db) {
    float sr = (sample_rate > 1000.0f) ? sample_rate : 48000.0f;
    float open_db = clamp_val(threshold_db, -75.0f, -10.0f);
    float close_db = open_db - 5.0f;
    NoiseGate ng;
    ng.threshold_lin = db_to_linear(open_db);
    ng.close_threshold_lin = db_to_linear(close_db);
    ng.floor_gain = db_to_linear(clamp_val(floor_db, -80.0f, -6.0f));
    ng.attack_coeff = time_to_coeff(2.5f, sr);
    ng.release_coeff = time_to_coeff(110.0f, sr);
    ng.hold_samples = (uint32_t)(sr * 0.045f);
    ng.enabled = false;
    return ng;
}

void NoiseGate::configure_from_strength(float sample_rate, float strength, bool en) {
    float s = clamp_val(strength, 0.0f, 1.0f);
    float open_db = -56.0f + s * 26.0f;
    float floor_db = -18.0f - s * 36.0f;
    float sr = (sample_rate > 1000.0f) ? sample_rate : 48000.0f;
    threshold_lin = db_to_linear(open_db);
    close_threshold_lin = db_to_linear(open_db - 4.5f);
    floor_gain = db_to_linear(floor_db);
    attack_coeff = time_to_coeff(2.0f, sr);
    release_coeff = time_to_coeff(90.0f + (1.0f - s) * 60.0f, sr);
    hold_samples = (uint32_t)(sr * 0.040f);
    sub_strength = 0.25f + s * 0.65f;
    enabled = en;
}

void NoiseGate::process_buffer(float* samples, size_t len, uint32_t channels) {
    if (!enabled || channels == 0 || !samples) return;
    size_t stride = channels;
    for (size_t i = 0; i + stride <= len; i += stride) {
        float peak = 0.0f;
        for (size_t ch = 0; ch < stride; ch++) {
            float a = std::fabs(samples[i + ch]);
            if (a > peak) peak = a;
        }
        if (peak > envelope) {
            envelope = attack_coeff * envelope + (1.0f - attack_coeff) * peak;
        } else {
            envelope = release_coeff * envelope + (1.0f - release_coeff) * peak;
        }
        if (envelope < threshold_lin) {
            noise_floor_est = 0.9995f * noise_floor_est + 0.0005f * envelope;
        } else if (envelope < noise_floor_est) {
            noise_floor_est = 0.99f * noise_floor_est + 0.01f * envelope;
        }
        float target_gain = floor_gain;
        if (envelope >= threshold_lin) {
            target_gain = 1.0f;
            hold_counter = hold_samples;
        } else if (hold_counter > 0) {
            hold_counter -= 1;
            target_gain = 1.0f;
        } else if (envelope > close_threshold_lin) {
            float span = std::max(threshold_lin - close_threshold_lin, 1.0e-6f);
            float t = (envelope - close_threshold_lin) / span;
            float smooth_t = t * t * (3.0f - 2.0f * t);
            target_gain = floor_gain + smooth_t * (1.0f - floor_gain);
        }
        if (envelope > 1.0e-6f) {
            float sub = std::max(0.0f, envelope - noise_floor_est * (1.0f + sub_strength)) / envelope;
            target_gain *= clamp_val(sub, floor_gain, 1.0f);
        }
        float smooth_coeff = (target_gain > gain_smooth) ? attack_coeff : release_coeff;
        gain_smooth = smooth_coeff * gain_smooth + (1.0f - smooth_coeff) * target_gain;
        for (size_t ch = 0; ch < stride; ch++) {
            samples[i + ch] *= gain_smooth;
        }
    }
}

void NoiseGate::reset() {
    envelope = 0.0f;
    gain_smooth = 1.0f;
    hold_counter = 0;
    noise_floor_est = 0.0005f;
}

static const size_t kBandEdges[AiBarkDenoiser::NUM_BANDS + 1] = {
    1, 2, 4, 6, 8, 10, 13, 16, 20, 25, 31, 39, 50, 70, 105, 165, 256
};

AiBarkDenoiser::AiBarkDenoiser() {
    for (size_t n = 0; n < FFT_N; n++) {
        float phase = (2.0f * kPi * (float)n) / (float)FFT_N;
        window[n] = std::sqrt(0.5f * (1.0f - std::cos(phase)));
        in_ring_l[n] = 0.0f;
        in_ring_r[n] = 0.0f;
        out_accum_l[n] = 0.0f;
        out_accum_r[n] = 0.0f;
    }
    for (size_t n = 0; n < HOP; n++) {
        out_ready_l[n] = 0.0f;
        out_ready_r[n] = 0.0f;
    }
    for (size_t b = 0; b < NUM_BANDS; b++) {
        noise_psd[b] = 1.0e-5f;
        prev_post_psd[b] = 0.0f;
        smooth_gain[b] = 1.0f;
    }
}

void AiBarkDenoiser::configure(float s, bool en) {
    strength = clamp_val(s, 0.05f, 1.0f);
    enabled = en;
}

static void fft512(float* re, float* im, bool inverse) {
    static constexpr size_t N = AiBarkDenoiser::FFT_N;
    size_t j = 0;
    for (size_t i = 1; i < N; i++) {
        size_t bit = N >> 1;
        while ((j & bit) != 0) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    float sign = inverse ? 1.0f : -1.0f;
    for (size_t len = 2; len <= N; len <<= 1) {
        size_t half = len >> 1;
        float ang = sign * 2.0f * kPi / (float)len;
        float wlen_r = std::cos(ang);
        float wlen_i = std::sin(ang);
        for (size_t i = 0; i < N; i += len) {
            float wr = 1.0f;
            float wi = 0.0f;
            for (size_t k = 0; k < half; k++) {
                float u_r = re[i + k];
                float u_i = im[i + k];
                float v_r = re[i + k + half] * wr - im[i + k + half] * wi;
                float v_i = re[i + k + half] * wi + im[i + k + half] * wr;
                re[i + k] = u_r + v_r;
                im[i + k] = u_i + v_i;
                re[i + k + half] = u_r - v_r;
                im[i + k + half] = u_i - v_i;
                float nwr = wr * wlen_r - wi * wlen_i;
                wi = wr * wlen_i + wi * wlen_r;
                wr = nwr;
            }
        }
    }
    if (inverse) {
        float inv_n = 1.0f / (float)N;
        for (size_t i = 0; i < N; i++) {
            re[i] *= inv_n;
            im[i] *= inv_n;
        }
    }
}

void AiBarkDenoiser::process_frame_pair(bool stereo) {
    float re_l[FFT_N];
    float im_l[FFT_N] = { 0.0f };
    float re_r[FFT_N];
    float im_r[FFT_N] = { 0.0f };

    for (size_t n = 0; n < FFT_N; n++) {
        re_l[n] = in_ring_l[n] * window[n];
        re_r[n] = stereo ? (in_ring_r[n] * window[n]) : 0.0f;
    }
    fft512(re_l, im_l, false);
    if (stereo) fft512(re_r, im_r, false);

    float band_psd[NUM_BANDS] = { 0.0f };
    for (size_t b = 0; b < NUM_BANDS; b++) {
        size_t k0 = kBandEdges[b];
        size_t k1 = kBandEdges[b + 1];
        float sum_p = 0.0f;
        for (size_t k = k0; k < k1; k++) {
            float p = re_l[k] * re_l[k] + im_l[k] * im_l[k];
            if (stereo) p = 0.5f * (p + re_r[k] * re_r[k] + im_r[k] * im_r[k]);
            sum_p += p;
        }
        band_psd[b] = sum_p / (float)std::max<size_t>(k1 - k0, 1);
    }

    if (warmup_frames < 8) {
        warmup_frames += 1;
        for (size_t b = 0; b < NUM_BANDS; b++) {
            if (warmup_frames == 1) {
                noise_psd[b] = std::max(band_psd[b], 1.0e-7f);
            } else {
                noise_psd[b] = 0.75f * noise_psd[b] + 0.25f * std::min(band_psd[b], noise_psd[b] * 2.5f);
            }
        }
    }

    float voice_band_energy = 1.0e-7f;
    float non_voice_energy = 1.0e-7f;
    float snr_accum = 0.0f;
    for (size_t b = 0; b < NUM_BANDS; b++) {
        float n_est = std::max(noise_psd[b], 1.0e-7f);
        float post_snr = band_psd[b] / n_est;
        if (b >= 2 && b <= 13) {
            voice_band_energy += band_psd[b];
            snr_accum += std::min(post_snr, 40.0f);
        } else {
            non_voice_energy += band_psd[b];
        }
    }

    float avg_voice_snr = snr_accum / 12.0f;
    float formant_ratio = voice_band_energy / (voice_band_energy + non_voice_energy * 1.5f);
    float logit = (avg_voice_snr - (2.2f + strength * 1.4f)) * 1.35f + (formant_ratio - 0.45f) * 3.2f;
    float raw_p_speech = 1.0f / (1.0f + std::exp(-clamp_val(logit, -12.0f, 12.0f)));
    float p_coeff = (raw_p_speech > speech_prob_smooth) ? 0.35f : 0.82f;
    speech_prob_smooth = p_coeff * speech_prob_smooth + (1.0f - p_coeff) * raw_p_speech;

    float over_sub = 1.0f + strength * 2.6f;
    float min_floor = db_to_linear(-14.0f - strength * 32.0f);

    float target_band_gain[NUM_BANDS];
    for (size_t b = 0; b < NUM_BANDS; b++) {
        float p_cur = band_psd[b];
        if (speech_prob_smooth < 0.35f) {
            noise_psd[b] = 0.96f * noise_psd[b] + 0.04f * p_cur;
        } else if (p_cur < noise_psd[b]) {
            noise_psd[b] = 0.85f * noise_psd[b] + 0.15f * p_cur;
        } else {
            noise_psd[b] *= 1.0004f;
        }
        float n_psd = std::max(noise_psd[b] * over_sub, 1.0e-8f);
        float gamma = p_cur / n_psd;
        float xi_dd = 0.92f * (prev_post_psd[b] / n_psd) + 0.08f * std::max(gamma - 1.0f, 0.0f);
        float g_wiener = xi_dd / (1.0f + xi_dd);
        float vad_weight = min_floor + (1.0f - min_floor) * (0.25f + 0.75f * speech_prob_smooth);
        g_wiener = std::max(g_wiener * vad_weight, min_floor);
        if (b == 0 || b == 15) {
            g_wiener *= (0.55f + 0.45f * speech_prob_smooth);
        }
        target_band_gain[b] = clamp_val(g_wiener, min_floor, 1.0f);
    }

    for (size_t b = 0; b < NUM_BANDS; b++) {
        float g = target_band_gain[b];
        if (b > 0 && b + 1 < NUM_BANDS) {
            g = 0.2f * target_band_gain[b - 1] + 0.6f * g + 0.2f * target_band_gain[b + 1];
        }
        float g_coeff = (g > smooth_gain[b]) ? 0.30f : 0.72f;
        smooth_gain[b] = g_coeff * smooth_gain[b] + (1.0f - g_coeff) * g;
        prev_post_psd[b] = band_psd[b] * smooth_gain[b] * smooth_gain[b];
    }

    re_l[0] *= min_floor; im_l[0] = 0.0f;
    re_l[FFT_N / 2] *= smooth_gain[NUM_BANDS - 1]; im_l[FFT_N / 2] = 0.0f;
    if (stereo) {
        re_r[0] *= min_floor; im_r[0] = 0.0f;
        re_r[FFT_N / 2] *= smooth_gain[NUM_BANDS - 1]; im_r[FFT_N / 2] = 0.0f;
    }

    for (size_t b = 0; b < NUM_BANDS; b++) {
        size_t k0 = kBandEdges[b];
        size_t k1 = kBandEdges[b + 1];
        float g0 = smooth_gain[b];
        float g1 = (b + 1 < NUM_BANDS) ? smooth_gain[b + 1] : g0;
        float span_f = (float)std::max<size_t>(k1 - k0, 1);
        for (size_t k = k0; k < k1; k++) {
            float t = (float)(k - k0) / span_f;
            float gk = g0 + (g1 - g0) * t;
            size_t mir = FFT_N - k;
            re_l[k] *= gk; im_l[k] *= gk;
            re_l[mir] = re_l[k]; im_l[mir] = -im_l[k];
            if (stereo) {
                re_r[k] *= gk; im_r[k] *= gk;
                re_r[mir] = re_r[k]; im_r[mir] = -im_r[k];
            }
        }
    }

    fft512(re_l, im_l, true);
    if (stereo) fft512(re_r, im_r, true);

    for (size_t n = 0; n < FFT_N; n++) {
        out_accum_l[n] += re_l[n] * window[n];
        if (stereo) out_accum_r[n] += re_r[n] * window[n];
    }
    std::memcpy(out_ready_l, out_accum_l, HOP * sizeof(float));
    std::memmove(out_accum_l, out_accum_l + HOP, HOP * sizeof(float));
    std::memset(out_accum_l + HOP, 0, HOP * sizeof(float));
    if (stereo) {
        std::memcpy(out_ready_r, out_accum_r, HOP * sizeof(float));
        std::memmove(out_accum_r, out_accum_r + HOP, HOP * sizeof(float));
        std::memset(out_accum_r + HOP, 0, HOP * sizeof(float));
    }
    primed = true;
}

void AiBarkDenoiser::process_buffer(float* samples, size_t len, uint32_t channels) {
    if (!enabled || channels == 0 || len == 0 || !samples) return;
    size_t stride = channels;
    bool stereo = (channels >= 2);
    for (size_t idx = 0; idx + stride <= len; idx += stride) {
        float in_l = samples[idx];
        float in_r = stereo ? samples[idx + 1] : in_l;
        in_ring_l[HOP + hop_pos] = in_l;
        if (stereo) in_ring_r[HOP + hop_pos] = in_r;
        if (primed) {
            samples[idx] = out_ready_l[hop_pos];
            if (stereo) samples[idx + 1] = out_ready_r[hop_pos];
        }
        hop_pos += 1;
        if (hop_pos >= HOP) {
            process_frame_pair(stereo);
            std::memmove(in_ring_l, in_ring_l + HOP, HOP * sizeof(float));
            if (stereo) std::memmove(in_ring_r, in_ring_r + HOP, HOP * sizeof(float));
            hop_pos = 0;
        }
    }
}

Compressor Compressor::make(float sample_rate, float threshold_db, float ratio) {
    float sr = (sample_rate > 1000.0f) ? sample_rate : 48000.0f;
    Compressor c;
    c.threshold_db = clamp_val(threshold_db, -45.0f, -3.0f);
    c.ratio = clamp_val(ratio, 1.2f, 20.0f);
    c.attack_coeff = time_to_coeff(6.0f, sr);
    c.release_coeff = time_to_coeff(110.0f, sr);
    c.env_db = 0.0f;
    c.enabled = false;
    c.update_makeup_gain();
    return c;
}

void Compressor::update_makeup_gain() {
    float gr_at_zero = (-threshold_db) * (1.0f - 1.0f / ratio);
    float makeup_db = clamp_val(gr_at_zero * 0.45f, 0.0f, 12.0f);
    makeup_gain_lin = db_to_linear(makeup_db);
}

void Compressor::configure_from_amount(float sample_rate, float amount, bool en) {
    float a = clamp_val(amount, 0.0f, 1.0f);
    float sr = (sample_rate > 1000.0f) ? sample_rate : 48000.0f;
    threshold_db = -12.0f - a * 16.0f;
    ratio = 1.8f + a * 4.2f;
    attack_coeff = time_to_coeff(5.0f, sr);
    release_coeff = time_to_coeff(95.0f, sr);
    update_makeup_gain();
    enabled = en;
}

void Compressor::process_buffer(float* samples, size_t len, uint32_t channels) {
    if (!enabled || channels == 0 || !samples) return;
    size_t stride = channels;
    float half_knee = knee_width_db * 0.5f;
    float inv_ratio_minus_one = (1.0f / ratio) - 1.0f;
    for (size_t i = 0; i + stride <= len; i += stride) {
        float peak = 0.0f;
        for (size_t ch = 0; ch < stride; ch++) {
            float a = std::fabs(samples[i + ch]);
            if (a > peak) peak = a;
        }
        float input_db = linear_to_db(peak);
        float over_db = input_db - threshold_db;
        float gain_reduction_db = 0.0f;
        if (over_db <= -half_knee) {
            gain_reduction_db = 0.0f;
        } else if (over_db >= half_knee) {
            gain_reduction_db = over_db * inv_ratio_minus_one;
        } else {
            float x = over_db + half_knee;
            gain_reduction_db = inv_ratio_minus_one * (x * x) / (2.0f * knee_width_db);
        }
        float coeff = (gain_reduction_db < env_db) ? attack_coeff : release_coeff;
        env_db = coeff * env_db + (1.0f - coeff) * gain_reduction_db;
        float total_gain = db_to_linear(env_db) * makeup_gain_lin;
        for (size_t ch = 0; ch < stride; ch++) {
            samples[i + ch] *= total_gain;
        }
    }
}

void Compressor::reset() {
    env_db = 0.0f;
}

VoiceChain::VoiceChain(float sr) {
    sample_rate = (sr > 1000.0f) ? sr : 48000.0f;
    high_pass = HighPass::make(sample_rate, 85.0f);
    high_pass.enabled = false;
    noise_gate = NoiseGate::make(sample_rate, -42.0f, -36.0f);
    compressor = Compressor::make(sample_rate, -20.0f, 3.5f);
}

void VoiceChain::configure_mic_chain_ex(
    float sr,
    bool noise_suppression,
    uint32_t mode,
    float ns_strength,
    bool compressor_enabled,
    float comp_amount,
    float gain_db,
    float volume
) {
    float valid_sr = (sr > 1000.0f) ? sr : 48000.0f;
    if (std::fabs(valid_sr - sample_rate) > 1.0f) {
        high_pass = HighPass::make(valid_sr, 85.0f);
        sample_rate = valid_sr;
    }
    ns_mode = mode;
    high_pass.enabled = noise_suppression;
    if (mode == 0) {
        ai_denoiser.configure(ns_strength, noise_suppression);
        noise_gate.configure_from_strength(valid_sr, ns_strength * 0.45f, noise_suppression);
    } else {
        ai_denoiser.configure(ns_strength, false);
        noise_gate.configure_from_strength(valid_sr, ns_strength, noise_suppression);
    }
    compressor.configure_from_amount(valid_sr, comp_amount, compressor_enabled);
    gain_linear = db_to_linear(clamp_val(gain_db, -24.0f, 30.0f));
    volume_multiplier = clamp_val(volume, 0.0f, 4.0f);
}

void VoiceChain::process_buffer(float* samples, size_t len, uint32_t channels) {
    if (!samples || len == 0 || channels == 0) return;
    high_pass.process_buffer(samples, len, channels);
    ai_denoiser.process_buffer(samples, len, channels);
    noise_gate.process_buffer(samples, len, channels);
    compressor.process_buffer(samples, len, channels);
    float total_scale = gain_linear * volume_multiplier;
    for (size_t i = 0; i < len; i++) {
        samples[i] = soft_limit(samples[i] * total_scale);
    }
}

SystemChain::SystemChain(float sr) {
    sample_rate = (sr > 1000.0f) ? sr : 48000.0f;
    high_pass = HighPass::make(sample_rate, 35.0f);
    high_pass.enabled = false;
    compressor = Compressor::make(sample_rate, -18.0f, 3.0f);
}

void SystemChain::configure_system_chain(
    float sr,
    bool clarity_hp,
    bool compressor_enabled,
    float comp_amount,
    float gain_db,
    float volume
) {
    float valid_sr = (sr > 1000.0f) ? sr : 48000.0f;
    if (std::fabs(valid_sr - sample_rate) > 1.0f) {
        high_pass = HighPass::make(valid_sr, 35.0f);
        sample_rate = valid_sr;
    }
    high_pass.enabled = clarity_hp;
    compressor.configure_from_amount(valid_sr, comp_amount, compressor_enabled);
    gain_linear = db_to_linear(clamp_val(gain_db, -12.0f, 18.0f));
    volume_multiplier = clamp_val(volume, 0.0f, 4.0f);
}

void SystemChain::process_buffer(float* samples, size_t len, uint32_t channels) {
    if (!samples || len == 0 || channels == 0) return;
    high_pass.process_buffer(samples, len, channels);
    compressor.process_buffer(samples, len, channels);
    float total_scale = gain_linear * volume_multiplier;
    for (size_t i = 0; i < len; i++) {
        samples[i] = soft_limit(samples[i] * total_scale);
    }
}

}

static ls_dsp::VoiceChain g_test_voice_chain(48000.0f);

extern "C" void lifescreen_dsp_test_mic_process_ex(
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
) {
    size_t total = (size_t)frame_count * (size_t)channels;
    if (!samples || total == 0) return;
    g_test_voice_chain.configure_mic_chain_ex(
        sample_rate,
        noise_suppression,
        ns_mode,
        ns_strength,
        compressor,
        comp_amount,
        gain_db,
        volume
    );
    g_test_voice_chain.process_buffer(samples, total, channels);
}

extern "C" void lifescreen_dsp_test_mic_process(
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
) {
    lifescreen_dsp_test_mic_process_ex(
        samples,
        frame_count,
        channels,
        sample_rate,
        noise_suppression,
        0,
        ns_strength,
        compressor,
        comp_amount,
        gain_db,
        volume
    );
}

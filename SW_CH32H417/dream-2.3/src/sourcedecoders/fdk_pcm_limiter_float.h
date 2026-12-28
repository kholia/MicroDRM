/******************************************************************************\
 * Floating-point translation of FDK-AAC's default PCM limiter.
 *
 * This follows pcmLimiter_Create(), pcmLimiter_SetSampleRate(),
 * pcmLimiter_Reset(), and pcmLimiter_Apply() in
 * fdk-aac/libPCMutils/src/limiter.cpp: 15 ms lookahead, 50 ms release, a
 * running peak over attack+1 samples, and FDK's corrected exponential attack.
 * It exists because FFmpeg emits float PCM while the FDK implementation takes
 * its own fixed-point PCM_LIM format.  It is a clipping-prevention limiter,
 * not loudness normalization or AGC.
\******************************************************************************/

#ifndef FDK_PCM_LIMITER_FLOAT_H_
#define FDK_PCM_LIMITER_FLOAT_H_

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

template <unsigned MaxChannels, unsigned MaxSampleRate = 48000>
class FdkPcmLimiterFloat
{
public:
    static const unsigned kAttackMs = 15;
    static const unsigned kReleaseMs = 50;
    static const unsigned kMaximumAttack =
        kAttackMs * MaxSampleRate / 1000;

    FdkPcmLimiterFloat() : attack_(0), channels_(0), maxBufferIndex_(0),
        delayBufferIndex_(0), maximum_(0.0f), correction_(1.0f),
        smoothGain_(1.0f), attackConstant_(0.0f), releaseConstant_(0.0f)
    {
        Reset();
    }

    bool Configure(unsigned sampleRate, unsigned channels)
    {
        if (sampleRate == 0 || sampleRate > MaxSampleRate || channels == 0 ||
            channels > MaxChannels)
            return false;
        attack_ = kAttackMs * sampleRate / 1000;
        if (attack_ == 0 || attack_ > kMaximumAttack)
            return false;
        channels_ = channels;
        attackConstant_ = std::pow(0.1f, 1.0f / float(attack_ + 1));
        const unsigned release = kReleaseMs * sampleRate / 1000;
        releaseConstant_ = std::pow(0.1f, 1.0f / float(release + 1));
        Reset();
        return true;
    }

    void Reset()
    {
        maxBufferIndex_ = 0;
        delayBufferIndex_ = 0;
        maximum_ = 0.0f;
        correction_ = 1.0f;
        smoothGain_ = 1.0f;
        std::memset(maxBuffer_, 0, sizeof(maxBuffer_));
        std::memset(delayBuffer_, 0, sizeof(delayBuffer_));
    }

    unsigned Delay() const { return attack_; }

    bool ApplyPlanar(const float* const* input, unsigned channels,
                     size_t frames, int16_t* output,
                     unsigned fadeInSamples = 0)
    {
        if (attack_ == 0 || channels != channels_ || output == nullptr)
            return false;

        /* FDK cannot receive NaN/Inf in its fixed-point domain.  Reject the
           complete float block before touching limiter history, allowing the
           caller to substitute concealment transactionally. */
        float blockPeak = 0.0f;
        for (unsigned channel = 0; channel < channels; ++channel) {
            if (input[channel] == nullptr)
                return false;
            for (size_t frame = 0; frame < frames; ++frame) {
                if (!std::isfinite(input[channel][frame]))
                    return false;
                blockPeak = std::max(blockPeak,
                                     std::fabs(input[channel][frame]));
            }
        }

        /* With unity gain and no peak above the PCM ceiling, UpdateGain()
           stays at unity for the entire block.  Every input to its peak
           history would be clamped to the same threshold.  Keep the delay
           and history positions exact, but skip the per-sample gain work. */
        const float threshold = 32767.0f / 32768.0f;
        if (fadeInSamples == 0 && blockPeak <= threshold &&
            maximum_ <= threshold && correction_ == 1.0f &&
            smoothGain_ == 1.0f) {
            std::fill(maxBuffer_, maxBuffer_ + attack_ + 1, threshold);
            maximum_ = threshold;
            size_t next = size_t(maxBufferIndex_) + frames;
            while (next >= attack_ + 1)
                next -= attack_ + 1;
            maxBufferIndex_ = unsigned(next);
            if (MaxChannels == 1) {
                /* The delay ring is one sample shorter than the peak ring,
                   so unity gain also bounds every delayed sample. Process
                   contiguous spans to avoid a wrap check per PCM frame. */
                const float* source = input[0];
                while (frames != 0) {
                    const size_t span = std::min(
                        frames, size_t(attack_ - delayBufferIndex_));
                    float* delay = delayBuffer_ + delayBufferIndex_;
                    for (size_t i = 0; i < span; ++i) {
                        output[i] = ToS16InRange(delay[i]);
                        delay[i] = source[i];
                    }
                    frames -= span;
                    output += span;
                    source += span;
                    delayBufferIndex_ += unsigned(span);
                    if (delayBufferIndex_ == attack_)
                        delayBufferIndex_ = 0;
                }
                return true;
            }

            for (size_t frame = 0; frame < frames; ++frame) {
                const size_t delayBase = size_t(delayBufferIndex_) * MaxChannels;
                for (unsigned channel = 0; channel < channels; ++channel) {
                    const float delayed = delayBuffer_[delayBase + channel];
                    delayBuffer_[delayBase + channel] = input[channel][frame];
                    output[frame * channels + channel] = ToS16(delayed);
                }
                AdvanceDelay();
            }
            return true;
        }

        for (size_t frame = 0; frame < frames; ++frame) {
            const float fade = fadeInSamples != 0 && frame < fadeInSamples
                ? float(frame + 1) / float(fadeInSamples) : 1.0f;
            float peak = 0.0f;
            for (unsigned channel = 0; channel < channels; ++channel)
                peak = std::max(peak, std::fabs(input[channel][frame] * fade));
            const float gain = UpdateGain(peak);
            const size_t delayBase = size_t(delayBufferIndex_) * MaxChannels;
            for (unsigned channel = 0; channel < channels; ++channel) {
                const float delayed = delayBuffer_[delayBase + channel];
                delayBuffer_[delayBase + channel] =
                    input[channel][frame] * fade;
                output[frame * channels + channel] = ToS16(delayed * gain);
            }
            AdvanceDelay();
        }
        return true;
    }

    bool ApplyMono(const float* input, size_t frames, int16_t* output,
                   unsigned fadeInSamples = 0)
    {
        const float* planes[1] = {input};
        return ApplyPlanar(planes, 1, frames, output, fadeInSamples);
    }

    bool ApplySilence(size_t frames, int16_t* output)
    {
        if (attack_ == 0 || channels_ == 0 || output == nullptr)
            return false;
        for (size_t frame = 0; frame < frames; ++frame) {
            const float gain = UpdateGain(0.0f);
            const size_t delayBase = size_t(delayBufferIndex_) * MaxChannels;
            for (unsigned channel = 0; channel < channels_; ++channel) {
                const float delayed = delayBuffer_[delayBase + channel];
                delayBuffer_[delayBase + channel] = 0.0f;
                output[frame * channels_ + channel] = ToS16(delayed * gain);
            }
            AdvanceDelay();
        }
        return true;
    }

private:
    static int16_t ToS16(float value)
    {
        value = std::max(-1.0f, std::min(value, 32767.0f / 32768.0f));
        return ToS16InRange(value);
    }

    static int16_t ToS16InRange(float value)
    {
        const float scaled = value * 32768.0f;
        return int16_t(int32_t(scaled + std::copysign(0.5f, scaled)));
    }

    float UpdateGain(float peak)
    {
        /* FDK uses MAXVAL_DBL and then narrows to signed 16-bit PCM.  Use the
           largest positive value representable by that output format; this
           preserves its clipping-prevention invariant despite float rounding. */
        const float threshold = 32767.0f / 32768.0f;
        peak = std::max(peak, threshold);

        const float old = maxBuffer_[maxBufferIndex_];
        maxBuffer_[maxBufferIndex_] = peak;
        if (peak >= maximum_) {
            maximum_ = peak;
        } else if (!(old < maximum_)) {
            maximum_ = maxBuffer_[0];
            for (unsigned i = 1; i <= attack_; ++i)
                maximum_ = std::max(maximum_, maxBuffer_[i]);
        }
        if (++maxBufferIndex_ >= attack_ + 1)
            maxBufferIndex_ = 0;

        const float target = maximum_ > threshold
            ? threshold / maximum_ : 1.0f;

        /* This is FDK's TDL_EXPONENTIAL attack correction.  Its fixed-point
           implementation stores gains divided by two; these are the same
           equations expressed in their natural [0,1] floating-point scale. */
        if (target < smoothGain_)
            correction_ = std::min(correction_,
                                   (target - 0.1f * smoothGain_) / 0.9f);
        else
            correction_ = target;

        if (correction_ < smoothGain_) {
            smoothGain_ = attackConstant_ * (smoothGain_ - correction_) +
                          correction_;
            smoothGain_ = std::max(smoothGain_, target);
        } else {
            smoothGain_ = releaseConstant_ * (smoothGain_ - correction_) +
                          correction_;
        }
        return smoothGain_;
    }

    void AdvanceDelay()
    {
        if (++delayBufferIndex_ >= attack_)
            delayBufferIndex_ = 0;
    }

    unsigned attack_;
    unsigned channels_;
    unsigned maxBufferIndex_;
    unsigned delayBufferIndex_;
    float maximum_;
    float correction_;
    float smoothGain_;
    float attackConstant_;
    float releaseConstant_;
    float maxBuffer_[kMaximumAttack + 1];
    float delayBuffer_[kMaximumAttack * MaxChannels];
};

#endif

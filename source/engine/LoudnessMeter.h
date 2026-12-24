#pragma once

#include "TruePeakInterpolator.h"

#include <array>
#include <cstdint>
#include <vector>

namespace keel
{

/** Loudness and peak meter after ITU-R BS.1770-5 and EBU R128 / Tech 3341-3342.

    - K-weighting: the standard's two biquads (high shelf, then high-pass), worked
      out for any sample rate from their analogue prototypes.
    - Momentary (400 ms) and short-term (3 s) loudness, updated every 100 ms.
    - Maximum momentary and short-term loudness since the last reset of the
      integrated reading (Tech 3341 2.2), taken over windows that slide in 10 ms
      steps, so a short burst is caught to within 0.06 dB wherever it falls
      against the 100 ms updates (Tech 3341 cases 10, 11, 13 and 14).
    - Integrated loudness over the whole history since the last reset, gated at
      -70 LUFS and then 10 LU below the ungated level. Blocks go into a histogram
      of 0.01 LU bins that also keeps each bin's summed power, so the gated mean
      is exact; only the gate's edge is quantised.
    - Loudness range (Tech 3342): short-term values gated at -70 LUFS and 20 LU
      below their mean, 95th minus 10th percentile.
    - True peak with a 4x reconstruction (our own 96-tap design, finer than the
      standard's 48-tap example) and sample peak.

    Silence reads as -infinity; values update every 100 ms. Real-time safe:
    prepare() allocates; nothing else does.
*/
class LoudnessMeter
{
public:
    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };

    /** The two K-weighting stages for a sample rate. */
    static std::array<Biquad, 2> kWeighting (double sampleRate) noexcept;

    void prepare (double sampleRate, int numChannels);
    void reset() noexcept;            // everything
    void resetIntegrated() noexcept;  // integrated, range and peaks only
    void clearAudio() noexcept;       // the filters' memory only: playback starts afresh, readings stay

    /** Weight of a channel in the sum (1 by default; 1.41 for surrounds). */
    void setChannelWeight (int channel, double weight) noexcept;

    void process (const float* const* channels, int numChannels, int numSamples) noexcept;

    double getMomentary() const noexcept { return momentary; }
    double getShortTerm() const noexcept { return shortTerm; }
    /** Integrated loudness and range are worked out every 100 ms, not per call. */
    double getIntegrated() const noexcept { return integrated; }
    double getLoudnessRange() const noexcept { return loudnessRange; }
    /** Highest momentary and short-term loudness since reset or resetIntegrated(),
        over windows sliding in 10 ms steps (finer than getMomentary()'s 100 ms). */
    double getMaxMomentary() const noexcept { return maxMomentary; }
    double getMaxShortTerm() const noexcept { return maxShortTerm; }
    double getTruePeakDb() const noexcept;
    double getSamplePeakDb() const noexcept;

    static constexpr double lowestBin = -70.0, highestBin = 20.0, binWidth = 0.01;
    static constexpr int numBins = 9000;

private:
    struct Histogram
    {
        std::vector<std::uint64_t> counts;
        std::vector<double> power;
        void prepare();
        void clear() noexcept;
        void add (double loudness, double meanPower) noexcept;
    };

    static double toLoudness (double meanPower) noexcept;

    void finishHop() noexcept;
    void finishStep() noexcept;
    double computeIntegrated() const noexcept;
    double computeLoudnessRange() const noexcept;

    int channelCount = 0;
    std::size_t hopLength = 4800, samplesInHop = 0;
    std::uint64_t hopsDone = 0;

    std::array<Biquad, 2> coefficients {};
    std::vector<std::array<double, 4>> state; // per channel: two DF2T stages, two states each
    std::vector<double> weights;

    std::array<double, 30> hopEnergy {}; // weighted sum of squares per 100 ms hop
    std::size_t hopWrite = 0;
    double currentEnergy = 0.0;

    // 10 ms steps for the maximum readings: 40 make a momentary window, 300 a
    // short-term one.
    static constexpr std::size_t stepsPerMomentary = 40, stepsPerShortTerm = 300;
    std::array<double, stepsPerShortTerm> stepEnergy {};
    std::size_t stepLength = 480, samplesInStep = 0, stepWrite = 0;
    double currentStepEnergy = 0.0;

    double momentary = 0.0, shortTerm = 0.0, integrated = 0.0, loudnessRange = 0.0;
    double maxMomentary = 0.0, maxShortTerm = 0.0;
    Histogram blocks, shortTermValues;

    TruePeakInterpolator truePeakDetector;
    float truePeak = 0.0f, samplePeak = 0.0f;
};

} // namespace keel

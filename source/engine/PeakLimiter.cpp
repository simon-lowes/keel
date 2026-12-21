#include "PeakLimiter.h"

#include <algorithm>
#include <cmath>

namespace keel
{

namespace
{
    // The running box sum is recomputed from its history this often, so rounding
    // can't build up over hours of audio.
    constexpr std::size_t resyncInterval = 1 << 16;

    // A gain this small is silence; keeps the log-domain release finite.
    constexpr double smallestGain = 1.0e-9;

    // Low-end hold: the band the bass period is measured in, how much of the
    // signal it has to be before it counts, and how fast the envelopes forget.
    constexpr double bassCutoffHz = 180.0;
    constexpr double bassShareThreshold = 0.3;
    constexpr double envelopeSeconds = 0.05;
    constexpr double crossingHysteresis = 0.1; // of the bass envelope

    // Adaptive release: reduction is averaged over this long, and at this depth
    // (6 dB, in nepers) or more the release is at its slowest.
    constexpr double depthAverageSeconds = 1.0;
    constexpr double depthForSlowest = 0.6907755278982137;
    constexpr double slowestReleaseFactor = 5.0;
}

void PeakLimiter::LowPass::setCutoff (double hz, double rate) noexcept
{
    const double safeRate = (std::isfinite (rate) && rate > 0.0) ? rate : 48000.0;
    const double safeHz = (std::isfinite (hz) && hz > 0.0) ? hz : bassCutoffHz;
    g = std::tan (3.141592653589793 * std::min (safeHz, 0.45 * safeRate) / safeRate);
}

double PeakLimiter::LowPass::process (double x) noexcept
{
    // Zavalishin, "The Art of VA Filter Design", 2-pole SVF.
    const double high = (x - (k + g) * s1 - s2) / (1.0 + g * (g + k));
    const double band = g * high + s1;
    s1 = g * high + band;
    const double low = g * band + s2;
    s2 = g * band + low;
    return low;
}

void PeakLimiter::Box::prepare (std::size_t maxLength)
{
    capacity = std::max<std::size_t> (maxLength, 1);
    history.assign (capacity, 1.0);
    length = 1;
    reset (1.0);
}

void PeakLimiter::Box::reset (double value) noexcept
{
    std::fill (history.begin(), history.end(), value);
    write = 0;
    sinceResync = 0;
    sum = value * static_cast<double> (length);
}

void PeakLimiter::Box::setLength (std::size_t newLength) noexcept
{
    const auto clamped = std::clamp<std::size_t> (newLength, 1, capacity);
    if (clamped == length)
        return;
    length = clamped;
    resync();
}

void PeakLimiter::Box::resync() noexcept
{
    // The last `length` values written, newest at write - 1.
    double total = 0.0;
    for (std::size_t i = 1; i <= length; ++i)
        total += history[(write + capacity - i) % capacity];
    sum = total;
    sinceResync = 0;
}

double PeakLimiter::Box::process (double value) noexcept
{
    const double leaving = history[(write + capacity - length) % capacity];
    history[write] = value;
    write = (write + 1) % capacity;
    sum += value - leaving;

    if (++sinceResync >= resyncInterval)
        resync();

    return sum / static_cast<double> (length);
}

void PeakLimiter::Chain::prepare (std::size_t maxWindow, std::size_t maxBox)
{
    minimum.prepare (maxWindow);
    box1.prepare (maxBox);
    box2.prepare (maxBox);
    reset();
}

void PeakLimiter::Chain::reset() noexcept
{
    minimum.reset();
    box1.reset (1.0);
    box2.reset (1.0);
    logReleased = 0.0;
    depthAverage = 0.0;
    logSteady = 0.0;
    gain = 1.0f;
}

void PeakLimiter::Chain::setBoxLength (std::size_t length) noexcept
{
    box1.setLength (length);
    box2.setLength (length);
}

float PeakLimiter::finePeak (float a, float b, float c, double cosHalfMaxStep) noexcept
{
    if (! std::isfinite (a) || ! std::isfinite (b) || ! std::isfinite (c))
        return 0.0f;

    const double y0 = std::abs (static_cast<double> (b));
    const double s = b < 0.0f ? -1.0 : 1.0;
    const double ym = s * a, yp = s * c; // the neighbours, flipped to b's sign

    // Only a local maximum of |x|.
    if (! (y0 > 0.0 && std::abs (ym) <= y0 && std::abs (yp) <= y0))
        return static_cast<float> (y0);

    // y(k) = A cos(w (k - d)): ym + yp = 2 y0 cos w, yp - ym = 2 A sin w sin(w d).
    const double cosW = std::clamp ((ym + yp) / (2.0 * y0), -1.0, 1.0);
    double peak;
    if (cosW > 0.999)
    {
        // Nearly flat: the parabola through the three is as good (error ~ w^4) and
        // doesn't divide by a vanishing sin w.
        const double curvature = ym - 2.0 * y0 + yp;
        peak = curvature < 0.0 ? y0 - (yp - ym) * (yp - ym) / (8.0 * curvature) : y0;
    }
    else
    {
        const double sinW = std::sqrt (1.0 - cosW * cosW);
        const double q = (yp - ym) / (2.0 * sinW);
        peak = std::sqrt (y0 * y0 + q * q);
    }

    const double cap = y0 / std::max (cosHalfMaxStep, 0.25);
    return static_cast<float> (std::clamp (peak, y0, cap));
}

void PeakLimiter::prepare (double newSampleRate, int numChannels, double lookaheadSeconds, double maxHoldSeconds, double maxStepRadians)
{
    if (! std::isfinite (newSampleRate) || newSampleRate < 8000.0)
        newSampleRate = 48000.0;
    else
        newSampleRate = std::min (newSampleRate, 768000.0 * 32.0);

    const double safeLookahead = (std::isfinite (lookaheadSeconds) && lookaheadSeconds > 0.0) ? lookaheadSeconds : 0.0;
    const double safeMaxHold = (std::isfinite (maxHoldSeconds) && maxHoldSeconds > 0.0) ? maxHoldSeconds : 0.0;
    const double safeMaxStep = std::isfinite (maxStepRadians) ? maxStepRadians : 3.141592653589793;

    cosHalfMaxStep = std::cos (0.5 * std::clamp (safeMaxStep, 0.0, 3.141592653589793));
    previous1.assign (static_cast<std::size_t> (std::max (numChannels, 1)), 0.0f);
    previous2 = previous1;

    sampleRate = newSampleRate;
    channelCount = std::max (numChannels, 1);
    maxDelaySamples = std::max (1, static_cast<int> (std::lround (safeLookahead * sampleRate)));
    delaySamples = maxDelaySamples;
    maxHoldSamples = static_cast<std::size_t> (std::max (0.0, std::ceil (safeMaxHold * sampleRate)));

    // Sized for the longest look-ahead; setLookahead() only ever uses less.
    const std::size_t maxWindow = static_cast<std::size_t> (maxDelaySamples) + 1 + maxHoldSamples;
    const auto longestBox = static_cast<std::size_t> ((maxDelaySamples + 2) / 2);
    chains.resize (static_cast<std::size_t> (channelCount));
    for (auto& chain : chains)
        chain.prepare (maxWindow, longestBox);
    delay.assign (static_cast<std::size_t> (channelCount), std::vector<float> (static_cast<std::size_t> (maxDelaySamples), 0.0f));
    sizeForDelay();

    bassFilter1.setCutoff (bassCutoffHz, sampleRate);
    bassFilter2.setCutoff (bassCutoffHz, sampleRate);
    envelopeDecay = std::exp (-1.0 / (envelopeSeconds * sampleRate));
    depthCoefficient = std::exp (-1.0 / (depthAverageSeconds * sampleRate));
    steadyCoefficient = std::exp (-1.0 / (steadySeconds * sampleRate));
    // Anything slower than the longest hold can't be bridged anyway.
    maxBassPeriod = std::max<std::size_t> (maxHoldSamples, 1);

    applySettings();
    reset();
}

void PeakLimiter::sizeForDelay() noexcept
{
    // Each box at most (D + 2) / 2 long, so any two together span at most D + 1.
    maxBoxLength = static_cast<std::size_t> ((delaySamples + 2) / 2);

    // Back at full link, the first chain may take over once nothing in any
    // window or box predates the switch.
    const std::size_t window = static_cast<std::size_t> (delaySamples) + 1 + maxHoldSamples;
    resyncSamples = window + 2 * maxBoxLength + 1;
}

void PeakLimiter::setLookahead (double lookaheadSeconds) noexcept
{
    delaySamples = std::clamp (static_cast<int> (std::lround (lookaheadSeconds * sampleRate)), 1, maxDelaySamples);
    sizeForDelay();
    applySettings();
    reset();
}

void PeakLimiter::reset() noexcept
{
    for (auto& chain : chains)
        chain.reset();
    allChains = false;
    steadyRunning = false;
    linkedRun = 0;
    currentLink = 1.0;
    lastGain = 1.0f;
    bassFilter1.reset();
    bassFilter2.reset();
    bassEnvelope = fullEnvelope = monoEnvelope = 0.0;
    bassPositive = haveUpCrossing = false;
    sampleCounter = lastUpCrossing = bassPeriod = currentHold = 0;
    safetyCatches = 0;
    delayWrite = 0;
    for (auto& line : delay)
        std::fill (line.begin(), line.end(), 0.0f);
    std::fill (previous1.begin(), previous1.end(), 0.0f);
    std::fill (previous2.begin(), previous2.end(), 0.0f);
}

void PeakLimiter::setSettings (const Settings& newSettings) noexcept
{
    settings = newSettings;
    applySettings();
}

void PeakLimiter::applySettings() noexcept
{
    const double safeCeiling = std::isfinite (settings.ceiling) ? settings.ceiling : 1.0;
    ceiling = static_cast<float> (std::max (1.0e-6, safeCeiling));

    const double safeAttack = std::isfinite (settings.attackSeconds) ? settings.attackSeconds : 0.0;
    const auto attack = static_cast<std::size_t> (std::max (0.0, std::round (safeAttack * sampleRate)));
    // The stack of two boxes of length B spans 2B - 1 samples.
    boxLength = std::clamp<std::size_t> ((attack + 2) / 2, 1, maxBoxLength);
    for (auto& chain : chains)
        chain.setBoxLength (boxLength);

    const double safeHold = std::isfinite (settings.holdSeconds) ? settings.holdSeconds : 0.0;
    holdSamples = std::min (maxHoldSamples,
                            static_cast<std::size_t> (std::max (0.0, std::round (safeHold * sampleRate))));

    const double safeRelease = std::isfinite (settings.releaseSeconds) ? settings.releaseSeconds : 0.05;
    releaseSamples = std::max (1.0, safeRelease * sampleRate);
}

float PeakLimiter::getChannelGain (int channel) const noexcept
{
    if (channel < 0 || channel >= channelCount || chains.empty())
        return 1.0f;
    return chains[allChains ? static_cast<std::size_t> (channel) : 0].gain;
}

void PeakLimiter::analyseBass (float linkedPeak, double mono) noexcept
{
    if (! std::isfinite (linkedPeak))
        linkedPeak = 0.0f;
    if (! std::isfinite (mono))
        mono = 0.0;

    double bass = bassFilter2.process (bassFilter1.process (mono));
    if (! std::isfinite (bass))
    {
        bassFilter1.reset();
        bassFilter2.reset();
        bass = 0.0;
    }
    const double bassLevel = std::abs (bass);
    bassEnvelope = std::max (bassLevel, bassEnvelope * envelopeDecay);
    fullEnvelope = std::max (static_cast<double> (linkedPeak), fullEnvelope * envelopeDecay);
    monoEnvelope = std::max (std::abs (mono), monoEnvelope * envelopeDecay);

    // Upward zero crossings with hysteresis; the gap between two is the period.
    const double threshold = crossingHysteresis * bassEnvelope;
    if (bassPositive)
    {
        if (bass < -threshold)
            bassPositive = false;
    }
    else if (bass > threshold && bassEnvelope > 0.0)
    {
        bassPositive = true;
        if (haveUpCrossing)
        {
            const auto gap = sampleCounter - lastUpCrossing;
            bassPeriod = gap <= maxBassPeriod ? gap : 0;
        }
        lastUpCrossing = sampleCounter;
        haveUpCrossing = true;
    }

    // No crossing for longer than a usable period: there's no bass to hold for.
    if (haveUpCrossing && sampleCounter - lastUpCrossing > maxBassPeriod)
        bassPeriod = 0;

    ++sampleCounter;
}

std::size_t PeakLimiter::lowEndHold() const noexcept
{
    if (bassPeriod == 0 || bassEnvelope < bassShareThreshold * fullEnvelope)
        return 0;

    return static_cast<std::size_t> (std::lround (settings.lowEndHold * static_cast<double> (bassPeriod)));
}

double PeakLimiter::bassShare() const noexcept
{
    // Against the mono sum the bass was taken from, so a loud channel over a
    // quiet one still reads as all bass when it is.
    return monoEnvelope > 0.0 ? std::clamp (bassEnvelope / monoEnvelope, 0.0, 1.0) : 0.0;
}

void PeakLimiter::updateSteady (Chain& chain, float gain) noexcept
{
    const double logGain = std::log (static_cast<double> (std::max (gain, 1.0e-9f)));
    // Switched on just now: start from where the gain is, not from stale state.
    chain.logSteady = steadyRunning ? steadyCoefficient * chain.logSteady + (1.0 - steadyCoefficient) * logGain : logGain;
}

float PeakLimiter::smooth (Chain& chain, float needed, std::size_t window, double releaseCoefficient, double adaptivity) noexcept
{
    const float safeNeeded = std::isfinite (needed) ? std::clamp (needed, 0.0f, 1.0f) : 0.0f;
    const double held = chain.minimum.push (safeNeeded, window);

    // Recover in the log domain (log gain shrinks towards 0), never above the minimum.
    double coefficient = releaseCoefficient;
    if (adaptivity > 0.0)
    {
        chain.depthAverage = depthCoefficient * chain.depthAverage - (1.0 - depthCoefficient) * chain.logReleased;
        const double sustained = std::min (1.0, chain.depthAverage / depthForSlowest);
        const double factor = 1.0 + adaptivity * (slowestReleaseFactor - 1.0) * sustained;
        coefficient = std::exp (-1.0 / (releaseSamples * factor));
    }
    chain.logReleased = std::min (std::log (std::max (held, smallestGain)), chain.logReleased * coefficient);
    // min() again: exp(log(x)) can round a hair above x.
    const double released = std::min (held, std::exp (chain.logReleased));

    chain.gain = static_cast<float> (chain.box2.process (chain.box1.process (released)));
    return chain.gain;
}

void PeakLimiter::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    process (channels, numChannels, numSamples, nullptr);
}

void PeakLimiter::process (float* const* channels, int numChannels, int numSamples, const float* gainLimit) noexcept
{
    process (channels, numChannels, numSamples, gainLimit, nullptr, nullptr);
}

void PeakLimiter::process (float* const* channels, int numChannels, int numSamples, const float* gainLimit,
                           const float* bassLevel, const double* bassMono) noexcept
{
    if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
        return;

    const bool otherBass = bassLevel != nullptr && bassMono != nullptr;
    const int used = std::min (numChannels, channelCount);
    const bool lowEnd = settings.lowEndHold > 0.0;
    const double adaptivity = std::clamp (settings.releaseAdaptivity, 0.0, 1.0);
    const double fixedReleaseCoefficient = std::exp (-1.0 / releaseSamples);
    const double stereoLink = std::clamp (settings.stereoLink, 0.0, 1.0);
    const double lowBandLink = std::clamp (settings.lowBandLink, 0.0, 1.0);
    const bool linked = stereoLink >= 1.0 || used < 2;
    const bool bassForLink = ! linked && lowBandLink > 0.0;
    const bool fine = settings.finePeaks;
    const double steadyLink = std::clamp (settings.steadyLink, 0.0, 1.0);
    const bool steady = steadyLink > 0.0;

    for (int i = 0; i < numSamples; ++i)
    {
        // The gain this sample needs, linked across channels. With fine peaks,
        // each channel's level also covers the crest of a maximum just passed.
        float levels[16];
        float peak = 0.0f;
        double sum = 0.0;
        for (int ch = 0; ch < used; ++ch)
        {
            float x = channels[ch][i];
            if (! std::isfinite (x))
            {
                x = 0.0f;
                channels[ch][i] = 0.0f;
            }
            float level = std::abs (x);
            if (fine)
            {
                const auto c = static_cast<std::size_t> (ch);
                level = std::max (level, finePeak (previous2[c], previous1[c], x, cosHalfMaxStep));
                previous2[c] = previous1[c];
                previous1[c] = x;
            }
            if (ch < 16)
                levels[ch] = level;
            peak = std::max (peak, level);
            sum += x;
        }

        if (lowEnd || bassForLink)
        {
            if (otherBass)
                analyseBass (std::isfinite (bassLevel[i]) ? bassLevel[i] : 0.0f,
                             std::isfinite (bassMono[i]) ? bassMono[i] : 0.0);
            else
                analyseBass (peak, sum / std::max (used, 1));
        }

        std::size_t hold = holdSamples;
        if (lowEnd)
            hold = std::min (maxHoldSamples, std::max (hold, lowEndHold()));
        currentHold = hold;
        const std::size_t window = static_cast<std::size_t> (delaySamples) + 1 + hold;

        float needed = peak > ceiling ? ceiling / peak : 1.0f;
        if (gainLimit != nullptr)
        {
            const float gl = gainLimit[i];
            if (std::isfinite (gl) && gl >= 0.0f)
                needed = std::min (needed, gl);
        }

        // Which chains run (see the class comment).
        if (! linked)
        {
            if (! allChains)
                for (std::size_t ch = 1; ch < chains.size(); ++ch)
                    chains[ch] = chains[0]; // same sizes, so no allocation
            allChains = true;
            linkedRun = 0;
        }
        else if (allChains && ++linkedRun > resyncSamples)
        {
            allChains = false;
        }

        float gains[16];
        if (allChains)
        {
            const double link = linked ? 1.0 : stereoLink + (1.0 - stereoLink) * lowBandLink * (bassForLink ? bassShare() : 0.0);
            currentLink = link;
            const double logLinked = std::log (static_cast<double> (std::max (needed, 1.0e-9f)));

            lastGain = 1.0f;
            for (int ch = 0; ch < used; ++ch)
            {
                const float level = ch < 16 ? levels[ch] : std::abs (channels[ch][i]);
                float own = level > ceiling ? ceiling / level : 1.0f;
                if (gainLimit != nullptr)
                {
                    const float gl = gainLimit[i];
                    if (std::isfinite (gl) && gl >= 0.0f)
                        own = std::min (own, gl);
                }

                float blended = needed;
                if (link < 1.0 && own > needed)
                {
                    const double mix = (1.0 - link) * std::log (static_cast<double> (own)) + link * logLinked;
                    // Never above what the channel needs, whatever the rounding.
                    blended = std::min (own, static_cast<float> (std::exp (mix)));
                }

                const float g = smooth (chains[static_cast<std::size_t> (ch)], blended, window, fixedReleaseCoefficient, adaptivity);
                if (ch < 16)
                    gains[ch] = g;
                lastGain = std::min (lastGain, g);
            }

            // Steady link (see the class comment): share the slow part of the gain.
            if (steady)
            {
                const int sharedChannels = std::min (used, 16);
                double lowestSteady = 0.0;
                for (int ch = 0; ch < sharedChannels; ++ch)
                {
                    auto& chain = chains[static_cast<std::size_t> (ch)];
                    updateSteady (chain, gains[ch]);
                    lowestSteady = ch == 0 ? chain.logSteady : std::min (lowestSteady, chain.logSteady);
                }
                for (int ch = 0; ch < sharedChannels; ++ch)
                {
                    const double drop = steadyLink * (lowestSteady - chains[static_cast<std::size_t> (ch)].logSteady); // <= 0
                    // Never above what the channel's chain gave, whatever the rounding.
                    gains[ch] = std::min (gains[ch], static_cast<float> (gains[ch] * std::exp (drop)));
                    chains[static_cast<std::size_t> (ch)].gain = gains[ch]; // what getChannelGain() reports
                    lastGain = std::min (lastGain, gains[ch]);
                }
            }
        }
        else
        {
            currentLink = 1.0;
            lastGain = smooth (chains[0], needed, window, fixedReleaseCoefficient, adaptivity);
            if (steady)
                updateSteady (chains[0], lastGain);
        }
        steadyRunning = steady;

        for (int ch = 0; ch < used; ++ch)
        {
            const float gain = allChains && ch < 16 ? gains[ch] : lastGain;
            auto& line = delay[static_cast<std::size_t> (ch)];
            const float delayed = line[static_cast<std::size_t> (delayWrite)];
            line[static_cast<std::size_t> (delayWrite)] = channels[ch][i];

            float out = delayed * gain;

            // Last resort only: rounding can put a product one ulp over; more than
            // that would be a bug, so it's counted for the tests.
            if (! std::isfinite (out))
            {
                ++safetyCatches;
                out = 0.0f;
            }
            else if (std::abs (out) > ceiling)
            {
                if (std::abs (out) > ceiling * (1.0f + 1.0e-5f))
                    ++safetyCatches;
                out = std::copysign (ceiling, out);
            }

            channels[ch][i] = out;
        }

        delayWrite = (delayWrite + 1) % delaySamples;
    }
}

} // namespace keel

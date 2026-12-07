#include "Saturation2Dsp.h"

namespace
{
    constexpr double pi = juce::MathConstants<double>::pi;
    constexpr int feedbackSize = 1 << 16;
    constexpr float minHz = 20.0f, maxHz = 20000.0f;
    constexpr float linearK = 1.0e-4f;

    // Butterworth-Güten (als k = 1/Q): 2. Ordnung, und die zwei Stufen der 4. Ordnung
    constexpr float k24 = 1.41421356f, kA = 1.84775907f, kB = 0.76536686f;

    // Rohkennlinien mit Steigung 1 im Nullpunkt
    double raw (int style, double u)
    {
        switch (style)
        {
            case Saturation2Dsp::tube:
            {
                constexpr double b = 0.35;
                static const double tb = std::tanh (b), slope = 1.0 - tb * tb;
                return (std::tanh (u + b) - tb) / slope;                                   // unsymmetrisch: gerade Obertöne
            }
            case Saturation2Dsp::tape:       return u >= 0.0 ? -std::expm1 (-u) : std::expm1 (u);          // weiches Knie
            case Saturation2Dsp::transistor: return u / std::pow (1.0 + u * u * u * u, 0.25);              // härteres Knie
            case Saturation2Dsp::diode:      return u >= 0.0 ? -std::expm1 (-u) : 0.5 * std::expm1 (2.0 * u); // eine Seite halb so hoch
            case Saturation2Dsp::fold:       return std::sin (u);                                          // faltet zurück
            case Saturation2Dsp::clip:       return juce::jlimit (-1.0, 1.0, u);                           // hart
            default:                         return u;
        }
    }

    // Normierung: Eingang 1 ergibt höchstens etwa Ausgang 1, egal wie viel Drive
    double norm (int style, double k)
    {
        switch (style)
        {
            case Saturation2Dsp::fold: return k < pi * 0.5 ? std::sin (k) : 1.0;
            case Saturation2Dsp::clip: return juce::jmin (k, 1.0);
            case Saturation2Dsp::tube: return juce::jmax (raw (style, k), -raw (style, -k));   // unsymmetrisch: lautere Seite zählt
            default:                   return raw (style, k);
        }
    }
}

// TPT-Zustandsvariablenfilter (g = tan, k = 1/Q, h = 1 / (1 + k g + g^2))
template <typename State>
static inline void svf (State& s, float g, float k, float h, float x, float& lp, float& bp, float& hp) noexcept
{
    hp = (x - (k + g) * s.s1 - s.s2) * h;
    bp = g * hp + s.s1;
    s.s1 = g * hp + bp;
    lp = g * bp + s.s2;
    s.s2 = g * bp + lp;
}

// Tiefpass 1. Ordnung (TPT), G = g / (1 + g)
static inline float onePole (float& z, float G, float x) noexcept
{
    const float v = (x - z) * G;
    const float lp = v + z;
    z = lp + v;
    return lp;
}

void Saturation2Dsp::CrossoverCoeffs::set (double hz, double fs)
{
    const double gd = std::tan (pi * juce::jlimit (1.0, fs * 0.49, hz) / fs);
    g = (float) gd;
    G = (float) (gd / (1.0 + gd));
    h24 = (float) (1.0 / (1.0 + k24 * gd + gd * gd));
    hA = (float) (1.0 / (1.0 + kA * gd + gd * gd));
    hB = (float) (1.0 / (1.0 + kB * gd + gd * gd));
}

float Saturation2Dsp::shape (int style, float x, float k)
{
    if (k < linearK)
        return x;
    return (float) (raw (style, (double) k * x) / norm (style, k));
}

float Saturation2Dsp::autoGainFor (int style, float k)
{
    if (k < linearK)
        return 1.0f;

    constexpr int n = 64;
    constexpr double a = 0.178;   // -15 dBFS Spitze
    const double inv = 1.0 / norm (style, k);
    double y[n], mean = 0.0;
    for (int i = 0; i < n; ++i)
    {
        y[i] = raw (style, k * a * std::sin (2.0 * pi * (i + 0.5) / n)) * inv;
        mean += y[i];
    }
    mean /= n;
    double power = 0.0;
    for (int i = 0; i < n; ++i)
        power += (y[i] - mean) * (y[i] - mean);
    const double rms = std::sqrt (power / n);
    return (float) juce::jlimit (0.1, 10.0, (a / std::sqrt (2.0)) / juce::jmax (1.0e-9, rms));
}

Saturation2Dsp::Saturation2Dsp() = default;
Saturation2Dsp::~Saturation2Dsp() = default;

void Saturation2Dsp::prepare (double sr, int maxBlockSize, int numChannels)
{
    baseRate = sr;
    maxBlock = juce::jmax (1, maxBlockSize);
    chunkSize = juce::jmin (maxBlock, 256);
    preparedChannels = juce::jlimit (1, maxChannels, numChannels);

    for (int i = 0; i < 2; ++i)
    {
        oversamplers[i] = std::make_unique<juce::dsp::Oversampling<float>> (
            (size_t) preparedChannels, (size_t) (i + 1), juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
        oversamplers[i]->initProcessing ((size_t) chunkSize);
    }

    for (auto& bandStates : state)
        for (auto& st : bandStates)
            st.fbBuffer.assign ((size_t) feedbackSize, 0.0f);

    output.reset (sr, 0.02);

    firstBlock = true;
    setupRate();
    reset();
}

int Saturation2Dsp::latencyFor (int os) const
{
    if (os <= 0 || oversamplers[0] == nullptr)
        return 0;
    return juce::roundToInt (oversamplers[juce::jmin (os, 2) - 1]->getLatencyInSamples());
}

void Saturation2Dsp::setupRate()
{
    osRate = baseRate * (1 << oversampling);
    latency = latencyFor (oversampling);

    for (auto& c : crossoverHz)
        c.reset (osRate, 0.03);
    for (auto& b : smooth)
    {
        for (auto* v : { &b.k, &b.comp, &b.toneGain, &b.dynamics, &b.feedback, &b.feedbackDelay, &b.mix, &b.level, &b.panL, &b.panR })
            v->reset (osRate, 0.02);
        for (auto& e : b.eqDb)
            e.reset (osRate, 0.02);
        for (auto& e : b.eq)
            e.lastDb = 1.0e9f;   // Koeffizienten für die neue Rate neu berechnen
    }
    mix.reset (osRate, 0.02);

    envRelease = (float) (1.0 - std::exp (-1.0 / (0.015 * osRate)));
    envSlowCoeff = (float) (1.0 - std::exp (-1.0 / (0.25 * osRate)));
    dcR = (float) (1.0 - 2.0 * pi * 10.0 / osRate);
    fbLpCoeff = (float) (1.0 - std::exp (-2.0 * pi * 8000.0 / osRate));
    styleFadeStep = (float) (1.0 / (0.02 * osRate));
}

void Saturation2Dsp::reset()
{
    for (auto& a : splitState) for (auto& b : a) for (auto& s : b) s = {};
    for (auto& a : allpassState) for (auto& b : a) for (auto& c : b) for (auto& s : c) s = {};
    for (auto& a : dryAllpassState) for (auto& b : a) for (auto& s : b) s = {};

    for (auto& bandStates : state)
        for (auto& st : bandStates)
        {
            st.dcX = st.dcY = st.envIn = st.envOut = st.envSlow = st.tilt = st.fbLp = 0.0f;
            st.fbPos = 0;
            std::fill (st.fbBuffer.begin(), st.fbBuffer.end(), 0.0f);
            for (auto& e : st.eq) e = {};
        }

    for (auto& os : oversamplers)
        if (os != nullptr)
            os->reset();

    snap = true;
    coeffCountdown = 0;
}

void Saturation2Dsp::applyConfig()
{
    setupRate();
    reset();
}

void Saturation2Dsp::process (juce::AudioBuffer<float>& buffer, const Settings& s)
{
    const int channels = juce::jmin (buffer.getNumChannels(), preparedChannels);
    const int n = buffer.getNumSamples();
    if (channels == 0 || n == 0)
        return;

    targetBands = juce::jlimit (1, maxBands, s.bands);
    targetOversampling = juce::jlimit (0, 2, s.oversampling);
    targetSlope = juce::jlimit (0, 2, s.slope);
    targetMidSide = s.midSide;
    autoGain = s.autoGain;

    if (firstBlock)
    {
        firstBlock = false;
        bands = targetBands;
        oversampling = targetOversampling;
        slope = targetSlope;
        midSide = targetMidSide;
        applyConfig();
        switchGain = 1.0f;
        switching = false;
    }

    chunkPeak.fill (0.0f);
    for (int start = 0; start < n; start += chunkSize)
        processChunk (buffer, channels, start, juce::jmin (chunkSize, n - start), s);

    for (int b = 0; b < maxBands; ++b)
        if (chunkPeak[(size_t) b] > bandPeak[(size_t) b].load())
            bandPeak[(size_t) b].store (chunkPeak[(size_t) b]);
}

void Saturation2Dsp::processChunk (juce::AudioBuffer<float>& buffer, int channels, int start, int num, const Settings& s)
{
    // Zielwerte der Glättungen (nach einem Umschalten direkt übernehmen)
    const auto target = [this] (juce::SmoothedValue<float>& v, float value)
    {
        if (snap) v.setCurrentAndTargetValue (value);
        else      v.setTargetValue (value);
    };

    for (int j = 0; j < maxBands - 1; ++j)
        target (crossoverHz[(size_t) j], juce::jlimit (minHz, maxHz, s.crossover[(size_t) j]));

    for (int b = 0; b < maxBands; ++b)
    {
        const auto& p = s.band[(size_t) b];
        auto& sm = smooth[(size_t) b];
        const int style = juce::jlimit (0, numStyles - 1, p.style);
        const float k = driveToGain (p.drive);

        if (style != sm.compStyle || k != sm.compK)
        {
            sm.compStyle = style;
            sm.compK = k;
            sm.compValue = autoGainFor (style, k);
        }

        target (sm.k, k);
        target (sm.comp, autoGain ? sm.compValue : 1.0f);
        target (sm.toneGain, juce::Decibels::decibelsToGain (6.0f * juce::jlimit (-1.0f, 1.0f, p.tone)));
        target (sm.eqDb[0], juce::jlimit (-12.0f, 12.0f, p.bassDb));
        target (sm.eqDb[1], juce::jlimit (-12.0f, 12.0f, p.midDb));
        target (sm.eqDb[2], juce::jlimit (-12.0f, 12.0f, p.presenceDb));
        target (sm.eqDb[3], juce::jlimit (-12.0f, 12.0f, p.trebleDb));
        target (sm.dynamics, juce::jlimit (-1.0f, 1.0f, p.dynamics));
        target (sm.feedback, juce::jlimit (0.0f, 1.0f, p.feedback));
        target (sm.feedbackDelay, (float) juce::jlimit (2.0, (double) feedbackSize - 3.0, osRate / juce::jlimit (10.0f, 5000.0f, p.feedbackHz)));
        target (sm.mix, juce::jlimit (0.0f, 1.0f, p.mix));
        target (sm.level, juce::Decibels::decibelsToGain (p.levelDb, -100.0f));
        const float pan = juce::jlimit (-1.0f, 1.0f, p.pan);
        target (sm.panL, pan > 0.0f ? 1.0f - pan : 1.0f);
        target (sm.panR, pan < 0.0f ? 1.0f + pan : 1.0f);

        if (snap)
        {
            sm.style = sm.prevStyle = style;
            sm.styleFade = 0.0f;
        }
        else if (style != sm.style)
        {
            sm.prevStyle = sm.style;
            sm.style = style;
            sm.styleFade = 1.0f;
        }
    }
    target (mix, juce::jlimit (0.0f, 1.0f, s.mix));
    target (output, juce::Decibels::decibelsToGain (s.outputDb, -100.0f));
    snap = false;

    // Effekt
    if (oversampling > 0)
    {
        auto& os = *oversamplers[oversampling - 1];
        juce::dsp::AudioBlock<float> block (buffer.getArrayOfWritePointers(), (size_t) channels, (size_t) start, (size_t) num);
        auto up = os.processSamplesUp (block);
        float* ptrs[maxChannels] {};
        for (int ch = 0; ch < channels; ++ch)
            ptrs[ch] = up.getChannelPointer ((size_t) ch);
        processOversampled (ptrs, channels, (int) up.getNumSamples());
        os.processSamplesDown (block);
    }
    else
    {
        float* ptrs[maxChannels] {};
        for (int ch = 0; ch < channels; ++ch)
            ptrs[ch] = buffer.getWritePointer (ch, start);
        processOversampled (ptrs, channels, num);
    }

    // Output, Aus-/Einblenden beim Umschalten
    if (targetBands != bands || targetOversampling != oversampling || targetSlope != slope || targetMidSide != midSide)
        switching = true;
    const float fadeOut = (float) (1.0 / (0.005 * baseRate)), fadeIn = (float) (1.0 / (0.01 * baseRate));

    for (int i = 0; i < num; ++i)
    {
        const float g = output.getNextValue();
        if (switching)
            switchGain = juce::jmax (0.0f, switchGain - fadeOut);
        else if (holdSamples > 0)
            --holdSamples;   // Oversampling-Filter laufen nach dem Zurücksetzen erst voll
        else
            switchGain = juce::jmin (1.0f, switchGain + fadeIn);

        for (int ch = 0; ch < channels; ++ch)
            buffer.getWritePointer (ch, start)[i] *= g * switchGain;
    }

    if (switching && switchGain <= 0.0f)
    {
        bands = targetBands;
        oversampling = targetOversampling;
        slope = targetSlope;
        midSide = targetMidSide;
        applyConfig();
        switching = false;
        holdSamples = latency + 16;
    }
}

void Saturation2Dsp::split (int j, int ch, float x, float& low, float& high) noexcept
{
    const auto& c = coeffs[(size_t) j];
    auto* st = splitState[(size_t) j][(size_t) ch].data();
    float lp, bp, hp;

    switch (slope)
    {
        case slope12:
        {
            // LR2: Tiefpass 1. Ordnung zweimal; Allpass 1. Ordnung = 2 LP - x; Hochpass = Allpass - LP2 (gepolt)
            const float lp1 = onePole (st[0].s1, c.G, x);
            const float lp2 = onePole (st[1].s1, c.G, lp1);
            low = lp2;
            high = 2.0f * lp1 - x - lp2;
            break;
        }
        case slope48:
        {
            // LR8: Butterworth 4. Ordnung (Stufen A, B) zweimal; Allpass 4. Ordnung = AP_B (AP_A (x))
            svf (st[0], c.g, kA, c.hA, x, lp, bp, hp);
            const float lpA = lp, apA = lp - kA * bp + hp;
            svf (st[1], c.g, kB, c.hB, lpA, lp, bp, hp);
            const float lp4 = lp;
            svf (st[2], c.g, kB, c.hB, apA, lp, bp, hp);
            const float ap4 = lp - kB * bp + hp;
            svf (st[3], c.g, kA, c.hA, lp4, lp, bp, hp);
            svf (st[4], c.g, kB, c.hB, lp, lp, bp, hp);
            low = lp;
            high = ap4 - lp;
            break;
        }
        default:
        {
            // LR4: Butterworth 2. Ordnung zweimal; Hochpass = Allpass - Tiefpass (Summe exakt der Allpass)
            svf (st[0], c.g, k24, c.h24, x, lp, bp, hp);
            const float ap = lp - k24 * bp + hp;
            const float lp1 = lp;
            svf (st[1], c.g, k24, c.h24, lp1, lp, bp, hp);
            low = lp;
            high = ap - lp;
            break;
        }
    }
}

float Saturation2Dsp::allpass (Svf* st, int j, float x) const noexcept
{
    const auto& c = coeffs[(size_t) j];
    float lp, bp, hp;
    switch (slope)
    {
        case slope12:
            return 2.0f * onePole (st[0].s1, c.G, x) - x;
        case slope48:
            svf (st[0], c.g, kA, c.hA, x, lp, bp, hp);
            x = lp - kA * bp + hp;
            svf (st[1], c.g, kB, c.hB, x, lp, bp, hp);
            return lp - kB * bp + hp;
        default:
            svf (st[0], c.g, k24, c.h24, x, lp, bp, hp);
            return lp - k24 * bp + hp;
    }
}

void Saturation2Dsp::updateEq (BandSmooth& sm, int)
{
    static constexpr float freqs[4] { bassHz, midHz, presenceHz, trebleHz };
    for (int e = 0; e < 4; ++e)
    {
        const float db = sm.eqDb[(size_t) e].skip (16);
        auto& c = sm.eq[(size_t) e];
        if (db == c.lastDb)
            continue;
        c.lastDb = db;
        c.active = std::abs (db) > 0.01f;
        if (! c.active)
            continue;

        const double A = std::pow (10.0, db / 40.0);
        const double w = std::tan (pi * juce::jmin ((double) freqs[e], osRate * 0.45) / osRate);
        double g = w, k, m0 = 1.0, m1, m2 = 0.0;
        constexpr double shelfQ = 0.7071;

        if (e == 0)        // Bass: Kuhschwanz unten
        {
            g = w / std::sqrt (A); k = 1.0 / shelfQ; m1 = k * (A - 1.0); m2 = A * A - 1.0;
        }
        else if (e == 3)   // Treble: Kuhschwanz oben
        {
            g = w * std::sqrt (A); k = 1.0 / shelfQ; m0 = A * A; m1 = k * (1.0 - A) * A; m2 = 1.0 - A * A;
        }
        else               // Mid (Q 0,7) und Presence (Q 1): Glocke
        {
            const double q = e == 1 ? 0.7 : 1.0;
            k = 1.0 / (q * A); m1 = k * (A * A - 1.0);
        }

        const double a1 = 1.0 / (1.0 + g * (g + k));
        c.a1 = (float) a1;
        c.a2 = (float) (g * a1);
        c.a3 = (float) (g * g * a1);
        c.m0 = (float) m0;
        c.m1 = (float) m1;
        c.m2 = (float) m2;
    }
}

void Saturation2Dsp::processOversampled (float* const* data, int channels, int num)
{
    const int numBands = bands, numSplits = bands - 1;
    const bool ms = midSide && channels == 2;
    float bandIn[maxBands][maxChannels] {};

    for (int i = 0; i < num; ++i)
    {
        // Trennfrequenzen und Klangregelung alle 16 Samples neu (geglättet; Trennungen aufsteigend, Faktor >= 1,2)
        if (--coeffCountdown <= 0)
        {
            coeffCountdown = 16;
            const float top = (float) juce::jmin ((double) maxHz, osRate * 0.45);
            float prev = minHz / 1.2f;
            for (int j = 0; j < maxBands - 1; ++j)
            {
                const float f = juce::jmin (top, juce::jmax (crossoverHz[(size_t) j].skip (16), prev * 1.2f));
                coeffs[(size_t) j].set (f, osRate);
                edges[(size_t) j] = f;
                prev = f;
            }
            for (int b = 0; b < numBands; ++b)
            {
                const double lo = b == 0 ? minHz : edges[(size_t) b - 1];
                const double hi = b == numBands - 1 ? maxHz : edges[(size_t) b];
                const double centre = std::sqrt (lo * juce::jmax (lo, hi));
                tiltCoeff[(size_t) b] = (float) (1.0 - std::exp (-2.0 * pi * centre / osRate));
                updateEq (smooth[(size_t) b], b);
            }
        }

        float in[maxChannels] {};
        for (int ch = 0; ch < channels; ++ch)
            in[ch] = data[ch][i];
        if (ms)
        {
            const float l = in[0], r = in[1];
            in[0] = 0.5f * (l + r);
            in[1] = 0.5f * (l - r);
        }

        // Weiche
        float dry[maxChannels] {};
        for (int ch = 0; ch < channels; ++ch)
        {
            float rest = in[ch];

            // Original für den globalen Mix durch dieselben Allpässe wie die Bandsumme -
            // sonst löscht z.B. Mix 50 % an den Trennfrequenzen aus
            dry[ch] = rest;
            for (int m = 0; m < numSplits; ++m)
                dry[ch] = allpass (dryAllpassState[(size_t) m][(size_t) ch].data(), m, dry[ch]);

            for (int j = 0; j < numSplits; ++j)
                split (j, ch, rest, bandIn[j][ch], rest);
            bandIn[numSplits][ch] = rest;

            // tiefe Bänder durch die Allpässe der höheren Trennungen (gleiche Phase -> flache Summe)
            for (int j = 0; j + 1 < numSplits; ++j)
                for (int m = j + 1; m < numSplits; ++m)
                    bandIn[j][ch] = allpass (allpassState[(size_t) j][(size_t) m][(size_t) ch].data(), m, bandIn[j][ch]);
        }

        // Bänder
        float sum[maxChannels] {};
        for (int b = 0; b < numBands; ++b)
        {
            auto& sm = smooth[(size_t) b];
            const float k = sm.k.getNextValue(), comp = sm.comp.getNextValue(), gH = sm.toneGain.getNextValue();
            const float dyn = sm.dynamics.getNextValue(), fb = sm.feedback.getNextValue() * 0.95f;
            const float delay = sm.feedbackDelay.getNextValue();
            const float m = sm.mix.getNextValue(), level = sm.level.getNextValue();
            const float pan[maxChannels] { sm.panL.getNextValue(), sm.panR.getNextValue() };
            const bool linear = k < linearK;
            const bool fading = sm.styleFade > 0.0f;
            const float inv = linear ? 1.0f : (float) (1.0 / norm (sm.style, k));
            const float invPrev = fading && ! linear ? (float) (1.0 / norm (sm.prevStyle, k)) : 1.0f;
            const float fade = sm.styleFade;
            if (fading)
                sm.styleFade = juce::jmax (0.0f, sm.styleFade - styleFadeStep);

            const float tiltA = tiltCoeff[(size_t) b];

            for (int ch = 0; ch < channels; ++ch)
            {
                auto& st = state[(size_t) b][(size_t) ch];
                const float x = bandIn[b][ch];

                // Rückkopplung, auf die Feedback-Frequenz gestimmt
                float u = x;
                if (fb > 0.0f || st.fbLp != 0.0f)
                {
                    float rp = (float) st.fbPos - delay;
                    if (rp < 0.0f)
                        rp += (float) feedbackSize;
                    const int r0 = juce::jlimit (0, feedbackSize - 1, (int) rp);
                    const float frac = rp - (float) r0;
                    const float d0 = st.fbBuffer[(size_t) r0], d1 = st.fbBuffer[(size_t) ((r0 + 1) & (feedbackSize - 1))];
                    st.fbLp += fbLpCoeff * (d0 + frac * (d1 - d0) - st.fbLp);
                    if (std::abs (st.fbLp) < 1.0e-15f)
                        st.fbLp = 0.0f;
                    u = x + fb * st.fbLp;
                }

                // Kennlinie (Drive 0 = linear); Gleichanteil der Verzerrung entfernen
                float y = u;
                if (! linear)
                {
                    float shaped = (float) raw (sm.style, (double) k * u) * inv;
                    if (fading)
                        shaped += fade * ((float) raw (sm.prevStyle, (double) k * u) * invPrev - shaped);

                    const float diff = shaped - u;
                    st.dcY = diff - st.dcX + dcR * st.dcY;
                    st.dcX = diff;
                    y = u + st.dcY;
                }

                st.fbBuffer[(size_t) st.fbPos] = y;
                st.fbPos = (st.fbPos + 1) & (feedbackSize - 1);

                // Dynamics. Spitzenwert-Hüllkurven mit sofortigem Anstieg (reagieren im selben Sample auf einen
                // Schlag, sonst gäbe es am Anfang jedes Transienten eine Spitze).
                //  + : Hüllkurve des Ausgangs an die des Eingangs angleichen (holt die Dynamik vor der Sättigung zurück)
                //  - : weiter verdichten - Ausgang gegen seinen eigenen langsamen Mittelwert (250 ms) ziehen
                const float ain = std::abs (u), aout = std::abs (y);
                st.envIn = ain > st.envIn ? ain : st.envIn + envRelease * (ain - st.envIn);
                st.envOut = aout > st.envOut ? aout : st.envOut + envRelease * (aout - st.envOut);
                st.envSlow += envSlowCoeff * (st.envOut - st.envSlow);
                if (dyn > 1.0e-4f)
                    y *= juce::jlimit (0.25f, 4.0f, std::pow ((st.envIn + 1.0e-5f) / (st.envOut + 1.0e-5f), dyn));
                else if (dyn < -1.0e-4f)
                    y *= juce::jlimit (0.25f, 4.0f, std::pow ((st.envSlow + 1.0e-5f) / (st.envOut + 1.0e-5f), -0.6f * dyn));

                // Auto-Gain (bei Drive 0 genau 1)
                y *= comp;

                // Tone: Kippen um die Bandmitte
                st.tilt += tiltA * (y - st.tilt);
                y = st.tilt / gH + (y - st.tilt) * gH;

                // Bass, Mid, Presence, Treble
                for (int e = 0; e < 4; ++e)
                {
                    const auto& c = sm.eq[(size_t) e];
                    auto& z = st.eq[(size_t) e];
                    if (! c.active)
                    {
                        z = {};
                        continue;
                    }
                    const float v3 = y - z.s2;
                    const float v1 = c.a1 * z.s1 + c.a2 * v3;
                    const float v2 = z.s2 + c.a2 * z.s1 + c.a3 * v3;
                    z.s1 = 2.0f * v1 - z.s1;
                    z.s2 = 2.0f * v2 - z.s2;
                    y = c.m0 * y + c.m1 * v1 + c.m2 * v2;
                }

                y = (x + m * (y - x)) * level;
                if (channels == 2)
                    y *= pan[ch];
                sum[ch] += y;
                chunkPeak[(size_t) b] = juce::jmax (chunkPeak[(size_t) b], std::abs (y));
            }
        }

        const float wet = mix.getNextValue();
        float out[maxChannels] {};
        for (int ch = 0; ch < channels; ++ch)
            out[ch] = dry[ch] + wet * (sum[ch] - dry[ch]);
        if (ms)
        {
            const float mid = out[0], side = out[1];
            out[0] = mid + side;
            out[1] = mid - side;
        }
        for (int ch = 0; ch < channels; ++ch)
            data[ch][i] = out[ch];
    }
}

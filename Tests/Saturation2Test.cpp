// Messprogramm für FH Saturation 2 - läuft im Release-CI, Release nur wenn alles grün ist.
#include "Saturation2Dsp.h"
#include "PbTest.h"
#include <juce_dsp/juce_dsp.h>
#include <memory>
#include <vector>

namespace
{
    constexpr double sr = 48000.0;
    constexpr int block = 512;

    using Settings = Saturation2Dsp::Settings;

    std::unique_ptr<Saturation2Dsp> makeDsp (int channels = 2)
    {
        auto d = std::make_unique<Saturation2Dsp>();
        d->prepare (sr, block, channels);
        return d;
    }

    Settings linear (int bands, int os)
    {
        Settings s;
        s.bands = bands;
        s.oversampling = os;
        for (auto& b : s.band)
            b.drive = 0.0f;
        return s;
    }

    /** Wie ein Host: in Blöcken verarbeiten. onBlock darf die Einstellungen pro Block ändern. */
    void run (Saturation2Dsp& d, pbtest::Buffer& x, Settings& s, std::function<void (int, Settings&)> onBlock = {})
    {
        for (int start = 0, index = 0; start < x.getNumSamples(); start += block, ++index)
        {
            if (onBlock)
                onBlock (index, s);
            const int n = juce::jmin (block, x.getNumSamples() - start);
            pbtest::Buffer view (x.getArrayOfWritePointers(), x.getNumChannels(), start, n);
            d.process (view, s);
        }
    }

    /** Betragsgang aus der Impulsantwort (dB je FFT-Bin). */
    std::vector<float> responseDb (const pbtest::Buffer& ir, int order = 15)
    {
        const int n = 1 << order;
        std::vector<float> data ((size_t) n * 2, 0.0f);
        for (int i = 0; i < juce::jmin (n, ir.getNumSamples()); ++i)
            data[(size_t) i] = ir.getSample (0, i);
        juce::dsp::FFT fft (order);
        fft.performFrequencyOnlyForwardTransform (data.data());
        std::vector<float> db ((size_t) n / 2);
        for (int i = 0; i < n / 2; ++i)
            db[(size_t) i] = pbtest::toDb (data[(size_t) i]);
        return db;
    }

    /** größte Abweichung von 0 dB zwischen lo und hi */
    float maxDeviationDb (const std::vector<float>& db, double lo, double hi, int order = 15)
    {
        const double binHz = sr / (1 << order);
        float m = 0.0f;
        for (int i = juce::jmax (1, (int) (lo / binHz)); i <= (int) (hi / binHz); ++i)
            m = juce::jmax (m, std::abs (db[(size_t) i]));
        return m;
    }

    float measureFlatness (Settings s, double hi = 20000.0)
    {
        auto d = makeDsp();
        auto x = pbtest::impulse (1 << 15, 0);
        run (*d, x, s);
        return maxDeviationDb (responseDb (x), 20.0, hi);
    }

    /** Klirrfaktor (Obertöne 2..9 zur Grundwelle) eines 1-kHz-Sinus bei -12 dBFS. */
    float thd (Settings s, int channels = 2)
    {
        auto d = makeDsp (channels);
        auto x = pbtest::sine (1000.0, 1.0, sr, 0.25f, channels);
        run (*d, x, s);
        const int start = 24000, len = 24000;
        const float f = pbtest::magnitudeAt (x, 1000.0, sr, 0, start, len);
        double h = 0.0;
        for (int k = 2; k <= 9; ++k)
        {
            const float a = pbtest::magnitudeAt (x, 1000.0 * k, sr, 0, start, len);
            h += (double) a * a;
        }
        return (float) (std::sqrt (h) / juce::jmax (1.0e-9f, f));
    }

    float crest (const pbtest::Buffer& b, int start)
    {
        return pbtest::peak (b, start) / juce::jmax (1.0e-9f, pbtest::rms (b, start));
    }

    /** Trommelartiges Signal: alle 100 ms ein abklingender 200-Hz-Schlag. */
    pbtest::Buffer hits (double seconds)
    {
        auto b = pbtest::silence (seconds, sr);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const double t = std::fmod (i / sr, 0.1);
                b.setSample (ch, i, (float) (0.8 * std::exp (-t * 40.0) * std::sin (juce::MathConstants<double>::twoPi * 200.0 * i / sr)));
            }
        return b;
    }
}

int main()
{
    pbtest::Report r ("FH Saturation 2");
    const auto names = Saturation2Dsp::styleNames();
    const char* osNames[] = { "aus", "2x", "4x" };

    // --- Stille ---------------------------------------------------------------------
    {
        auto d = makeDsp();
        Settings s;
        for (auto& b : s.band) { b.drive = 1.0f; b.style = Saturation2Dsp::tube; }
        auto x = pbtest::silence (0.5, sr);
        run (*d, x, s);
        r.check (pbtest::peak (x) < 1.0e-6f, "Stille bleibt still (Tube, Drive 100 %)");
    }

    // --- Bänder summieren flach bei Drive 0 -------------------------------------------
    for (int os = 0; os <= 2; ++os)
    {
        float worst = 0.0f;
        for (int bands = 1; bands <= 6; ++bands)
            worst = juce::jmax (worst, measureFlatness (linear (bands, os)));
        r.check (worst < 0.05f, juce::String ("Drive 0, 1..6 Bänder, Oversampling ") + osNames[os]
                                    + ": Summe flach 20 Hz..20 kHz (max. Abweichung " + pbtest::fmt (worst, 3) + " dB)");
    }
    {
        auto s = linear (6, 0);
        s.crossover = { 40.0f, 90.0f, 700.0f, 6000.0f, 19000.0f };
        const float dev = measureFlatness (s);
        r.check (dev < 0.05f, "Drive 0, 6 Bänder mit ungewöhnlichen Trennungen: flach (" + pbtest::fmt (dev, 3) + " dB)");

        s.crossover = { 5000.0f, 300.0f, 300.0f, 100.0f, 50.0f };   // unsortiert / zu eng: DSP sortiert selbst
        const float dev2 = measureFlatness (s);
        r.check (dev2 < 0.05f, "Drive 0, unsortierte Trennfrequenzen: flach (" + pbtest::fmt (dev2, 3) + " dB)");
    }
    {
        auto s = linear (4, 2);
        s.mix = 0.5f;
        const float dev = measureFlatness (s);
        r.check (dev < 0.05f, "Drive 0, globaler Mix 50 %, 4 Bänder, 4x: flach, keine Auslöschung (" + pbtest::fmt (dev, 3) + " dB)");

        auto s2 = linear (5, 0);
        for (auto& b : s2.band) b.mix = 0.3f;
        const float dev2 = measureFlatness (s2);
        r.check (dev2 < 0.05f, "Drive 0, Band-Mix 30 %: flach (" + pbtest::fmt (dev2, 3) + " dB)");
    }

    // --- Harmonische steigen mit Drive ---------------------------------------------------
    for (int style = 0; style < Saturation2Dsp::numStyles; ++style)
    {
        Settings s = linear (1, 0);
        s.band[0].style = style;
        juce::String line;
        float last = -1.0f;
        bool rising = true;
        for (float drive : { 0.0f, 0.15f, 0.3f, 0.5f, 0.75f, 1.0f })
        {
            s.band[0].drive = drive;
            const float t = thd (s);
            line << pbtest::fmt (100.0f * t, 2) << "% ";
            if (drive == 0.0f)
                rising = t < 1.0e-4f;
            else if (style == Saturation2Dsp::fold && drive == 1.0f)
                rising = rising && t > 0.5f;   // Fold faltet ab hier mehrfach: Grundton schwankt, Obertöne bleiben stark
            else
                rising = rising && t > last;
            last = t;
        }
        r.check (rising, names[style] + ": Klirrfaktor 0 bei Drive 0 und steigt mit Drive (" + line.trim() + ")"
                             + (style == Saturation2Dsp::fold ? juce::String (", ab 75 % mehrfach gefaltet") : juce::String()));
    }
    {
        Settings s = linear (4, 1);
        s.band[1].drive = 0.6f;   // Band 2 enthält 1 kHz (150..1500 Hz)
        s.band[1].style = Saturation2Dsp::tube;
        const float t = thd (s);
        s.band[1].drive = 0.0f;
        s.band[0].drive = 1.0f;   // Band 1 (unter 150 Hz) trifft 1 kHz nicht
        const float t0 = thd (s);
        r.check (t > 0.02f && t0 < 0.002f, "Multiband: nur das Band mit dem Signal verzerrt (" + pbtest::fmt (100 * t, 2) + " % / "
                                               + pbtest::fmt (100 * t0, 3) + " %)");
    }
    {
        Settings s = linear (1, 0);
        s.band[0].style = Saturation2Dsp::tube;
        s.band[0].drive = 0.5f;
        auto d = makeDsp();
        auto x = pbtest::sine (1000.0, 1.0, sr, 0.25f);
        run (*d, x, s);
        const float h2 = pbtest::magnitudeAt (x, 2000.0, sr, 0, 24000, 24000), h3 = pbtest::magnitudeAt (x, 3000.0, sr, 0, 24000, 24000);
        r.check (h2 > h3 * 0.3f, "Tube: deutliche gerade Obertöne (k2 " + pbtest::fmt (pbtest::toDb (h2), 1) + " dB, k3 "
                                      + pbtest::fmt (pbtest::toDb (h3), 1) + " dB)");
    }

    // --- Latenz je Oversampling -----------------------------------------------------------
    for (int os = 0; os <= 2; ++os)
    {
        auto d = makeDsp();
        auto s = linear (1, os);
        auto x = pbtest::impulse (8192, 3000);
        run (*d, x, s);
        const int measured = pbtest::indexOfPeak (x) - 3000;
        const int reported = d->getLatency();
        const bool ok = measured == reported && (os != 0 || reported == 0);
        r.check (ok, juce::String ("Latenz Oversampling ") + osNames[os] + ": gemeldet " + juce::String (reported) + ", gemessen "
                         + juce::String (measured) + " Samples (" + pbtest::fmt ((float) (reported * 1000.0 / sr), 2) + " ms bei 48 kHz)");
    }
    {
        // Latenz mit Bändern und Mix 50 %: Original und Effekt zeitgleich (Sinus 3 kHz, Drive 0 -> Pegel unverändert)
        auto d = makeDsp();
        auto s = linear (3, 2);
        s.mix = 0.5f;
        auto x = pbtest::sine (3000.0, 0.5, sr, 0.5f);
        run (*d, x, s);
        const float level = pbtest::toDb (pbtest::magnitudeAt (x, 3000.0, sr, 0, 12000, 12000) / 0.5f);
        r.check (pbtest::near (level, 0.0f, 0.05f), "Mix 50 % mit 4x und 3 Bändern: Pegel " + pbtest::fmt (level, 3) + " dB");
    }

    // --- Level je Band, Tone, Dynamics, Feedback ----------------------------------------------
    {
        auto d = makeDsp();
        auto s = linear (3, 0);
        s.band[0].levelDb = -12.0f;
        auto x = pbtest::sine (25.0, 1.0, sr, 0.5f);   // weit unter der Trennung 150 Hz
        run (*d, x, s);
        const float level = pbtest::toDb (pbtest::magnitudeAt (x, 25.0, sr, 0, 24000, 24000) / 0.5f);
        r.check (pbtest::near (level, -12.0f, 0.1f), "Level Band 1 -12 dB: 25 Hz kommt mit " + pbtest::fmt (level, 2) + " dB");
    }
    {
        Settings s = linear (1, 0);
        s.band[0].drive = 0.5f;
        s.band[0].tone = 1.0f;
        auto a = makeDsp(); auto xa = pbtest::sine (1000.0, 1.0, sr, 0.25f); run (*a, xa, s);
        s.band[0].tone = -1.0f;
        auto b = makeDsp(); auto xb = pbtest::sine (1000.0, 1.0, sr, 0.25f); run (*b, xb, s);
        const float bright = pbtest::magnitudeAt (xa, 5000.0, sr, 0, 24000, 24000), dark = pbtest::magnitudeAt (xb, 5000.0, sr, 0, 24000, 24000);
        const float diff = pbtest::toDb (bright) - pbtest::toDb (dark);
        r.check (diff > 8.0f, "Tone hell gegen dunkel: 5. Oberton " + pbtest::fmt (diff, 1) + " dB lauter");
    }
    {
        Settings s = linear (1, 0);
        s.band[0].drive = 0.3f;
        float c[3];
        for (int i = 0; i < 3; ++i)
        {
            s.band[0].dynamics = (float) (i - 1);
            auto d = makeDsp();
            auto x = hits (1.0);
            run (*d, x, s);
            c[i] = crest (x, 4800);
        }
        r.check (c[0] < c[1] && c[1] < c[2], "Dynamics -1/0/+1: Crestfaktor " + pbtest::fmt (c[0]) + " < " + pbtest::fmt (c[1]) + " < " + pbtest::fmt (c[2]));
    }
    {
        auto s = linear (3, 0);
        for (auto& b : s.band) b.feedback = 0.8f;
        const float dev = measureFlatness (s);
        r.check (dev > 1.0f, "Feedback 80 % färbt (Resonanz, Abweichung " + pbtest::fmt (dev, 1) + " dB)");
    }

    // --- Extremwerte: keine NaN, begrenzt ----------------------------------------------------
    {
        bool finite = true;
        float worst = 0.0f;
        for (int os = 0; os <= 2; os += 2)
            for (int style = 0; style < Saturation2Dsp::numStyles; ++style)
                for (float dyn : { -1.0f, 1.0f })
                {
                    Settings s;
                    s.bands = 6;
                    s.oversampling = os;
                    for (auto& b : s.band)
                    {
                        b.style = style; b.drive = 1.0f; b.feedback = 1.0f; b.dynamics = dyn; b.tone = 1.0f; b.levelDb = 12.0f;
                    }
                    s.outputDb = 0.0f;
                    auto d = makeDsp();
                    auto x = pbtest::noise (1.0, sr, 4.0f);   // +12 dBFS
                    run (*d, x, s);
                    finite = finite && pbtest::allFinite (x);
                    worst = juce::jmax (worst, pbtest::peak (x));
                }
        r.check (finite, "Rauschen +12 dBFS, Drive/Feedback/Level max, alle Stile: keine ungültigen Werte");
        r.check (worst < 400.0f, "dabei begrenzt (Spitze " + pbtest::fmt (pbtest::toDb (worst), 1) + " dBFS)");
    }

    // --- Umschalten ohne Knackser ------------------------------------------------------------
    {
        // Sprung beim Umschalten im Vergleich zu den größten Sprüngen des Signals davor und danach
        // (Clip mit viel Drive hat selbst steile Flanken - verglichen wird also mit dem eigenen Klang)
        struct Event { int block; const char* what; };
        const Event events[] = { { 50, "Bänder 3->5" }, { 100, "Oversampling aus->4x" }, { 150, "Stil Tape->Clip" },
                                 { 200, "Drive 40->90 %" }, { 250, "Trennung 150->1200 Hz" }, { 300, "Oversampling 4x->aus" },
                                 { 350, "Mix 100->0 %" }, { 400, "Bänder 5->2" }, { 450, "Flanke 24->48 dB/Okt" },
                                 { 500, "L/R->M/S" }, { 550, "Flanke 48->12 dB/Okt" }, { 600, "Bass +12 dB" },
                                 { 650, "Pan Band 1 ganz rechts" }, { 700, "Auto-Gain aus" } };
        auto d = makeDsp();
        Settings s;
        for (auto& b : s.band) b.drive = 0.4f;
        auto x = pbtest::sine (200.0, 10.0, sr, 0.5f);
        run (*d, x, s, [] (int blockIndex, Settings& st)
        {
            if (blockIndex == 50)  st.bands = 5;
            if (blockIndex == 100) st.oversampling = 2;
            if (blockIndex == 150) for (auto& b : st.band) b.style = Saturation2Dsp::clip;
            if (blockIndex == 200) for (auto& b : st.band) b.drive = 0.9f;
            if (blockIndex == 250) st.crossover[0] = 1200.0f;
            if (blockIndex == 300) st.oversampling = 0;
            if (blockIndex == 350) st.mix = 0.0f;
            if (blockIndex == 400) st.bands = 2;
            if (blockIndex == 450) st.slope = Saturation2Dsp::slope48;
            if (blockIndex == 500) st.midSide = true;
            if (blockIndex == 550) st.slope = Saturation2Dsp::slope12;
            if (blockIndex == 600) { st.mix = 1.0f; for (auto& b : st.band) b.bassDb = 12.0f; }
            if (blockIndex == 650) st.band[0].pan = 1.0f;
            if (blockIndex == 700) st.autoGain = false;
        });

        const auto stepIn = [&x] (int fromBlock, int toBlock)
        {
            pbtest::Buffer view (x.getArrayOfWritePointers(), 1, fromBlock * block, (toBlock - fromBlock) * block);
            return pbtest::maxStep (view);
        };

        bool ok = pbtest::allFinite (x);
        juce::String worst;
        float worstRatio = 0.0f;
        for (auto& e : events)
        {
            const float around = juce::jmax (stepIn (e.block - 20, e.block), stepIn (e.block + 12, e.block + 30));
            const float at = stepIn (e.block, e.block + 12);
            const float ratio = at / juce::jmax (1.0e-4f, around);
            if (ratio > worstRatio) { worstRatio = ratio; worst = e.what; }
            ok = ok && at <= around * 1.25f + 0.005f;
        }
        r.check (ok, "Umschalten (Bänder, Oversampling, Stil, Drive, Trennung, Mix, Flanke, M/S, EQ, Pan, Auto-Gain) ohne Knackser: schlimmster Fall " + worst
                         + ", Sprung " + pbtest::fmt (worstRatio, 2) + "x des normalen");
    }

    // --- 1.1: Trennflanke ----------------------------------------------------------------------
    for (int slope = 0; slope < 3; ++slope)
    {
        float worst = 0.0f;
        for (int bands = 2; bands <= 6; ++bands)
        {
            auto s = linear (bands, slope == 1 ? 2 : 0);
            s.slope = slope;
            worst = juce::jmax (worst, measureFlatness (s));
        }

        // Tiefes Band allein (Trennung 1 kHz): Dämpfung zwei Oktaven darüber
        auto s = linear (2, 0);
        s.slope = slope;
        s.crossover[0] = 1000.0f;
        s.band[1].levelDb = -150.0f;
        auto d = makeDsp();
        auto x = pbtest::impulse (1 << 15, 0);
        run (*d, x, s);
        const auto db = responseDb (x);
        const double binHz = sr / (1 << 15);
        const float atFc = db[(size_t) juce::roundToInt (1000.0 / binHz)], at4 = db[(size_t) juce::roundToInt (4000.0 / binHz)];
        // Sollwert Linkwitz-Riley |LP| = 1 / (1 + w^n), w mit der Frequenzverzerrung der bilinearen Abbildung
        const double w = std::tan (juce::MathConstants<double>::pi * 4000.0 / sr) / std::tan (juce::MathConstants<double>::pi * 1000.0 / sr);
        const int order = 2 << slope;   // 2, 4, 8
        const float target = pbtest::toDb ((float) (1.0 / (1.0 + std::pow (w, order))));
        const float expected[] { target, target, target };
        r.check (worst < 0.05f && pbtest::near (atFc, -6.0f, 0.3f) && pbtest::near (at4, expected[slope], 1.5f),
                 Saturation2Dsp::slopeNames()[slope] + ": Summe flach (" + pbtest::fmt (worst, 3) + " dB), tiefes Band bei 1 kHz "
                     + pbtest::fmt (atFc, 1) + " dB, bei 4 kHz " + pbtest::fmt (at4, 1) + " dB (soll " + pbtest::fmt (expected[slope], 1) + ")");
    }

    // --- 1.1: Mitte/Seite ---------------------------------------------------------------------
    {
        auto s = linear (4, 0);
        s.midSide = true;
        const float dev = measureFlatness (s);
        r.check (dev < 0.05f, "M/S, Drive 0: flach (" + pbtest::fmt (dev, 3) + " dB)");

        // nur Mitte (Pan -1 im M/S-Modus): reine Seite (L = -R) verschwindet, Mono bleibt
        auto ms = linear (1, 0);
        ms.midSide = true;
        ms.band[0].pan = -1.0f;
        auto d1 = makeDsp();
        auto side = pbtest::sine (1000.0, 0.5, sr, 0.5f);
        side.applyGain (1, 0, side.getNumSamples(), -1.0f);
        run (*d1, side, ms);
        auto d2 = makeDsp();
        auto mono = pbtest::sine (1000.0, 0.5, sr, 0.5f);
        run (*d2, mono, ms);
        const float sideDb = pbtest::toDb (pbtest::peak (side, 4800) / 0.5f), monoDb = pbtest::toDb (pbtest::peak (mono, 4800) / 0.5f);
        r.check (sideDb < -80.0f && pbtest::near (monoDb, 0.0f, 0.05f), "M/S, Pan ganz Mitte: Seite " + pbtest::fmt (sideDb, 1)
                                                                            + " dB, Mono " + pbtest::fmt (monoDb, 2) + " dB");

        // M/S mit Drive: Mono-Signal verzerrt wie L/R, Seite bleibt 0
        auto msd = linear (1, 0);
        msd.midSide = true;
        msd.band[0].drive = 0.6f;
        auto d3 = makeDsp();
        auto m3 = pbtest::sine (1000.0, 0.5, sr, 0.5f);
        run (*d3, m3, msd);
        float diff = 0.0f;
        for (int i = 0; i < m3.getNumSamples(); ++i)
            diff = juce::jmax (diff, std::abs (m3.getSample (0, i) - m3.getSample (1, i)));
        r.check (diff < 1.0e-5f, "M/S mit Drive, Mono-Eingang: L und R bleiben gleich (Unterschied " + pbtest::fmt (diff, 7) + ")");
    }

    // --- 1.1: Pan je Band ------------------------------------------------------------------------
    {
        auto s = linear (1, 0);
        s.band[0].pan = 1.0f;
        auto d = makeDsp();
        auto x = pbtest::sine (1000.0, 0.5, sr, 0.5f);
        run (*d, x, s);
        const float l = pbtest::peak (x, 4800, -1, 0), rr = pbtest::peak (x, 4800, -1, 1);
        r.check (l < 1.0e-6f && pbtest::near (pbtest::toDb (rr / 0.5f), 0.0f, 0.05f), "Pan ganz rechts: links " + pbtest::fmt (pbtest::toDb (l), 0)
                                                                                      + " dB, rechts " + pbtest::fmt (pbtest::toDb (rr / 0.5f), 2) + " dB");
    }

    // --- 1.1: Bass, Mid, Presence, Treble ------------------------------------------------------------
    {
        struct Case { const char* name; float Saturation2Dsp::Band::* field; double hz; double offHz; };
        const Case cases[] { { "Bass", &Saturation2Dsp::Band::bassDb, 30.0, 2000.0 },
                             { "Mid", &Saturation2Dsp::Band::midDb, Saturation2Dsp::midHz, 15000.0 },
                             { "Presence", &Saturation2Dsp::Band::presenceDb, Saturation2Dsp::presenceHz, 100.0 },
                             { "Treble", &Saturation2Dsp::Band::trebleDb, 18000.0, 500.0 } };
        for (auto& c : cases)
        {
            auto s = linear (2, 1);
            for (auto& b : s.band) b.*(c.field) = 6.0f;
            auto d = makeDsp();
            auto x = pbtest::impulse (1 << 15, 0);
            run (*d, x, s);
            const auto db = responseDb (x);
            const double binHz = sr / (1 << 15);
            const float on = db[(size_t) juce::roundToInt (c.hz / binHz)], off = db[(size_t) juce::roundToInt (c.offHz / binHz)];
            r.check (pbtest::near (on, 6.0f, 0.5f) && std::abs (off) < 0.5f, juce::String (c.name) + " +6 dB: " + pbtest::fmt (on, 2) + " dB bei "
                                                                         + juce::String (juce::roundToInt (c.hz)) + " Hz, " + pbtest::fmt (off, 2) + " dB bei "
                                                                         + juce::String (juce::roundToInt (c.offHz)) + " Hz");
        }
    }

    // --- 1.1: Feedback-Frequenz ---------------------------------------------------------------------
    {
        auto s = linear (1, 0);
        s.band[0].feedback = 0.8f;
        s.band[0].feedbackHz = 500.0f;
        auto d = makeDsp();
        auto x = pbtest::impulse (1 << 15, 0);
        run (*d, x, s);
        const auto db = responseDb (x);
        const double binHz = sr / (1 << 15);
        float peakDb = -200.0f;
        double peakHz = 0.0;
        for (int i = juce::roundToInt (300.0 / binHz); i <= juce::roundToInt (750.0 / binHz); ++i)
            if (db[(size_t) i] > peakDb) { peakDb = db[(size_t) i]; peakHz = i * binHz; }
        r.check (std::abs (peakHz - 500.0) < 15.0 && peakDb > 6.0f, "Feedback-Frequenz 500 Hz: Resonanz bei " + juce::String (juce::roundToInt (peakHz))
                                                                       + " Hz, +" + pbtest::fmt (peakDb, 1) + " dB");
    }

    // --- 1.1: Auto-Gain, Standard-Einstellung -----------------------------------------------------------
    {
        // Standardwerte des Plugins: 3 Bänder, Drive 20 %, Tube/Tape/Transistor, Auto-Gain an
        Settings s;
        s.band[0].style = Saturation2Dsp::tube;
        s.band[1].style = Saturation2Dsp::tape;
        s.band[2].style = Saturation2Dsp::transistor;
        const float a = juce::Decibels::decibelsToGain (-18.0f);
        juce::String line;
        float worstGain = 0.0f, worstThd = -200.0f;
        for (double hz : { 63.0, 250.0, 1000.0, 4000.0 })
        {
            auto d = makeDsp();
            auto x = pbtest::sine (hz, 1.0, sr, a);
            run (*d, x, s);
            const float g = pbtest::toDb (pbtest::magnitudeAt (x, hz, sr, 0, 24000, 24000) / a);
            double h = 0.0;
            for (int k = 2; k <= 5; ++k)
                if (hz * k < 20000.0)
                    h += std::pow ((double) pbtest::magnitudeAt (x, hz * k, sr, 0, 24000, 24000), 2.0);
            const float t = pbtest::toDb ((float) std::sqrt (h) / juce::jmax (1.0e-9f, pbtest::magnitudeAt (x, hz, sr, 0, 24000, 24000)));
            worstGain = juce::jmax (worstGain, std::abs (g));
            worstThd = juce::jmax (worstThd, t);
            line << juce::String (juce::roundToInt (hz)) << " Hz " << pbtest::fmt (g, 2) << " dB/" << pbtest::fmt (t, 1) << " dB; ";
        }
        // Vergleich mit Referenz (Standard, -18 dBFS): Pegel bis +2,1 dB, Klirr -33 dB (63 Hz) .. -52 dB (1 kHz)
        float thd1k = 0.0f;
        {
            auto d = makeDsp();
            auto x = pbtest::sine (1000.0, 1.0, sr, a);
            run (*d, x, s);
            double h = 0.0;
            for (int k = 2; k <= 5; ++k)
                h += std::pow ((double) pbtest::magnitudeAt (x, 1000.0 * k, sr, 0, 24000, 24000), 2.0);
            thd1k = pbtest::toDb ((float) std::sqrt (h) / pbtest::magnitudeAt (x, 1000.0, sr, 0, 24000, 24000));
        }
        r.check (worstGain < 1.0f && worstThd < -32.0f && thd1k < -48.0f, "Standard, -18 dBFS, Auto-Gain an: Pegel max. " + pbtest::fmt (worstGain, 2)
                                                           + " dB Abweichung, Klirr max. " + pbtest::fmt (worstThd, 1) + " dB (" + line.trim() + ")");

        s.autoGain = false;
        auto d = makeDsp();
        auto x = pbtest::sine (1000.0, 1.0, sr, a);
        run (*d, x, s);
        const float g = pbtest::toDb (pbtest::magnitudeAt (x, 1000.0, sr, 0, 24000, 24000) / a);
        r.check (g > 0.3f, "Auto-Gain aus: 1 kHz wird um " + pbtest::fmt (g, 2) + " dB lauter (Sättigung hebt leise Pegel an)");
    }

    // --- Mono -----------------------------------------------------------------------------
    {
        Settings s = linear (3, 1);
        s.band[1].drive = 0.6f;
        const float t = thd (s, 1);
        r.check (t > 0.02f && std::isfinite (t), "Mono: funktioniert (Klirrfaktor " + pbtest::fmt (100 * t, 2) + " %)");
    }

    return r.finish();
}

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <memory>
#include <vector>

/** DSP von FH Saturation 2 - ohne JUCE-Processor, damit der Test ihn direkt messen kann.

    Ablauf: (optional hochtakten) -> (optional Mitte/Seite) -> Linkwitz-Riley-Weiche (12/24/48 dB/Okt, IIR, Latenz 0)
    in bis zu 6 Bänder; tiefere Bänder bekommen die Allpässe der höheren Trennungen, damit die Summe flach bleibt ->
    je Band: Feedback (eigene Frequenz), Drive in die Kennlinie des Stils (mit Auto-Gain), Dynamics, Tone,
    Bass/Mid/Presence/Treble, Mix, Level, Pan -> Summe -> globaler Mix mit dem Original (durch dieselben Allpässe,
    damit nichts auslöscht) -> (zurück nach L/R) -> (heruntertakten) -> Output.

    Drive 0 ist exakt linear: dann summieren die Bänder zu einem reinen Allpass (Betrag flach). */
class Saturation2Dsp
{
public:
    static constexpr int maxBands = 6;
    static constexpr int maxChannels = 2;

    enum Style { tube, tape, transistor, diode, fold, clip, numStyles };
    static juce::StringArray styleNames() { return { "Tube", "Tape", "Transistor", "Diode", "Fold", "Clip" }; }

    enum Slope { slope12, slope24, slope48 };
    static juce::StringArray slopeNames() { return { "choice.slope.12", "choice.slope.24", "choice.slope.48" }; }   // Wörterbuch-Schlüssel

    /** Festfrequenzen der Klangregelung je Band */
    static constexpr float bassHz = 100.0f, midHz = 700.0f, presenceHz = 3500.0f, trebleHz = 8000.0f;

    struct Band
    {
        int style = tape;
        float drive = 0.2f;        // 0..1 (0 = linear)
        float tone = 0.0f;         // -1 (dunkel) .. +1 (hell), Kippen um die Bandmitte, +-6 dB
        float bassDb = 0.0f, midDb = 0.0f, presenceDb = 0.0f, trebleDb = 0.0f;   // +-12 dB
        float dynamics = 0.0f;     // -1 (verdichten) .. +1 (Dynamik zurückholen)
        float feedback = 0.0f;     // 0..1
        float feedbackHz = 250.0f; // Stimmung der Rückkopplung
        float mix = 1.0f;          // 0..1
        float levelDb = 0.0f;      // Pegel des Bandes
        float pan = 0.0f;          // -1 links .. +1 rechts (M/S: -1 nur Mitte .. +1 nur Seite)
    };

    struct Settings
    {
        int bands = 3;                                                       // 1..6
        std::array<float, maxBands - 1> crossover { 150.0f, 1500.0f, 5000.0f, 9000.0f, 14000.0f };
        int slope = slope24;
        bool midSide = false;
        bool autoGain = true;
        std::array<Band, maxBands> band;
        int oversampling = 0;                                                // 0 aus, 1 = 2x, 2 = 4x
        float mix = 1.0f;
        float outputDb = 0.0f;
    };

    Saturation2Dsp();
    ~Saturation2Dsp();

    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset();

    /** Verarbeitet den Block an Ort und Stelle. Einstellungen werden pro Block übernommen und geglättet.
        Wechsel von Bandzahl, Flanke, L/R-M/S oder Oversampling: kurz aus- und wieder einblenden, ohne Knackser. */
    void process (juce::AudioBuffer<float>&, const Settings&);

    /** Latenz in Samples (nur durch Oversampling; aus = 0). */
    int getLatency() const noexcept { return latency; }

    /** Latenz, die eine Oversampling-Stufe hätte (nach prepare). */
    int latencyFor (int oversampling) const;

    /** Kennlinie des Stils, normiert: Drive 0 -> y = x; |x| = 1 -> |y| <= ~1. Auch für die Anzeige. */
    static float shape (int style, float x, float k);
    static float driveToGain (float drive01) { return 24.0f * std::pow (juce::jlimit (0.0f, 1.0f, drive01), 2.5f); }

    /** Auto-Gain: Ausgleich, damit ein Sinus bei -15 dBFS (Spitze) gleich laut bleibt. */
    static float autoGainFor (int style, float k);

    /** Spitzenpegel je Band seit dem letzten Abruf (für die Anzeige). */
    float getAndResetBandPeak (int b) noexcept { return bandPeak[(size_t) b].exchange (0.0f); }

private:
    struct Svf { float s1 = 0.0f, s2 = 0.0f; };

    struct CrossoverCoeffs
    {
        float g = 0.0f, G = 0.0f, h24 = 1.0f, hA = 1.0f, hB = 1.0f;
        void set (double hz, double fs);
    };

    struct EqCoeffs
    {
        float a1 = 1.0f, a2 = 0.0f, a3 = 0.0f, m0 = 1.0f, m1 = 0.0f, m2 = 0.0f;
        bool active = false;
        float lastDb = 1.0e9f;
    };

    struct BandState
    {
        float dcX = 0.0f, dcY = 0.0f;
        float envIn = 0.0f, envOut = 0.0f, envSlow = 0.0f;
        float tilt = 0.0f;
        float fbLp = 0.0f;
        int fbPos = 0;
        std::vector<float> fbBuffer;
        std::array<Svf, 4> eq {};
    };

    struct BandSmooth
    {
        juce::SmoothedValue<float> k, comp, toneGain, dynamics, feedback, feedbackDelay, mix, level, panL, panR;
        std::array<juce::SmoothedValue<float>, 4> eqDb;
        std::array<EqCoeffs, 4> eq;
        int style = tape, prevStyle = tape;
        float styleFade = 0.0f;   // 1 -> 0: Überblendung vom alten zum neuen Stil
        int compStyle = -1;
        float compK = -1.0f, compValue = 1.0f;
    };

    void applyConfig();
    void setupRate();
    void processChunk (juce::AudioBuffer<float>& buffer, int channels, int start, int num, const Settings& s);
    void processOversampled (float* const* data, int channels, int num);
    void split (int j, int ch, float x, float& low, float& high) noexcept;
    float allpass (Svf* st, int j, float x) const noexcept;
    void updateEq (BandSmooth&, int bandIndex);

    double baseRate = 44100.0, osRate = 44100.0;
    int maxBlock = 512, chunkSize = 256, preparedChannels = 2;
    int latency = 0;

    // aktive Konfiguration und Ziel (Umschalten mit Aus-/Einblenden)
    int bands = 3, oversampling = 0, slope = slope24;
    bool midSide = false;
    int targetBands = 3, targetOversampling = 0, targetSlope = slope24;
    bool targetMidSide = false, autoGain = true;
    float switchGain = 1.0f;
    bool switching = false, firstBlock = true, snap = true;
    int holdSamples = 0;   // nach dem Umschalten: still, bis die Oversampling-Filter gefüllt sind

    std::unique_ptr<juce::dsp::Oversampling<float>> oversamplers[2];

    std::array<juce::SmoothedValue<float>, maxBands - 1> crossoverHz;
    std::array<CrossoverCoeffs, maxBands - 1> coeffs;
    int coeffCountdown = 0;
    std::array<float, maxBands - 1> edges {};
    std::array<float, maxBands> tiltCoeff {};

    // Weiche: split[j][ch] (bis 5 Filterstufen), allpass[j][m][ch] = Allpass der Trennung m im Band j (bis 2 Stufen)
    std::array<std::array<std::array<Svf, 5>, maxChannels>, maxBands - 1> splitState {};
    std::array<std::array<std::array<std::array<Svf, 2>, maxChannels>, maxBands - 1>, maxBands> allpassState {};
    std::array<std::array<std::array<Svf, 2>, maxChannels>, maxBands - 1> dryAllpassState {};

    std::array<std::array<BandState, maxChannels>, maxBands> state;
    std::array<BandSmooth, maxBands> smooth;

    float envSlowCoeff = 0.0f, envRelease = 0.0f, dcR = 0.0f, fbLpCoeff = 0.0f, styleFadeStep = 0.0f;

    juce::SmoothedValue<float> mix { 1.0f }, output { 1.0f };

    std::array<std::atomic<float>, maxBands> bandPeak {};
    std::array<float, maxBands> chunkPeak {};
};

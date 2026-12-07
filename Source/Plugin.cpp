#include "PbPlugin.h"
#include "Saturation2Dsp.h"
#include "ProEditor.h"

using namespace juce;

namespace
{
    constexpr int maxBands = Saturation2Dsp::maxBands;
    const float defaultCrossovers[maxBands - 1] { 150.0f, 1500.0f, 5000.0f, 9000.0f, 14000.0f };
    const int defaultStyles[maxBands] { Saturation2Dsp::tube, Saturation2Dsp::tape, Saturation2Dsp::transistor,
                                        Saturation2Dsp::tape, Saturation2Dsp::diode, Saturation2Dsp::tape };

    String bandId (int band, const char* what) { return "b" + String (band + 1) + "_" + what; }
    String crossoverId (int index)              { return "xo" + String (index + 1); }
}

/** FH Saturation 2: Multiband-Sättigung, je Band Stil, Drive, Tone, Dynamics, Feedback, Mix, Level. */
class Saturation2Processor : public pb::Processor
{
public:
    Saturation2Processor() : pb::Processor (createLayout())
    {
        bandsParam = params.getRawParameterValue ("bands");
        osParam = params.getRawParameterValue ("os");
        slopeParam = params.getRawParameterValue ("slope");
        stereoParam = params.getRawParameterValue ("stereo");
        autoGainParam = params.getRawParameterValue ("autogain");
        mixParam = params.getRawParameterValue ("mix");
        outputParam = params.getRawParameterValue ("output");
        for (int j = 0; j < maxBands - 1; ++j)
            crossoverParams[(size_t) j] = params.getRawParameterValue (crossoverId (j));
        for (int b = 0; b < maxBands; ++b)
        {
            auto& p = bandParams[(size_t) b];
            p.style = params.getRawParameterValue (bandId (b, "style"));
            p.drive = params.getRawParameterValue (bandId (b, "drive"));
            p.tone = params.getRawParameterValue (bandId (b, "tone"));
            p.dynamics = params.getRawParameterValue (bandId (b, "dyn"));
            p.feedback = params.getRawParameterValue (bandId (b, "fb"));
            p.mix = params.getRawParameterValue (bandId (b, "mix"));
            p.level = params.getRawParameterValue (bandId (b, "level"));
            p.bass = params.getRawParameterValue (bandId (b, "bass"));
            p.mid = params.getRawParameterValue (bandId (b, "mid"));
            p.presence = params.getRawParameterValue (bandId (b, "pres"));
            p.treble = params.getRawParameterValue (bandId (b, "treble"));
            p.pan = params.getRawParameterValue (bandId (b, "pan"));
            p.feedbackHz = params.getRawParameterValue (bandId (b, "fbhz"));
        }
    }

    static pb::Layout createLayout()
    {
        pb::Layout layout;
        layout.add (pb::choiceParam ("bands", "param.bands", { "1", "2", "3", "4", "5", "6" }, 2));
        layout.add (pb::choiceParam ("os", "param.os", { "choice.os.off", "2x", "4x" }, 0));
        layout.add (pb::choiceParam ("slope", "param.slope", Saturation2Dsp::slopeNames(), Saturation2Dsp::slope24));
        layout.add (pb::choiceParam ("stereo", "param.stereo", { "L/R", "M/S" }, 0));
        layout.add (pb::boolParam ("autogain", "param.autogain", true));
        layout.add (pb::percentParam ("mix", "param.mix", 1.0f));
        layout.add (pb::dbParam ("output", "param.output", -24.0f, 24.0f, 0.0f));

        for (int j = 0; j < maxBands - 1; ++j)
            layout.add (pb::hzParam (crossoverId (j), "param." + crossoverId (j), 20.0f, 20000.0f, defaultCrossovers[j]));

        // Band-Parameter: Name "Band n <Fachbegriff>" ist in beiden Sprachen gleich, nur Stil und
        // Feedback-Frequenz haben je Band einen Schlüssel ("param.b1_style" ...)
        for (int b = 0; b < maxBands; ++b)
        {
            const String n = "Band " + String (b + 1) + " ";
            layout.add (pb::choiceParam (bandId (b, "style"), "param." + bandId (b, "style"), Saturation2Dsp::styleNames(), defaultStyles[b]));
            layout.add (pb::percentParam (bandId (b, "drive"), n + "Drive", 0.2f));
            layout.add (pb::floatParam (bandId (b, "tone"), n + "Tone", -100.0f, 100.0f, 0.0f, {}, 0.0f, 0));
            layout.add (pb::floatParam (bandId (b, "dyn"), n + "Dynamics", -100.0f, 100.0f, 0.0f, {}, 0.0f, 0));
            layout.add (pb::percentParam (bandId (b, "fb"), n + "Feedback", 0.0f));
            layout.add (pb::percentParam (bandId (b, "mix"), n + "Mix", 1.0f));
            layout.add (pb::dbParam (bandId (b, "level"), n + "Level", -24.0f, 12.0f, 0.0f));
            // ab 1.1
            layout.add (pb::dbParam (bandId (b, "bass"), n + "Bass", -12.0f, 12.0f, 0.0f));
            layout.add (pb::dbParam (bandId (b, "mid"), n + "Mid", -12.0f, 12.0f, 0.0f));
            layout.add (pb::dbParam (bandId (b, "pres"), n + "Presence", -12.0f, 12.0f, 0.0f));
            layout.add (pb::dbParam (bandId (b, "treble"), n + "Treble", -12.0f, 12.0f, 0.0f));
            layout.add (pb::panParam (bandId (b, "pan"), n + "Pan"));   // "L 40 / C / R 40"
            layout.add (pb::hzParam (bandId (b, "fbhz"), "param." + bandId (b, "fbhz"), 20.0f, 2000.0f, 250.0f));
        }
        return layout;
    }

    StringArray getEditorParameters() const override { return {}; }   // eigener Editor (createEditor)

    // Akzent der Profi-Linie (palette.json): FH Saturation 2
    Colour getPluginColour() const override { return pb::pro::accentFor ("Saturation 2").dark; }

    // Editor der FH Profi-Linie (Source/ProEditor.h). Editor-Bild ohne Host (PB_DEMO): Band 2 gewählt, Pegel je Band fest.
    AudioProcessorEditor* createEditor() override
    {
        std::vector<float> demoLevels;
        if (SystemStats::getEnvironmentVariable ("PB_DEMO", {}).isNotEmpty())
        {
            const std::pair<const char*, float> demo[] { { "b1_drive", 0.30f }, { "b2_drive", 0.55f }, { "b3_drive", 0.20f }, { "os", 1.0f } };
            for (auto& [id, v] : demo)
                if (auto* prm = params.getParameter (id))
                    prm->setValueNotifyingHost (prm->convertTo0to1 (v));
            selectedBand = 1;
            demoLevels = { -12.0f, -9.0f, -16.0f, -20.0f, -20.0f, -20.0f };
        }
        return new s2ui::Editor (*this, [this] (int b) { return dsp.getAndResetBandPeak (b); }, selectedBand, demoLevels);
    }

    // Werks-Presets: je Kategorie von zurückhaltend bis extrem. Nur Abweichungen vom Standard
    // (3 Bänder bei 150 Hz / 1,5 kHz, Drive 20 %, Auto-Gain an). "bands" ist ein Index: 0 = 1 Band ... 5 = 6 Bänder.
    // Stil je Band: 0 Tube, 1 Tape, 2 Transistor, 3 Diode, 4 Fold, 5 Clip. Tone/Dynamics/Pan -100..100.
    std::vector<pb::Preset> getFactoryPresets() const override
    {
        struct Entry { const char* id; float value; };   // Aggregat: ganze Zahlen ohne Umwandlungs-Warnung
        using KV = std::initializer_list<Entry>;
        const auto make = [] (const char* category, const String& name, KV global, std::initializer_list<KV> bands)
        {
            pb::Preset p { category, name, {} };
            for (auto& [id, v] : global)
                p.values.emplace_back (id, v);
            int b = 0;
            for (auto& band : bands)
            {
                for (auto& [what, v] : band)
                    p.values.emplace_back (bandId (b, what).toRawUTF8(), v);
                ++b;
            }
            return p;
        };

        return {
            make ("Farbe", "Band warm",          { { "bands", 0 } }, { { { "style", 1 }, { "drive", 25 }, { "tone", -15 } } }),
            make ("Farbe", "Röhre sanft",          { { "bands", 0 } }, { { { "style", 0 }, { "drive", 30 }, { "dyn", 20 } } }),
            make ("Farbe", "Konsole",            { { "bands", 0 }, { "os", 1 } }, { { { "style", 2 }, { "drive", 35 }, { "pres", 1.5f } } }),

            make ("Drums", "Drums dichter",      { { "bands", 0 }, { "os", 1 } }, { { { "style", 1 }, { "drive", 45 }, { "dyn", -40 } } }),
            make ("Drums", "Drumbus knallt",     { { "bands", 1 }, { "xo1", 200 } },
                  { { { "style", 0 }, { "drive", 35 }, { "bass", 2 } }, { { "style", 2 }, { "drive", 40 }, { "dyn", 30 } } }),
            make ("Drums", "Kick zerren",        { { "bands", 1 }, { "xo1", 120 } },
                  { { { "style", 1 }, { "drive", 20 } }, { { "style", 3 }, { "drive", 55 }, { "mix", 70 } } }),

            make ("Bass", "Bass anfetten",       { { "bands", 1 }, { "xo1", 150 } },
                  { { { "style", 0 }, { "drive", 15 } }, { { "style", 2 }, { "drive", 50 }, { "mid", 2 } } }),
            make ("Bass", "Bass mit Zerre",      { { "bands", 1 }, { "xo1", 100 }, { "os", 1 } },
                  { { { "style", 1 }, { "drive", 10 } }, { { "style", 3 }, { "drive", 70 }, { "tone", 10 }, { "mix", 60 } } }),

            make ("Gesang", "Gesang Wärme",          { { "bands", 0 } }, { { { "style", 0 }, { "drive", 25 }, { "tone", -10 }, { "dyn", 20 }, { "mix", 70 } } }),
            make ("Gesang", "Gesang Präsenz",          { { "xo1", 300 }, { "xo2", 3000 } },
                  { { { "style", 1 }, { "drive", 10 } }, { { "style", 0 }, { "drive", 30 } }, { { "style", 1 }, { "drive", 20 }, { "treble", 1.5f } } }),

            make ("Master", "Band-Politur",       { { "os", 2 } },
                  { { { "style", 1 }, { "drive", 15 } }, { { "style", 1 }, { "drive", 12 } }, { { "style", 1 }, { "drive", 10 } } }),

            make ("Gitarre", "Crunch",           { { "bands", 0 }, { "os", 1 } }, { { { "style", 2 }, { "drive", 55 }, { "bass", -2 }, { "mid", 2 }, { "pres", 2 } } }),
            make ("Gitarre", "Fuzz",             { { "bands", 0 }, { "os", 2 } }, { { { "style", 3 }, { "drive", 85 }, { "tone", 20 }, { "bass", -3 } } }),

            make ("Kreativ", "Rückkopplung",          { { "bands", 0 } }, { { { "style", 0 }, { "drive", 40 }, { "fb", 60 }, { "fbhz", 220 } } }),
            make ("Kreativ", "Faltung",          { { "bands", 0 }, { "os", 2 } }, { { { "style", 4 }, { "drive", 75 }, { "mix", 50 } } }),
            make ("Kreativ", "Kaputte Box", { { "bands", 0 } }, { { { "style", 5 }, { "drive", 90 }, { "bass", -10 }, { "mid", 6 }, { "treble", -10 } } }),
        };
    }

    void prepareDsp (double newSampleRate, int maxBlockSize, int numChannels) override
    {
        dsp.prepare (newSampleRate, maxBlockSize, numChannels);
        setDspLatency (dsp.latencyFor ((int) osParam->load()));
    }

    void resetDsp() override { dsp.reset(); }

    void processDsp (AudioBuffer<float>& buffer) override
    {
        Saturation2Dsp::Settings s;
        s.bands = (int) bandsParam->load() + 1;
        s.oversampling = (int) osParam->load();
        s.slope = (int) slopeParam->load();
        s.midSide = stereoParam->load() > 0.5f;
        s.autoGain = autoGainParam->load() > 0.5f;
        s.mix = mixParam->load();
        s.outputDb = outputParam->load();
        for (int j = 0; j < maxBands - 1; ++j)
            s.crossover[(size_t) j] = crossoverParams[(size_t) j]->load();
        for (int b = 0; b < maxBands; ++b)
        {
            const auto& p = bandParams[(size_t) b];
            auto& d = s.band[(size_t) b];
            d.style = (int) p.style->load();
            d.drive = p.drive->load();
            d.tone = p.tone->load() / 100.0f;
            d.dynamics = p.dynamics->load() / 100.0f;
            d.feedback = p.feedback->load();
            d.mix = p.mix->load();
            d.levelDb = p.level->load();
            d.bassDb = p.bass->load();
            d.midDb = p.mid->load();
            d.presenceDb = p.presence->load();
            d.trebleDb = p.treble->load();
            d.pan = p.pan->load() / 100.0f;
            d.feedbackHz = p.feedbackHz->load();
        }
        dsp.process (buffer, s);
        setDspLatency (dsp.getLatency());
    }

    Saturation2Dsp dsp;
    int selectedBand = 0;   // gewähltes Band im Editor

private:
    struct BandParams
    {
        std::atomic<float>* style, * drive, * tone, * dynamics, * feedback, * mix, * level;
        std::atomic<float>* bass, * mid, * presence, * treble, * pan, * feedbackHz;
    };

    std::atomic<float>* bandsParam = nullptr, * osParam = nullptr, * mixParam = nullptr, * outputParam = nullptr;
    std::atomic<float>* slopeParam = nullptr, * stereoParam = nullptr, * autoGainParam = nullptr;
    std::array<std::atomic<float>*, maxBands - 1> crossoverParams {};
    std::array<BandParams, maxBands> bandParams {};
};

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Saturation2Processor(); }

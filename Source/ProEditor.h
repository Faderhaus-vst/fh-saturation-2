#pragma once

// FH Saturation 2 im Look der FH Profi-Linie (kit/FhPro.h). Vorlage: profi-linie-handoff, Abschnitt "FH Saturation 2",
// mockups/quelle/Saturation2.dc.html (Maße in Design-Pixeln des Inhalts 960 x 520).
//
//   oben    Bandkarte: je Band eine Spalte über die Frequenz, Hitze (Verlauf von unten) nach Drive, Stil und Drive oben,
//           Ausgangswelle des Bandes als Linie, Trennfrequenzen als Chips unten (waagerecht ziehen, Doppelklick =
//           Standard), Klick auf eine Spalte wählt das Band, Mausrad über einem Band = Drive
//   unten   Konsole des gewählten Bandes: Stil als 6 Symbolkacheln, Drive als Ring mit Glut, Dynamics, Feedback,
//           FB Freq, Mix, Level, Pan, Tone/Bass/Mid/Presence/Treble als Bogenschieber, rechts die Kennlinie (Transfer)
//   Fuß     Bands, Slope, Stereo, Oversampling, Auto Gain, Mix, Output

#include "FhPro.h"
#include "Saturation2Dsp.h"
#include <functional>
#include <memory>
#include <vector>

namespace s2ui
{
    namespace pro = pb::pro;
    using juce::Colour;
    using juce::Point;
    using juce::Rectangle;

    constexpr int maxBands = Saturation2Dsp::maxBands;

    inline juce::String bandId (int band, const char* what)   { return "b" + juce::String (band + 1) + "_" + what; }
    inline juce::String crossoverId (int index)               { return "xo" + juce::String (index + 1); }

    inline float get (juce::AudioProcessorValueTreeState& p, const juce::String& id)
    {
        auto* v = p.getRawParameterValue (id);
        return v != nullptr ? v->load() : 0.0f;
    }

    inline int numBands (juce::AudioProcessorValueTreeState& p)   { return juce::jlimit (1, maxBands, (int) get (p, "bands") + 1); }

    /** Wirksame Trennfrequenzen wie im DSP: aufsteigend, mindestens Faktor 1,2. */
    inline std::array<float, maxBands - 1> edgesOf (juce::AudioProcessorValueTreeState& p)
    {
        std::array<float, maxBands - 1> e {};
        float prev = 20.0f / 1.2f;
        for (int j = 0; j < maxBands - 1; ++j)
            prev = e[(size_t) j] = juce::jmin (20000.0f, juce::jmax (get (p, crossoverId (j)), prev * 1.2f));
        return e;
    }

    inline float edgeLow (juce::AudioProcessorValueTreeState& p, int b)  { return b <= 0 ? 20.0f : edgesOf (p)[(size_t) b - 1]; }
    inline float edgeHigh (juce::AudioProcessorValueTreeState& p, int b) { return b >= numBands (p) - 1 ? 20000.0f : edgesOf (p)[(size_t) b]; }

    /** x der Bandkarte (Mockup X(fr) = 14 + log(fr/20)/log(1000) * 932). */
    inline float xFor (float hz)   { return 14.0f + std::log (juce::jmax (1.0f, hz) / 20.0f) / std::log (1000.0f) * 932.0f; }
    inline float hzFor (float x)   { return 20.0f * std::pow (1000.0f, juce::jlimit (0.0f, 1.0f, (x - 14.0f) / 932.0f)); }

    inline Point<float> polar (Point<float> c, float r, float deg)
    {
        const float a = juce::degreesToRadians (deg);
        return { c.x + r * std::sin (a), c.y - r * std::cos (a) };
    }

    inline void strokeRound (juce::Graphics& g, const juce::Path& p, float w)
    {
        g.strokePath (p, juce::PathStrokeType (w, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    /** Hitze eines Bandes (Mockup heat(d)): wenig Drive = Gold, viel Drive = Akzent. Bypass: entsättigt wie der Akzent. */
    inline Colour heat (const pro::Look& look, float d)
    {
        auto c = pro::mix (look.dark ? Colour (0xffffd27a) : Colour (0xffe8a33a), look.acc(), juce::jmax (0.0f, 1.0f - d * 1.4f));
        return look.bypassed ? c.withSaturation (c.getSaturation() * 0.2f) : c;
    }

    inline juce::String styleName (int style)
    {
        return Saturation2Dsp::styleNames()[juce::jlimit (0, (int) Saturation2Dsp::numStyles - 1, style)];
    }

    //==============================================================================
    /** Bandkarte über die ganze Breite (0..960 x 0..276). */
    class BandMap : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        BandMap (juce::AudioProcessorValueTreeState& p, std::function<int()> selectedBand, std::function<void (int)> select)
            : params (p), selected (std::move (selectedBand)), onSelect (std::move (select))
        {
            for (int j = 0; j < maxBands - 1; ++j)
                crossovers.emplace_back (p, crossoverId (j));
            levelDb.fill (-100.0f);
        }

        std::array<float, maxBands> levelDb {};   // Ausgangspegel je Band (geglättet)
        float phase = 0.0f;                         // Lauf der Ausgangswelle

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const int n = numBands (params), sel = juce::jmin (selected(), n - 1);
            const auto e = edgesOf (params);
            const auto edgeAt = [&] (int i) { return i <= 0 ? 20.0f : i >= n ? 20000.0f : e[(size_t) i - 1]; };

            // Raster und Frequenzen
            const std::pair<float, const char*> marks[] { { 50.0f, "50" }, { 100.0f, "100" }, { 200.0f, "200" }, { 500.0f, "500" },
                                                          { 1000.0f, "1k" }, { 2000.0f, "2k" }, { 5000.0f, "5k" }, { 10000.0f, "10k" } };
            for (auto& [hz, label] : marks)
            {
                g.setColour (T.grid);
                g.fillRect (Rectangle<float> (xFor (hz) - 0.5f, 14.0f, 1.0f, 236.0f));
                pro::drawText (g, label, { xFor (hz) + 4.0f, 254.0f, 40.0f, pro::lineHeight (10.0f) },
                               pro::font (10.0f, pro::Weight::semiBold, 0.0f, true), T.faint, juce::Justification::centredLeft);
            }

            // Spalten: Hitze von unten nach Drive, Linie oben, gewähltes Band umrandet
            for (int i = 0; i < n; ++i)
            {
                const float x0 = xFor (edgeAt (i)) + 2.0f, x1 = xFor (edgeAt (i + 1)) - 2.0f, w = juce::jmax (1.0f, x1 - x0);
                const float d = get (params, bandId (i, "drive"));
                const float hh = 24.0f + d * 200.0f, top = 250.0f - hh;
                const auto c1 = heat (look, d * 0.6f), c2 = heat (look, d);
                const float o1 = (look.dark ? 0.25f : 0.18f) + d * (look.dark ? 0.55f : 0.45f);
                g.setGradientFill (juce::ColourGradient::vertical (c1.withAlpha (juce::jmin (1.0f, o1)), 250.0f, c2.withAlpha (0.0f), top));
                g.fillRoundedRectangle ({ x0, top, w, hh }, 4.0f);
                g.setColour (c2.withAlpha (0.6f + 0.4f * d));
                g.fillRect (Rectangle<float> (x0, top - 1.0f, w, 2.0f));
                if (i == sel)
                {
                    g.setColour (look.acc().withAlpha (0.9f));
                    g.drawRoundedRectangle ({ x0, 14.0f, w, 236.0f }, 6.0f, 1.5f);
                }
            }

            // Ausgangswelle je Band: Sinus durch die Kennlinie des Stils, Höhe nach Ausgangspegel
            {
                juce::Path wave;
                constexpr float step = 2.0f, centre = 214.0f, height = 16.0f;
                std::vector<float> amp;
                for (float x = 14.0f; x <= 946.0f; x += step)
                {
                    const int b = bandAtHz (hzFor (x), n, e);
                    amp.push_back (juce::jlimit (0.0f, 1.0f, (levelDb[(size_t) b] + 48.0f) / 48.0f));
                }
                // weich über die Trennungen
                std::vector<float> smooth (amp.size());
                for (size_t k = 0; k < amp.size(); ++k)
                {
                    float s = 0.0f;
                    int cnt = 0;
                    for (int o = -6; o <= 6; ++o)
                    {
                        const auto idx = (int) k + o;
                        if (idx >= 0 && idx < (int) amp.size()) { s += amp[(size_t) idx]; ++cnt; }
                    }
                    smooth[k] = s / (float) juce::jmax (1, cnt);
                }
                size_t k = 0;
                for (float x = 14.0f; x <= 946.0f; x += step, ++k)
                {
                    const int b = bandAtHz (hzFor (x), n, e);
                    const int style = (int) get (params, bandId (b, "style"));
                    const float kk = Saturation2Dsp::driveToGain (get (params, bandId (b, "drive")));
                    const float s = std::sin (juce::MathConstants<float>::twoPi * x / 46.0f - phase);
                    const float y = centre - juce::jlimit (-1.1f, 1.1f, Saturation2Dsp::shape (style, s * smooth[k], kk)) * height;
                    if (k == 0) wave.startNewSubPath (x, y); else wave.lineTo (x, y);
                }
                g.setColour (look.dark ? Colour (230, 234, 240).withAlpha (0.45f) : Colour (40, 44, 50).withAlpha (0.4f));
                g.strokePath (wave, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }

            // Trennlinien
            for (int j = 0; j < n - 1; ++j)
            {
                g.setColour (T.text.withAlpha (0.35f));
                g.fillRect (Rectangle<float> (xFor (e[(size_t) j]) - 0.5f, 14.0f, 1.0f, 236.0f));
            }

            // Stil und Drive oben in der Spalte
            for (int i = 0; i < n; ++i)
            {
                const float x0 = xFor (edgeAt (i)) + 2.0f, x1 = xFor (edgeAt (i + 1)) - 2.0f, cx = 0.5f * (x0 + x1);
                const bool isSel = i == sel;
                const float d = get (params, bandId (i, "drive"));
                const auto nameFont = pro::font (11.0f, pro::Weight::bold, 0.16f);
                const auto name = pro::upper (styleName ((int) get (params, bandId (i, "style"))));
                const float y = 24.0f;
                if (x1 - x0 > pro::textWidth (nameFont, name) + 8.0f)
                {
                    pro::drawText (g, name, { cx - 80.0f, y, 160.0f, pro::lineHeight (11.0f) }, nameFont, isSel ? T.text : T.muted);
                    pro::drawText (g, pro::fmt::percent (d * 100.0f), { cx - 80.0f, y + pro::lineHeight (11.0f) + 1.0f, 160.0f, pro::lineHeight (11.0f) },
                                   pro::font (11.0f, pro::Weight::semiBold, 0.0f, true),
                                   isSel ? (look.dark ? look.accText() : T.text) : T.faint);
                }
                else if (x1 - x0 > 14.0f)
                {
                    pro::drawText (g, juce::String (i + 1), { cx - 20.0f, y, 40.0f, pro::lineHeight (11.0f) },
                                   pro::font (11.0f, pro::Weight::bold, 0.0f, true), isSel ? T.text : T.muted);
                }
            }

            // Trennfrequenzen als Chips unten
            for (int j = 0; j < n - 1; ++j)
            {
                const auto r = chip (j);
                const bool hot = j == hovered || j == dragging;
                g.setColour (look.dark ? Colour (0xff16181b) : juce::Colours::white);
                g.fillRoundedRectangle (r, 9.0f);
                g.setColour (hot ? look.acc() : T.line2);
                g.drawRoundedRectangle (r.reduced (0.5f), 8.5f, 1.0f);
                pro::drawText (g, chipText (j), r, chipFont(), hot && dragging == j ? look.accText() : T.text);
            }
        }

        //--- Maus --------------------------------------------------------------------
        void mouseMove (const juce::MouseEvent& e) override
        {
            const int over = chipAt (e.position);
            setMouseCursor (over >= 0 ? juce::MouseCursor::LeftRightResizeCursor
                                      : inMap (e.position) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
            if (over != hovered)
            {
                hovered = over;
                repaint();
            }
        }

        void mouseExit (const juce::MouseEvent&) override
        {
            hovered = -1;
            repaint();
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            dragging = chipAt (e.position);
            if (dragging >= 0)
            {
                crossovers[(size_t) dragging].begin();
                return;
            }
            if (inMap (e.position) && onSelect)
                onSelect (bandAtHz (hzFor (e.position.x), numBands (params), edgesOf (params)));
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragging < 0)
                return;
            const int n = numBands (params);
            const auto ed = edgesOf (params);
            const float lo = dragging > 0 ? ed[(size_t) dragging - 1] * 1.2f : 20.0f;
            const float hi = dragging < n - 2 ? ed[(size_t) dragging + 1] / 1.2f : 20000.0f;
            const float fine = e.mods.isShiftDown() ? pro::interact::fineFactor : 1.0f;
            const float x = dragStartX + ((float) e.getDistanceFromDragStartX()) * fine;
            crossovers[(size_t) dragging].setPlain (juce::jlimit (lo, juce::jmax (lo, hi), hzFor (x)));
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragging >= 0)
                crossovers[(size_t) dragging].end();
            dragging = -1;
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            const int j = chipAt (e.position);
            if (j >= 0)
                crossovers[(size_t) j].reset();
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            if (! inMap (e.position))
                return;
            const int b = bandAtHz (hzFor (e.position.x), numBands (params), edgesOf (params));
            pro::ParamRef drive (params, bandId (b, "drive"));
            drive.setOnce01 (drive.value01() + 2.0f * pro::interact::wheelDelta (w, e.mods.isShiftDown()));
        }

        juce::String getTooltip() override
        {
            const auto p = getMouseXYRelative().toFloat();
            if (chipAt (p) >= 0)   return pb::tr ("tip.crossover");
            if (inMap (p))         return pb::tr ("tip.map");
            return {};
        }

        bool hitTest (int x, int y) override   { return y < 276 && x >= 0; }

    private:
        static juce::Font chipFont()   { return pro::font (10.0f, pro::Weight::bold, 0.0f, true); }
        static bool inMap (Point<float> p)   { return p.x >= 14.0f && p.x <= 946.0f && p.y >= 14.0f && p.y <= 250.0f; }

        static int bandAtHz (float hz, int n, const std::array<float, maxBands - 1>& e)
        {
            for (int b = 0; b < n - 1; ++b)
                if (hz <= e[(size_t) b])
                    return b;
            return n - 1;
        }

        juce::String chipText (int j) const   { return pro::fmt::hz (edgesOf (params)[(size_t) j]); }

        Rectangle<float> chip (int j) const
        {
            const float w = std::ceil (pro::textWidth (chipFont(), chipText (j))) + 16.0f;
            return { xFor (edgesOf (params)[(size_t) j]) - w * 0.5f, 236.0f, w, 18.0f };
        }

        int chipAt (Point<float> p)
        {
            const int n = numBands (params);
            for (int j = 0; j < n - 1; ++j)
                if (chip (j).expanded (3.0f).contains (p))
                {
                    dragStartX = xFor (edgesOf (params)[(size_t) j]);
                    return j;
                }
            return -1;
        }

        juce::AudioProcessorValueTreeState& params;
        std::function<int()> selected;
        std::function<void (int)> onSelect;
        std::vector<pro::ParamRef> crossovers;
        int hovered = -1, dragging = -1;
        float dragStartX = 0.0f;
    };

    //==============================================================================
    /** Drive als Ring mit Glut (Mockup hero() mit Hitze): Kappe und Schein glühen mit dem Wert. 112er Regler. */
    class DriveKnob : public pro::Control
    {
    public:
        DriveKnob (juce::AudioProcessorValueTreeState& p, const juce::String& id) : pro::Control (p, id)
        {
            setDragAxis (Axis::vertical, 1.0f / pro::interact::dragPerPixel);
        }

        static constexpr int size = 112, box = size + 12;

        Point<int> preferredSize() const override
        {
            return { box + 64, (int) std::ceil ((float) box - 1.0f + pro::lineHeight (12.0f) + pro::lineHeight (20.0f)) };
        }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const float d = juce::jlimit (0.0f, 1.0f, ref().value01());
            const Point<float> c ((float) getWidth() * 0.5f, (float) box * 0.5f);
            const float s = (float) size, r = s * 0.46f, cr = s * 0.34f, sw = 4.0f;
            const float a = -135.0f + 270.0f * d;

            // Schein
            const float haloR = cr * (1.05f + d * 0.75f);
            const float haloOp = juce::jmin (1.0f, (look.dark ? 0.05f : 0.03f) + d * (look.dark ? 0.85f : 0.6f));
            {
                juce::ColourGradient halo (acc.withAlpha (haloOp), c, acc.withAlpha (0.0f), c.translated (haloR, 0.0f), true);
                halo.addColour (0.45, acc.withAlpha (haloOp));
                g.setGradientFill (halo);
                g.fillEllipse (Rectangle<float> (2.0f * haloR, 2.0f * haloR).withCentre (c));
            }
            if (isHovered())
            {
                g.setColour (look.dark ? juce::Colours::white.withAlpha (0.05f) : juce::Colours::white.withAlpha (0.7f));
                g.fillEllipse (Rectangle<float> (2.0f * (r + 9.0f), 2.0f * (r + 9.0f)).withCentre (c));
            }

            // Skalenstriche (11)
            juce::Path ticks;
            for (int i = 0; i < 11; ++i)
            {
                const float aa = -135.0f + 27.0f * (float) i;
                ticks.startNewSubPath (polar (c, r + 5.0f, aa));
                ticks.lineTo (polar (c, r + (i % 5 == 0 ? 9.0f : 7.5f), aa));
            }
            g.setColour (T.tick);
            strokeRound (g, ticks, 1.2f);

            // Spur, Wertebogen mit Lichtsaum, Spitze
            g.setColour (T.track);
            strokeRound (g, pro::arc (c, r, -135.0f, 135.0f), sw);
            if (a + 135.0f >= 0.5f)
            {
                const auto v = pro::arc (c, r, -135.0f, a);
                g.setColour (acc.withAlpha (juce::jmin (1.0f, isDragging() ? juce::jmax (0.38f, 0.12f + d * 0.6f) : 0.12f + d * 0.6f)));
                strokeRound (g, v, sw * 3.4f);
                g.setColour (acc);
                strokeRound (g, v, sw);
            }
            g.setColour (look.dark ? juce::Colours::white : pro::mix (acc, juce::Colours::black, 0.7f));
            g.fillEllipse (Rectangle<float> (2.0f * sw * 0.85f, 2.0f * sw * 0.85f).withCentre (polar (c, r, a)));

            // Kappe: glüht mit Drive
            const auto capHi = pro::mix (pro::mix (Colour (0xffffe3a8), acc, 0.35f + 0.4f * (1.0f - d)), T.capHi, std::pow (d, 1.1f));
            const auto capLo = pro::mix (pro::mix (acc, juce::Colours::black, 0.25f), T.capLo, d);
            const auto capEdge = pro::mix (pro::mix (acc, juce::Colours::black, 0.4f), T.capEdge, d);
            const auto cap = Rectangle<float> (2.0f * cr, 2.0f * cr).withCentre (c);
            juce::Path capPath;
            capPath.addEllipse (cap);
            juce::DropShadow (acc, juce::roundToInt (2.0f + d * 16.0f), { 0, 0 }).drawForPath (g, capPath);
            g.setGradientFill (juce::ColourGradient (capHi, cap.getX() + 0.38f * cap.getWidth(), cap.getY() + 0.28f * cap.getHeight(),
                                                     capLo, cap.getX() + 0.38f * cap.getWidth() + 0.8f * cap.getWidth(),
                                                     cap.getY() + 0.28f * cap.getHeight(), true));
            g.fillPath (capPath);
            g.setColour (capEdge);
            g.strokePath (capPath, juce::PathStrokeType (1.0f));
            g.setColour (juce::Colours::white.withAlpha (0.22f));
            g.drawEllipse (Rectangle<float> (2.0f * cr * 0.8f, 2.0f * cr * 0.8f).withCentre (c), 1.0f);

            juce::Path groove;
            groove.startNewSubPath (polar (c, cr * 0.22f, a));
            groove.lineTo (polar (c, cr * 0.8f, a));
            g.setColour (look.dark ? Colour (0xff111316) : juce::Colours::white);
            strokeRound (g, groove, 3.6f);

            // Beschriftung: Name 12/700, Wert 16..20/700 in Akzent
            const float full = (float) getWidth();
            float y = (float) box + 1.0f - 2.0f;
            pro::drawText (g, pro::upper (caption()), { 0.0f, y, full, pro::lineHeight (12.0f) }, pro::font (12.0f, pro::Weight::bold, 0.14f), T.text);
            y += pro::lineHeight (12.0f);
            const float px = std::round (16.0f + d * 4.0f);
            pro::drawText (g, valueText(), { 0.0f, y, full, pro::lineHeight (20.0f) }, pro::font (px, pro::Weight::bold, 0.0f, true),
                           look.dark ? acc : pro::mix (acc, juce::Colours::black, 0.85f), juce::Justification::centredTop);
        }

    private:
        bool hitsHandle (Point<float> p) const override   { return p.y < (float) box; }
    };

    //==============================================================================
    /** Stil als 6 Symbolkacheln (3 x 2, je 46 x 36, Abstand 5). */
    class StyleTiles : public juce::Component,
                       public juce::SettableTooltipClient,
                       private juce::AudioProcessorParameter::Listener,
                       private juce::AsyncUpdater
    {
    public:
        StyleTiles (juce::AudioProcessorValueTreeState& p, const juce::String& id) : param (p, id)
        {
            if (param.get() != nullptr)
                param.get()->addListener (this);
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }

        ~StyleTiles() override
        {
            cancelPendingUpdate();
            if (param.get() != nullptr)
                param.get()->removeListener (this);
        }

        static constexpr int tileW = 46, tileH = 36, gap = 5;
        static constexpr int width = 3 * tileW + 2 * gap, height = 2 * tileH + gap;

        void paint (juce::Graphics& g) override
        {
            static const char* icons[] { "M1 12C8 12 10 2 25 2", "M1 12C10 12 12 3 25 3", "M1 13L8 13L18 1H25",
                                         "M1 13H10L14 3C16 1 20 1 25 1", "M1 13L7 1L13 13L19 1L25 13", "M1 13L7 13L13 1H25" };
            static const char* abbr[] { "TU", "TA", "TR", "DI", "FO", "CL" };
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const int cur = (int) param.plain();
            const auto mouse = getMouseXYRelative();
            for (int i = 0; i < 6; ++i)
            {
                const auto r = tile (i);
                const bool on = i == cur, hot = isMouseOver() && r.contains (mouse.toFloat());
                g.setColour (on ? look.A (look.dark ? 0.18f : 0.12f) : hot ? T.ctrlHi : T.ctrl);
                g.fillRoundedRectangle (r, 8.0f);
                if (on)
                {
                    g.setColour (look.acc());
                    g.drawRoundedRectangle (r.reduced (0.5f), 7.5f, 1.0f);
                }
                const auto ink = on ? (look.dark ? look.acc() : T.text) : T.muted;
                auto icon = juce::Drawable::parseSVGPath (icons[i]);
                const float lh = pro::lineHeight (9.0f);
                const float top = r.getY() + (tileH - (14.0f + 1.0f + lh)) * 0.5f;
                icon.applyTransform (juce::AffineTransform::translation (r.getCentreX() - 13.0f, top));
                g.setColour (ink);
                g.strokePath (icon, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                pro::drawText (g, abbr[i], { r.getX(), top + 15.0f, r.getWidth(), lh }, pro::font (9.0f, pro::Weight::bold, 0.1f), ink);
            }
        }

        void mouseMove (const juce::MouseEvent&) override  { repaint(); }
        void mouseExit (const juce::MouseEvent&) override  { repaint(); }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            for (int i = 0; i < 6; ++i)
                if (tile (i).contains (e.position))
                    param.setOncePlain ((float) i);
        }

        juce::String getTooltip() override
        {
            const auto p = getMouseXYRelative().toFloat();
            for (int i = 0; i < 6; ++i)
                if (tile (i).contains (p))
                    return styleName (i) + " - " + pb::tr ("tip.style");
            return {};
        }

    private:
        static Rectangle<float> tile (int i)
        {
            return { (float) ((i % 3) * (tileW + gap)), (float) ((i / 3) * (tileH + gap)), (float) tileW, (float) tileH };
        }

        void parameterValueChanged (int, float) override  { triggerAsyncUpdate(); }
        void parameterGestureChanged (int, bool) override {}
        void handleAsyncUpdate() override                  { repaint(); }
        pro::ParamRef param;
    };

    //==============================================================================
    /** Konsole eines Bandes (Fläche über den ganzen Inhalt, nur die Bauteile nehmen Klicks an). */
    class BandPanel : public juce::Component
    {
    public:
        BandPanel (juce::AudioProcessorValueTreeState& p, int bandIndex)
            : params (p), band (bandIndex),
              styles (p, bandId (bandIndex, "style")), drive (p, bandId (bandIndex, "drive")),
              dyn (p, bandId (bandIndex, "dyn"), 48), fb (p, bandId (bandIndex, "fb"), 48), fbHz (p, bandId (bandIndex, "fbhz"), 48),
              mix (p, bandId (bandIndex, "mix"), 48), level (p, bandId (bandIndex, "level"), 48), pan (p, bandId (bandIndex, "pan"), 40),
              tone (p, bandId (bandIndex, "tone"), 68), bass (p, bandId (bandIndex, "bass"), 68), mid (p, bandId (bandIndex, "mid"), 68),
              presence (p, bandId (bandIndex, "pres"), 68), treble (p, bandId (bandIndex, "treble"), 68),
              styleParam (p, bandId (bandIndex, "style")), driveParam (p, bandId (bandIndex, "drive")), fbParam (p, bandId (bandIndex, "fb"))
        {
            setInterceptsMouseClicks (false, true);
            for (juce::Component* c : std::initializer_list<juce::Component*> { &styles, &drive, &dyn, &fb, &fbHz, &mix, &level, &pan,
                                                                                 &tone, &bass, &mid, &presence, &treble })
                addAndMakeVisible (c);

            const auto signedInt = [] (float v)
            {
                const int i = juce::roundToInt (v);
                return i == 0 ? juce::String ("0") : (i > 0 ? "+" : pro::fmt::realMinus ("-")) + juce::String (std::abs (i));
            };
            dyn.setFormatter (signedInt);
            tone.setFormatter (signedInt);

            const std::pair<pro::Control*, const char*> keys[] {
                { &drive, "label.drive" }, { &dyn, "label.dyn" }, { &fb, "label.fb" }, { &fbHz, "label.fbhz" }, { &mix, "label.mix" },
                { &level, "label.level" }, { &pan, "label.pan" }, { &tone, "label.tone" }, { &bass, "label.bass" }, { &mid, "label.mid" },
                { &presence, "label.pres" }, { &treble, "label.treble" } };
            for (auto& [c, key] : keys)
                c->setCaptionKey (key);
            const std::pair<pro::Control*, const char*> tips[] {
                { &dyn, "tip.dyn" }, { &fb, "tip.fb" }, { &fbHz, "tip.fbhz" }, { &pan, "tip.pan" }, { &tone, "tip.tone" },
                { &bass, "tip.bass" }, { &mid, "tip.mid" }, { &presence, "tip.pres" }, { &treble, "tip.treble" }, { &drive, "tip.drive" } };
            for (auto& [c, key] : tips)
                c->setTooltipKey (key);

            styles.setBounds (18, 322, StyleTiles::width, StyleTiles::height);
            drive.setTopCentre (250, 298);
            dyn.setTopCentre (372, 298);
            fb.setTopCentre (452, 298);
            fbHz.setTopCentre (532, 298);
            mix.setTopCentre (612, 298);
            level.setTopCentre (692, 298);
            pan.setTopCentre (764, 302);
            const int arcX[] { 372, 452, 532, 612, 692 };
            int i = 0;
            for (auto* a : { &tone, &bass, &mid, &presence, &treble })
                a->setTopCentre (arcX[i++], 412);
            update();
        }

        int getBand() const   { return band; }

        /** 30 Hz: FB Freq blass ohne Feedback, Kopf und Kennlinie nachziehen. */
        void update()
        {
            fbHz.setAlpha (fbParam.plain() > 0.005f ? 1.0f : 0.45f);
            juce::String key;
            key << styleParam.plain() << "/" << driveParam.plain() << "/" << edgeLow (params, band) << "/" << edgeHigh (params, band);
            if (key != lastKey)
            {
                lastKey = key;
                repaint (0, 280, 500, 140);
                repaint (transferBox().toNearestInt().expanded (2));
            }
        }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const float d = juce::jlimit (0.0f, 1.0f, driveParam.plain());

            // Trennlinie zur Bandkarte
            g.setColour (T.line);
            g.fillRect (Rectangle<float> (0.0f, 276.0f, (float) getWidth(), 1.0f));

            // Kopf: Punkt in Hitzefarbe, "Band n", Bereich
            const auto hc = heat (look, d);
            const auto dot = Rectangle<float> (8.0f, 8.0f).withCentre ({ 22.0f, 300.0f });
            juce::Path dp;
            dp.addEllipse (dot);
            juce::DropShadow (hc, 8, { 0, 0 }).drawForPath (g, dp);
            g.setColour (hc);
            g.fillPath (dp);
            const auto nameFont = pro::font (16.0f, pro::Weight::bold);
            const auto name = pb::tr ("label.band") + " " + juce::String (band + 1);
            const float nw = pro::textWidth (nameFont, name);
            const float base = 288.0f + pro::lineHeight (16.0f);
            pro::drawText (g, name, { 36.0f, 288.0f, nw + 1.0f, pro::lineHeight (16.0f) }, nameFont, T.text, juce::Justification::centredLeft);
            const auto rangeText = pro::fmt::hz (edgeLow (params, band)) + juce::String::fromUTF8 (" \xe2\x80\x93 ") + pro::fmt::hz (edgeHigh (params, band));
            const float rh = pro::lineHeight (12.0f);
            pro::drawText (g, rangeText, { 36.0f + nw + 10.0f, base - rh - 1.5f, 300.0f, rh }, pro::font (12.0f, pro::Weight::regular, 0.0f, true),
                           T.muted, juce::Justification::centredLeft);

            // Stilname unter den Kacheln
            pro::drawText (g, styleName ((int) styleParam.plain()), { 18.0f, 402.0f, 148.0f, pro::lineHeight (13.0f) },
                           pro::font (13.0f, pro::Weight::bold), look.accText());

            // Kennlinie (Transfer) des Stils, live mit Drive
            const auto b = transferBox();
            g.setColour (look.dark ? Colour (12, 14, 16).withAlpha (0.6f) : juce::Colours::white.withAlpha (0.8f));
            g.fillRoundedRectangle (b, 10.0f);
            {
                juce::Graphics::ScopedSaveState state (g);
                g.reduceClipRegion (b.toNearestInt());
                const auto o = b.getTopLeft();
                g.setColour (T.grid);
                g.fillRect (Rectangle<float> (o.x + 8.0f, o.y + 77.5f, 140.0f, 1.0f));
                g.fillRect (Rectangle<float> (o.x + 77.5f, o.y + 8.0f, 1.0f, 140.0f));
                juce::Path diag, dashed;
                diag.startNewSubPath (o.x + 8.0f, o.y + 148.0f);
                diag.lineTo (o.x + 148.0f, o.y + 8.0f);
                const float dash[] { 3.0f, 4.0f };
                juce::PathStrokeType (1.0f).createDashedStroke (dashed, diag, dash, 2);
                g.setColour (T.grid2);
                g.fillPath (dashed);

                const int style = (int) styleParam.plain();
                const float k = Saturation2Dsp::driveToGain (d);
                juce::Path curve;
                for (int i = 0; i <= 80; ++i)
                {
                    const float x = -1.0f + (float) i / 40.0f;
                    const float y = juce::jlimit (-1.05f, 1.05f, Saturation2Dsp::shape (style, x, k));
                    const Point<float> pt (o.x + 78.0f + x * 70.0f, o.y + 78.0f - y * 70.0f);
                    if (i == 0) curve.startNewSubPath (pt); else curve.lineTo (pt);
                }
                g.setColour (look.acc().withAlpha (0.18f));
                g.strokePath (curve, juce::PathStrokeType (7.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                g.setColour (look.dark ? pro::mix (juce::Colours::white, look.acc(), 0.45f) : look.acc());
                g.strokePath (curve, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
            g.setColour (T.line2);
            g.drawRoundedRectangle (b.reduced (0.5f), 10.0f, 1.0f);
            pro::drawText (g, pro::upper (pb::tr ("label.transfer")), { b.getX() + 10.0f, b.getY() + 8.0f, 130.0f, pro::lineHeight (9.5f) },
                           pro::font (9.5f, pro::Weight::bold, 0.14f), T.muted, juce::Justification::centredLeft);
        }

    private:
        static Rectangle<float> transferBox()   { return { 794.0f, 292.0f, 156.0f, 156.0f }; }

        juce::AudioProcessorValueTreeState& params;
        int band;
        StyleTiles styles;
        DriveKnob drive;
        pro::Knob dyn, fb, fbHz, mix, level, pan;
        pro::ArcSlider tone, bass, mid, presence, treble;
        pro::ParamRef styleParam, driveParam, fbParam;
        juce::String lastKey;
    };

    //==============================================================================
    class Editor : public pro::Editor
    {
    public:
        /** bandPeak: Spitzenpegel (linear) eines Bandes seit dem letzten Abruf; selectedBand: gewähltes Band (bleibt am
            Processor, überlebt das Schließen); demoLevelsDb: Editor-Bild ohne Host (Pegel je Band). */
        Editor (pb::Processor& p, std::function<float (int)> bandPeak, int& selectedBand, std::vector<float> demoLevelsDb)
            : pro::Editor (p, pro::accentFor ("Saturation 2")), params (p.params), peak (std::move (bandPeak)), selected (selectedBand),
              map (p.params, [this] { return selected; }, [this] (int b) { selectBand (b); })
        {
            for (size_t b = 0; b < demoLevelsDb.size() && b < (size_t) maxBands; ++b)
                map.levelDb[b] = demoLevelsDb[b];
            demo = ! demoLevelsDb.empty();

            content().addAndMakeVisible (map);
            setFooterItems ({ { "bands", {} }, { "slope", {} }, { "stereo", {} }, { "os", {} }, { "autogain", {}, true },
                              { "mix", {} }, { "output", {} } });
            selectBand (selected);
            layoutContent();
            tick();
        }

        void selectBand (int b)
        {
            selected = juce::jlimit (0, numBands (params) - 1, b);
            if (panel == nullptr || panel->getBand() != selected)
            {
                panel = std::make_unique<BandPanel> (params, selected);
                content().addAndMakeVisible (*panel);
                panel->setBounds (0, 0, designW, contentH);
            }
            map.repaint();
        }

    protected:
        void layoutContent() override
        {
            map.setBounds (0, 0, designW, 276);
            if (panel != nullptr)
                panel->setBounds (0, 0, designW, contentH);
        }

        void tick() override
        {
            if (selected >= numBands (params))
                selectBand (numBands (params) - 1);

            if (peak != nullptr && ! demo)
                for (int b = 0; b < maxBands; ++b)
                {
                    const float db = juce::Decibels::gainToDecibels (peak (b), -100.0f);
                    auto& m = map.levelDb[(size_t) b];
                    m = db > m ? db : juce::jmax (db, m - 3.0f);   // schnell hoch, ~300 ms runter
                }
            map.phase += 0.35f;
            map.repaint();
            if (panel != nullptr)
                panel->update();
        }

    private:
        juce::AudioProcessorValueTreeState& params;
        std::function<float (int)> peak;
        int& selected;
        bool demo = false;
        BandMap map;
        std::unique_ptr<BandPanel> panel;
    };
}

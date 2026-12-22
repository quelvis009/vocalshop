#include <JuceHeader.h>
#include "Engine.h"

static const char* knobIds[]   = { "pitch","tune","stutter","reverse","lowcut","air","cutoff","revmix","revsize","dlymix","dlyfb","width","swing","gain" };
static const char* knobNames[] = { "Tono","Afinar","Stutter","Reversa","Corte grave","Aire","Filtro","Reverb","Sala","Delay","Ecos","Espacio","Swing","Volumen" };
constexpr int numKnobs = 14;
static const juce::StringArray styles { juce::String::fromUTF8 ("Reguetón"),"Trap","Afrobeat","House","Future bass","Lo-fi","Pop" };
// tune, stutter, reverse, lowcut, air, cutoff, revmix, revsize, dlymix, dlyfb, width, swing
static const float presets[7][12] = {
    {1,.05f,0,.2f,.3f,1,.15f,.4f,.2f,.3f,.6f,0},
    {1,.35f,.15f,.15f,.2f,.85f,.25f,.6f,.25f,.4f,.7f,0},
    {1,.05f,.05f,.2f,.4f,1,.2f,.5f,.2f,.3f,.7f,.35f},
    {1,.1f,0,.35f,.4f,.95f,.2f,.45f,.3f,.45f,.65f,.1f},
    {1,.25f,.1f,.25f,.5f,1,.4f,.75f,.3f,.45f,1,0},
    {.8f,0,.1f,.1f,0,.55f,.35f,.6f,.25f,.35f,.5f,.5f},
    {1,.05f,0,.25f,.35f,1,.25f,.5f,.15f,.25f,.6f,0} };

class ChopProcessor : public juce::AudioProcessor
{
public:
    ChopProcessor() : AudioProcessor (BusesProperties().withInput ("Entrada", juce::AudioChannelSet::stereo(), true)
                                                       .withOutput ("Salida", juce::AudioChannelSet::stereo(), true)),
                      params (*this, nullptr, "P", layout()) {}

    static juce::AudioProcessorValueTreeState::ParameterLayout layout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout l;
        for (int i = 0; i < numKnobs; ++i)
        {
            const float lo = i == 0 ? -12.0f : 0.0f, hi = i == 0 ? 12.0f : 1.0f;
            const float def = i == 0 ? 0.0f : i == 13 ? 0.7f : presets[0][i - 1];
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { knobIds[i], 1 }, knobNames[i],
                       juce::NormalisableRange<float> (lo, hi, i == 0 ? 1.0f : 0.01f), def));
        }
        auto choice = [&] (const char* id, const char* name, juce::StringArray items, int def)
        { l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id, 1 }, name, items, def)); };
        choice ("key", "Tonalidad", { "Do","Do#","Re","Re#","Mi","Fa","Fa#","Sol","Sol#","La","La#","Si" }, 0);
        choice ("scale", "Escala", { "Mayor","Menor",juce::String::fromUTF8 ("Menor armónica"), juce::String::fromUTF8 ("Pentatónica mayor"), juce::String::fromUTF8 ("Pentatónica menor"), juce::String::fromUTF8 ("Dórica"),"Frigia" }, 1);
        choice ("style", "Estilo", styles, 0);
        choice ("dlytime", "Tiempo delay", { "1/16","1/8","3/16","1/4" }, 2);
        l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "sync", 1 }, "Tempo de FL", true));
        l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "tape", 1 }, "Modo cinta", false));
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "bpm", 1 }, "BPM",
                   juce::NormalisableRange<float> (60.0f, 200.0f, 1.0f), 95.0f));
        return l;
    }
    float v (const char* id) const { return params.getRawParameterValue (id)->load(); }
    void set (const char* id, float value)
    {
        auto* p = params.getParameter (id);
        p->setValueNotifyingHost (p->convertTo0to1 (value));
    }
    Settings settings() const
    {
        Settings s;
        float* f[] = { &s.pitch,&s.tune,&s.stutter,&s.reverse,&s.lowCut,&s.air,&s.cutoff,&s.revMix,&s.revSize,&s.dlyMix,&s.dlyFb,&s.width,&s.swing,&s.gain };
        for (int i = 0; i < numKnobs; ++i) *f[i] = v (knobIds[i]);
        s.dlyFb *= 0.85f;
        s.key = (int) v ("key"); s.scale = (int) v ("scale"); s.dlyTime = (int) v ("dlytime"); s.tape = v ("tape") > 0.5f;
        return s;
    }
    void applyPreset (int i)
    {
        for (int k = 0; k < 12; ++k) set (knobIds[k + 1], presets[i][k]);
        set ("style", (float) i);
        rebuild (seed);
    }
    void rebuild (juce::int64 newSeed)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        seed = newSeed;
        pattern = makePattern (seed, (int) v ("style"), sample ? (int) sample->slices.size() : 0);
    }
    std::shared_ptr<Sample> getSample() { const juce::SpinLock::ScopedLockType sl (lock); return sample; }
    Pattern getPattern() { const juce::SpinLock::ScopedLockType sl (lock); return pattern; }
    void setSample (std::shared_ptr<Sample> s)
    {
        { const juce::SpinLock::ScopedLockType sl (lock); sample = std::move (s); ++version; }
        rebuild (seed);
    }
    void commit (juce::AudioBuffer<float>&& audio, double rate)
    {
        if (audio.getNumSamples() < 4096 || audio.getMagnitude (0, audio.getNumSamples()) < 0.001f) return;
        auto s = std::make_shared<Sample>();
        s->audio = std::move (audio); s->sr = rate;
        analysis::slice (*s);
        setSample (s);
    }
    bool load (const juce::File& file)
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (file));
        if (r == nullptr) return false;
        const int n = (int) juce::jmin (r->lengthInSamples, (juce::int64) (r->sampleRate * 30.0));
        juce::AudioBuffer<float> b (2, n);
        r->read (&b, 0, n, 0, true, true);
        commit (std::move (b), r->sampleRate);
        return true;
    }
    void toggleTransfer()
    {
        if (! recording)
        {
            playing = false;
            const juce::ScopedLock sl (getCallbackLock());
            recorded = 0; recording = true;
            return;
        }
        juce::AudioBuffer<float> copy;
        {
            const juce::ScopedLock sl (getCallbackLock());
            recording = false;
            int first = 0;   // quita el silencio inicial
            while (first < recorded && std::abs (record.getSample (0, first)) + std::abs (record.getSample (1, first)) < 0.01f) ++first;
            copy.setSize (2, recorded - first);
            for (int c = 0; c < 2; ++c) copy.copyFrom (c, 0, record, c, first, recorded - first);
        }
        commit (std::move (copy), rate);
    }

    void prepareToPlay (double sr, int block) override
    {
        rate = sr; recording = false;
        record.setSize (2, (int) (sr * 30.0));
        engine.prepare (sr, juce::jmax (block, 8192));
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& b) const override
    {
        return b.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
            && b.getMainInputChannelSet() == juce::AudioChannelSet::stereo();
    }
    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        juce::ScopedNoDenormals noDenormals;
        const int n = juce::jmin (buffer.getNumSamples(), 8192);
        if (recording)   // mientras transfiere, se escucha el audio original
        {
            const int count = juce::jmin (n, record.getNumSamples() - recorded.load());
            for (int c = 0; c < 2; ++c) record.copyFrom (c, recorded, buffer, c, 0, count);
            recorded += count;
            return;
        }
        double hostBpm = 0, hostBeat = 0; bool hostPlaying = false;
        if (auto* head = getPlayHead())
            if (auto pos = head->getPosition())
            {
                hostBpm = pos->getBpm().orFallback (0.0);
                hostBeat = pos->getPpqPosition().orFallback (0.0);
                hostPlaying = pos->getIsPlaying();
            }
        const double bpm = v ("sync") > 0.5f && hostBpm > 0 ? hostBpm : (double) v ("bpm");
        currentBpm = (float) bpm;

        const juce::SpinLock::ScopedTryLockType sl (lock);
        if (! sl.isLocked() || sample == nullptr) return;   // sin muestra, el audio pasa limpio
        if (heard != version) { engine.stopVoices(); heard = version; }
        const auto set = settings();
        buffer.clear();
        const int pad = padRequest.exchange (-1);
        const int held = (int) (engine.sr * 4.0);
        if (pad >= 0) engine.trigger (*sample, set, pad, 0, held, false);
        for (const auto m : midi)
        {
            const auto msg = m.getMessage();
            if (msg.isNoteOn()) engine.trigger (*sample, set, msg.getNoteNumber() % 16, 0, held, false);
        }
        if (playing)
        {
            if (hostPlaying && hostBeat >= 0) beat = hostBeat;
            renderPattern (engine, *sample, set, pattern, buffer, beat, bpm, 0, n);
            step = (int) (beat * 4.0) % 32;
        }
        else
        {
            beat = 0; step = -1;
            engine.render (*sample, set, buffer, 0, n, bpm);
        }
    }

    juce::File exportWav()
    {
        auto s = getSample(); if (s == nullptr) return {};
        const auto p = getPattern(); const auto set = settings();
        const double bpm = currentBpm.load();
        const int loop = (int) std::round (8.0 * 60.0 / bpm * rate);
        Engine e; e.prepare (rate, 512);
        juce::AudioBuffer<float> out (2, loop); out.clear();
        double b = 0;
        for (int pos = 0; pos < loop; pos += 512)
            renderPattern (e, *s, set, p, out, b, bpm, pos, juce::jmin (512, loop - pos));
        auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                        .getNonexistentChildFile ("ChopMusik_" + juce::String ((int) bpm) + "bpm", ".wav");
        juce::WavAudioFormat wav;
        auto stream = file.createOutputStream();
        if (stream == nullptr) return {};
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (stream.get(), rate, 2, 24, {}, 0));
        if (w == nullptr) return {};
        stream.release();
        w->writeFromAudioSampleBuffer (out, 0, loop);
        return file;
    }

    void getStateInformation (juce::MemoryBlock& dest) override
    {
        auto state = params.copyState();
        state.setProperty ("seed", seed, nullptr);
        if (auto s = getSample())
        {
            juce::MemoryBlock audio;
            for (int c = 0; c < 2; ++c) audio.append (s->audio.getReadPointer (c), sizeof (float) * (size_t) s->audio.getNumSamples());
            juce::String cuts;
            for (auto& sl : s->slices) cuts << sl.start << " " << sl.end << " " << sl.midi << ";";
            state.setProperty ("audio", audio, nullptr);
            state.setProperty ("cuts", cuts, nullptr);
            state.setProperty ("rate", s->sr, nullptr);
        }
        juce::MemoryOutputStream out (dest, false);
        state.writeToStream (out);
    }
    void setStateInformation (const void* data, int size) override
    {
        auto state = juce::ValueTree::readFromData (data, (size_t) size);
        if (! state.isValid()) return;
        seed = (juce::int64) state.getProperty ("seed", 1);
        if (auto* audio = state.getProperty ("audio").getBinaryData())
        {
            const int n = (int) (audio->getSize() / (2 * sizeof (float)));
            auto s = std::make_shared<Sample>();
            s->sr = state.getProperty ("rate", 44100.0);
            s->audio.setSize (2, n);
            for (int c = 0; c < 2; ++c) s->audio.copyFrom (c, 0, static_cast<const float*> (audio->getData()) + c * n, n);
            for (auto& item : juce::StringArray::fromTokens (state.getProperty ("cuts").toString(), ";", ""))
            {
                auto t = juce::StringArray::fromTokens (item, " ", "");
                if (t.size() == 3) s->slices.push_back ({ juce::jlimit (0, n, t[0].getIntValue()), juce::jlimit (0, n, t[1].getIntValue()), t[2].getFloatValue() });
            }
            state.removeProperty ("audio", nullptr);
            params.replaceState (state);
            setSample (s);
        }
        else { params.replaceState (state); rebuild (seed); }
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "ChopMusik"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    juce::AudioProcessorValueTreeState params;
    std::atomic<bool> recording { false }, playing { false };
    std::atomic<int> recorded { 0 }, padRequest { -1 }, step { -1 };
    std::atomic<float> currentBpm { 95.0f };
    juce::int64 seed = 1;
private:
    juce::SpinLock lock;
    std::shared_ptr<Sample> sample;
    Pattern pattern;
    int version = 0, heard = 0;
    Engine engine;
    juce::AudioBuffer<float> record;
    double rate = 44100.0, beat = 0;
};

// ---------------- Interfaz ----------------
namespace colour {
const juce::Colour voidC (0xff0c0620), panel (0xff1a0d3d), magenta (0xffff2bd6), cyan (0xff23f0ff), lime (0xffc6ff3d), violet (0xff7b3bff);
}
static juce::Path hexagon (juce::Rectangle<float> r)
{
    juce::Path p;
    p.addPolygon (r.getCentre(), 6, juce::jmin (r.getWidth(), r.getHeight()) * 0.5f, juce::MathConstants<float>::halfPi);
    return p;
}
static void glow (juce::Graphics& g, const juce::Path& p, juce::Colour c, float width)
{
    g.setColour (c.withAlpha (0.12f)); g.strokePath (p, juce::PathStrokeType (width * 5));
    g.setColour (c.withAlpha (0.3f));  g.strokePath (p, juce::PathStrokeType (width * 2.5f));
    g.setColour (c);                   g.strokePath (p, juce::PathStrokeType (width));
}

struct AlienLook : juce::LookAndFeel_V4
{
    AlienLook()
    {
        setColour (juce::ComboBox::backgroundColourId, colour::panel);
        setColour (juce::ComboBox::outlineColourId, colour::violet);
        setColour (juce::ComboBox::arrowColourId, colour::cyan);
        setColour (juce::PopupMenu::backgroundColourId, colour::panel);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, colour::violet);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxTextColourId, juce::Colours::white);
        setColour (juce::Slider::trackColourId, colour::violet);
        setColour (juce::Slider::thumbColourId, colour::lime);
    }
    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) override
    {
        auto area = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (4);
        const float rad = juce::jmin (area.getWidth(), area.getHeight()) * 0.5f, angle = a0 + pos * (a1 - a0);
        const auto c = area.getCentre();
        const auto col = colour::cyan.interpolatedWith (colour::magenta, pos);
        juce::Path track, value;
        track.addCentredArc (c.x, c.y, rad, rad, 0, a0, a1, true);
        value.addCentredArc (c.x, c.y, rad, rad, 0, a0, angle, true);
        g.setColour (colour::violet.withAlpha (0.35f)); g.strokePath (track, juce::PathStrokeType (2));
        glow (g, value, col, 2.5f);
        auto core = hexagon (juce::Rectangle<float> (rad * 1.35f, rad * 1.35f).withCentre (c));
        core.applyTransform (juce::AffineTransform::rotation (angle, c.x, c.y));
        g.setGradientFill ({ colour::panel.brighter (0.35f), c.x, c.y - rad, colour::voidC, c.x, c.y + rad, false });
        g.fillPath (core);
        g.setColour (col.withAlpha (0.7f)); g.strokePath (core, juce::PathStrokeType (1.2f));
        const auto moon = c.getPointOnCircumference (rad, angle);   // satélite en órbita
        g.setColour (juce::Colours::white); g.fillEllipse (juce::Rectangle<float> (7, 7).withCentre (moon));
    }
    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (3);
        const float cut = r.getHeight() * 0.4f;
        juce::Path p;
        p.startNewSubPath (r.getX() + cut, r.getY()); p.lineTo (r.getRight(), r.getY());
        p.lineTo (r.getRight() - cut, r.getBottom()); p.lineTo (r.getX(), r.getBottom()); p.closeSubPath();
        const bool on = b.getToggleState() || down;
        g.setColour (on ? colour::magenta : colour::panel.brighter (over ? 0.3f : 0.0f)); g.fillPath (p);
        glow (g, p, on ? colour::magenta : colour::cyan, 1.2f);
    }
};

class ChopEditor : public juce::AudioProcessorEditor, public juce::FileDragAndDropTarget,
                   public juce::DragAndDropContainer, private juce::Timer
{
public:
    explicit ChopEditor (ChopProcessor& p) : AudioProcessorEditor (p), proc (p)
    {
        setLookAndFeel (&look);
        for (int i = 0; i < numKnobs; ++i)
        {
            auto& k = knobs[i];
            k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 16);
            addAndMakeVisible (k);
            knobLinks[i] = std::make_unique<SliderLink> (proc.params, knobIds[i], k);
        }
        const char* ids[] = { "key","scale","dlytime" };
        juce::ComboBox* boxes[] = { &key, &scale, &dlyTime };
        for (int i = 0; i < 3; ++i)
        {
            boxes[i]->addItemList (proc.params.getParameter (ids[i])->getAllValueStrings(), 1);
            addAndMakeVisible (*boxes[i]);
            boxLinks[i] = std::make_unique<BoxLink> (proc.params, ids[i], *boxes[i]);
        }
        preset.addItemList (styles, 1);
        preset.setSelectedId ((int) proc.v ("style") + 1, juce::dontSendNotification);
        preset.onChange = [this] { proc.applyPreset (preset.getSelectedId() - 1); };
        bpm.setSliderStyle (juce::Slider::LinearBar);
        bpm.setTextValueSuffix (" BPM");
        addAndMakeVisible (preset); addAndMakeVisible (bpm);
        bpmLink = std::make_unique<SliderLink> (proc.params, "bpm", bpm);

        for (auto* b : { &transfer, &play, &generate, &open, &sync, &tape }) addAndMakeVisible (b);
        sync.setClickingTogglesState (true); tape.setClickingTogglesState (true);
        syncLink = std::make_unique<ButtonLink> (proc.params, "sync", sync);
        tapeLink = std::make_unique<ButtonLink> (proc.params, "tape", tape);
        transfer.onClick = [this] { proc.toggleTransfer(); };
        play.onClick = [this] { proc.playing = ! proc.playing.load(); };
        generate.onClick = [this] { proc.rebuild (juce::Random::getSystemRandom().nextInt64()); };
        open.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Elige un audio", juce::File(), "*.wav;*.mp3;*.aif;*.aiff;*.flac");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& f) { if (f.getResult().existsAsFile()) proc.load (f.getResult()); });
        };
        setSize (980, 660);
        startTimerHz (30);
    }
    ~ChopEditor() override { setLookAndFeel (nullptr); }

    bool isInterestedInFileDrag (const juce::StringArray&) override { return true; }
    void filesDropped (const juce::StringArray& f, int, int) override { proc.load (juce::File (f[0])); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (colour::voidC);
        g.setColour (colour::violet.withAlpha (0.13f));   // panal de fondo
        for (int row = 0; row < 16; ++row)
            for (int col = 0; col < 23; ++col)
                g.strokePath (hexagon ({ col * 46.0f + (row % 2) * 23.0f - 23, row * 40.0f, 52, 52 }), juce::PathStrokeType (1));

        g.setFont (juce::FontOptions (34.0f, juce::Font::bold | juce::Font::italic));
        g.setColour (colour::magenta); g.drawText ("ChopMusik", 23, 12, 240, 42, juce::Justification::left);
        g.setColour (colour::cyan);    g.drawText ("ChopMusik", 19, 10, 240, 42, juce::Justification::left);
        g.setColour (juce::Colours::white.withAlpha (0.6f));
        g.setFont (juce::FontOptions (12.0f));
        g.drawText ("Propiedad de Keywyll", 20, 50, 240, 16, juce::Justification::left);

        // Onda y cortes
        const auto w = wave.toFloat();
        g.setColour (colour::panel.withAlpha (0.85f)); g.fillRoundedRectangle (w, 22);
        juce::Path rim; rim.addRoundedRectangle (w, 22); glow (g, rim, colour::violet, 1.5f);
        auto s = proc.getSample();
        g.setFont (juce::FontOptions (16.0f));
        if (proc.recording)
        {
            g.setColour (colour::magenta);
            g.drawText ("Transfiriendo " + juce::String (proc.recorded / juce::jmax (1.0, proc.getSampleRate()), 1)
                        + " s. Pulsa Detener al terminar.", wave, juce::Justification::centred);
        }
        else if (s == nullptr)
        {
            g.setColour (juce::Colours::white);
            g.drawText (juce::String::fromUTF8 ("Arrastra un audio aquí, o pulsa Transferir y dale play en FL"), wave, juce::Justification::centred);
        }
        else
        {
            const int total = s->audio.getNumSamples(), width = wave.getWidth() - 24;
            for (int x = 0; x < width; x += 3)
            {
                const int a = (int) ((juce::int64) x * total / width);
                const float m = s->audio.getMagnitude (0, a, juce::jmin (total - a, juce::jmax (1, total * 3 / width)));
                const float h = juce::jmax (1.0f, juce::jmin (1.0f, m) * wave.getHeight() * 0.42f);
                g.setColour (colour::cyan.interpolatedWith (colour::magenta, x / (float) width));
                g.fillRect ((float) wave.getX() + 12 + x, w.getCentreY() - h, 2.0f, h * 2);
            }
            g.setColour (colour::lime);
            for (auto& sl : s->slices) g.fillRect (xFor (sl.start, total), w.getY() + 6, 1.5f, w.getHeight() - 12);
        }

        // Pads hexagonales
        const int count = s ? (int) s->slices.size() : 0;
        for (int i = 0; i < 16; ++i)
        {
            auto h = hexagon (pad (i));
            const bool lit = i == flash;
            g.setColour (lit ? colour::lime : colour::panel); g.fillPath (h);
            glow (g, h, i < count ? (i % 2 ? colour::magenta : colour::cyan) : colour::violet.withAlpha (0.4f), 1.3f);
            g.setColour (lit ? colour::voidC : juce::Colours::white.withAlpha (i < count ? 1.0f : 0.3f));
            g.drawText (juce::String (i + 1), pad (i), juce::Justification::centred);
        }

        // Patrón de 2 compases
        const auto p = proc.getPattern();
        const int now = proc.step;
        for (int i = 0; i < 32; ++i)
        {
            const float x = 24.0f + i * 29.2f + (i / 4) * 0.6f;
            const bool on = p[(size_t) i].slice >= 0;
            const float h = on ? 16.0f + (p[(size_t) i].degree + 1) * 3.0f : 6.0f;
            g.setColour (i == now ? colour::lime : on ? colour::magenta : colour::violet.withAlpha (i % 4 ? 0.3f : 0.6f));
            g.fillRoundedRectangle (x, 404.0f - h, 23.0f, h, 3.0f);
        }

        g.setColour (juce::Colours::white); g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        for (int i = 0; i < numKnobs; ++i)
            g.drawText (juce::String::fromUTF8 (knobNames[i]), knobs[i].getX(), knobs[i].getY() - 14, knobs[i].getWidth(), 14, juce::Justification::centred);

        g.drawText ("Tiempo del delay", 750, 318, 134, 24, juce::Justification::right);
        g.setColour (colour::lime);
        g.drawText (juce::String::fromUTF8 ("Arrastra desde aquí a FL para exportar el WAV"), dragZone, juce::Justification::centred);
        juce::Path d; d.addRoundedRectangle (dragZone.toFloat(), 14); glow (g, d, colour::lime, 1.0f);
    }
    void resized() override
    {
        preset.setBounds (270, 20, 150, 30); key.setBounds (430, 20, 80, 30); scale.setBounds (520, 20, 170, 30);
        bpm.setBounds (700, 20, 100, 30); sync.setBounds (806, 18, 90, 34); tape.setBounds (896, 18, 80, 34);
        wave = { 20, 76, 940, 180 };
        transfer.setBounds (20, 266, 150, 38); open.setBounds (176, 266, 130, 38);
        play.setBounds (312, 266, 130, 38); generate.setBounds (448, 266, 150, 38);
        dragZone = { 620, 268, 340, 34 };
        dlyTime.setBounds (890, 318, 70, 24);
        for (int i = 0; i < numKnobs; ++i)
            knobs[i].setBounds (330 + (i % 5) * 126, 428 + (i / 5) * 78, 116, 64);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        dragging = -1;
        for (int i = 0; i < 16; ++i)
            if (hexagon (pad (i)).contains (e.position)) { proc.padRequest = i; flash = i; flashTime = 6; return; }
        auto s = proc.getSample();
        if (s && wave.contains (e.getPosition()))
            for (size_t i = 1; i < s->slices.size(); ++i)
                if (std::abs (xFor (s->slices[i].start, s->audio.getNumSamples()) - e.position.x) < 8) dragging = (int) i;
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragZone.contains (e.getMouseDownPosition()) && e.getDistanceFromDragStart() > 8 && ! exporting)
        {
            auto f = proc.exportWav();
            if (f.existsAsFile())
            {
                exporting = true;
                performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this, [this] { exporting = false; });
            }
        }
        auto s = proc.getSample();
        if (s && dragging > 0 && dragging < (int) s->slices.size())   // mover un corte a mano
        {
            auto copy = std::make_shared<Sample> (*s);
            auto& a = copy->slices[(size_t) dragging - 1]; auto& b = copy->slices[(size_t) dragging];
            const int pos = (int) ((e.position.x - wave.getX() - 12) / (wave.getWidth() - 24) * copy->audio.getNumSamples());
            b.start = a.end = juce::jlimit (a.start + 2048, juce::jmax (a.start + 2048, b.end - 2048), pos);
            b.start = a.end = juce::jmin (a.end, b.end);
            proc.setSample (copy);
        }
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        auto s = proc.getSample();
        if (s && dragging > 0)
        {
            auto copy = std::make_shared<Sample> (*s);
            for (int i : { dragging - 1, dragging })
                copy->slices[(size_t) i].midi = analysis::detectMidi (copy->audio, copy->slices[(size_t) i].start, copy->slices[(size_t) i].end, copy->sr);
            proc.setSample (copy);
        }
        dragging = -1;
    }
private:
    float xFor (int sample, int total) const { return wave.getX() + 12 + (wave.getWidth() - 24) * (sample / (float) total); }
    static juce::Rectangle<float> pad (int i)
    {
        const int col = i % 4, row = i / 4;
        return { 24.0f + col * 66.0f + (row % 2) * 33.0f, 416.0f + row * 56.0f, 66, 66 };
    }
    void timerCallback() override
    {
        transfer.setButtonText (proc.recording ? "Detener" : "Transferir");
        transfer.setToggleState (proc.recording, juce::dontSendNotification);
        play.setButtonText (proc.playing ? "Parar" : "Tocar");
        play.setToggleState (proc.playing, juce::dontSendNotification);
        if (flashTime > 0 && --flashTime == 0) flash = -1;
        const int style = (int) proc.v ("style");
        if (preset.getSelectedId() != style + 1) preset.setSelectedId (style + 1, juce::dontSendNotification);
        if (proc.v ("sync") > 0.5f && ! bpm.isMouseButtonDown()) bpm.setEnabled (false); else bpm.setEnabled (true);
        repaint();
    }
    using SliderLink = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BoxLink = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using ButtonLink = juce::AudioProcessorValueTreeState::ButtonAttachment;
    ChopProcessor& proc;
    AlienLook look;
    juce::Slider knobs[numKnobs], bpm;
    juce::ComboBox preset, key, scale, dlyTime;
    juce::TextButton transfer { "Transferir" }, play { "Tocar" }, generate { "Generar" }, open { "Abrir audio" },
                     sync { "Tempo FL" }, tape { "Cinta" };
    std::unique_ptr<SliderLink> knobLinks[numKnobs], bpmLink;
    std::unique_ptr<BoxLink> boxLinks[3];
    std::unique_ptr<ButtonLink> syncLink, tapeLink;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> wave, dragZone;
    int flash = -1, flashTime = 0, dragging = -1;
    bool exporting = false;
};

juce::AudioProcessorEditor* ChopProcessor::createEditor() { return new ChopEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ChopProcessor(); }

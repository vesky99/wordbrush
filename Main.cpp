#include <juce_audio_utils/juce_audio_utils.h>

enum Fx { stutter, backwards, swell, echo, phone };
struct Stroke { int start, end, fx; double bpm; };

class WordBrush : public juce::AudioProcessor
{
public:
    WordBrush() : AudioProcessor (BusesProperties()
        .withInput ("In", juce::AudioChannelSet::stereo())
        .withOutput ("Out", juce::AudioChannelSet::stereo())) {}

    juce::AudioBuffer<float> dry, wet;
    std::vector<Stroke> strokes;
    juce::SpinLock lock;
    double fileRate = 44100.0, hostRate = 44100.0, pos = 0.0;
    std::atomic<bool> playing { false };
    std::atomic<double> bpm { 120.0 };

    bool load (const juce::File& f)
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
        if (r == nullptr || r->lengthInSamples < 1 || r->lengthInSamples > r->sampleRate * 600)
            return false;
        playing = false;
        dry.setSize (2, (int) r->lengthInSamples);
        r->read (&dry, 0, dry.getNumSamples(), 0, true, true);
        fileRate = r->sampleRate;
        strokes.clear();
        render();
        return true;
    }

    void render()
    {
        juce::AudioBuffer<float> out;
        out.makeCopyOf (dry);
        const int total = dry.getNumSamples();
        const int fade = juce::jmax (1, (int) (fileRate * 0.005));

        for (auto& s : strokes)
        {
            const int len = s.end - s.start;
            const double beat = fileRate * 60.0 / s.bpm;
            juce::AudioBuffer<float> word (2, len);
            for (int c = 0; c < 2; ++c)
                word.copyFrom (c, 0, out, c, s.start, len);   // so effects stack

            if (s.fx == stutter || s.fx == backwards)
            {
                const int slice = s.fx == stutter ? juce::jmax (2 * fade, (int) (beat / 4)) : len;
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < len; ++i)
                    {
                        const int j = i % slice;
                        const int edge = juce::jmin (j, slice - 1 - j, len - 1 - i);
                        const float g = juce::jmin (1.0f, edge / (float) fade);
                        const int k = s.fx == stutter ? j : len - 1 - i;
                        out.setSample (c, s.start + i, word.getSample (c, k) * g);
                    }
            }
            else if (s.fx == swell)
            {
                // reverb on the reversed word, flipped back so it rises into the word
                juce::AudioBuffer<float> tail (2, len + (int) beat * 4);
                tail.clear();
                for (int c = 0; c < 2; ++c)
                {
                    tail.copyFrom (c, 0, word, c, 0, len);
                    tail.reverse (c, 0, len);
                }
                juce::Reverb verb;
                verb.setSampleRate (fileRate);
                verb.setParameters ({ 0.8f, 0.4f, 0.6f, 0.0f, 1.0f, 0.0f });
                verb.processStereo (tail.getWritePointer (0), tail.getWritePointer (1), tail.getNumSamples());
                const int n = juce::jmin (s.start, (int) beat * 4);
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < n; ++i)
                        out.addSample (c, s.start - 1 - i, tail.getSample (c, i)
                                       * juce::jmin (1.0f, (n - i) / (float) fade));
            }
            else if (s.fx == echo)
            {
                const int gap = juce::jmax (1, (int) (beat / 2));
                float gain = 0.5f;
                for (int r = 1; r <= 6; ++r, gain *= 0.6f)
                {
                    const int at = s.start + r * gap;
                    const int n = juce::jmin (len, total - at);
                    for (int c = 0; c < 2 && n > 0; ++c)
                        out.addFrom (c, at, word, c, 0, n, gain);
                }
            }
            else
            {
                for (int c = 0; c < 2; ++c)
                {
                    juce::IIRFilter hp, lp;
                    hp.setCoefficients (juce::IIRCoefficients::makeHighPass (fileRate, 400.0));
                    lp.setCoefficients (juce::IIRCoefficients::makeLowPass (fileRate, 3000.0));
                    hp.processSamples (word.getWritePointer (c), len);
                    lp.processSamples (word.getWritePointer (c), len);
                    out.copyFrom (c, s.start, word, c, 0, len);
                }
            }
        }
        const juce::SpinLock::ScopedLockType l (lock);
        wet = std::move (out);
    }

    void play() { const juce::SpinLock::ScopedLockType l (lock); pos = 0; playing = true; }

    bool save (const juce::File& f)
    {
        f.deleteFile();
        auto stream = f.createOutputStream();
        if (stream == nullptr) return false;
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (stream.get(), fileRate, 2, 24, {}, 0));
        if (w == nullptr) return false;
        stream.release();
        return w->writeFromAudioSampleBuffer (wet, 0, wet.getNumSamples());
    }

    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        if (auto* head = getPlayHead())
            if (auto info = head->getPosition())
                if (auto t = info->getBpm())
                    bpm = *t;

        const juce::SpinLock::ScopedTryLockType l (lock);
        if (! l.isLocked() || ! playing) return;   // otherwise input passes through
        b.clear();
        const double step = fileRate / hostRate;
        for (int i = 0; i < b.getNumSamples(); ++i, pos += step)
        {
            const int p = (int) pos;
            if (p >= wet.getNumSamples()) { playing = false; break; }
            for (int c = 0; c < b.getNumChannels(); ++c)
                b.setSample (c, i, wet.getSample (juce::jmin (c, 1), p));
        }
    }

    void prepareToPlay (double sr, int) override { hostRate = sr; }
    void releaseResources() override {}
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "WordBrush"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
};

class Editor : public juce::AudioProcessorEditor
{
public:
    Editor (WordBrush& p) : AudioProcessorEditor (p), proc (p)
    {
        for (auto* b : { &loadB, &modeB, &undoB, &playB, &saveB })
            addAndMakeVisible (*b);

        loadB.onClick = [this] { choose (false); };
        saveB.onClick = [this] { choose (true); };
        modeB.onClick = [this]
        {
            const char* names[] = { "Stutter", "Reverse", "Swell", "Echo", "Phone" };
            fx = (fx + 1) % 5;
            modeB.setButtonText (juce::String ("Brush: ") + names[fx]);
        };
        undoB.onClick = [this] { if (! proc.strokes.empty()) { proc.strokes.pop_back(); proc.render(); repaint(); } };
        playB.onClick = [this] { if (proc.playing) proc.playing = false; else proc.play(); };
        setSize (760, 300);
    }

    void resized() override
    {
        int x = 10;
        for (auto* b : { &loadB, &modeB, &undoB, &playB, &saveB })
        {
            b->setBounds (x, 10, 140, 30);
            x += 150;
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff15171c));
        const int n = proc.dry.getNumSamples();
        if (n == 0)
        {
            g.setColour (juce::Colours::white);
            g.drawText ("Load a vocal, then drag across a word", getLocalBounds(), juce::Justification::centred);
            return;
        }
        for (auto& s : proc.strokes)
        {
            const juce::Colour colours[] = { juce::Colours::deeppink, juce::Colours::orange,
                                             juce::Colours::mediumpurple, juce::Colours::limegreen,
                                             juce::Colours::yellow };
            g.setColour (colours[s.fx].withAlpha (0.35f));
            g.fillRect (toX (s.start), 50, toX (s.end) - toX (s.start), getHeight() - 60);
        }
        g.setColour (juce::Colours::aqua);
        const float mid = (getHeight() + 40) * 0.5f;
        for (int x = 0; x < getWidth(); ++x)
        {
            const int a = (int) ((juce::int64) x * n / getWidth());
            const int len = juce::jmax (1, juce::jmin (n / getWidth(), n - a));
            const float h = proc.wet.getMagnitude (0, a, len) * (getHeight() - 70) * 0.5f;
            g.drawVerticalLine (x, mid - h, mid + h + 1);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override { from = toSample (e.x); }

    void mouseUp (const juce::MouseEvent& e) override
    {
        const int to = toSample (e.x);
        if (proc.dry.getNumSamples() == 0 || std::abs (to - from) < 500) return;
        proc.strokes.push_back ({ juce::jmin (from, to), juce::jmax (from, to), fx, juce::jmax (20.0, proc.bpm.load()) });
        proc.render();
        repaint();
    }

private:
    int toX (int s) const { return (int) ((juce::int64) s * getWidth() / proc.dry.getNumSamples()); }
    int toSample (int x) const
    {
        return (int) ((juce::int64) juce::jlimit (0, getWidth(), x) * proc.dry.getNumSamples() / getWidth());
    }

    void choose (bool saving)
    {
        if (saving && proc.wet.getNumSamples() == 0) return;
        chooser = std::make_unique<juce::FileChooser> (saving ? "Save WAV" : "Load vocal", juce::File(),
                                                       saving ? "*.wav" : "*.wav;*.aif;*.aiff;*.flac");
        const int flags = juce::FileBrowserComponent::canSelectFiles
            | (saving ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting
                      : juce::FileBrowserComponent::openMode);

        chooser->launchAsync (flags, [this, saving] (const juce::FileChooser& fc)
        {
            const auto f = fc.getResult();
            if (f == juce::File()) return;
            const bool ok = saving ? proc.save (f.withFileExtension ("wav")) : proc.load (f);
            if (! ok)
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                        "WordBrush", "That file did not work.");
            repaint();
        });
    }

    WordBrush& proc;
    juce::TextButton loadB { "Load vocal" }, modeB { "Brush: Stutter" }, undoB { "Undo" },
                     playB { "Play / Stop" }, saveB { "Save WAV" };
    std::unique_ptr<juce::FileChooser> chooser;
    int fx = stutter;
    int from = 0;
};

juce::AudioProcessorEditor* WordBrush::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new WordBrush(); }

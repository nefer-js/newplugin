#include <juce_audio_utils/juce_audio_utils.h>

class Processor : public juce::AudioProcessor, private juce::Timer
{
public:
    juce::AudioProcessorValueTreeState params;
    // Aşağıdakiler yalnızca mesaj (arayüz) thread'inde kullanılır
    juce::AudioBuffer<float> result;
    juce::File resultFile;
    int version = 0;
    juce::String error;

    Processor()
        : AudioProcessor(BusesProperties()
              .withInput("In", juce::AudioChannelSet::stereo(), true)
              .withOutput("Out", juce::AudioChannelSet::stereo(), true)),
          params(*this, nullptr, "P", layout())
    {
        startTimerHz(15);
    }
    ~Processor() override { stopTimer(); }

    static juce::AudioProcessorValueTreeState::ParameterLayout layout()
    {
        using F = juce::AudioParameterFloat;
        return {
            std::make_unique<juce::AudioParameterBool>("listen", "Dinle", true),
            std::make_unique<F>("thresh", "Esik (dB)", -60.0f, -10.0f, -35.0f),
            std::make_unique<F>("hold", "Bitis sessizligi (ms)", 100.0f, 1500.0f, 400.0f),
            std::make_unique<juce::AudioParameterChoice>("rate", "Stutter",
                juce::StringArray{ "Kapali", "1/8", "1/16", "1/32" }, 2),
            std::make_unique<F>("depth", "Stutter derinligi", 0.0f, 1.0f, 1.0f),
            std::make_unique<F>("reverb", "Reverb", 0.0f, 1.0f, 0.5f)
        };
    }
    float get(const char* id) const { return params.getRawParameterValue(id)->load(); }

    void prepareToPlay(double sr, int) override
    {
        rate = sr;
        capture.setSize(2, (int) (sr * 10.0)); // en fazla 10 sn
        length = lastLoud = 0;
        ready = false;
    }
    void releaseResources() override {}

    bool isBusesLayoutSupported(const BusesLayout& l) const override
    {
        auto out = l.getMainOutputChannelSet();
        return out == l.getMainInputChannelSet()
            && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
    }

    // Ses aynen geçer; biz sadece kopyasını yakalarız. Burada bellek ayırma yok.
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
                if (auto t = pos->getBpm())
                    bpm = *t;

        const int channels = getTotalNumInputChannels();
        if (ready || get("listen") < 0.5f || channels == 0) return;

        const float threshold = juce::Decibels::decibelsToGain(get("thresh"));
        const int hold = (int) (get("hold") * 0.001 * rate);

        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            float level = 0.0f;
            for (int c = 0; c < channels; ++c)
                level = juce::jmax(level, std::abs(buffer.getSample(c, i)));

            const bool loud = level > threshold;
            if (length == 0 && ! loud) continue;

            for (int c = 0; c < 2; ++c)
                capture.setSample(c, length, buffer.getSample(juce::jmin(c, channels - 1), i));
            ++length;
            if (loud) lastLoud = length;

            if (length - lastLoud > hold || length >= capture.getNumSamples())
            {
                if (lastLoud > (int) (rate * 0.1)) ready = true; // çok kısa sesleri atla
                else length = lastLoud = 0;
                if (ready) break;
            }
        }
    }

    void rerender() { if (raw.getNumSamples() > 0) render(); }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Reverse Stutter"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& data) override
    {
        if (auto xml = params.copyState().createXml()) copyXmlToBinary(*xml, data);
    }
    void setStateInformation(const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary(data, size))
            params.replaceState(juce::ValueTree::fromXml(*xml));
    }

private:
    juce::AudioBuffer<float> capture, raw;
    int length = 0, lastLoud = 0;
    double rate = 44100.0, rawRate = 44100.0;
    std::atomic<double> bpm { 120.0 };
    std::atomic<bool> ready { false };

    void timerCallback() override
    {
        if (! ready) return;
        raw.setSize(2, lastLoud);
        for (int c = 0; c < 2; ++c) raw.copyFrom(c, 0, capture, c, 0, lastLoud);
        rawRate = rate;
        length = lastLoud = 0;
        ready = false;
        render();
    }

    void render()
    {
        const float wet = get("reverb"), depth = get("depth");
        const int tail = wet > 0.0f ? (int) (rawRate * 1.5) : 0;
        const int n = raw.getNumSamples() + tail;

        juce::AudioBuffer<float> out(2, n);
        out.clear();
        for (int c = 0; c < 2; ++c) out.copyFrom(c, 0, raw, c, 0, raw.getNumSamples());

        if (wet > 0.0f) // önce reverb, sonra ters çevir = klasik "reverse reverb"
        {
            juce::Reverb reverb;
            reverb.setSampleRate(rawRate);
            juce::Reverb::Parameters p;
            p.roomSize = 0.8f;
            p.wetLevel = wet * 0.5f;
            p.dryLevel = (1.0f - wet) * 0.5f;
            reverb.setParameters(p);
            reverb.processStereo(out.getWritePointer(0), out.getWritePointer(1), n);
        }
        out.reverse(0, n);

        const int choice = (int) get("rate");
        if (choice > 0)
        {
            const double beats[] = { 0.0, 0.5, 0.25, 0.125 };
            const double period = rawRate * 60.0 / bpm.load() * beats[choice];
            const float step = 1.0f / (float) (rawRate * 0.003); // 3 ms, tık sesini önler
            float gate = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                // ızgara dosyanın SONUNA hizalı: efekt vuruşta biter
                const bool open = std::fmod((double) (n - i), period) > period * 0.5;
                gate = juce::jlimit(0.0f, 1.0f, gate + (open ? step : -step));
                for (int c = 0; c < 2; ++c)
                    out.setSample(c, i, out.getSample(c, i) * (1.0f - depth + depth * gate));
            }
        }

        const int fade = juce::jmin(n / 2, (int) (rawRate * 0.005));
        out.applyGainRamp(0, fade, 0.0f, 1.0f);
        out.applyGainRamp(n - fade, fade, 1.0f, 0.0f);
        const float peak = out.getMagnitude(0, n);
        if (peak > 0.0f) out.applyGain(0.9f / peak);

        result = std::move(out);
        save();
        ++version;
    }

    void save()
    {
        auto dir = juce::File::getSpecialLocation(juce::File::userMusicDirectory)
                       .getChildFile("ReverseStutter");
        dir.createDirectory();
        auto file = dir.getNonexistentChildFile(
            "reverse_" + juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S"), ".wav");

        resultFile = juce::File();
        error = "WAV yazilamadi: " + dir.getFullPathName();
        auto stream = file.createOutputStream();
        if (stream == nullptr) return;

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(
            wav.createWriterFor(stream.get(), rawRate, 2, 24, {}, 0));
        if (writer == nullptr) return;
        stream.release(); // artık writer'a ait
        if (writer->writeFromAudioSampleBuffer(result, 0, result.getNumSamples()))
        {
            resultFile = file;
            error.clear();
        }
    }
};

// Dalga formunu gösterir; buradan DAW'a sürüklenir
class DragArea : public juce::Component, private juce::Timer
{
public:
    explicit DragArea(Processor& p) : proc(p) { startTimerHz(10); }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff181820));
        g.setColour(juce::Colours::orange);
        const auto& b = proc.result;
        const int w = getWidth(), per = b.getNumSamples() / juce::jmax(1, w);
        if (per > 0)
            for (int x = 0; x < w; ++x)
            {
                const float h = b.getMagnitude(x * per, per) * getHeight() * 0.5f;
                g.drawVerticalLine(x, getHeight() * 0.5f - h, getHeight() * 0.5f + h);
            }
        g.setColour(juce::Colours::white);
        const auto text = proc.error.isNotEmpty() ? proc.error
            : proc.resultFile.existsAsFile() ? juce::String("Surukle ve DAW'a birak")
            : juce::String("Vokali cal veya soyle...");
        g.drawText(text, getLocalBounds().reduced(8), juce::Justification::centredTop);
    }

    void mouseDrag(const juce::MouseEvent&) override
    {
        if (! dragging && proc.resultFile.existsAsFile())
        {
            dragging = true;
            juce::DragAndDropContainer::performExternalDragDropOfFiles(
                { proc.resultFile.getFullPathName() }, false, this);
        }
    }
    void mouseUp(const juce::MouseEvent&) override { dragging = false; }
    void mouseDown(const juce::MouseEvent&) override { dragging = false; }

private:
    Processor& proc;
    int seen = -1;
    bool dragging = false;
    void timerCallback() override
    {
        if (seen != proc.version) { seen = proc.version; repaint(); }
    }
};

class Editor : public juce::AudioProcessorEditor
{
public:
    explicit Editor(Processor& p) : AudioProcessorEditor(p), knobs(p), area(p)
    {
        addAndMakeVisible(knobs);
        addAndMakeVisible(area);
        addAndMakeVisible(again);
        again.onClick = [&p] { p.rerender(); };
        setSize(520, 460);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff2b2b33)); }
    void resized() override
    {
        auto r = getLocalBounds().reduced(10);
        knobs.setBounds(r.removeFromTop(260));
        again.setBounds(r.removeFromBottom(30));
        area.setBounds(r.reduced(0, 8));
    }

private:
    juce::GenericAudioProcessorEditor knobs;
    DragArea area;
    juce::TextButton again { "Yeni ayarlarla tekrar isle" };
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }

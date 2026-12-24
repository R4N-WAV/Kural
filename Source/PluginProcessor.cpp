#include "PluginProcessor.h"
#include "PluginEditor.h"

KuralProcessor::KuralProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "KURAL", kural::createParameterLayout())
{
    using namespace kural;
    auto raw = [this] (const juce::String& id) { auto* p = apvts.getRawParameterValue (id); jassert (p != nullptr); return p; };
    pOutput = raw (ids::output);           pBypass = raw (ids::bypass);
    pKey = raw (ids::key);                 pScale = raw (ids::scale);
    pHarmOn = raw (ids::harmonyOn);        pHarmLevel = raw (ids::harmonyLevel);
    pDryLevel = raw (ids::dryLevel);       pConsonants = raw (ids::consonants);
    pGlide = raw (ids::glide);
    pTuneOn = raw (ids::tuneOn);           pRetune = raw (ids::retune);
    pTuneVibrato = raw (ids::tuneVibrato); pHumanize = raw (ids::humanize);
    pFlex = raw (ids::flexTune);           pLeadPitch = raw (ids::leadPitch);
    pLeadFormant = raw (ids::leadFormant);
    pNatural = raw (ids::naturalness);     pDuetOn = raw (ids::duetOn);
    pDuetLevel = raw (ids::duetLevel);     pDuetSpread = raw (ids::duetSpread);
    pLowCut = raw (ids::eqLowCut);         pPresence = raw (ids::eqPresence);   pAir = raw (ids::eqAir);
    pComp = raw (ids::compAmount);         pTube = raw (ids::tubeDrive);
    pMutOn = raw (ids::mutateOn);          pMutRatio = raw (ids::mutateRatio);  pMutMix = raw (ids::mutateMix);
    pDlyMix = raw (ids::delayMix);         pDlyTime = raw (ids::delayTime);     pDlySync = raw (ids::delaySync);
    pDlyFb = raw (ids::delayFeedback);     pDlyPing = raw (ids::delayPingPong);
    pRvbMix = raw (ids::reverbMix);        pRvbSize = raw (ids::reverbSize);    pRvbDecay = raw (ids::reverbDecay);
    pRvbDamp = raw (ids::reverbDamping);   pWidth = raw (ids::width);
    pInputType = raw (ids::inputType);
    for (int v = 0; v < registeredVoices; ++v)
        pVoice[(size_t) v] = { raw (ids::voiceId (v, "on")), raw (ids::voiceId (v, "mode")), raw (ids::voiceId (v, "interval")),
                               raw (ids::voiceId (v, "semis")), raw (ids::voiceId (v, "octave")), raw (ids::voiceId (v, "cents")),
                               raw (ids::voiceId (v, "formant")), raw (ids::voiceId (v, "level")), raw (ids::voiceId (v, "pan")) };
    apvts.state.setProperty (engineRevisionProperty, engineCurrent, nullptr);
}

bool KuralProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    const bool inOk = in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
    // mono → mono, mono → stereo (harmonies spread across the stereo field), stereo → stereo
    if (out == juce::AudioChannelSet::stereo()) return inOk;
    if (out == juce::AudioChannelSet::mono())   return in == juce::AudioChannelSet::mono();
    return false;
}

void KuralProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    fs = sampleRate > 0.0 ? sampleRate : 48000.0;
    maxBlock = juce::jmax (1, samplesPerBlock);
    mono.assign ((size_t) maxBlock, 0.0f);
    harmL.assign ((size_t) maxBlock, 0.0f);
    harmR.assign ((size_t) maxBlock, 0.0f);
    leadBuf.assign ((size_t) maxBlock, 0.0f);
    leadBufR.assign ((size_t) maxBlock, 0.0f);
    fxL.assign ((size_t) maxBlock, 0.0f);
    fxR.assign ((size_t) maxBlock, 0.0f);
    eq.prepare (fs); comp.prepare (fs); tube.prepare (fs); mutate.prepare (fs); delay.prepare (fs, 2100.0f); reverb.prepare (fs);

    {
        const juce::ScopedLock sl (engineLock);
        legacy.prepare (fs);
        tuner.prepare (fs);
        running = requestedEngine.load();
        runningEngine.store (running);
        warm = 1 << 30;                       // starts with the block: nothing to bridge
        handOver = 0;
    }
    latency = tuner.latency();
    jassert (latency == legacy.latency());    // one constant latency, whichever engine renders
    int ringSize = 1;
    while (ringSize < latency + 1) ringSize <<= 1;
    for (auto& r : dryRing) r.assign ((size_t) ringSize, 0.0f);
    dryMask = ringSize - 1;
    dryPos = 0;

    outGain.reset (fs, 0.03);
    dryGain.reset (fs, 0.03);
    wetMix.reset (fs, 0.02);
    leadMix.reset (fs, 0.02);
    voiceMix.reset (fs, 0.02);
    voiceMix.setCurrentAndTargetValue (1.0f);
    outGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (pOutput->load()));
    dryGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (pDryLevel->load(), -59.9f));
    wetMix.setCurrentAndTargetValue (pBypass->load() > 0.5f ? 0.0f : 1.0f);
    readParameters();
    eq.reset(); comp.reset(); tube.reset(); mutate.reset(); delay.reset(); reverb.reset();
    widthS = pWidth->load() * 0.01f;
    leadMix.setCurrentAndTargetValue (withEngine ([] (auto& e) { return e.leadActive(); }) ? 1.0f : 0.0f);

    fifo.reset();
    clockSec.store (0.0);
    inPeak = outPeak = 0.0f;
    peakCount = 0;
    setLatencySamples (latency);
}

template <typename Engine>
void KuralProcessor::readEngineParameters (Engine& engine) noexcept
{
    using namespace kural::dsp;
    HarmonyEngineParams ep;
    ep.scale = Scale::make ((int) pKey->load(), (ScaleType) juce::jlimit (0, (int) ScaleType::chromatic, (int) pScale->load()));
    ep.unvoicedGain = pConsonants->load() * 0.01f;
    ep.glideMs = pGlide->load();
    ep.harmonyGain = pHarmOn->load() > 0.5f ? juce::Decibels::decibelsToGain (pHarmLevel->load(), -59.9f) : 0.0f;
    ep.naturalness = pNatural->load() * 0.01f;
    engine.setParams (ep);
    LeadParams lp;
    lp.tune.on = pTuneOn->load() > 0.5f;
    lp.tune.scale = ep.scale;
    lp.tune.retuneMs = pRetune->load();
    lp.tune.vibrato = pTuneVibrato->load() * 0.01f;
    lp.tune.humanize = pHumanize->load() * 0.01f;
    lp.tune.flex = pFlex->load() * 0.01f;
    lp.transposeSemis = pLeadPitch->load();
    lp.formantSemis = pLeadFormant->load();
    engine.setLead (lp);
    DuetParams dp;
    dp.on = pDuetOn->load() > 0.5f;
    dp.gain = juce::Decibels::decibelsToGain (pDuetLevel->load());
    dp.spread = pDuetSpread->load() * 0.01f;
    engine.setDuet (dp);
    for (int v = 0; v < kural::registeredVoices; ++v)
    {
        const auto& p = pVoice[(size_t) v];
        HarmonyVoiceParams vp;
        vp.on = p.on->load() > 0.5f && pHarmOn->load() > 0.5f;
        vp.interval.mode = p.mode->load() > 0.5f ? IntervalMode::semitones : IntervalMode::scaleSteps;
        vp.interval.steps = vp.interval.mode == IntervalMode::semitones ? (int) std::lround (p.semis->load())
                                                                        : (int) std::lround (p.interval->load()) - 6;
        vp.interval.octave = (int) std::lround (p.octave->load());
        vp.interval.cents = p.cents->load();
        vp.formantSemis = p.formant->load();
        vp.gain = juce::Decibels::decibelsToGain (p.level->load(), -59.9f);
        vp.pan = p.pan->load();
        engine.setVoice (v, vp);
    }
}

void KuralProcessor::readParameters() noexcept
{
    if (running == kural::engineLegacy) readEngineParameters (legacy);
    else
    {
        readEngineParameters (tuner);
        const int type = juce::roundToInt (pInputType->load());
        tuner.setInputType (type > 0 && type < (int) kural::dsp::InputType::count ? (kural::dsp::InputType) type : kural::dsp::InputType::automatic);
    }

    // effects
    using namespace kural::dsp::fx;
    eq.set ({ pLowCut->load(), pPresence->load(), pAir->load() });
    comp.set ({ pComp->load() * 0.01f });
    tube.set ({ pTube->load() * 0.01f, 1.0f });
    mutate.set ({ pMutOn->load() > 0.5f, kural::mutateRatioValue ((int) pMutRatio->load()), 0.0f, pMutMix->load() * 0.01f });
    const double beats = kural::delaySyncBeats ((int) pDlySync->load());
    const float dlyMs = beats > 0.0 ? (float) (beats * 60000.0 / juce::jlimit (30.0, 300.0, bpm)) : pDlyTime->load();
    delay.set ({ juce::jmin (dlyMs, 2000.0f), pDlyFb->load() * 0.01f, pDlyMix->load() * 0.01f, pDlyPing->load() > 0.5f, 6500.0f });
    reverb.set ({ pRvbSize->load() * 0.01f, pRvbDecay->load() * 0.01f, pRvbDamp->load() * 0.01f, pRvbMix->load() * 0.01f, 18.0f, 1.0f });
}

void KuralProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    midi.clear();                    // MIDI input is accepted but not used yet (Phase 7)
    process (buffer, false);
}

void KuralProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    midi.clear();
    process (buffer, true);
}

void KuralProcessor::process (juce::AudioBuffer<float>& buffer, bool bypassedByHost)
{
    juce::ScopedNoDenormals noDenormals;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
            if (auto b = pos->getBpm()) bpm = *b;
    if (const int want = requestedEngine.load (std::memory_order_acquire); want != running)
    {
        // the sounding engine fades to the delayed dry signal first; the new one (reset by the caller) fades
        // in once its latency has filled
        if (handOver == 0) handOver = (int) (0.025 * fs) + 1;
        else if (handOver == 1)
        {
            running = want;
            warm = 0;
            handOver = 0;
            runningEngine.store (want, std::memory_order_release);
        }
    }
    else handOver = 0;
    readParameters();
    const int n = buffer.getNumSamples();
    const auto t0 = juce::Time::getHighResolutionTicks();
    // a host may send more samples than announced in prepareToPlay: work in announced-size pieces
    for (int start = 0; start < n; start += maxBlock)
        processChunk (buffer, start, juce::jmin (maxBlock, n - start), bypassedByHost);
    if (n > 0)
    {
        const double used = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
        const float load = (float) (used / ((double) n / fs));
        cpuLoad.store (cpuLoad.load (std::memory_order_relaxed) * 0.95f + load * 0.05f, std::memory_order_relaxed);
    }
}

void KuralProcessor::processChunk (juce::AudioBuffer<float>& buffer, int start, int n, bool bypassedByHost)
{
    const int inCh = getTotalNumInputChannels(), outCh = getTotalNumOutputChannels();
    const int chans = buffer.getNumChannels();
    if (n <= 0 || chans == 0) return;
    const int useIn = juce::jmin (inCh, chans), useOut = juce::jmin (outCh, chans);

    // a broken plug-in upstream must not poison delay lines and filters here: not-a-number and absurd values
    // become silence (engine 1 keeps its behaviour, sample for sample)
    if (running == kural::engineCurrent)
        for (int c = 0; c < useIn; ++c)
        {
            float* x = buffer.getWritePointer (c, start);
            for (int i = 0; i < n; ++i) if (! (std::abs (x[i]) < 1.0e6f)) x[i] = 0.0f;
        }

    // ---- mono sum: input meter, and the source of engine 1
    float* m = mono.data();
    if (useIn <= 0)
        std::fill (m, m + n, 0.0f);
    else
    {
        std::copy (buffer.getReadPointer (0, start), buffer.getReadPointer (0, start) + n, m);
        for (int c = 1; c < useIn; ++c)
        {
            const float* s = buffer.getReadPointer (c, start);
            for (int i = 0; i < n; ++i) m[i] += s[i];
        }
        if (useIn > 1)
            for (int i = 0; i < n; ++i) m[i] *= 1.0f / (float) useIn;
    }
    for (int i = 0; i < n; ++i) inPeak = juce::jmax (inPeak, std::abs (m[i]));

    // ---- harmonies (stereo, delayed by the engine latency)
    std::fill (harmL.begin(), harmL.begin() + n, 0.0f);
    std::fill (harmR.begin(), harmR.begin() + n, 0.0f);
    if (running == kural::engineLegacy)
    {
        legacy.process (m, harmL.data(), useOut > 1 ? harmR.data() : nullptr, leadBuf.data(), n,
                        [this] (const kural::dsp::PitchFrame& f, const kural::dsp::HarmonyEngine& e) { pushFrame (f, e); });
        std::copy (leadBuf.begin(), leadBuf.begin() + n, leadBufR.begin());
    }
    else
    {
        const float* l = useIn > 0 ? buffer.getReadPointer (0, start) : m;
        const float* r = useIn > 1 ? buffer.getReadPointer (1, start) : l;
        tuner.process (l, r, harmL.data(), useOut > 1 ? harmR.data() : nullptr, leadBuf.data(), leadBufR.data(), n,
                       [this] (const kural::dsp::PitchFrame& f, const kural::dsp::TuneEngine& e) { pushFrame (f, e); });
    }
    const bool leadOn = withEngine ([] (auto& e) { return e.leadActive(); });
    const int settle = latency + (int) (0.06 * fs);          // the delay line, then the first periods found
    if (handOver > 1) handOver = juce::jmax (1, handOver - n);
    if (warm < settle) warm += n;
    const bool sounding = handOver == 0 && warm >= settle;
    voiceMix.setTargetValue (sounding ? 1.0f : 0.0f);
    if (voiceMix.isSmoothing() || ! sounding)
        for (int i = 0; i < n; ++i) { const float g = voiceMix.getNextValue(); harmL[(size_t) i] *= g; harmR[(size_t) i] *= g; }
    // ---- dry, delayed by the same latency; mono input feeds both sides
    const bool bypass = bypassedByHost || pBypass->load() > 0.5f;
    outGain.setTargetValue (juce::Decibels::decibelsToGain (pOutput->load()));
    dryGain.setTargetValue (juce::Decibels::decibelsToGain (pDryLevel->load(), -59.9f));
    wetMix.setTargetValue (bypass ? 0.0f : 1.0f);
    leadMix.setTargetValue (leadOn && sounding ? 1.0f : 0.0f);
    // the dry (delayed) input, and the processed signal: lead (dry or tuned) + harmonies, then effects
    float* d0s = mono.data();                 // reused: the mono sum is no longer needed
    for (int i = 0; i < n; ++i)
    {
        const int w = dryPos;
        const int r = (dryPos - latency) & dryMask;
        const float in0 = useIn > 0 ? buffer.getSample (0, start + i) : 0.0f;
        const float in1 = useIn > 1 ? buffer.getSample (1, start + i) : in0;
        dryRing[0][(size_t) w] = in0;
        dryRing[1][(size_t) w] = in1;
        dryPos = (dryPos + 1) & dryMask;
        const float d0 = dryRing[0][(size_t) r], d1 = dryRing[1][(size_t) r];
        const float dg = dryGain.getNextValue();
        // the lead: the dry vocal, or the processed (tuned / transposed) lead in its place, crossfaded
        // when switched; both are delayed by the same latency
        const float lm = leadMix.getNextValue();
        const float l0 = lm <= 0.0f ? d0 : d0 + (leadBuf[(size_t) i] - d0) * lm;
        const float l1 = lm <= 0.0f ? d1 : d1 + (leadBufR[(size_t) i] - d1) * lm;
        fxL[(size_t) i] = l0 * dg + harmL[(size_t) i];
        fxR[(size_t) i] = l1 * dg + harmR[(size_t) i];
        d0s[i] = d0;
        leadBuf[(size_t) i] = d1;             // reused: delayed dry, right
    }
    float* fr = useOut > 1 ? fxR.data() : nullptr;
    withEngine ([this] (auto& e) { if (e.leadVoiced()) mutate.setPitch (kural::dsp::midiToHz (e.leadMidi())); });
    eq.process (fxL.data(), fr, n);
    comp.process (fxL.data(), fr, n);
    tube.process (fxL.data(), fr, n);
    mutate.process (fxL.data(), fr, n);
    delay.process (fxL.data(), fr, n);
    reverb.process (fxL.data(), fr, n);
    if (fr != nullptr)
    {
        const float wt = pWidth->load() * 0.01f;
        if (std::abs (wt - 1.0f) > 1e-3f || std::abs (widthS - 1.0f) > 1e-3f)
            for (int i = 0; i < n; ++i)
            {
                widthS += (wt - widthS) * 0.001f;
                const float m = 0.5f * (fxL[(size_t) i] + fxR[(size_t) i]), sd = 0.5f * (fxL[(size_t) i] - fxR[(size_t) i]) * widthS;
                fxL[(size_t) i] = m + sd;
                fxR[(size_t) i] = m - sd;
            }
        else widthS = wt;
    }

    for (int i = 0; i < n; ++i)
    {
        const float d0 = d0s[i], d1 = leadBuf[(size_t) i];
        const float og = outGain.getNextValue(), wm = wetMix.getNextValue();
        const float p0 = fxL[(size_t) i] * og;
        const float p1 = (fr != nullptr ? fxR[(size_t) i] : fxL[(size_t) i]) * og;
        // bypassed: exactly the delayed input; switching crossfades so it never clicks
        const float o0 = wm >= 1.0f ? p0 : wm <= 0.0f ? d0 : d0 + (p0 - d0) * wm;
        const float o1 = wm >= 1.0f ? p1 : wm <= 0.0f ? d1 : d1 + (p1 - d1) * wm;
        if (useOut > 0) buffer.setSample (0, start + i, o0);
        if (useOut > 1) buffer.setSample (1, start + i, o1);
    }
    for (int c = useOut; c < chans; ++c) buffer.clear (c, start, n);

    for (int c = 0; c < useOut; ++c)
        outPeak = juce::jmax (outPeak, buffer.getMagnitude (c, start, n));

    // meters: publish roughly every 20 ms
    peakCount += n;
    if (peakCount >= (int) (fs * 0.02))
    {
        auto toDb = [] (float v) { return v > 1.0e-6f ? 20.0f * std::log10 (v) : -120.0f; };
        inputPeakDb.store (toDb (inPeak), std::memory_order_relaxed);
        outputPeakDb.store (toDb (outPeak), std::memory_order_relaxed);
        inPeak = outPeak = 0.0f;
        peakCount = 0;
    }
}

template <typename Engine>
void KuralProcessor::pushFrame (const kural::dsp::PitchFrame& f, const Engine& engine) noexcept
{
    AnalysisFrame a;
    a.timeSec = (double) f.centreSample / fs;
    a.f0Hz = f.f0Hz;
    a.confidence = f.confidence;
    a.rmsDb = f.rmsDb;
    a.voicing = f.voicing;
    for (int v = 0; v < displayVoices; ++v)
    {
        a.shift[(size_t) v] = engine.voiceShift (v) + engine.leadCorrection();   // harmonies follow the corrected lead
        if (engine.voiceActive (v)) a.activeVoices = (std::uint16_t) (a.activeVoices | (1u << v));
    }
    a.leadShift = engine.leadShift();
    a.leadActive = engine.leadActive();
    clockSec.store (a.timeSec, std::memory_order_relaxed);

    // full FIFO (editor closed or stalled): the frame is dropped, never blocks
    const auto scope = fifo.write (1);
    if (scope.blockSize1 > 0) fifoData[(size_t) scope.startIndex1] = a;
    else if (scope.blockSize2 > 0) fifoData[(size_t) scope.startIndex2] = a;
}

int KuralProcessor::popAnalysis (AnalysisFrame* dest, int maxFrames)
{
    const auto scope = fifo.read (juce::jmin (maxFrames, fifo.getNumReady()));
    int k = 0;
    for (int i = 0; i < scope.blockSize1; ++i) dest[k++] = fifoData[(size_t) (scope.startIndex1 + i)];
    for (int i = 0; i < scope.blockSize2; ++i) dest[k++] = fifoData[(size_t) (scope.startIndex2 + i)];
    return k;
}

// ------------------------------------------------------------------------------------ engine and state
void KuralProcessor::setEngineRevision (int revision)
{
    revision = juce::jlimit (kural::engineLegacy, kural::engineCurrent, revision);
    const juce::ScopedLock sl (engineLock);
    apvts.state.setProperty (kural::engineRevisionProperty, revision, nullptr);
    if (requestedEngine.load() == revision) return;
    // the audio thread does not touch the other engine until it is requested, so it can be reset here;
    // if it is still running (a switch away from it was not picked up yet) it just stays in use
    if (runningEngine.load (std::memory_order_acquire) != revision)
    {
        if (revision == kural::engineLegacy) legacy.reset(); else tuner.reset();
    }
    requestedEngine.store (revision, std::memory_order_release);
}

void KuralProcessor::restore (const juce::ValueTree& saved)
{
    const auto s = kural::migrateState (saved, apvts);
    apvts.replaceState (s);
    setEngineRevision (kural::engineRevisionOf (s));
}

void KuralProcessor::upgradeEngine()
{
    if (engineRevision() == kural::engineCurrent) return;
    beforeUpgrade = apvts.copyState();
    setEngineRevision (kural::engineCurrent);
}

void KuralProcessor::undoUpgrade()
{
    if (! beforeUpgrade.isValid()) return;
    restore (beforeUpgrade);
    beforeUpgrade = {};
}

void KuralProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("stateVersion", kural::stateVersion, nullptr);
    state.setProperty ("pluginVersion", KURAL_VERSION_STRING, nullptr);
    state.setProperty (kural::engineRevisionProperty, engineRevision(), nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void KuralProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            const auto tree = juce::ValueTree::fromXml (*xml);
            // a state without a single parameter is damaged, not a request to erase the project
            if (tree.getNumChildren() > 0) { restore (tree); beforeUpgrade = {}; }
        }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new KuralProcessor();
}

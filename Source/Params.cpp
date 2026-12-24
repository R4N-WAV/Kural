#include "Params.h"
#include "DSP/Harmony.h"

juce::String kural::ids::voiceId (int v, const char* suffix)
{
    return "v" + juce::String (v + 1).paddedLeft ('0', 2) + "_" + suffix;
}

juce::StringArray kural::intervalNames()
{
    return { "7th below", "6th below", "5th below", "4th below", "3rd below", "2nd below", "Unison",
             "2nd above", "3rd above", "4th above", "5th above", "6th above", "7th above" };
}

juce::StringArray kural::inputTypeNames()
{
    return { "Auto", "Soprano", "Alto/Tenor", "Low Male", "Instrument", "Bass Instrument" };
}

juce::StringArray kural::keyNames()
{
    return { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
}

juce::StringArray kural::scaleNames()
{
    juce::StringArray s;
    for (int t = 0; t < (int) kural::dsp::ScaleType::custom; ++t) s.add (kural::dsp::scaleName ((kural::dsp::ScaleType) t));
    return s;
}

juce::StringArray kural::mutateRatioNames()
{
    juce::StringArray a;
    for (auto* t : { "\xc2\xbd\xc3\x97", "\xc2\xbe\xc3\x97", "1\xc3\x97", "1\xc2\xbd\xc3\x97", "2\xc3\x97", "3\xc3\x97", "5\xc3\x97" })
        a.add (juce::String (juce::CharPointer_UTF8 (t)));     // ½× ¾× 1× 1½× 2× 3× 5×
    return a;
}
float kural::mutateRatioValue (int i) { const float v[] = { 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f, 5.0f }; return v[juce::jlimit (0, 6, i)]; }
juce::StringArray kural::delaySyncNames() { return { "Free", "1/16", "1/8", "1/8 dotted", "1/4", "1/4 dotted", "1/2", "1 bar" }; }
double kural::delaySyncBeats (int i) { const double b[] = { 0.0, 0.25, 0.5, 0.75, 1.0, 1.5, 2.0, 4.0 }; return b[juce::jlimit (0, 7, i)]; }

juce::AudioProcessorValueTreeState::ParameterLayout kural::createParameterLayout()
{
    using namespace juce;
    std::vector<std::unique_ptr<RangedAudioParameter>> p;

    auto db = [] (float v, int)
    {
        if (v <= -59.95f) return String ("-inf dB");
        const float r = std::round (v * 10.0f) / 10.0f;
        return (r > 0.0f ? "+" : "") + String (r, 1) + " dB";
    };
    auto num = [] (const String& t) { return t.retainCharacters ("-+0123456789.").getFloatValue(); };
    auto dbParam = [&] (const String& id, const String& name, float lo, float hi, float def, int version)
    {
        NormalisableRange<float> r (lo, hi, 0.1f);
        if (lo <= -59.0f) r.setSkewForCentre (-12.0f);
        return std::make_unique<AudioParameterFloat> (ParameterID { id, version }, name, r, def,
                                                      AudioParameterFloatAttributes().withLabel ("dB").withStringFromValueFunction (db)
                                                                                     .withValueFromStringFunction (num));
    };

    // ---- v1
    p.push_back (dbParam (ids::output, "Output", -24.0f, 12.0f, 0.0f, 1));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::bypass, 1 }, "Bypass", false));

    // ---- v2: harmony
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::key, 2 }, "Key", keyNames(), 0));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::scale, 2 }, "Scale", scaleNames(), 0));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::harmonyOn, 2 }, "Harmonies", false));
    p.push_back (dbParam (ids::harmonyLevel, "Harmony Level", -60.0f, 6.0f, -3.0f, 2));
    p.push_back (dbParam (ids::dryLevel, "Dry Level", -60.0f, 6.0f, 0.0f, 2));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ids::consonants, 2 }, "Consonants",
                                                        NormalisableRange<float> (0.0f, 100.0f, 1.0f), 30.0f,
                                                        AudioParameterFloatAttributes().withLabel ("%")
                                                            .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " %"; })
                                                            .withValueFromStringFunction (num)));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ids::glide, 2 }, "Glide",
                                                        NormalisableRange<float> (0.0f, 250.0f, 1.0f, 0.5f), 30.0f,
                                                        AudioParameterFloatAttributes().withLabel ("ms")
                                                            .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " ms"; })
                                                            .withValueFromStringFunction (num)));

    // ---- v3: lead vocal (pitch correction, transpose, formant)
    auto pct = [&] (const String& id, const String& name, float def)
    {
        return std::make_unique<AudioParameterFloat> (ParameterID { id, 3 }, name, NormalisableRange<float> (0.0f, 100.0f, 1.0f), def,
                                                      AudioParameterFloatAttributes().withLabel ("%")
                                                          .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " %"; })
                                                          .withValueFromStringFunction (num));
    };
    auto semis = [&] (const String& id, const String& name, float lo, float hi)
    {
        return std::make_unique<AudioParameterFloat> (ParameterID { id, 3 }, name, NormalisableRange<float> (lo, hi, 0.01f), 0.0f,
                                                      AudioParameterFloatAttributes().withLabel ("st")
                                                          .withStringFromValueFunction ([] (float f, int)
                                                              { const float r = std::round (f * 100.0f) / 100.0f; return (r > 0 ? "+" : "") + String (r, 2) + " st"; })
                                                          .withValueFromStringFunction (num));
    };
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::tuneOn, 3 }, "Tune", true));
    p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ids::retune, 3 }, "Retune Speed",
                                                        NormalisableRange<float> (0.0f, 400.0f, 1.0f, 0.4f), 25.0f,
                                                        AudioParameterFloatAttributes().withLabel ("ms")
                                                            .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " ms"; })
                                                            .withValueFromStringFunction (num)));
    p.push_back (pct (ids::tuneVibrato, "Vibrato Kept", 100.0f));
    p.push_back (pct (ids::humanize, "Humanize", 0.0f));
    p.push_back (pct (ids::flexTune, "Flex-Tune", 0.0f));
    p.push_back (semis (ids::leadPitch, "Lead Pitch", -24.0f, 24.0f));
    p.push_back (semis (ids::leadFormant, "Lead Formant", -12.0f, 12.0f));

    // ---- v4: naturalness, duet, effects
    auto pct4 = [&] (const String& id, const String& name, float def, float hi = 100.0f)
    {
        return std::make_unique<AudioParameterFloat> (ParameterID { id, 4 }, name, NormalisableRange<float> (0.0f, hi, 1.0f), def,
                                                      AudioParameterFloatAttributes().withLabel ("%")
                                                          .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " %"; })
                                                          .withValueFromStringFunction (num));
    };
    auto db4 = [&] (const String& id, const String& name, float lo, float hi, float def)
    {
        return std::make_unique<AudioParameterFloat> (ParameterID { id, 4 }, name, NormalisableRange<float> (lo, hi, 0.1f), def,
                                                      AudioParameterFloatAttributes().withLabel ("dB").withStringFromValueFunction (db)
                                                          .withValueFromStringFunction (num));
    };
    auto unit4 = [&] (const String& id, const String& name, float lo, float hi, float def, float skewCentre, const String& unit)
    {
        NormalisableRange<float> r (lo, hi, 1.0f);
        r.setSkewForCentre (skewCentre);
        return std::make_unique<AudioParameterFloat> (ParameterID { id, 4 }, name, r, def,
                                                      AudioParameterFloatAttributes().withLabel (unit)
                                                          .withStringFromValueFunction ([unit] (float v, int) { return String (roundToInt (v)) + " " + unit; })
                                                          .withValueFromStringFunction (num));
    };
    p.push_back (pct4 (ids::naturalness, "Naturalness", 30.0f));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::duetOn, 4 }, "Duet", false));
    p.push_back (db4 (ids::duetLevel, "Duet Level", -30.0f, 6.0f, -3.0f));
    p.push_back (pct4 (ids::duetSpread, "Duet Spread", 50.0f));
    p.push_back (unit4 (ids::eqLowCut, "Low Cut", 20.0f, 400.0f, 20.0f, 100.0f, "Hz"));
    p.push_back (db4 (ids::eqPresence, "Presence", -9.0f, 9.0f, 0.0f));
    p.push_back (db4 (ids::eqAir, "Air", -9.0f, 9.0f, 0.0f));
    p.push_back (pct4 (ids::compAmount, "Compression", 0.0f));
    p.push_back (pct4 (ids::tubeDrive, "Tube", 0.0f));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::mutateOn, 4 }, "Mutate", false));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::mutateRatio, 4 }, "Mutate Ratio", mutateRatioNames(), 3));
    p.push_back (pct4 (ids::mutateMix, "Mutate Mix", 50.0f));
    p.push_back (pct4 (ids::delayMix, "Delay", 0.0f));
    p.push_back (unit4 (ids::delayTime, "Delay Time", 10.0f, 2000.0f, 300.0f, 300.0f, "ms"));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::delaySync, 4 }, "Delay Sync", delaySyncNames(), 4));
    p.push_back (pct4 (ids::delayFeedback, "Delay Feedback", 30.0f, 95.0f));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::delayPingPong, 4 }, "Ping-Pong", true));
    p.push_back (pct4 (ids::reverbMix, "Reverb", 0.0f));
    p.push_back (pct4 (ids::reverbSize, "Reverb Size", 50.0f));
    p.push_back (pct4 (ids::reverbDecay, "Reverb Decay", 45.0f));
    p.push_back (pct4 (ids::reverbDamping, "Reverb Damping", 50.0f));
    p.push_back (pct4 (ids::width, "Width", 100.0f, 200.0f));

    // ---- v2: voices 1–4
    struct Default { bool on; int interval; int octave; float pan; };
    const Default defaults[] = { { true, 8, 0, -0.35f }, { true, 4, 0, 0.35f }, { false, 10, 0, -0.6f }, { false, 6, -1, 0.6f } };
    for (int v = 0; v < registeredVoices; ++v)
    {
        const String n = "Voice " + String (v + 1) + " ";
        const auto& d = defaults[v];
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::voiceId (v, "on"), 2 }, n + "On", d.on));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::voiceId (v, "mode"), 2 }, n + "Mode",
                                                             StringArray { "Scale", "Semitones" }, 0));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::voiceId (v, "interval"), 2 }, n + "Interval",
                                                             intervalNames(), d.interval));
        p.push_back (std::make_unique<AudioParameterInt> (ParameterID { ids::voiceId (v, "semis"), 2 }, n + "Semitones", -12, 12, 4,
                                                          AudioParameterIntAttributes().withStringFromValueFunction ([] (int s, int)
                                                              { return (s > 0 ? "+" : "") + String (s) + " st"; })));
        p.push_back (std::make_unique<AudioParameterInt> (ParameterID { ids::voiceId (v, "octave"), 2 }, n + "Octave", -2, 2, d.octave,
                                                          AudioParameterIntAttributes().withStringFromValueFunction ([] (int o, int)
                                                              { return o == 0 ? String ("0 oct") : (o > 0 ? "+" : "") + String (o) + " oct"; })));
        p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ids::voiceId (v, "cents"), 2 }, n + "Fine",
                                                            NormalisableRange<float> (-50.0f, 50.0f, 1.0f), 0.0f,
                                                            AudioParameterFloatAttributes().withLabel ("ct")
                                                                .withStringFromValueFunction ([] (float c, int) { return (c > 0 ? "+" : "") + String (roundToInt (c)) + " ct"; })
                                                                .withValueFromStringFunction (num)));
        p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ids::voiceId (v, "formant"), 2 }, n + "Formant",
                                                            NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
                                                            AudioParameterFloatAttributes().withLabel ("st")
                                                                .withStringFromValueFunction ([] (float f, int)
                                                                    { const float r = std::round (f * 10.0f) / 10.0f; return (r > 0 ? "+" : "") + String (r, 1) + " st"; })
                                                                .withValueFromStringFunction (num)));
        p.push_back (dbParam (ids::voiceId (v, "level"), n + "Level", -60.0f, 6.0f, 0.0f, 2));
        p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { ids::voiceId (v, "pan"), 2 }, n + "Pan",
                                                            NormalisableRange<float> (-1.0f, 1.0f, 0.01f), d.pan,
                                                            AudioParameterFloatAttributes()
                                                                .withStringFromValueFunction ([] (float x, int)
                                                                {
                                                                    const int pc = roundToInt (std::abs (x) * 100.0f);
                                                                    return pc == 0 ? String ("C") : String (pc) + (x < 0 ? " L" : " R");
                                                                })
                                                                .withValueFromStringFunction ([] (const String& t)
                                                                {
                                                                    const float amount = t.retainCharacters ("0123456789.").getFloatValue() / 100.0f;
                                                                    return t.containsIgnoreCase ("L") ? -amount : amount;
                                                                })));
    }

    // ---- v5: appended last, so the positions hosts may have stored for the others do not move
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::inputType, 5 }, "Input Type", inputTypeNames(), 0));
    return { p.begin(), p.end() };
}

float kural::legacyDefault (const juce::RangedAudioParameter& p)
{
    // 2.0 opens as a tuner; these two are the only defaults that changed (Tests/fixtures/params_1.0.csv)
    if (p.getParameterID() == ids::harmonyOn) return 1.0f;
    if (p.getParameterID() == ids::tuneOn) return 0.0f;
    return p.convertFrom0to1 (p.getDefaultValue());
}

int kural::engineRevisionOf (const juce::ValueTree& state)
{
    if (! state.hasProperty (engineRevisionProperty)) return engineLegacy;
    return juce::jlimit (engineLegacy, engineCurrent, (int) state.getProperty (engineRevisionProperty));
}

juce::ValueTree kural::migrateState (const juce::ValueTree& saved, juce::AudioProcessorValueTreeState& apvts)
{
    auto s = saved.createCopy();
    const bool tagged = s.hasProperty (engineRevisionProperty);
    for (auto* q : apvts.processor.getParameters())
        if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (q))
        {
            const float def = tagged ? r->convertFrom0to1 (r->getDefaultValue()) : legacyDefault (*r);
            auto c = s.getChildWithProperty ("id", r->getParameterID());
            if (! c.isValid())
            {
                c = juce::ValueTree ("PARAM");
                c.setProperty ("id", r->getParameterID(), nullptr);
                s.appendChild (c, nullptr);
            }
            const float v = (float) (double) c.getProperty ("value", (double) def);
            if (! c.hasProperty ("value") || ! std::isfinite (v)) c.setProperty ("value", def, nullptr);
        }
    s.setProperty (engineRevisionProperty, engineRevisionOf (saved), nullptr);
    s.setProperty ("stateVersion", stateVersion, nullptr);
    return s;
}

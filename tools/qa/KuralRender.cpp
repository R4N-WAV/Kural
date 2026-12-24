// KuralRender: runs the real KuralProcessor offline over WAV files, for measurement (tools/qa).
// The same file builds against the 1.0 sources and the current ones, so a baseline and a candidate are
// rendered by identical host code.
//
//   KuralRender jobs <list.txt>          one job per line, fields separated by '|':
//       in.wav | out.wav | block | id=value;id=value;... | t:id=value;t:id=value;... | options
//     block      samples per callback; "r<max>" = random sizes 1..max (fixed seed)
//     options    engine=1|2 (engine revision, ignored by 1.0) ; reset (reset between jobs is implied) ;
//                raw (do not compensate the latency) ; bypass=host ;
//                trace=<file.csv> (builds with KURAL_TRACE: every pitch decision of the lead, one row per frame) ;
//                lab=<kernel 0-2>,<servo 0/1>,<centring 0/1> (renderer experiments, engine 2)
//   KuralRender bench <in.wav> <block> <seconds> <runs> <id=value;...> [options]
//       "-" as input is a built-in stereo phrase; per-callback times: one line per run "p50 p95 p99.9 max mean_ns_per_sample callbacks"
//   KuralRender state <out.xml> <preset|-> <id=value;...>     the state a host would save (fixtures)
//   KuralRender load <in.xml>            restores a state and prints every parameter (rollback check)
//   KuralRender factory                  every factory preset fully expanded: preset,id,value
//   KuralRender params                   id, index, default (plain and normalised) of every parameter
//
// Input WAVs are float32 or PCM16, mono or stereo; output is float32 stereo, aligned with the input.
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>
#if __has_include("DSP/TuneEngine.h")
 #define KURAL_HAS_ENGINE2 1
#endif

namespace
{
using Buf = juce::AudioBuffer<float>;

bool readWav (const juce::String& path, Buf& b, double& fs)
{
    juce::WavAudioFormat f;
    std::unique_ptr<juce::AudioFormatReader> r (f.createReaderFor (new juce::FileInputStream (juce::File (path)), true));
    if (r == nullptr) return false;
    fs = r->sampleRate;
    b.setSize ((int) r->numChannels, (int) r->lengthInSamples);
    return r->read (&b, 0, (int) r->lengthInSamples, 0, true, true);
}

bool writeWav (const juce::String& path, const Buf& b, int from, int n, double fs)
{
    juce::File out (path);
    out.deleteFile();
    juce::MemoryOutputStream m;
    const int ch = b.getNumChannels(), bytes = n * ch * 4;
    m.write ("RIFF", 4); m.writeInt (36 + bytes); m.write ("WAVEfmt ", 8); m.writeInt (16); m.writeShort (3);
    m.writeShort ((short) ch); m.writeInt ((int) fs); m.writeInt ((int) fs * ch * 4); m.writeShort ((short) (ch * 4)); m.writeShort (32);
    m.write ("data", 4); m.writeInt (bytes);
    for (int i = 0; i < n; ++i) for (int c = 0; c < ch; ++c) m.writeFloat (b.getSample (c, from + i));
    return out.replaceWithData (m.getData(), m.getDataSize());
}

void setParam (KuralProcessor& p, const juce::String& id, float v)
{
    if (auto* prm = p.apvts.getParameter (id)) prm->setValueNotifyingHost (prm->convertTo0to1 (v));
    else std::fprintf (stderr, "unknown parameter %s\n", id.toRawUTF8());
}
void setAll (KuralProcessor& p, const juce::String& list)
{
    for (auto& kv : juce::StringArray::fromTokens (list, ";", ""))
        if (kv.containsChar ('=')) setParam (p, kv.upToFirstOccurrenceOf ("=", false, false).trim(), kv.fromFirstOccurrenceOf ("=", false, false).getFloatValue());
}
juce::String option (const juce::String& opts, const juce::String& key)
{
    for (auto& t : juce::StringArray::fromTokens (opts, ";", ""))
        if (t.trim() == key) return "1";
        else if (t.trim().startsWith (key + "=")) return t.trim().fromFirstOccurrenceOf ("=", false, false);
    return {};
}
void setEngine (KuralProcessor& p, const juce::String& opts)
{
   #if KURAL_HAS_ENGINE2
    const auto e = option (opts, "engine");
    if (e.isNotEmpty()) p.setEngineRevision (e.getIntValue());
   #else
    juce::ignoreUnused (p, opts);
   #endif
}

void setLab (KuralProcessor& p, const juce::String& opts)
{
   #if KURAL_HAS_ENGINE2
    const auto l = juce::StringArray::fromTokens (option (opts, "lab"), ",", "");
    if (l.size() == 3) p.currentEngineForTests().setLab (l[0].getIntValue(), l[1].getIntValue() != 0, l[2].getIntValue() != 0);
   #else
    juce::ignoreUnused (p, opts);
   #endif
}

int runJob (const juce::String& line)
{
    auto f = juce::StringArray::fromTokens (line, "|", "");
    while (f.size() < 6) f.add ({});
    Buf in; double fs = 0;
    if (! readWav (f[0].trim(), in, fs)) { std::printf ("FAIL read %s\n", f[0].toRawUTF8()); return 1; }
    KuralProcessor p;
    setAll (p, "harmonyOn=0");
    setAll (p, f[3]);
    setEngine (p, f[5]);
    const int inCh = in.getNumChannels();
    juce::AudioProcessor::BusesLayout l;
    l.inputBuses.add (inCh == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo());
    l.outputBuses.add (juce::AudioChannelSet::stereo());
    p.setBusesLayout (l);
    const bool rnd = f[2].trim().startsWith ("r");
    const int blk = juce::jmax (1, f[2].retainCharacters ("0123456789").getIntValue());
    p.setNonRealtime (true);
    p.prepareToPlay (fs, blk);
    struct Ev { long long at; juce::String id; float v; };
    std::vector<Ev> evs;
    for (auto& t : juce::StringArray::fromTokens (f[4], ";", ""))
        if (t.containsChar (':'))
        {
            const auto r = t.fromFirstOccurrenceOf (":", false, false);
            evs.push_back ({ (long long) std::llround (t.upToFirstOccurrenceOf (":", false, false).getDoubleValue() * fs),
                             r.upToFirstOccurrenceOf ("=", false, false), r.fromFirstOccurrenceOf ("=", false, false).getFloatValue() });
        }
    const int lat = p.getLatencySamples(), N = in.getNumSamples(), total = N + lat;
    Buf out (2, total);
    Buf b (2, blk);
    juce::MidiBuffer midi;
    juce::Random r (5);
    const bool hostBypass = option (f[5], "bypass") == "host";
    size_t e = 0;
    double sec = 0.0;
    setLab (p, f[5]);
   #if KURAL_TRACE
    std::unique_ptr<juce::FileOutputStream> trace;
    if (const auto t = option (f[5], "trace"); t.isNotEmpty())
    {
        juce::File (t).deleteFile();
        trace = std::make_unique<juce::FileOutputStream> (juce::File (t));
        *trace << "t,arrival,voicing,onset,ref,f0,q,margin,rms,conf,raw,trend,before,target,age,vib,flex,desired,applied,band,cover,ratio,segment,mark,guards\n";
    }
   #endif
    for (int done = 0; done < total;)
    {
        const int n = juce::jmin (rnd ? 1 + r.nextInt (blk) : blk, total - done);
        while (e < evs.size() && evs[e].at < done + n) { setParam (p, evs[e].id, evs[e].v); ++e; }   // block-rate, as the wrapper delivers it
        b.setSize (2, n, false, false, true);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < n; ++i) b.setSample (c, i, c < inCh && done + i < N ? in.getSample (c, done + i) : 0.0f);
        const auto t0 = std::chrono::steady_clock::now();
        if (hostBypass) p.processBlockBypassed (b, midi); else p.processBlock (b, midi);
        sec += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        for (int c = 0; c < 2; ++c) out.copyFrom (c, done, b, c, 0, n);
       #if KURAL_TRACE
        kural::dsp::TraceRecord rec[64];
        for (int k; trace != nullptr && (k = p.currentEngineForTests().drainTrace (rec, 64)) > 0;)
            for (int i = 0; i < k; ++i)
            {
                const auto& q = rec[i];
                *trace << juce::String::formatted ("%.5f,%.5f,%d,%d,%d,%.3f,%.4f,%.3f,%.1f,%.3f,%.2f,%.2f,%.0f,%.0f,%.3f,%.2f,%.3f,%.2f,%.2f,%.1f,%.3f,%.5f,%d,%d,%d\n",
                                                   q.centre / fs, q.arrival / fs, q.voicing, q.onset, q.reference, q.f0, q.aperiodicity, q.octaveMargin, q.rmsDb, q.confidence, q.raw, q.trend,
                                                   q.targetBefore, q.target, q.age, q.vibrato, q.flex, q.desired, q.applied, q.band, q.coverage, q.ratio, (int) q.segment, (int) q.mark, (int) q.guards);
            }
       #endif
        done += n;
    }
    const bool raw = option (f[5], "raw").isNotEmpty();
    const bool ok = writeWav (f[1].trim(), out, raw ? 0 : lat, raw ? total : N, fs);
    std::printf ("%s %s lat=%d cpu=%.5f\n", ok ? "ok" : "FAIL write", f[1].trim().toRawUTF8(), lat, sec / ((double) total / fs));
    return ok ? 0 : 1;
}

int bench (int argc, char** argv)
{
    Buf in; double fs = 0;
    if (argc < 7) return 2;
    if (juce::String (argv[2]) == "-")
    {
        // 10 s of a sung line (vibrato, note changes, breaths, consonant noise), slightly different left and right
        fs = 48000.0;
        in.setSize (2, 480000);
        juce::Random r (1);
        double ph = 0.0;
        for (int i = 0; i < in.getNumSamples(); ++i)
        {
            const double t = i / fs, beat = std::fmod (t, 0.6);
            const double note = 48.0 + (double) ((int) (t / 0.6) * 5 % 13) + 0.3 * std::sin (34.0 * t) + 0.2 * std::exp (-beat * 40.0);
            ph += 6.283185307179586 * 440.0 * std::pow (2.0, (note - 69.0) / 12.0) / fs;
            double s = 0.0;
            for (int h = 1; h <= 14; ++h) s += std::sin (h * ph + 0.3 * h * h) / (1.0 + 0.4 * h);
            const float hiss = r.nextFloat() - 0.5f;
            const float v = beat < 0.07 ? 0.12f * hiss : beat > 0.52 ? 0.0f : (float) (0.08 * s) + 0.004f * hiss;
            in.setSample (0, i, v);
            in.setSample (1, i, 0.8f * v + 0.003f * (r.nextFloat() - 0.5f));
        }
    }
    else if (! readWav (argv[2], in, fs)) return 2;
    const int blk = juce::String (argv[3]).getIntValue(), runs = juce::String (argv[5]).getIntValue();
    const double secs = juce::String (argv[4]).getDoubleValue();
    const juce::String opts = argc > 7 ? argv[7] : "";
    for (int k = 0; k < runs; ++k)
    {
        KuralProcessor p;
        setAll (p, "harmonyOn=0");
        setAll (p, argv[6]);
        setEngine (p, opts);
        p.prepareToPlay (fs, blk);
        const long blocks = (long) (secs * fs / blk), warm = (long) (0.2 * blocks);
        std::vector<double> t; t.reserve ((size_t) blocks);
        Buf b (2, blk); juce::MidiBuffer midi;
        long long pos = 0; const int N = in.getNumSamples();
        for (long i = 0; i < blocks + warm; ++i)
        {
            for (int s = 0; s < blk; ++s, ++pos)
                for (int c = 0; c < 2; ++c) b.setSample (c, s, in.getSample (juce::jmin (c, in.getNumChannels() - 1), (int) (pos % N)));
            const auto t0 = std::chrono::steady_clock::now();
            p.processBlock (b, midi);
            const double d = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
            if (i >= warm) t.push_back (d * 1e6);
        }
        double sum = 0; for (double d : t) sum += d;
        std::sort (t.begin(), t.end());
        auto q = [&] (double x) { return t[(size_t) juce::jmin ((double) t.size() - 1.0, x * (double) t.size())]; };
        std::printf ("%.3f %.3f %.3f %.3f %.2f %zu\n", q (0.5), q (0.95), q (0.999), t.back(), 1000.0 * sum / ((double) t.size() * blk), t.size());
        std::fflush (stdout);
    }
    return 0;
}
} // namespace

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    const juce::String mode = argc > 1 ? argv[1] : "";
    if (mode == "jobs" && argc > 2)
    {
        juce::StringArray lines; juce::File (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2])).readLines (lines);
        int bad = 0;
        for (auto& l : lines) if (l.trim().isNotEmpty()) bad += runJob (l);
        return bad;
    }
    if (mode == "bench") return bench (argc, argv);
    if (mode == "state" && argc > 4)
    {
        KuralProcessor p;
        for (int i = 0; i < p.presets.list().size(); ++i) if (p.presets.list()[i].name == argv[3]) p.presets.load (i);
        setAll (p, argv[4]);
        juce::MemoryBlock mb;
        p.getStateInformation (mb);
        auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        return xml != nullptr && xml->writeTo (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2])) ? 0 : 1;
    }
    if (mode == "load" && argc > 2)
    {
        auto xml = juce::XmlDocument::parse (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]));
        if (xml == nullptr) return 1;
        juce::MemoryBlock mb;
        juce::AudioProcessor::copyXmlToBinary (*xml, mb);
        KuralProcessor p;
        p.setStateInformation (mb.getData(), (int) mb.getSize());
        for (auto* q : p.getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (q))
                std::printf ("%s,%.6g\n", r->getParameterID().toRawUTF8(), r->convertFrom0to1 (r->getValue()));
        return 0;
    }
    if (mode == "factory")
    {
        KuralProcessor p;
        for (int i = 0; i < p.presets.list().size(); ++i)
        {
            if (! p.presets.list()[i].factory) continue;
            p.presets.load (i);
            for (auto* q : p.getParameters())
                if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (q))
                    std::printf ("%s,%s,%.6g\n", p.presets.list()[i].name.toRawUTF8(), r->getParameterID().toRawUTF8(), r->convertFrom0to1 (r->getValue()));
        }
        return 0;
    }
    if (mode == "params")
    {
        KuralProcessor p;
        int i = 0;
        for (auto* q : p.getParameters())
        {
            auto* r = dynamic_cast<juce::RangedAudioParameter*> (q);
            const auto& nr = r->getNormalisableRange();
            std::printf ("%d,%s,%d,%s,%.6g,%.6g,%.6g,%.6g,%.6g,%.7f\n", i++, r->getParameterID().toRawUTF8(), r->getVersionHint(), r->getName (64).toRawUTF8(),
                         nr.start, nr.end, nr.interval, nr.skew, r->convertFrom0to1 (r->getDefaultValue()), r->getDefaultValue());
        }
        return 0;
    }
    std::printf ("usage: see the head of KuralRender.cpp\n");
    return 2;
}

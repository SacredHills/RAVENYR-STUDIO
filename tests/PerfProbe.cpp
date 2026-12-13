#include <juce_core/juce_core.h>
#if JUCE_LINUX
 #include <dlfcn.h>
#endif
#include "core/GuitarPro.h"
#include "core/ProjectFile.h"
#include "core/DrumModel.h"
#include "core/Timeline.h"
#include "engine/AudioEngine.h"
#include "engine/fx/NamModel.h"
#include "engine/fx/AmpRig.h"
#include <juce_audio_formats/juce_audio_formats.h>
// Optional: FF_PERF_GP=file.gp5 ff_tests  -> prints how long serialising / autosaving a project with that score takes
struct PerfProbe : juce::UnitTest
{
    PerfProbe() : juce::UnitTest ("Perf probe", "perf") {}
    void runTest() override
    {
        beginTest ("nam perf");
        if (auto nf = juce::SystemStats::getEnvironmentVariable ("FF_PERF_NAM", {}); nf.isNotEmpty())
        {
            juce::String err;
            auto m = ff::fx::NamModel::load (juce::File (nf), err);
            expect (m != nullptr, err);
            if (m != nullptr)
            {
                const int block = 512;
                m->prepare (44100.0, block);
                #if JUCE_LINUX
                auto* mallocCount = (volatile long*) dlsym (RTLD_DEFAULT, "g_malloc_count");
#else
                volatile long* mallocCount = nullptr;
#endif
                long startAllocs = 0;
                std::vector<float> io ((size_t) block);
                juce::Random rnd (3);
                double worst = 0, total = 0; const int blocks = 2000;
                for (int b = 0; b < blocks + 100; ++b)
                {
                    for (auto& x : io) x = rnd.nextFloat() * 0.5f - 0.25f;
                    if (b == 100 && mallocCount != nullptr) startAllocs = *mallocCount;
                    auto a = juce::Time::getMillisecondCounterHiRes();
                    m->process (io.data(), block);
                    auto d = juce::Time::getMillisecondCounterHiRes() - a;
                    if (b >= 100) { total += d; worst = juce::jmax (worst, d); }
                }
                if (mallocCount != nullptr) logMessage ("allocations during process: " + juce::String ((juce::int64) (*mallocCount - startAllocs)) + " in " + juce::String (blocks) + " blocks");
                logMessage ("NAM @44.1k/512: avg " + juce::String (total / blocks, 3) + " ms, worst " + juce::String (worst, 3) + " ms, budget "
                            + juce::String (block * 1000.0 / 44100.0, 2) + " ms; resampling " + juce::String ((int) m->isResampling()));
            }
        }
        if (juce::SystemStats::getEnvironmentVariable ("FF_PERF_RESAMPLE", {}).isNotEmpty())
        {
            juce::LagrangeInterpolator up, down;
            std::vector<float> a (600, 0.1f), b (700, 0.0f), c (600, 0.0f);
            auto t0 = juce::Time::getMillisecondCounterHiRes();
            for (int i = 0; i < 4000; ++i)
            {
                up.process (44100.0 / 48000.0, a.data(), b.data(), 557);
                down.process (48000.0 / 44100.0, b.data(), c.data(), 512);
            }
            logMessage ("resampler up+down per 512 block: " + juce::String ((juce::Time::getMillisecondCounterHiRes() - t0) / 4000.0, 3) + " ms");
        }
        if (auto nf = juce::SystemStats::getEnvironmentVariable ("FF_PERF_RIG", {}); nf.isNotEmpty())
        {
            juce::String err;
            auto m = ff::fx::NamModel::load (juce::File (nf), err);
            ff::fx::AmpRig rig;
            rig.prepare (44100.0, 512);
            const auto irPath = juce::SystemStats::getEnvironmentVariable ("FF_PERF_IR", {});
            if (irPath.isNotEmpty())
            {
                juce::AudioFormatManager fm; fm.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (juce::File (irPath)));
                if (rd != nullptr) { juce::AudioBuffer<float> ir (1, (int) rd->lengthInSamples); rd->read (&ir, 0, (int) rd->lengthInSamples, 0, true, false); rig.setImpulseResponse (std::move (ir), rd->sampleRate); }
            }
            if (m != nullptr) { m->prepare (44100.0, 512); rig.setModel (std::move (m)); }
            rig.finishLoadingOffline();
            std::vector<float> L (512), R (512); juce::Random rnd (5);
            double worst = 0, total = 0; const int blocks = 2000;
            for (int b = 0; b < blocks + 100; ++b)
            {
                for (int i = 0; i < 512; ++i) L[(size_t) i] = R[(size_t) i] = rnd.nextFloat() * 0.5f - 0.25f;
                auto a = juce::Time::getMillisecondCounterHiRes();
                rig.process (L.data(), R.data(), 512);
                auto d = juce::Time::getMillisecondCounterHiRes() - a;
                if (b >= 100) { total += d; worst = juce::jmax (worst, d); }
            }
            logMessage ("AmpRig @44.1k/512: avg " + juce::String (total / blocks, 3) + " ms, worst " + juce::String (worst, 3) + " ms; modelActive " + juce::String ((int) rig.modelActive.load()) + " irActive " + juce::String ((int) rig.irActive.load()));
        }
        beginTest ("clips perf");
        if (juce::SystemStats::getEnvironmentVariable ("FF_PERF_CLIPS", {}).isNotEmpty())
        {
            namespace tl = ff::timeline;
            const int nTracks = 10, perTrack = juce::SystemStats::getEnvironmentVariable ("FF_PERF_CLIPS", {}).getIntValue();
            const double sr = 44100.0;
            auto dir = juce::File::createTempFile ("perfclips");
            ff::project::Bundle::createStructure (dir);
            {
                auto f = dir.getChildFile ("Audio/a.wav"); f.getParentDirectory().createDirectory();
                juce::AudioBuffer<float> b (2, (int) (sr * 200 / (juce::SystemStats::getEnvironmentVariable ("FF_PERF_FAST", {}).isNotEmpty() ? 20 : 1)));
                juce::Random rnd (1);
                for (int c = 0; c < 2; ++c) for (int i = 0; i < b.getNumSamples(); ++i) b.setSample (c, i, rnd.nextFloat() * 0.2f - 0.1f);
                juce::WavAudioFormat wav; std::unique_ptr<juce::OutputStream> out (f.createOutputStream().release());
                std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (out.get(), sr, 2, 24, {}, 0)); out.release();
                w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            }
            auto project = ff::project::createDefault ("P");
            auto tracks = project.getChildWithName (ff::project::ids::TRACKS);
            for (int t = 0; t < nTracks; ++t)
            {
                auto tr = tl::createTrack ("T" + juce::String (t), t);
                tracks.appendChild (tr, nullptr);
                const double len = 195.0 / perTrack;
                for (int c = 0; c < perTrack; ++c)
                {
                    auto clip = tl::createClip ("Audio/a.wav", "a", c * len, len, c * len);
                    tr.appendChild (clip, nullptr);
                }
            }
            ff::AudioCache cache;
            ff::GraphBuildOptions o; o.sampleRate = sr; o.waitForAudio = true;
            auto t0 = juce::Time::getMillisecondCounterHiRes();
            auto g = ff::buildPlaybackGraph (tracks, dir, cache, o);
            auto t1 = juce::Time::getMillisecondCounterHiRes();
            auto g2 = ff::buildPlaybackGraph (tracks, dir, cache, o);
            auto t2 = juce::Time::getMillisecondCounterHiRes();
            ff::AudioEngine e; e.prepare (sr, 512);
            e.submitGraph (std::move (g));
            std::vector<float> in (512), l (512), r (512);
            const float* ins[1] = { in.data() }; float* outs[2] = { l.data(), r.data() };
            e.play();
            double worst = 0, total = 0; const int blocks = 3000;
            for (int b = 0; b < blocks; ++b)
            {
                auto a = juce::Time::getMillisecondCounterHiRes();
                e.process (ins, 1, outs, 2, 512);
                auto d = juce::Time::getMillisecondCounterHiRes() - a;
                total += d; worst = juce::jmax (worst, d);
            }
            logMessage ("clips/track " + juce::String (perTrack) + ": graph build " + juce::String (t1 - t0, 1) + " ms (again " + juce::String (t2 - t1, 1)
                        + " ms); callback avg " + juce::String (total / blocks, 3) + " ms, worst " + juce::String (worst, 3) + " ms of "
                        + juce::String (512 * 1000.0 / sr, 2) + " ms");
            dir.deleteRecursively();
        }
        const auto f = juce::SystemStats::getEnvironmentVariable ("FF_PERF_GP", {});
        beginTest ("perf");
        if (f.isEmpty()) return;
        auto project = ff::project::createDefault ("Perf");
        auto score = ff::tab::getOrCreateScore (project);
        auto r = ff::tab::gp::importFile (score, juce::File (f), true, nullptr);
        int nodes = 0;
        std::function<void (const juce::ValueTree&)> count = [&] (const juce::ValueTree& t) { ++nodes; for (auto c : t) count (c); };
        count (project);
        auto t0 = juce::Time::getMillisecondCounterHiRes();
        auto copy = project.createCopy();
        auto t1 = juce::Time::getMillisecondCounterHiRes();
        auto text = ff::project::serialise (copy);
        auto t2 = juce::Time::getMillisecondCounterHiRes();
        auto dir = juce::File::createTempFile ("perf");
        ff::project::Bundle::createStructure (dir);
        ff::project::Bundle::writeAutosave (project, dir);
        auto t3 = juce::Time::getMillisecondCounterHiRes();
        logMessage ("nodes " + juce::String (nodes) + "  text " + juce::String (text.length() / 1024) + " KB  copy " + juce::String (t1 - t0, 1)
                    + " ms  serialise " + juce::String (t2 - t1, 1) + " ms  autosave " + juce::String (t3 - t2, 1) + " ms");
        dir.deleteRecursively();
        expect (r.result.wasOk());
    }
};
static PerfProbe perfProbe;

// visiblePieces was rewritten to be O(n log n); this keeps the original quadratic version to prove both give the same pieces.
namespace
{
    using ff::timeline::ClipSpan;
    using ff::timeline::Piece;
    struct RefCover { double start, end, leftFade, rightFade; };
    void refAdd (std::vector<RefCover>& covers, RefCover c)
    {
        if (c.end <= c.start) return;
        std::vector<RefCover> out;
        for (auto& x : covers)
        {
            if (x.end < c.start || x.start > c.end) { out.push_back (x); continue; }
            if (x.start < c.start) { c.start = x.start; c.leftFade = x.leftFade; }
            if (x.end > c.end) { c.end = x.end; c.rightFade = x.rightFade; }
        }
        out.push_back (c);
        std::sort (out.begin(), out.end(), [] (const RefCover& a, const RefCover& b) { return a.start < b.start; });
        covers.swap (out);
    }
    std::vector<Piece> refPieces (const std::vector<ClipSpan>& clips)
    {
        std::vector<Piece> pieces;
        std::vector<RefCover> covers;
        for (int i = (int) clips.size() - 1; i >= 0; --i)
        {
            const auto& c = clips[(size_t) i];
            if (c.muted || c.length <= 0.0) continue;
            const double s = c.start, e = c.start + c.length;
            const double fi = juce::jlimit (0.0, c.length, c.fadeIn);
            const double fo = juce::jlimit (0.0, c.length - fi, c.fadeOut);
            double cursor = s, leftFadeForNext = -1.0;
            auto emit = [&] (double a, double b, double inIn, double inOut) {
                if (b - a <= 1.0e-9) return;
                Piece p; p.clip = c.index; p.start = a; p.end = b; p.srcAtStart = c.offset + (a - s); p.gain = c.gain;
                if (inIn >= 0.0) { p.fadeInStart = a; p.fadeInEnd = juce::jmin (b, a + inIn); } else { p.fadeInStart = s; p.fadeInEnd = s + fi; }
                if (inOut >= 0.0) { p.fadeOutStart = juce::jmax (a, b - inOut); p.fadeOutEnd = b; } else { p.fadeOutStart = e - fo; p.fadeOutEnd = e; }
                pieces.push_back (p);
            };
            for (auto& cv : covers)
            {
                if (cv.end <= cursor || cv.start >= e) continue;
                if (cv.start > cursor) emit (cursor, juce::jmin (cv.start, e), leftFadeForNext, cv.start < e ? cv.leftFade : -1.0);
                cursor = juce::jmax (cursor, cv.end);
                leftFadeForNext = cv.rightFade;
                if (cursor >= e) break;
            }
            if (cursor < e) emit (cursor, e, leftFadeForNext, -1.0);
            refAdd (covers, { s + fi, e - fo, fi, fo });
        }
        std::sort (pieces.begin(), pieces.end(), [] (const Piece& a, const Piece& b) { return a.start < b.start; });
        return pieces;
    }
}

struct VisiblePiecesEquivalence : juce::UnitTest
{
    VisiblePiecesEquivalence() : juce::UnitTest ("visiblePieces equals the reference", "engine") {}
    void runTest() override
    {
        beginTest ("random layered clips");
        juce::Random rnd (42);
        bool same = true;
        for (int round = 0; round < 300 && same; ++round)
        {
            std::vector<ClipSpan> clips;
            const int n = 1 + rnd.nextInt (60);
            for (int i = 0; i < n; ++i)
            {
                ClipSpan c;
                c.start = rnd.nextInt (400) * 0.05; c.length = 0.05 + rnd.nextInt (60) * 0.05;
                c.offset = rnd.nextInt (100) * 0.1; c.fadeIn = rnd.nextBool() ? 0.0 : rnd.nextInt (10) * 0.01;
                c.fadeOut = rnd.nextBool() ? 0.0 : rnd.nextInt (10) * 0.01; c.gain = 0.5 + rnd.nextFloat();
                c.muted = rnd.nextInt (10) == 0; c.index = i;
                clips.push_back (c);
            }
            const auto a = ff::timeline::visiblePieces (clips), b = refPieces (clips);
            same = a.size() == b.size();
            for (size_t k = 0; same && k < a.size(); ++k)
                same = a[k].clip == b[k].clip && a[k].start == b[k].start && a[k].end == b[k].end && a[k].srcAtStart == b[k].srcAtStart
                       && a[k].fadeInStart == b[k].fadeInStart && a[k].fadeInEnd == b[k].fadeInEnd
                       && a[k].fadeOutStart == b[k].fadeOutStart && a[k].fadeOutEnd == b[k].fadeOutEnd;
        }
        expect (same, "pieces differ from the reference");
    }
};
static VisiblePiecesEquivalence visiblePiecesEquivalence;

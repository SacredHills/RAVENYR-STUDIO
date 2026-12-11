#include <juce_core/juce_core.h>
#include <random>
#include "core/AudioAnalysis.h"
#include "core/QuantizePlan.h"
#include "core/McpServer.h"
#include "core/Timeline.h"

namespace
{
using namespace ff;

// a drum-like hit: a short burst of noise with a fast decay
void addHit (std::vector<float>& x, double t, double fs, float level, unsigned seed)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-1.0f, 1.0f);
    const size_t start = (size_t) std::llround (t * fs);
    for (size_t i = 0; i < (size_t) (0.12 * fs) && start + i < x.size(); ++i)
        x[start + i] += level * d (rng) * std::exp (-(float) i / (float) (0.02 * fs));
}

class McpTests : public juce::UnitTest
{
public:
    McpTests() : juce::UnitTest ("MCP, analysis and quantize", "Assistant") {}

    void runTest() override
    {
        const double fs = 48000.0;

        beginTest ("loudness of a sine is the standard value");
        {
            // 997 Hz at -20 dBFS in both channels = -20.0 LUFS (BS.1770: a 0 dBFS stereo sine is 0 LUFS, one channel only -3.0)
            std::vector<float> s ((size_t) (fs * 6));
            for (size_t i = 0; i < s.size(); ++i) s[i] = 0.1f * std::sin (2.0f * juce::MathConstants<float>::pi * 997.0f * (float) i / (float) fs);
            const auto lv = analysis::measure (s.data(), s.data(), s.size(), fs);
            expectWithinAbsoluteError (lv.lufs, -20.0, 0.15);
            expectWithinAbsoluteError (lv.peakDb, -20.0, 0.05);
            expectWithinAbsoluteError (lv.rmsDb, -23.0, 0.05);
            expectWithinAbsoluteError (lv.correlation, 1.0, 1.0e-6);
            expect (lv.bandDb[2] > -1.0, "a 1 kHz sine sits in the mid band (400-1.5k)");
        }
        beginTest ("tonal balance puts energy in the right band");
        {
            std::vector<float> lo ((size_t) (fs * 3)), hi (lo.size());
            for (size_t i = 0; i < lo.size(); ++i)
            {
                lo[i] = 0.3f * std::sin (2.0f * juce::MathConstants<float>::pi * 60.0f * (float) i / (float) fs);
                hi[i] = 0.3f * std::sin (2.0f * juce::MathConstants<float>::pi * 7000.0f * (float) i / (float) fs);
            }
            const auto a = analysis::measure (lo.data(), nullptr, lo.size(), fs), b = analysis::measure (hi.data(), nullptr, hi.size(), fs);
            expect (a.bandDb[0] > -1.0, "60 Hz is in the low band");
            expect (b.bandDb[4] > -1.0, "7 kHz is in the presence band");
        }
        beginTest ("out-of-phase stereo shows as negative correlation; silence is silent");
        {
            std::vector<float> l ((size_t) fs), r (l.size());
            for (size_t i = 0; i < l.size(); ++i) { l[i] = 0.2f * std::sin (0.05f * (float) i); r[i] = -l[i]; }
            expectWithinAbsoluteError (analysis::measure (l.data(), r.data(), l.size(), fs).correlation, -1.0, 1.0e-6);
            std::vector<float> z ((size_t) fs, 0.0f);
            expect (analysis::measure (z.data(), z.data(), z.size(), fs).silent);
        }

        beginTest ("hit detection finds hits within a millisecond, not the decays");
        {
            std::vector<float> x ((size_t) (fs * 4), 0.0f);
            const double times[] = { 0.5, 1.0, 1.25, 2.1, 3.0 };
            unsigned seed = 1;
            for (auto t : times) addHit (x, t, fs, t == 1.25 ? 0.4f : 0.9f, seed++);
            const auto hits = analysis::detectHits (x.data(), x.size(), fs, 0.5);
            expectEquals ((int) hits.size(), 5);
            for (size_t i = 0; i < juce::jmin<size_t> (hits.size(), 5); ++i)
                expectWithinAbsoluteError (hits[i], times[i], 0.002);
        }

        beginTest ("quantize plan: moves hits towards the grid, leaves close and far ones, honours strength");
        {
            TempoMap map;
            map.set (120.0, {});   // a 16th is 125 ms
            const std::vector<double> hits { 0.0, 0.5 + 0.020, 1.0 - 0.012, 1.5 + 0.0008, 2.0 + 0.2 };
            quantize::Settings q;
            const auto plan = quantize::plan (hits, map, q);
            expectEquals ((int) plan.size(), 5);
            expect (! plan[0].moves);
            expect (plan[1].moves);   expectWithinAbsoluteError (plan[1].shift, -0.020, 1.0e-9);
            expect (plan[2].moves);   expectWithinAbsoluteError (plan[2].shift, 0.012, 1.0e-9);
            expect (! plan[3].moves, "under the threshold");
            q.strength = 0.5;
            expectWithinAbsoluteError (quantize::plan (hits, map, q)[1].shift, -0.010, 1.0e-9);
            q.strength = 1.0; q.maxShiftSec = 0.01;
            expect (! quantize::plan (hits, map, q)[1].moves, "further than max shift");
            q = {}; q.gridNote = 8.0;
            expectWithinAbsoluteError (quantize::plan ({ 0.26 }, map, q)[0].target, 0.25, 1.0e-9);
            q.triplet = true;   // eighth triplets: 1/3 of a beat = 0.1667 s
            expectWithinAbsoluteError (quantize::plan ({ 0.17 }, map, q)[0].target, 1.0 / 6.0, 1.0e-9);
        }

        beginTest ("cuts and shifts");
        {
            std::vector<quantize::HitPlan> plan (3);
            plan[0].time = 1.0; plan[0].shift = 0.01;
            plan[1].time = 1.5; plan[1].shift = 0.01;   // same shift: no cut
            plan[2].time = 2.0; plan[2].shift = -0.02;
            const auto cs = quantize::cuts (plan, 0.015);
            expectEquals ((int) cs.size(), 2);
            expectWithinAbsoluteError (cs[0].time, 1.0 - 0.015 - 0.010, 1.0e-9);   // the preroll plus the 10 ms gap the cut opens up
            expectWithinAbsoluteError (quantize::shiftAt (cs, 0.5), 0.0, 1.0e-12);
            expectWithinAbsoluteError (quantize::shiftAt (cs, 1.7), 0.01, 1.0e-12);
            expectWithinAbsoluteError (quantize::shiftAt (cs, 5.0), -0.02, 1.0e-12);
        }

        beginTest ("shifting a clip cuts it and keeps the audio in the right place");
        {
            using namespace timeline;
            auto track = createTrack ("Snare", 0);
            auto clip = createClip ("a.wav", "a", 10.0, 4.0, 2.0);   // timeline 10..14, source starts at 2.0 s
            track.appendChild (clip, nullptr);
            // hit at timeline 11.0 must move 20 ms later; hit at 12.0 must move 10 ms earlier
            const std::vector<quantize::Cut> cs { { 10.985, 0.020 }, { 11.985, -0.010 } };
            expectEquals (quantize::shiftClip (clip, cs, 0.004, 0.012, nullptr), 3);
            expectEquals (track.getNumChildren(), 3);
            auto a = track.getChild (0), b = track.getChild (1), c = track.getChild (2);
            // piece b holds the source from 2.0 + 0.985 and now starts 20 ms later; the piece before can cover only 12 ms of that gap,
            // so b reaches back the other 8 ms (it starts 8 ms earlier in the source, and plays it at the same shift: no hole)
            expectWithinAbsoluteError ((double) b[ids::offset], 2.0 + 0.985 - 0.008, 1.0e-9);
            expectWithinAbsoluteError ((double) b[ids::start], 10.985 + 0.020 - 0.008, 1.0e-9);
            expectWithinAbsoluteError ((double) c[ids::offset], 2.0 + 1.985, 1.0e-9);
            expectWithinAbsoluteError ((double) c[ids::start], 11.985 - 0.010, 1.0e-9);
            // the piece before a later-moving cut grows to fill the gap (20 ms, but at most 12 ms); an earlier-moving one is shortened
            // ... and each runs on by the crossfade, under the fade-in of the next piece
            expectWithinAbsoluteError ((double) a[ids::length], 0.985 + 0.012 + 0.004, 1.0e-9);
            expectWithinAbsoluteError ((double) b[ids::length], 1.0 - 0.030 + 0.008 + 0.004, 1.0e-9);
            expectWithinAbsoluteError ((double) a[ids::fadeOut], 0.004, 1.0e-9);
            expect (c.getProperty (ids::id) != b.getProperty (ids::id), "new pieces get their own id");
            expectWithinAbsoluteError ((double) b[ids::fadeIn], 0.004, 1.0e-9);
        }

        beginTest ("a gap that opens up is filled with the original audio, up to the transient");
        {
            using namespace timeline;
            // two hits at 1.0 s and 2.0 s: the first stays, the second has to move 40 ms later
            std::vector<quantize::HitPlan> plan (2);
            plan[0].time = 1.0; plan[0].shift = 0.0;
            plan[1].time = 2.0; plan[1].shift = 0.040;
            const auto cs = quantize::cuts (plan, 0.015, 0.006);
            expectEquals ((int) cs.size(), 1);
            // 15 ms lead + the 40 ms gap + the crossfade in front of the hit
            expectWithinAbsoluteError (cs[0].time, 2.0 - 0.061, 1.0e-9);
            expectWithinAbsoluteError (cs[0].hit, 2.0, 1.0e-12);
            auto track = createTrack ("Hat", 0);
            auto clip = createClip ("a.wav", "a", 0.0, 4.0, 0.0);
            track.appendChild (clip, nullptr);
            quantize::shiftClip (clip, cs, 0.006, 0.08, nullptr);
            auto a = track.getChild (0), b = track.getChild (1);
            // the first piece reaches the start of the second plus the crossfade: no hole
            expectWithinAbsoluteError ((double) a[ids::start] + (double) a[ids::length], (double) b[ids::start] + 0.006, 1.0e-9);
            // and it never plays on to the original hit (it stops before 2.0 s in the source)
            expect ((double) a[ids::offset] + (double) a[ids::length] < 2.0 - 0.002, "stops before the transient");
            expectWithinAbsoluteError ((double) b[ids::fadeIn], 0.006, 1.0e-9);
        }

        beginTest ("a cut goes in front of a tom that is struck just before the snare, not through it");
        {
            using namespace timeline;
            std::vector<quantize::HitPlan> plan (2);
            plan[0].time = 1.0; plan[0].shift = 0.0;
            plan[1].time = 2.0; plan[1].shift = 0.020;   // the snare has to move 20 ms later
            // the kick of the first hit, a tom 25 ms in front of the snare, and the snare (seen on its own track too, 1 ms apart)
            const std::vector<double> guards { 1.0, 1.001, 1.975, 2.0, 2.001 };
            const auto cs = quantize::cuts (plan, guards, 0.015, 0.006);
            expectEquals ((int) cs.size(), 1);
            expectWithinAbsoluteError (cs[0].hit, 1.975, 1.0e-12);   // the gesture starts with the tom
            expectWithinAbsoluteError (cs[0].time, 1.975 - (0.015 + 0.020 + 0.006), 1.0e-9);
            expect (cs[0].time < 1.975, "in front of the tom's attack");
            // a run of hits that belong to the previous hit are not pulled into the gesture
            const auto cs2 = quantize::cuts (plan, { 1.0, 1.003, 1.01, 2.0 }, 0.015, 0.006);
            expect (cs2[0].hit > 1.5, "the previous hit's own flam is not part of this gesture");
            // a tom struck 81 ms before the snare (a fill) is still part of the gesture; the cut goes in front of it
            std::vector<quantize::HitPlan> plan3 (2);
            plan3[0].time = 40.0;  plan3[0].shift = 0.0;
            plan3[1].time = 46.682; plan3[1].shift = 0.042;   // the snare moves 42 ms later; the tom before it must move with it
            const auto cs3 = quantize::cuts (plan3, { 40.0, 46.601, 46.682 }, 0.015, 0.006);
            expectEquals ((int) cs3.size(), 1);
            expectWithinAbsoluteError (cs3[0].hit, 46.601, 1.0e-12);
            expect (cs3[0].time < 46.601, "the cut is in front of the tom, not 59 ms into its ring");
        }

        beginTest ("no hole at a cut, however little room there is in front of the hit");
        {
            using namespace timeline;
            auto track = createTrack ("Tom", 0);
            auto clip = createClip ("a.wav", "a", 0.0, 4.0, 0.0);
            track.appendChild (clip, nullptr);
            // the hit is 10 ms behind the cut and has to move 30 ms later: the piece before can cover only a little of that
            quantize::shiftClip (clip, { { 1.990, 0.030, 2.0 } }, 0.006, 0.08, nullptr);
            auto a = track.getChild (0), b = track.getChild (1);
            expect ((double) a[ids::start] + (double) a[ids::length] >= (double) b[ids::start] + 0.006 - 1.0e-9, "the pieces overlap by the crossfade");
            // the hit itself still lands exactly 30 ms later
            expectWithinAbsoluteError ((double) b[ids::start] + (2.0 - (double) b[ids::offset]), 2.030, 1.0e-9);
            expect ((double) a[ids::offset] + (double) a[ids::length] < 2.0, "the piece before still stops before the transient");

            // and with random hits and shifts, every join of the kit overlaps
            juce::Random rnd (7);
            std::vector<quantize::HitPlan> plan;
            double t = 1.0, shiftNow = 0.0;
            for (int i = 0; i < 200; ++i)
            {
                t += 0.02 + 0.2 * rnd.nextDouble();
                quantize::HitPlan h; h.time = t;
                if (rnd.nextFloat() < 0.5f) shiftNow = (rnd.nextDouble() - 0.5) * 0.12;
                h.shift = shiftNow;
                plan.push_back (h);
            }
            std::vector<double> guards;
            for (auto& h : plan) { guards.push_back (h.time); if (rnd.nextFloat() < 0.3f) guards.push_back (h.time - 0.03 * rnd.nextDouble()); }
            std::sort (guards.begin(), guards.end());
            const auto cs = quantize::cuts (plan, guards, 0.015, 0.006);
            auto track2 = createTrack ("Kit", 0);
            auto clip2 = createClip ("a.wav", "a", 0.0, t + 5.0, 0.0);
            track2.appendChild (clip2, nullptr);
            quantize::shiftClip (clip2, cs, 0.006, 0.08, nullptr);
            int holes = 0, outOfOrder = 0;
            for (int i = 0; i + 1 < track2.getNumChildren(); ++i)
            {
                auto p = track2.getChild (i), q = track2.getChild (i + 1);
                if ((double) p[ids::start] + (double) p[ids::length] < (double) q[ids::start] + 0.0005) ++holes;
                if ((double) q[ids::start] < (double) p[ids::start]) ++outOfOrder;
            }
            expectEquals (holes, 0);
            expectEquals (outOfOrder, 0);
        }

        beginTest ("a piece that slides before time zero is dropped, the rest starts at 0");
        {
            using namespace timeline;
            auto track = createTrack ("Kick", 0);
            auto clip = createClip ("a.wav", "a", 0.0, 2.0, 0.0);
            track.appendChild (clip, nullptr);
            // a hit 20 ms from the start that has to move 20 ms earlier: cut 5 ms in front of it
            expectEquals (quantize::shiftClip (clip, { { 0.005, -0.020 } }, 0.004, 0.012, nullptr), 2);
            expectEquals (track.getNumChildren(), 1);
            auto c = track.getChild (0);
            expectWithinAbsoluteError ((double) c[ids::start], 0.0, 1.0e-12);
            expectWithinAbsoluteError ((double) c[ids::offset], 0.020, 1.0e-9);   // plays the source from the hit itself (20 ms in): it lands at time 0
        }

        beginTest ("MCP protocol");
        {
            McpServer server ("test", "1", "hello");
            server.addTool ({ "echo", "Echoes.", McpServer::schema ({ "x" }, { { "x", McpServer::prop ("string", "value") } }),
                              [] (const juce::var& a) { return a["x"]; }, true });
            server.addTool ({ "boom", "Fails.", McpServer::schema ({}, {}), [] (const juce::var&) -> juce::var { throw std::runtime_error ("nope"); } });

            auto reply = juce::JSON::parse (server.handleMessage (R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})"));
            expectEquals (reply["result"]["serverInfo"]["name"].toString(), juce::String ("test"));
            expectEquals (reply["result"]["protocolVersion"].toString(), juce::String ("2025-06-18"));
            expectEquals (server.handleMessage (R"({"jsonrpc":"2.0","method":"notifications/initialized"})"), juce::String());
            reply = juce::JSON::parse (server.handleMessage (R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})"));
            expectEquals (reply["result"]["tools"].size(), 2);
            expectEquals (reply["result"]["tools"][0]["name"].toString(), juce::String ("echo"));
            reply = juce::JSON::parse (server.handleMessage (R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"echo","arguments":{"x":"hi"}}})"));
            expectEquals (reply["result"]["content"][0]["text"].toString(), juce::String ("hi"));
            expect (! (bool) reply["result"]["isError"]);
            reply = juce::JSON::parse (server.handleMessage (R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"boom"}})"));
            expect ((bool) reply["result"]["isError"]);
            expectEquals (reply["result"]["content"][0]["text"].toString(), juce::String ("nope"));
            reply = juce::JSON::parse (server.handleMessage (R"({"jsonrpc":"2.0","id":5,"method":"nothing"})"));
            expectEquals ((int) reply["error"]["code"], -32601);
            reply = juce::JSON::parse (server.handleMessage ("{ not json"));
            expectEquals ((int) reply["error"]["code"], -32700);
        }

        beginTest ("MCP over HTTP: only from this computer, only POST");
        {
            McpServer server ("test", "1", "");
            server.addTool ({ "echo", "Echoes.", McpServer::schema ({}, {}), [] (const juce::var&) { return juce::var ("pong"); }, true });
            const int port = 47200 + (int) (juce::Time::currentTimeMillis() % 500);
            if (! server.start (port)) { logMessage ("  (port busy, skipped)"); }
            else
            {
                auto request = [&] (const juce::String& verb, const juce::String& host, const juce::String& origin, const juce::String& body) {
                    juce::StreamingSocket c;
                    if (! c.connect ("127.0.0.1", port, 3000)) return juce::String ("no connection");
                    juce::String req = verb + " /mcp HTTP/1.1\r\nHost: " + host + "\r\n" + (origin.isNotEmpty() ? "Origin: " + origin + "\r\n" : "")
                                       + "Content-Type: application/json\r\nContent-Length: " + juce::String ((int) body.getNumBytesAsUTF8()) + "\r\n\r\n" + body;
                    c.write (req.toRawUTF8(), (int) req.getNumBytesAsUTF8());
                    juce::MemoryBlock got;
                    char buf[2048];
                    for (int tries = 0; tries < 20; ++tries)
                    {
                        if (c.waitUntilReady (true, 250) <= 0) continue;
                        const int n = c.read (buf, sizeof (buf), false);
                        if (n <= 0) break;
                        got.append (buf, (size_t) n);
                    }
                    return juce::String::fromUTF8 ((const char*) got.getData(), (int) got.getSize());
                };
                const auto call = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"echo","arguments":{}}})";
                const auto ok = request ("POST", "127.0.0.1:" + juce::String (port), {}, call);
                expect (ok.startsWith ("HTTP/1.1 200"), ok);
                expect (ok.contains ("pong"), ok);
                expect (request ("POST", "127.0.0.1", "http://evil.example", call).startsWith ("HTTP/1.1 403"), "a web page must not be able to use it");
                expect (request ("POST", "evil.example", {}, call).startsWith ("HTTP/1.1 403"), "nor via a rebinding host name");
                expect (request ("GET", "127.0.0.1", {}, "").startsWith ("HTTP/1.1 405"));
                expect (request ("POST", "localhost", {}, R"({"jsonrpc":"2.0","method":"notifications/initialized"})").startsWith ("HTTP/1.1 202"));
                server.stop();
                expect (! server.isRunning());
            }
        }
    }
};
static McpTests mcpTests;
}

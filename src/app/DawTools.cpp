#include "DawTools.h"
#include "ProjectDocument.h"
#include "SessionController.h"
#include "core/AudioAnalysis.h"
#include "core/QuantizePlan.h"
#include "core/Timeline.h"
#include "engine/PlaybackGraph.h"
#include <cmath>

namespace ff
{
using namespace timeline;
namespace
{
constexpr double analysisRate = 48000.0;
constexpr double maxAnalysisSeconds = 20.0 * 60.0;

[[noreturn]] void fail (const juce::String& m) { throw std::runtime_error (m.toStdString()); }

juce::var obj (std::initializer_list<std::pair<const char*, juce::var>> kv)
{
    auto* o = new juce::DynamicObject();
    for (auto& p : kv) o->setProperty (p.first, p.second);
    return juce::var (o);
}
double round1 (double v) { return std::round (v * 10.0) / 10.0; }
double round3 (double v) { return std::round (v * 1000.0) / 1000.0; }
double dbOrNull (double v) { return v <= -119.0 ? -120.0 : round1 (v); }

double num (const juce::var& args, const char* key, double fallback) { return args.hasProperty (key) && ! args[key].isVoid() ? (double) args[key] : fallback; }
bool flag (const juce::var& args, const char* key, bool fallback) { return args.hasProperty (key) && ! args[key].isVoid() ? (bool) args[key] : fallback; }

struct ClipInfo
{
    juce::String id, trackId;
    juce::File file;
    double start = 0, length = 0, offset = 0, gainDb = 0;
};
struct TrackInfo
{
    juce::String id, name;
    double gainDb = 0, pan = 0;
    bool mute = false, solo = false;
    std::vector<ClipInfo> clips;
};
struct Snapshot
{
    std::vector<TrackInfo> tracks;
    TempoMap map;
    int tsNum = 4, tsDen = 4;
    double songEnd = 0;
    bool anySolo = false;
};

Snapshot takeSnapshot (ProjectDocument& doc, SessionController& session)
{
    Snapshot s;
    McpServer::onMessageThread ([&] {
        s.map = doc.tempoMap();
        s.tsNum = doc.tsNum();
        s.tsDen = doc.tsDen();
        s.songEnd = songEnd (doc.tracks());
        for (auto t : doc.tracks())
        {
            if (! isAudioTrack (t) || isFolder (t)) continue;
            TrackInfo ti;
            ti.id = t[ids::id].toString();
            ti.name = t[ids::name].toString();
            ti.gainDb = (double) t[ids::gainDb];
            ti.pan = (double) t[ids::pan];
            ti.mute = (bool) t[ids::mute];
            ti.solo = (bool) t[ids::solo];
            s.anySolo = s.anySolo || ti.solo;
            for (auto c : t)
            {
                if (! c.hasType (ids::CLIP) || (bool) c[ids::muted]) continue;
                ClipInfo ci;
                ci.id = c[ids::id].toString();
                ci.trackId = ti.id;
                ci.file = session.fileFor (c);
                ci.start = (double) c[ids::start];
                ci.length = (double) c[ids::length];
                ci.offset = (double) c[ids::offset];
                ci.gainDb = (double) c[ids::gainDb];
                ti.clips.push_back (ci);
            }
            s.tracks.push_back (std::move (ti));
        }
    });
    return s;
}

/** Finds a track by id or (case-insensitive) name. */
const TrackInfo& findInfo (const Snapshot& s, const juce::String& key)
{
    const TrackInfo* byName = nullptr;
    int matches = 0;
    for (auto& t : s.tracks)
    {
        if (t.id == key) return t;
        if (t.name.equalsIgnoreCase (key)) { byName = &t; ++matches; }
    }
    if (matches == 1) return *byName;
    fail (matches > 1 ? "More than one track is called \"" + key + "\"; use its id." : "No audio track \"" + key + "\" (see list_tracks).");
}

std::vector<const TrackInfo*> resolveTracks (const Snapshot& s, const juce::var& list, bool defaultAll)
{
    std::vector<const TrackInfo*> out;
    if (auto* a = list.getArray())
        for (auto& v : *a) out.push_back (&findInfo (s, v.toString()));
    else if (defaultAll)
        for (auto& t : s.tracks) out.push_back (&t);
    if (out.empty()) fail ("No tracks given.");
    return out;
}

/** Mixes the clips of a track between t0 and t1 into a stereo (or mono) buffer at the analysis rate. Clip gain and the track's
    fader / pan are optional (detection wants the raw signal; the level report wants what the fader does). */
void renderTrack (AudioCache& cache, const TrackInfo& t, double t0, double t1, bool withFader, std::vector<float>& L, std::vector<float>& R)
{
    const size_t n = (size_t) std::llround ((t1 - t0) * analysisRate);
    if (L.size() < n) { L.resize (n, 0.0f); R.resize (n, 0.0f); }
    float tg = 1.0f, pl = 1.0f, pr = 1.0f;
    if (withFader)
    {
        tg = t.gainDb <= -59.95 ? 0.0f : juce::Decibels::decibelsToGain ((float) t.gainDb);
        panGains ((float) t.pan, 1.0f, pl, pr);
    }
    for (auto& c : t.clips)
    {
        const double a = juce::jmax (t0, c.start), b = juce::jmin (t1, c.start + c.length);
        if (b <= a) continue;
        auto audio = cache.loadSync (c.file);
        if (audio == nullptr) continue;
        const float cg = juce::Decibels::decibelsToGain ((float) c.gainDb);
        const int ch = audio->numChannels();
        const float* src0 = audio->buffer.getReadPointer (0);
        const float* src1 = audio->buffer.getReadPointer (ch > 1 ? 1 : 0);
        const auto len = (juce::int64) audio->length();
        const size_t i0 = (size_t) std::llround ((a - t0) * analysisRate), i1 = juce::jmin (n, (size_t) std::llround ((b - t0) * analysisRate));
        for (size_t i = i0; i < i1; ++i)
        {
            const double pos = (c.offset + ((double) i / analysisRate + t0 - c.start)) * audio->sampleRate;
            const auto k = (juce::int64) pos;
            if (k < 0 || k + 1 >= len) continue;
            const float f = (float) (pos - (double) k);
            const float v0 = src0[k] + (src0[k + 1] - src0[k]) * f, v1 = src1[k] + (src1[k + 1] - src1[k]) * f;
            if (ch > 1 || ! withFader) { L[i] += v0 * cg * tg * pl; R[i] += v1 * cg * tg * pr; }
            else { L[i] += v0 * cg * tg * pl; R[i] += v0 * cg * tg * pr; }
        }
    }
}

juce::var levelsToVar (const analysis::Levels& lv)
{
    if (lv.silent) return obj ({ { "silent", true } });
    juce::Array<juce::var> bands;
    for (int b = 0; b < analysis::numBands; ++b)
        bands.add (obj ({ { "band", analysis::bandName (b) }, { "share_db", round1 (lv.bandDb[b]) } }));
    return obj ({ { "peak_dbfs", dbOrNull (lv.peakDb) }, { "rms_dbfs", dbOrNull (lv.rmsDb) }, { "lufs", dbOrNull (lv.lufs) },
                  { "crest_db", round1 (lv.crestDb) }, { "stereo_correlation", round3 (lv.correlation) },
                  { "tonal_balance", bands } });
}

juce::String barBeat (const Snapshot& s, double t)
{
    const double q = s.map.quarterAtSeconds (t) * (s.tsDen / 4.0);   // beats of the meter's denominator
    const int bar = (int) std::floor (q / s.tsNum) + 1;
    return "bar " + juce::String (bar) + ", beat " + juce::String (std::fmod (q, (double) s.tsNum) + 1.0, 2);
}

juce::ValueTree findNode (ProjectDocument& doc, const juce::String& key)
{
    juce::ValueTree byName;
    int matches = 0;
    for (auto t : doc.tracks())
    {
        if (t[ids::id].toString() == key) return t;
        if (t[ids::name].toString().equalsIgnoreCase (key)) { byName = t; ++matches; }
    }
    if (matches == 1) return byName;
    fail (matches > 1 ? "More than one track is called \"" + key + "\"; use its id." : "No track \"" + key + "\" (see list_tracks).");
}

struct TimeRange { double t0, t1; };
TimeRange rangeOf (const Snapshot& s, const juce::var& args)
{
    const double t0 = juce::jmax (0.0, num (args, "start", 0.0));
    double t1 = num (args, "end", s.songEnd);
    if (t1 <= t0) fail ("Nothing to analyse: the range is empty (is there audio on the tracks?).");
    t1 = juce::jmin (t1, t0 + maxAnalysisSeconds);
    return { t0, t1 };
}
} // namespace

void registerDawTools (McpServer& server, ProjectDocument& doc, SessionController& session)
{
    using S = McpServer;
    const auto tracksProp = S::arrayOf ("string", "Track ids or names.");

    server.addTool ({ "get_project", "Tempo, meter, length and track count of the open project.",
        S::schema ({}, {}), [&doc, &session] (const juce::var&) {
            auto s = takeSnapshot (doc, session);
            juce::String name; int total = 0;
            S::onMessageThread ([&] { name = doc.displayName(); total = doc.tracks().getNumChildren(); });
            return obj ({ { "name", name }, { "tempo_bpm", round3 (s.map.baseBpm()) }, { "tempo_changes", ! s.map.isConstant() },
                          { "time_signature", juce::String (s.tsNum) + "/" + juce::String (s.tsDen) }, { "length_seconds", round3 (s.songEnd) },
                          { "tracks", total } });
        }, true });

    server.addTool ({ "list_tracks", "Every track: id, name, kind, fader (dB), pan (-1..1), mute, solo, group, output, sends, number of clips and plugins.",
        S::schema ({}, {}), [&doc] (const juce::var&) {
            juce::Array<juce::var> out;
            S::onMessageThread ([&] {
                for (auto t : doc.tracks())
                {
                    if (isFolder (t)) continue;
                    juce::Array<juce::var> sends;
                    for (auto c : t)
                        if (c.hasType (ids::SEND)) sends.add (obj ({ { "target", c[ids::target].toString() }, { "level_db", (double) c[ids::level] }, { "pre_fader", (bool) c[ids::pre] } }));
                    int clips = 0;
                    for (auto c : t) if (c.hasType (ids::CLIP)) ++clips;
                    out.add (obj ({ { "id", t[ids::id].toString() }, { "name", t[ids::name].toString() }, { "kind", kindName (kindOf (t)) },
                                    { "gain_db", (double) t[ids::gainDb] }, { "pan", (double) t[ids::pan] }, { "mute", (bool) t[ids::mute] },
                                    { "solo", (bool) t[ids::solo] }, { "group", t[ids::group].toString() }, { "output", outputOf (t).isEmpty() ? juce::String ("master") : outputOf (t) },
                                    { "sends", sends }, { "clips", clips } }));
                }
            });
            return juce::var (out);
        }, true });

    server.addTool ({ "list_clips", "The clips on audio tracks: id, track, file name, start / length / source offset (seconds), clip gain (dB). Use it to check an edit.",
        S::schema ({}, { { "tracks", tracksProp } }), [&doc, &session] (const juce::var& args) {
            auto s = takeSnapshot (doc, session);
            juce::Array<juce::var> out;
            for (auto* t : resolveTracks (s, args["tracks"], true))
                for (auto& c : t->clips)
                    out.add (obj ({ { "id", c.id }, { "track", t->name }, { "file", c.file.getFileName() }, { "start", round3 (c.start) },
                                    { "length", round3 (c.length) }, { "source_offset", round3 (c.offset) }, { "gain_db", round1 (c.gainDb) } }));
            return juce::var (out);
        }, true });

    server.addTool ({ "import_audio", "Brings audio files (wav, aiff, flac, mp3, ogg) from this computer into the project, each on its own new track, at `start` seconds. Takes absolute paths.",
        S::schema ({ "files" }, { { "files", S::arrayOf ("string", "Absolute file paths.") }, { "start", S::prop ("number", "Seconds, default 0.") } }),
        [&doc, &session] (const juce::var& args) {
            auto* list = args["files"].getArray();
            if (list == nullptr || list->isEmpty()) fail ("`files` must be a list of paths.");
            juce::Array<juce::File> files;
            for (auto& v : *list)
            {
                const juce::File f (v.toString());
                if (! juce::File::isAbsolutePath (v.toString()) || ! f.existsAsFile()) fail ("Not a file: " + v.toString());
                if (! f.hasFileExtension ("wav;aif;aiff;flac;mp3;ogg")) fail ("Only wav, aiff, flac, mp3 and ogg files can be imported: " + f.getFileName());
                files.add (f);
            }
            juce::String error;
            int before = 0, after = 0;
            S::onMessageThread ([&] {
                before = doc.tracks().getNumChildren();
                doc.undo().beginNewTransaction ("AI import");
                if (auto r = session.importFiles (files, {}, juce::jmax (0.0, num (args, "start", 0.0))); r.failed()) error = r.getErrorMessage();
                after = doc.tracks().getNumChildren();
            });
            if (error.isNotEmpty()) fail (error);
            return obj ({ { "files", files.size() }, { "new_tracks", after - before } });
        } });

    server.addTool ({ "set_mix",
        "Changes faders, pan, mute and solo. `changes` is a list of {track, gain_db?, pan?, mute?, solo?}; track is an id or a name. "
        "Faders go from -60 (off) to +6 dB. One undo step; use undo to take it back. Returns the new values.",
        S::schema ({ "changes" }, { { "changes", S::arrayOf ("object", "List of {track, gain_db?, pan?, mute?, solo?}.") } }),
        [&doc] (const juce::var& args) {
            auto* list = args["changes"].getArray();
            if (list == nullptr || list->isEmpty()) fail ("`changes` must be a list.");
            juce::Array<juce::var> out;
            S::onMessageThread ([&] {
                // check everything first so a mistake in the third item doesn't leave the first two applied
                std::vector<juce::ValueTree> nodes;
                for (auto& c : *list) nodes.push_back (findNode (doc, c["track"].toString()));
                doc.undo().beginNewTransaction ("AI mix");
                for (int i = 0; i < list->size(); ++i)
                {
                    const auto c = (*list)[i];
                    auto t = nodes[(size_t) i];
                                        if (c.hasProperty ("gain_db")) doc.set (t, ids::gainDb, juce::jlimit (-60.0, 6.0, (double) c["gain_db"]));
                    {
                        if (c.hasProperty ("pan")) doc.set (t, ids::pan, juce::jlimit (-1.0, 1.0, (double) c["pan"]));
                        if (c.hasProperty ("mute")) { doc.set (t, ids::mute, (bool) c["mute"]); if ((bool) c["mute"]) doc.set (t, ids::solo, false); }
                        if (c.hasProperty ("solo")) { doc.set (t, ids::solo, (bool) c["solo"]); if ((bool) c["solo"]) doc.set (t, ids::mute, false); }
                    }
                    out.add (obj ({ { "track", t[ids::name].toString() }, { "gain_db", (double) t[ids::gainDb] }, { "pan", (double) t[ids::pan] },
                                    { "mute", (bool) t[ids::mute] }, { "solo", (bool) t[ids::solo] } }));
                }
            });
            return juce::var (out);
        } });

    server.addTool ({ "set_send", "Sets how much of a track goes to an FX / bus track (adds the send if there is none).",
        S::schema ({ "track", "target", "level_db" }, { { "track", S::prop ("string", "Source track id or name.") }, { "target", S::prop ("string", "FX or bus track id or name.") },
                                                         { "level_db", S::prop ("number", "-60 .. +6") }, { "pre_fader", S::prop ("boolean", "Tap before the fader (default false).") } }),
        [&doc] (const juce::var& args) {
            juce::var result;
            S::onMessageThread ([&] {
                auto src = findNode (doc, args["track"].toString()), dst = findNode (doc, args["target"].toString());
                if (! src.hasType (ids::TRACK) || ! dst.hasType (ids::TRACK)) fail ("Both must be tracks.");
                if (! canRouteTo (doc.tracks(), src, dst)) fail ("That send would feed back into itself, or the target cannot take input.");
                const double level = juce::jlimit (-60.0, 6.0, (double) args["level_db"]);
                doc.undo().beginNewTransaction ("AI send");
                juce::ValueTree send;
                for (auto c : src) if (c.hasType (ids::SEND) && c[ids::target].toString() == dst[ids::id].toString()) send = c;
                if (send.isValid()) { doc.set (send, ids::level, level); if (args.hasProperty ("pre_fader")) doc.set (send, ids::pre, (bool) args["pre_fader"]); }
                else addSend (src, dst[ids::id].toString(), level, flag (args, "pre_fader", false), &doc.undo());
                result = obj ({ { "track", src[ids::name].toString() }, { "target", dst[ids::name].toString() }, { "level_db", level } });
            });
            return result;
        } });

    server.addTool ({ "undo", "Takes back the last change (the same as Edit > Undo). Call again to go further back.",
        S::schema ({}, {}), [&doc] (const juce::var&) {
            juce::String what;
            S::onMessageThread ([&] { what = doc.undo().getUndoDescription(); doc.undo().undo(); });
            return obj ({ { "undone", what } });
        } });
    server.addTool ({ "redo", "Puts back what undo took away.",
        S::schema ({}, {}), [&doc] (const juce::var&) {
            juce::String what;
            S::onMessageThread ([&] { what = doc.undo().getRedoDescription(); doc.undo().redo(); });
            return obj ({ { "redone", what } });
        } });

    server.addTool ({ "analyze_tracks",
        "Measures audio tracks like meters would: peak, RMS, integrated loudness (LUFS), crest factor, stereo correlation and how the energy is spread over six "
        "frequency bands. Includes the sum of the tracks as `mix`. It reads the clips with clip gain, fader, pan, mute and solo applied; it does NOT include "
        "plugins, amp rigs or instrument / MIDI tracks, and ignores bus routing (everything sums to the master). Use `start` / `end` (seconds) to look at one section.",
        S::schema ({}, { { "tracks", tracksProp }, { "start", S::prop ("number", "Seconds, default 0.") }, { "end", S::prop ("number", "Seconds, default the end of the song.") } }),
        [&doc, &session] (const juce::var& args) {
            auto s = takeSnapshot (doc, session);
            const auto tracks = resolveTracks (s, args["tracks"], true);
            const auto r = rangeOf (s, args);
            const size_t n = (size_t) std::llround ((r.t1 - r.t0) * analysisRate);
            std::vector<float> mixL (n, 0.0f), mixR (n, 0.0f);
            juce::Array<juce::var> perTrack;
            for (auto* t : tracks)
            {
                std::vector<float> L (n, 0.0f), R (n, 0.0f);
                renderTrack (session.cache, *t, r.t0, r.t1, true, L, R);
                auto lv = analysis::measure (L.data(), R.data(), n, analysisRate);
                auto v = levelsToVar (lv);
                v.getDynamicObject()->setProperty ("track", t->name);
                v.getDynamicObject()->setProperty ("muted_by_mute_or_solo", t->mute || (s.anySolo && ! t->solo));
                perTrack.add (v);
                if (t->mute || (s.anySolo && ! t->solo)) continue;
                for (size_t i = 0; i < n; ++i) { mixL[i] += L[i]; mixR[i] += R[i]; }
            }
            return obj ({ { "range_seconds", obj ({ { "start", round3 (r.t0) }, { "end", round3 (r.t1) } }) }, { "tracks", perTrack },
                          { "mix", levelsToVar (analysis::measure (mixL.data(), mixR.data(), n, analysisRate)) } });
        }, true });

    // detection input: the raw signal of the chosen tracks added together
    auto detect = [&session] (const Snapshot& s, const std::vector<const TrackInfo*>& tracks, const juce::var& args, TimeRange r, std::vector<double>& hits) {
        const size_t n = (size_t) std::llround ((r.t1 - r.t0) * analysisRate);
        std::vector<float> L (n, 0.0f), R (n, 0.0f);
        for (auto* t : tracks) renderTrack (session.cache, *t, r.t0, r.t1, false, L, R);
        for (size_t i = 0; i < n; ++i) L[i] = 0.5f * (L[i] + R[i]);
        hits = analysis::detectHits (L.data(), n, analysisRate, juce::jlimit (0.0, 1.0, num (args, "sensitivity", 0.5)));
        for (auto& h : hits) h += r.t0;
        (void) s;
    };
    auto settingsFrom = [] (const juce::var& args) {
        quantize::Settings q;
        q.gridNote = num (args, "grid", 16.0);
        q.triplet = flag (args, "triplet", false);
        q.strength = num (args, "strength", 1.0);
        q.thresholdSec = num (args, "threshold_ms", 2.0) / 1000.0;
        q.maxShiftSec = num (args, "max_shift_ms", 50.0) / 1000.0;
        if (q.gridNote < 1.0 || q.gridNote > 128.0) fail ("`grid` is a note value: 4 = quarter notes, 8 = eighths, 16 = sixteenths, 32 ...");
        return q;
    };
    auto summary = [] (const std::vector<quantize::HitPlan>& plan) {
        double sum = 0, sumSq = 0; int within5 = 0, within10 = 0;
        for (auto& h : plan) { sum += h.errorSec * 1000.0; sumSq += h.errorSec * h.errorSec * 1.0e6; if (std::abs (h.errorSec) < 0.005) ++within5; if (std::abs (h.errorSec) < 0.010) ++within10; }
        const double n = juce::jmax (1.0, (double) plan.size()), mean = sum / n;
        return obj ({ { "hits", (int) plan.size() }, { "mean_error_ms", round1 (mean) }, { "spread_ms", round1 (std::sqrt (juce::jmax (0.0, sumSq / n - mean * mean))) },
                      { "within_5ms", within5 }, { "within_10ms", within10 } });
    };

    const auto detectProps = std::initializer_list<std::pair<const char*, juce::var>> {};
    (void) detectProps;
    server.addTool ({ "timing_report",
        "Finds the drum hits on the given tracks (kick and snare tracks give the cleanest result; the signals are added together) and reports how far each is from the "
        "nearest grid line: + = late, - = early (milliseconds). Also gives the average error and the spread, so you can tell a steady drummer who is just offset from a loose one. "
        "Changes nothing.",
        S::schema ({ "tracks" }, { { "tracks", tracksProp }, { "grid", S::prop ("number", "Note value of the grid: 4, 8, 16 (default), 32.") }, { "triplet", S::prop ("boolean", "Triplet grid.") },
                                   { "sensitivity", S::prop ("number", "0..1, higher finds softer hits (default 0.5).") }, { "start", S::prop ("number", "Seconds.") }, { "end", S::prop ("number", "Seconds.") },
                                   { "max_hits_listed", S::prop ("number", "How many individual hits to list (default 100).") } }),
        [&doc, &session, detect, settingsFrom, summary] (const juce::var& args) {
            auto s = takeSnapshot (doc, session);
            const auto tracks = resolveTracks (s, args["tracks"], false);
            const auto r = rangeOf (s, args);
            std::vector<double> hits;
            detect (s, tracks, args, r, hits);
            auto q = settingsFrom (args);
            q.thresholdSec = 0.0; q.maxShiftSec = 1.0e9;
            const auto plan = quantize::plan (hits, s.map, q);
            juce::Array<juce::var> list;
            const int maxList = (int) num (args, "max_hits_listed", 100.0);
            for (auto& h : plan)
            {
                if (list.size() >= maxList) break;
                list.add (obj ({ { "time", round3 (h.time) }, { "position", barBeat (s, h.time) }, { "error_ms", round1 (h.errorSec * 1000.0) } }));
            }
            return obj ({ { "summary", summary (plan) }, { "tempo_bpm", round3 (s.map.baseBpm()) }, { "hits", list } });
        }, true });

    server.addTool ({ "quantize_audio",
        "Lines recorded audio up to the tempo grid. Hits are found on `detect_from` (default: the same tracks), then every track in `tracks` is cut just before each hit that "
        "has to move and the pieces are slid onto the grid, so a whole multitrack kit stays in phase. `strength` 0..1 moves hits only part of the way (0.7 keeps some feel); "
        "hits already within `threshold_ms`, or further than `max_shift_ms` (probably deliberate), are left alone. With apply=false (the default) it only reports what it would do. "
        "Applying is one undo step. Limits: cymbal tails / room sound that continue across a cut are short-gap-filled, not stretched; check the result by listening, and undo if it sounds wrong.",
        S::schema ({ "tracks" }, { { "tracks", tracksProp }, { "detect_from", S::arrayOf ("string", "Tracks used to find the hits (e.g. kick + snare). Default: `tracks`.") },
                                   { "grid", S::prop ("number", "Note value: 4, 8, 16 (default), 32.") }, { "triplet", S::prop ("boolean", "Triplet grid.") },
                                   { "strength", S::prop ("number", "0..1, default 1.") }, { "threshold_ms", S::prop ("number", "Default 2.") }, { "max_shift_ms", S::prop ("number", "Default 50.") },
                                   { "sensitivity", S::prop ("number", "Hit detection 0..1, default 0.5.") }, { "start", S::prop ("number", "Seconds.") }, { "end", S::prop ("number", "Seconds.") },
                                   { "crossfade_ms", S::prop ("number", "Fade at every cut, default 4.") }, { "apply", S::prop ("boolean", "false = preview only (default).") } }),
        [&doc, &session, detect, settingsFrom, summary] (const juce::var& args) {
            auto s = takeSnapshot (doc, session);
            const auto moving = resolveTracks (s, args["tracks"], false);
            const auto source = args.hasProperty ("detect_from") ? resolveTracks (s, args["detect_from"], false) : moving;
            const auto r = rangeOf (s, args);
            std::vector<double> hits;
            detect (s, source, args, r, hits);
            const auto q = settingsFrom (args);
            auto plan = quantize::plan (hits, s.map, q);
            const auto before = summary (plan);
            int moved = 0, left = 0;
            double biggest = 0;
            for (auto& h : plan) { if (h.moves) { ++moved; biggest = juce::jmax (biggest, std::abs (h.shift)); } else ++left; }
            // what the timing looks like afterwards
            std::vector<quantize::HitPlan> after = plan;
            for (auto& h : after) h.errorSec = h.time + h.shift - h.target;
            auto result = obj ({ { "hits_found", (int) plan.size() }, { "hits_moved", moved }, { "hits_left_alone", left }, { "largest_move_ms", round1 (biggest * 1000.0) },
                                 { "timing_before", before }, { "timing_after", summary (after) }, { "applied", false } });
            if (! flag (args, "apply", false)) return result;
            if (moved == 0) return result;

            auto cuts = quantize::cuts (plan);
            if (! cuts.empty() && std::abs (cuts.back().shift) > 1.0e-9) cuts.push_back ({ r.t1, 0.0 });   // what comes after the range stays where it is
            const double xfade = num (args, "crossfade_ms", 4.0) / 1000.0;
            int clipsChanged = 0;
            S::onMessageThread ([&] {
                doc.undo().beginNewTransaction ("AI quantize");
                for (auto* t : moving)
                {
                    auto track = findNode (doc, t->id);
                    juce::Array<juce::ValueTree> clips;
                    for (auto c : track) if (c.hasType (ids::CLIP)) clips.add (c);
                    for (auto c : clips)
                    {
                        const double a = (double) c[ids::start], b = clipEnd (c);
                        if (b < r.t0 || a > r.t1) continue;
                        if (quantize::shiftClip (c, cuts, xfade, 0.012, &doc.undo()) > 1 || std::abs (quantize::shiftAt (cuts, a)) > 1.0e-9) ++clipsChanged;
                    }
                }
            });
            result.getDynamicObject()->setProperty ("applied", true);
            result.getDynamicObject()->setProperty ("clips_changed", clipsChanged);
            return result;
        } });
}
}

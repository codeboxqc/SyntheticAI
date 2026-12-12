#include "composer/ai_composer.hpp"
#include "midi/midi_file.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>

using json = nlohmann::json;

namespace studio {

namespace {

std::string extractJsonObject(const std::string& text) {
    auto s = text.find('{');
    auto e = text.rfind('}');
    if (s == std::string::npos || e == std::string::npos || e <= s) return {};
    return text.substr(s, e - s + 1);
}

std::vector<std::vector<int>> parseProgressionDegrees(const std::string& prog, bool isMinor) {
    std::vector<std::vector<int>> res;
    std::string tok;
    std::istringstream iss(prog);
    auto degreeFromRoman = [&](std::string r) -> std::vector<int> {
        r.erase(std::remove_if(r.begin(), r.end(), [](char c) { return c == '-' || c == ',' || c == ' '; }), r.end());
        if (r == "I"   || r == "Imaj7") return {0, 4, 7};
        if (r == "i"   || r == "im7")   return {0, 3, 7};
        if (r == "ii"  || r == "ii7")   return {2, 5, 9};
        if (r == "II")                  return {2, 6, 9};
        if (r == "III" || r == "bIII")  return {3, 7, 10};
        if (r == "iii")                 return {4, 7, 11};
        if (r == "IV"  || r == "IVmaj7")return {5, 9, 12};
        if (r == "iv")                  return {5, 8, 12};
        if (r == "V"   || r == "V7")    return {7, 11, 14};
        if (r == "v")                   return {7, 10, 14};
        if (r == "VI"  || r == "bVI")   return {8, 12, 15};
        if (r == "vi"  || r == "vi7")   return {9, 12, 16};
        if (r == "VII" || r == "bVII")  return {10, 14, 17};
        return isMinor ? std::vector<int>{0, 3, 7} : std::vector<int>{0, 4, 7};
    };
    while (iss >> tok) {
        if (tok == "-" || tok == "|") continue;
        res.push_back(degreeFromRoman(tok));
    }
    if (res.empty()) {
        res = isMinor ? std::vector<std::vector<int>>{{0,3,7},{8,12,15},{3,7,10},{10,14,17}}
                      : std::vector<std::vector<int>>{{0,4,7},{7,11,14},{9,12,16},{5,9,12}};
    }
    return res;
}

// Music-theory deterministic generator (also used for transparent fallback when no GGUF is loaded)
MidiSong buildTheorySong(const CompositionRequest& req, uint32_t seedOffset = 0) {
    MidiSong song;
    song.title = req.genre + " - " + req.mood;
    song.ppq = 480;
    song.tempoMap = {{0, TempoEvent::bpmToUspq(req.bpm)}};
    song.timeSigs = {{0, req.timeSigNum, req.timeSigDen}};
    bool isMin = (req.scale.find("minor") != std::string::npos || req.scale == "dorian" || req.scale.find("japanese") != std::string::npos);
    song.keySigs = {{0, 0, isMin}};

    const uint64_t ticksPerBeat = song.ppq;
    const uint64_t ticksPerBar = ticksPerBeat * req.timeSigNum;
    // Support up to 12+ minute compositions (up to 480 bars)
    const int totalBars = std::clamp(req.durationBars, 4, 480);

    // Build musical sections
    std::vector<std::string> secNames;
    if (req.useIntro) secNames.push_back("Intro");
    if (req.useVerse) secNames.push_back("Verse");
    if (req.useChorus) secNames.push_back("Chorus");
    if (req.useBridge) secNames.push_back("Bridge");
    if (req.useOutro) secNames.push_back("Outro");
    if (secNames.empty()) secNames = {"Main"};

    int barsPerSec = std::max(2, totalBars / static_cast<int>(secNames.size()));
    int barCursor = 0;
    for (size_t i = 0; i < secNames.size() && barCursor < totalBars; ++i) {
        int endB = (i + 1 == secNames.size()) ? totalBars : std::min(totalBars, barCursor + barsPerSec);
        song.sections.push_back({secNames[i], static_cast<uint64_t>(barCursor) * ticksPerBar,
                                 static_cast<uint64_t>(endB) * ticksPerBar});
        barCursor = endB;
    }

    auto chords = parseProgressionDegrees(req.chordProgression, isMin);
    auto scaleIvs = MusicTheory::scaleIntervals(req.scale);

    // Genre-aware default 8-instrument ensemble (GM programs)
    std::string gLow = req.genre;
    std::transform(gLow.begin(), gLow.end(), gLow.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    bool isJazz    = gLow.find("jazz") != std::string::npos || gLow.find("blues") != std::string::npos;
    bool isDisco   = gLow.find("disco") != std::string::npos || gLow.find("funk") != std::string::npos;
    bool isRock    = gLow.find("rock") != std::string::npos || gLow.find("metal") != std::string::npos;
    bool isWestern = gLow.find("western") != std::string::npos || gLow.find("country") != std::string::npos;
    bool isGame    = gLow.find("game") != std::string::npos || gLow.find("electronic") != std::string::npos || gLow.find("synthwave") != std::string::npos;

    uint8_t pLead = 0, pHarm = 48, pBass = 33, pCounter = 73, pPad = 89, pComp = 25, pSparkle = 11;
    if (isJazz)         { pLead = 65; pHarm = 4;  pBass = 32; pCounter = 56; pPad = 49; pComp = 26; pSparkle = 11; } // Alto Sax, EP, Upright Bass, Trumpet, Strings, Jazz Guitar, Vibes
    else if (isDisco)   { pLead = 81; pHarm = 48; pBass = 38; pCounter = 62; pPad = 50; pComp = 27; pSparkle = 5;  } // Saw Lead, Strings, Synth Bass, Synth Brass, Clean Guitar, EP2
    else if (isRock)    { pLead = 29; pHarm = 18; pBass = 34; pCounter = 30; pPad = 48; pComp = 27; pSparkle = 0;  } // Overdriven Gtr, Rock Organ, Picked Bass, Dist Gtr, Strings
    else if (isWestern) { pLead = 22; pHarm = 25; pBass = 32; pCounter = 105; pPad = 40; pComp = 24; pSparkle = 46; } // Harmonica, Steel Gtr, Acoustic Bass, Banjo, Fiddle, Nylon Gtr
    else if (isGame)    { pLead = 80; pHarm = 81; pBass = 38; pCounter = 82; pPad = 88; pComp = 7;  pSparkle = 98; } // Square Lead, Saw, Synth Bass, Calliope, New Age Pad, Clavinet

    if (!req.gmPrograms.empty()) pLead = req.gmPrograms[0];
    if (req.gmPrograms.size() > 1) pHarm = req.gmPrograms[1];
    if (req.gmPrograms.size() > 2) pBass = req.gmPrograms[2];

    auto makeTrack = [&](const std::string& role, uint8_t ch, uint8_t prog, float vol, SynthEngineType eng = SynthEngineType::FluidSynth) {
        MidiTrack tr;
        tr.name = role + " (" + std::string(gmInstrumentNames()[prog & 0x7F]) + ")";
        tr.channel = ch;
        tr.program = prog;
        tr.volume = vol;
        tr.engine = eng;
        return tr;
    };

    MidiTrack lead    = makeTrack("Lead Melody", 0, pLead, 0.92f, isGame ? SynthEngineType::AdLibOPL : SynthEngineType::FluidSynth);
    MidiTrack harm    = makeTrack("Harmony / Chords", 1, pHarm, 0.68f);
    MidiTrack bass    = makeTrack("Bassline", 2, pBass, 0.85f);
    MidiTrack counter = makeTrack("Counter / Arp", 3, pCounter, 0.65f, isGame ? SynthEngineType::AdLibOPL : SynthEngineType::FluidSynth);
    MidiTrack pad     = makeTrack("Ensemble Pad", 4, pPad, 0.55f);
    MidiTrack comp    = makeTrack("Rhythm Comp", 5, pComp, 0.65f);
    MidiTrack sparkle = makeTrack("Accent / Bells", 6, pSparkle, 0.58f);

    MidiTrack drums;
    drums.name = "Drums (GM Ch 10)";
    drums.channel = 9;
    drums.program = 0;
    drums.engine = SynthEngineType::AdLibOPL;
    drums.volume = 0.78f;

    uint32_t h = 2166136261u ^ seedOffset;
    for (char c : req.prompt) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
    auto nextRand = [&]() -> uint32_t { h = h * 1664525u + 1013904223u; return h; };

    int prevMelodyPitch = 60 + req.keyRootPc + 12;
    for (int bar = 0; bar < totalBars; ++bar) {
        const auto& ch = chords[bar % chords.size()];
        uint64_t barTick = static_cast<uint64_t>(bar) * ticksPerBar;

        // Check section energy
        std::string curSec = "Main";
        for (const auto& s : song.sections) {
            if (barTick >= s.startTick && barTick < s.endTick) { curSec = s.name; break; }
        }
        bool highEnergy = (curSec == "Chorus");
        bool sparse = (curSec == "Intro" || curSec == "Outro");

        // Harmony arpeggiated or sustained chord (voice-led around C4)
        for (size_t ci = 0; ci < ch.size(); ++ci) {
            uint8_t p = static_cast<uint8_t>(std::clamp(48 + req.keyRootPc + ch[ci], 36, 76));
            uint64_t offset = sparse ? (ci * (ticksPerBeat / 2)) : 0;
            uint64_t dur = (ticksPerBar > offset) ? (ticksPerBar - offset - 20) : ticksPerBeat;
            harm.notes.push_back({song.allocateNoteId(), barTick + offset, dur, 1, p,
                                  static_cast<uint8_t>(highEnergy ? 88 : 68), false});
        }

        // Bassline (genre-aware: walking jazz, disco octaves, western gallop, or root-fifth)
        if (req.includeBassline && !sparse) {
            uint8_t rootBass = static_cast<uint8_t>(std::clamp(36 + req.keyRootPc + (ch[0] % 12), 28, 52));
            uint8_t fifthBass = static_cast<uint8_t>(std::clamp(rootBass + 7, 35, 59));
            if (isJazz) {
                // Smooth 4-beat walking upright bass
                for (int b = 0; b < req.timeSigNum; ++b) {
                    int deg = (b == 0) ? 0 : (b == 1 ? 3 : (b == 2 ? 7 : 10));
                    uint8_t bp = MusicTheory::snapPitchToScale(
                        static_cast<uint8_t>(std::clamp(static_cast<int>(rootBass) + deg, 28, 56)), req.keyRootPc, req.scale);
                    bass.notes.push_back({song.allocateNoteId(), barTick + static_cast<uint64_t>(b) * ticksPerBeat,
                                          ticksPerBeat - 30, 2, bp, 92, false});
                }
            } else if (isDisco) {
                // Classic Disco octave-pumping 8th-note bassline
                for (int s = 0; s < req.timeSigNum * 2; ++s) {
                    uint8_t bp = (s % 2 == 0) ? rootBass : static_cast<uint8_t>(std::min(60, rootBass + 12));
                    bass.notes.push_back({song.allocateNoteId(), barTick + static_cast<uint64_t>(s) * (ticksPerBeat / 2),
                                          ticksPerBeat / 2 - 20, 2, bp, static_cast<uint8_t>(s % 2 == 0 ? 102 : 88), false});
                }
            } else {
                bass.notes.push_back({song.allocateNoteId(), barTick, ticksPerBeat * 2 - 20, 2, rootBass, 96, false});
                if (req.timeSigNum >= 4) {
                    bass.notes.push_back({song.allocateNoteId(), barTick + ticksPerBeat * 2, ticksPerBeat - 20, 2, fifthBass, 84, false});
                    bass.notes.push_back({song.allocateNoteId(), barTick + ticksPerBeat * 3, ticksPerBeat - 20, 2, rootBass, 90, false});
                }
            }
        }

        // Additional Ensemble Tracks when numInstruments >= 4..8
        if (req.numInstruments >= 4 && !sparse) {
            // Counter-melody / arpeggio
            for (int b = 0; b < req.timeSigNum; ++b) {
                uint8_t ap = static_cast<uint8_t>(std::clamp(60 + req.keyRootPc + ch[b % ch.size()], 48, 84));
                counter.notes.push_back({song.allocateNoteId(), barTick + static_cast<uint64_t>(b) * ticksPerBeat + ticksPerBeat / 2,
                                         ticksPerBeat / 2 - 15, 3, ap, 74, false});
            }
        }
        if (req.numInstruments >= 5) {
            // Sustained warm pad on root & fifth
            uint8_t padRoot = static_cast<uint8_t>(std::clamp(48 + req.keyRootPc + ch[0], 40, 72));
            pad.notes.push_back({song.allocateNoteId(), barTick, ticksPerBar - 20, 4, padRoot, 62, false});
        }
        if (req.numInstruments >= 6 && !sparse) {
            // Off-beat rhythm comping (great for Disco, Jazz, Rock, Western)
            for (int b = 0; b < req.timeSigNum; ++b) {
                if (b % 2 == 1 || isDisco) {
                    uint8_t cp = static_cast<uint8_t>(std::clamp(52 + req.keyRootPc + ch[b % ch.size()], 44, 76));
                    comp.notes.push_back({song.allocateNoteId(), barTick + static_cast<uint64_t>(b) * ticksPerBeat + (isJazz ? ticksPerBeat * 2 / 3 : 0),
                                          ticksPerBeat / 2, 5, cp, 76, false});
                }
            }
        }
        if (req.numInstruments >= 7 && (highEnergy || bar % 2 == 0)) {
            // High sparkle bell / accent on bar downbeat
            uint8_t sp = static_cast<uint8_t>(std::clamp(72 + req.keyRootPc + ch[ch.size() - 1], 64, 96));
            sparkle.notes.push_back({song.allocateNoteId(), barTick, ticksPerBeat * 2, 6, sp, 72, false});
        }

        // Melody with stepwise voice leading & chord-tone anchors on strong beats
        int subdiv = (req.melodyComplexity > 0.65f || highEnergy) ? 2 : 1; // eighths vs quarters
        int steps = req.timeSigNum * subdiv;
        uint64_t stepTicks = ticksPerBar / static_cast<uint64_t>(steps);
        for (int s = 0; s < steps; ++s) {
            if (sparse && (s % 2 == 1)) continue;
            if ((nextRand() % 100) < (highEnergy ? 12u : 24u)) continue; // breathing rests

            int targetPitch = prevMelodyPitch;
            if (s == 0 || s == steps / 2) {
                // Anchor to chord tone near current register
                int ct = ch[nextRand() % ch.size()];
                targetPitch = 60 + req.keyRootPc + ct + (highEnergy ? 12 : 0);
                while (targetPitch - prevMelodyPitch > 7) targetPitch -= 12;
                while (prevMelodyPitch - targetPitch > 7) targetPitch += 12;
            } else {
                // Stepwise melodic contour within scale
                int delta = static_cast<int>(nextRand() % 5) - 2; // -2..+2 semitone move snapped to scale
                targetPitch = MusicTheory::snapPitchToScale(
                    static_cast<uint8_t>(std::clamp(prevMelodyPitch + delta * 2, 55, 88)),
                    req.keyRootPc, req.scale);
            }
            targetPitch = std::clamp(targetPitch, 55, 88);
            prevMelodyPitch = targetPitch;
            uint8_t vel = static_cast<uint8_t>(std::clamp<int>((s == 0 ? 104 : 88) + (highEnergy ? 12 : 0), 50, 124));
            lead.notes.push_back({song.allocateNoteId(), barTick + s * stepTicks,
                                  std::max<uint64_t>(120, stepTicks - 15), 0,
                                  static_cast<uint8_t>(targetPitch), vel, false});
        }

        // Drums (genre-aware: Disco 4-on-floor, Jazz swing ride, Rock/Western/Game backbeat)
        if (req.includeDrums && curSec != "Intro") {
            for (int b = 0; b < req.timeSigNum; ++b) {
                uint64_t bt = barTick + static_cast<uint64_t>(b) * ticksPerBeat;
                if (isDisco || b == 0 || (highEnergy && b == 2))
                    drums.notes.push_back({song.allocateNoteId(), bt, 120, 9, 36, static_cast<uint8_t>(isDisco ? 112 : 104), false});
                if (!isJazz && (b == 1 || b == 3))
                    drums.notes.push_back({song.allocateNoteId(), bt, 120, 9, 38, 96, false});
                if (isJazz) {
                    // Jazz swing ride pattern (51) + soft snare ghost on 2 & 4
                    drums.notes.push_back({song.allocateNoteId(), bt, 110, 9, 51, 76, false});
                    if (b == 1 || b == 3) {
                        drums.notes.push_back({song.allocateNoteId(), bt + (ticksPerBeat * 2) / 3, 90, 9, 51, 64, false});
                        drums.notes.push_back({song.allocateNoteId(), bt, 90, 9, 38, 56, false});
                    }
                } else {
                    drums.notes.push_back({song.allocateNoteId(), bt, 90, 9, 42, 74, false});
                    drums.notes.push_back({song.allocateNoteId(), bt + ticksPerBeat / 2, 90, 9, static_cast<uint8_t>(isDisco ? 46 : 42), 66, false});
                }
            }
        }
    }

    song.tracks.push_back(std::move(lead));
    if (req.numInstruments >= 2) song.tracks.push_back(std::move(harm));
    if (req.includeBassline && req.numInstruments >= 3) song.tracks.push_back(std::move(bass));
    if (req.numInstruments >= 4 && !counter.notes.empty()) song.tracks.push_back(std::move(counter));
    if (req.numInstruments >= 5 && !pad.notes.empty()) song.tracks.push_back(std::move(pad));
    if (req.numInstruments >= 6 && !comp.notes.empty()) song.tracks.push_back(std::move(comp));
    if (req.numInstruments >= 7 && !sparkle.notes.empty()) song.tracks.push_back(std::move(sparkle));
    if (req.includeDrums && !drums.notes.empty()) song.tracks.push_back(std::move(drums));
    return song;
}

} // namespace

MidiAnalysisReport AiComposer::analyzeMidiSong(const MidiSong& song) {
    MidiAnalysisReport rep;
    rep.bpm = song.initialBpm();
    if (!song.timeSigs.empty()) {
        rep.timeSignature = std::to_string(song.timeSigs.front().numerator) + "/" +
                            std::to_string(song.timeSigs.front().denominator);
    }

    // Krumhansl-Schmuckler tonal pitch-class histogram
    std::array<double, 12> hist{};
    static constexpr double kMajorProf[12] = {6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88};
    static constexpr double kMinorProf[12] = {6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17};

    double bestMeanPitch = -1.0, lowestMeanPitch = 999.0;
    int offBeatCount = 0;
    const uint64_t ticksPerBar = static_cast<uint64_t>(song.ppq) *
                                 (song.timeSigs.empty() ? 4 : song.timeSigs.front().numerator);
    std::map<uint64_t, std::vector<uint8_t>> pitchesByBar;

    for (const auto& t : song.tracks) {
        std::string inst = (t.channel == 9) ? "GM Percussion (Ch 10)" : gmInstrumentNames()[t.program & 0x7F];
        rep.instrumentation.push_back(t.name + " [" + inst + "]");
        if (t.channel == 9 || t.notes.empty()) continue;

        double sumP = 0.0;
        for (const auto& n : t.notes) {
            rep.totalNotes++;
            sumP += n.pitch;
            hist[n.pitch % 12] += static_cast<double>(n.durationTicks) / song.ppq;
            pitchesByBar[n.startTick / std::max<uint64_t>(1, ticksPerBar)].push_back(n.pitch);
            if ((n.startTick % song.ppq) != 0) offBeatCount++;
        }
        double avgP = sumP / t.notes.size();
        if (avgP > bestMeanPitch) { bestMeanPitch = avgP; rep.mainMelodyTrack = t.name; }
        if (avgP < lowestMeanPitch) { lowestMeanPitch = avgP; rep.basslineTrack = t.name; }
    }

    // Correlate histogram against all 24 keys
    double bestCorr = -1e9;
    for (int root = 0; root < 12; ++root) {
        double cMaj = 0.0, cMin = 0.0;
        for (int i = 0; i < 12; ++i) {
            cMaj += hist[(root + i) % 12] * kMajorProf[i];
            cMin += hist[(root + i) % 12] * kMinorProf[i];
        }
        if (cMaj > bestCorr) { bestCorr = cMaj; rep.keyRootPc = root; rep.isMinor = false; }
        if (cMin > bestCorr) { bestCorr = cMin; rep.keyRootPc = root; rep.isMinor = true; }
    }
    rep.detectedKey = MusicTheory::pitchClassName(rep.keyRootPc) + (rep.isMinor ? " minor" : " major");

    // Measure-by-measure chord detection (first 16 bars)
    int barCount = 0;
    for (const auto& [bar, ps] : pitchesByBar) {
        if (barCount++ >= 16) break;
        if (auto cm = MusicTheory::identifyChord(ps)) rep.chordProgression.push_back(cm->name);
    }

    double dur = std::max(0.1, song.durationSeconds());
    rep.noteDensityPerSec = rep.totalNotes / dur;
    rep.syncopationRatio = rep.totalNotes > 0 ? static_cast<double>(offBeatCount) / rep.totalNotes : 0.0;

    if (rep.bpm >= 135 && rep.noteDensityPerSec > 6.0) rep.inferredStyle = "Upbeat Electronic / Action OST";
    else if (rep.isMinor && rep.bpm < 95) rep.inferredStyle = "Emotional Ballad / Dramatic Piano";
    else if (rep.instrumentation.size() >= 4) rep.inferredStyle = "Multi-Instrument Cinematic / Orchestral";
    else rep.inferredStyle = "Melodic Instrumental / Anime Soundtrack";

    for (const auto& sec : song.sections) rep.sections.push_back(sec.name);
    if (rep.sections.empty()) {
        int bars = static_cast<int>(song.totalTicks() / std::max<uint64_t>(1, ticksPerBar));
        rep.sections = {"Section A (Bars 1-" + std::to_string(std::max(1, bars / 2)) + ")",
                        "Section B (Bars " + std::to_string(std::max(1, bars / 2) + 1) + "-" + std::to_string(std::max(2, bars)) + ")"};
    }

    std::ostringstream oss;
    oss << "Key: " << rep.detectedKey << " | Tempo: " << static_cast<int>(std::round(rep.bpm))
        << " BPM | Time: " << rep.timeSignature << " | Notes: " << rep.totalNotes
        << " (" << std::round(rep.noteDensityPerSec * 10.0) / 10.0 << " notes/sec)\n"
        << "Style: " << rep.inferredStyle << "\n"
        << "Lead Track: " << (rep.mainMelodyTrack.empty() ? "N/A" : rep.mainMelodyTrack)
        << " | Bass Track: " << (rep.basslineTrack.empty() ? "N/A" : rep.basslineTrack) << "\n"
        << "Chords: ";
    for (size_t i = 0; i < rep.chordProgression.size(); ++i) {
        if (i) oss << " -> ";
        oss << rep.chordProgression[i];
    }
    rep.summaryText = oss.str();
    return rep;
}

bool AiComposer::parseStructuredSongJson(const std::string& rawText, const CompositionRequest& req,
                                         MidiSong& outSong, std::string& err) {
    std::string js = extractJsonObject(rawText);
    if (js.empty()) { err = "AI output did not contain a valid JSON object."; return false; }
    try {
        json root = json::parse(js);
        MidiSong song;
        song.title = root.value("title", req.genre + " AI Composition");
        song.ppq = 480;
        double bpm = std::clamp(root.value("bpm", req.bpm), 40.0, 240.0);
        song.tempoMap = {{0, TempoEvent::bpmToUspq(bpm)}};
        song.timeSigs = {{0, req.timeSigNum, req.timeSigDen}};
        song.keySigs = {{0, 0, req.scale.find("minor") != std::string::npos}};

        if (!root.contains("tracks") || !root["tracks"].is_array() || root["tracks"].empty()) {
            err = "JSON missing non-empty 'tracks' array.";
            return false;
        }
        int tIdx = 0;
        for (const auto& jt : root["tracks"]) {
            MidiTrack trk;
            trk.name = jt.value("name", "Track " + std::to_string(tIdx + 1));
            trk.channel = static_cast<uint8_t>(std::clamp(jt.value("channel", tIdx), 0, 15));
            trk.program = static_cast<uint8_t>(std::clamp(jt.value("program", 0), 0, 127));
            if (trk.channel == 9) trk.engine = SynthEngineType::AdLibOPL;

            if (jt.contains("notes") && jt["notes"].is_array()) {
                for (const auto& jn : jt["notes"]) {
                    int pitch = std::clamp(jn.value("pitch", 60), 21, 108);
                    double startBeat = std::max(0.0, jn.value("start_beat", 0.0));
                    double durBeats = std::clamp(jn.value("dur_beats", 1.0), 0.125, 16.0);
                    int vel = std::clamp(jn.value("vel", 92), 1, 127);

                    // Music-theory harmonic validation: snap non-drum pitches gently to requested scale
                    if (trk.channel != 9 && !MusicTheory::isPitchInScale(static_cast<uint8_t>(pitch), req.keyRootPc, req.scale)) {
                        pitch = MusicTheory::snapPitchToScale(static_cast<uint8_t>(pitch), req.keyRootPc, req.scale);
                    }
                    MidiNote n;
                    n.id = song.allocateNoteId();
                    n.startTick = static_cast<uint64_t>(std::llround(startBeat * song.ppq));
                    n.durationTicks = std::max<uint64_t>(60, static_cast<uint64_t>(std::llround(durBeats * song.ppq)));
                    n.channel = trk.channel;
                    n.pitch = static_cast<uint8_t>(pitch);
                    n.velocity = static_cast<uint8_t>(vel);
                    trk.notes.push_back(n);
                }
            }
            if (!trk.notes.empty()) song.tracks.push_back(std::move(trk));
            tIdx++;
        }
        auto val = MidiFileIO::validate(song);
        if (!val.valid || song.tracks.empty()) {
            err = "Parsed MIDI failed validation.";
            return false;
        }
        outSong = std::move(song);
        return true;
    } catch (const std::exception& e) {
        err = std::string("JSON parse error: ") + e.what();
        return false;
    }
}

// Parser for numeric MIDI-token specialist models (e.g., llama-midi-v9-2 emitting "pitch dur_ms delta_ms" lines)
bool parseNumericMidiTokens(const std::string& rawText, const CompositionRequest& req, MidiSong& outSong) {
    struct RawNote { int pitch; int durMs; int stepMs; };
    std::vector<RawNote> notes;
    std::istringstream iss(rawText);
    std::string line;
    while (std::getline(iss, line)) {
        std::istringstream ls(line);
        int a = -1, b = -1, c = -1;
        if (ls >> a) {
            if (a >= 21 && a <= 108) {
                if (!(ls >> b)) b = 300;
                if (!(ls >> c)) c = b;
                b = std::clamp(b, 60, 2400);
                c = std::clamp(c, 0, 2400); // 0 ms delta = simultaneous chord note!
                notes.push_back({a, b, c});
            }
        }
    }
    if (notes.size() < 2) return false;

    MidiSong song;
    song.title = req.genre + " (Local MIDI-LLM)";
    song.ppq = 480;
    song.tempoMap = {{0, TempoEvent::bpmToUspq(req.bpm)}};
    song.timeSigs = {{0, req.timeSigNum, req.timeSigDen}};
    song.keySigs = {{0, 0, req.scale.find("minor") != std::string::npos}};

    MidiTrack lead;
    lead.name = "AI MIDI-LLM Lead (" + std::string(gmInstrumentNames()[req.gmPrograms.empty() ? 0 : req.gmPrograms[0]]) + ")";
    lead.channel = 0;
    lead.program = req.gmPrograms.empty() ? 0 : req.gmPrograms[0];

    const double msPerBeat = 60000.0 / std::max(40.0, req.bpm);
    uint64_t curTick = 0;
    const uint64_t maxTicks = static_cast<uint64_t>(std::clamp(req.durationBars, 4, 64)) * req.timeSigNum * song.ppq;
    for (const auto& rn : notes) {
        if (curTick >= maxTicks) break;
        uint8_t p = static_cast<uint8_t>(rn.pitch);
        if (!MusicTheory::isPitchInScale(p, req.keyRootPc, req.scale)) {
            p = MusicTheory::snapPitchToScale(p, req.keyRootPc, req.scale);
        }
        uint64_t durTicks = std::max<uint64_t>(120, static_cast<uint64_t>(std::llround((rn.durMs / msPerBeat) * song.ppq)));
        uint64_t stepTicks = (rn.stepMs == 0) ? 0ULL : std::max<uint64_t>(60, static_cast<uint64_t>(std::llround((rn.stepMs / msPerBeat) * song.ppq)));
        lead.notes.push_back({song.allocateNoteId(), curTick, durTicks, 0, p, 96, false});
        curTick += stepTicks;
    }

    // If the MIDI-LLM generated a short motif (< 2 bars), develop it across the requested phrase so it plays a full piece
    const uint64_t ticksPerBar = static_cast<uint64_t>(song.ppq) * req.timeSigNum;
    uint64_t motifEnd = 0;
    for (const auto& n : lead.notes) motifEnd = std::max(motifEnd, n.endTick());
    if (!lead.notes.empty() && motifEnd < ticksPerBar * 2) {
        const auto baseMotif = lead.notes;
        uint64_t phraseStep = std::max(ticksPerBar, ((motifEnd + song.ppq - 1) / song.ppq) * song.ppq);
        static constexpr int kShift[4] = {0, -2, 3, -5};
        for (int rep = 1; rep < std::min(req.durationBars, 8); ++rep) {
            uint64_t off = static_cast<uint64_t>(rep) * phraseStep;
            if (off >= maxTicks) break;
            int shift = kShift[rep % 4];
            for (const auto& bn : baseMotif) {
                uint8_t np = static_cast<uint8_t>(std::clamp(static_cast<int>(bn.pitch) + shift, 36, 96));
                np = MusicTheory::snapPitchToScale(np, req.keyRootPc, req.scale);
                lead.notes.push_back({song.allocateNoteId(), bn.startTick + off, bn.durationTicks, 0, np, bn.velocity, false});
            }
        }
    }

    if (lead.notes.empty()) return false;
    song.tracks.push_back(std::move(lead));
    outSong = std::move(song);
    return true;
}

bool isMidiTokenSpecialistModel(const GgufMetadata& meta) {
    if (meta.capability == ModelCapability::MidiSpecialist) return true;
    std::string lower = meta.fileName + " " + meta.modelName;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower.find("llama-midi") != std::string::npos || lower.find("midi-llm") != std::string::npos;
}

bool AiComposer::composeSong(LibInferEngine& ai, const CompositionRequest& req,
                             MidiSong& outSong, std::string& statusMsg, bool& usedLocalLlm) {
    usedLocalLlm = false;
    if (ai.isModelLoaded()) {
        const bool specialist = isMidiTokenSpecialistModel(ai.activeMeta());
        std::string sys;
        std::ostringstream up;
        if (specialist) {
            // Native musical caption prompt for llama-midi-v9-2 (numeric "pitch dur_ms delta_ms" format)
            up << req.mood << " " << req.genre << " in " << MusicTheory::pitchClassName(req.keyRootPc)
               << " " << req.scale << ", " << static_cast<int>(req.bpm) << " BPM. " << req.prompt;
        } else {
            sys =
                "You are a professional MIDI music composer. Output ONLY valid JSON with schema: "
                "{\"title\":\"...\",\"bpm\":112,\"tracks\":[{\"name\":\"Piano\",\"channel\":0,\"program\":0,"
                "\"notes\":[{\"pitch\":60,\"start_beat\":0.0,\"dur_beats\":1.0,\"vel\":96}]}]}. "
                "Follow music theory, scale compatibility, voice leading, and rhythmic phrasing strictly.";
            up << "Compose a " << req.durationBars << "-bar " << req.genre << " (" << req.mood << ") piece at "
               << req.bpm << " BPM in " << MusicTheory::pitchClassName(req.keyRootPc) << " " << req.scale
               << ", time " << (int)req.timeSigNum << "/" << (int)req.timeSigDen
               << ", chords: " << req.chordProgression << ". Request: " << req.prompt;
        }

        auto r = ai.generateSync(sys, up.str());
        std::string parseErr;
        if (r.success && !specialist && parseStructuredSongJson(r.text, req, outSong, parseErr)) {
            usedLocalLlm = true;
            ai.setLastParseNote("Parsed structured JSON song successfully.");
            statusMsg = "Composed with local GGUF model (" + std::to_string(static_cast<int>(r.tokensPerSec)) + " tok/s).";
            return true;
        }
        if (r.success && parseNumericMidiTokens(r.text, req, outSong)) {
            usedLocalLlm = true;
            ai.setLastParseNote(specialist
                                    ? ("Parsed native MIDI-LLM numeric tokens (" + std::to_string(outSong.tracks[0].notes.size()) + " notes).")
                                    : ("JSON parse failed (" + parseErr + "); parsed numeric MIDI-LLM note tokens (" +
                                       std::to_string(outSong.tracks[0].notes.size()) + " notes)."));
            statusMsg = "Composed with local MIDI-LLM (" + std::to_string(outSong.tracks[0].notes.size()) +
                        " notes @ " + std::to_string(static_cast<int>(r.tokensPerSec)) + " tok/s).";
            return true;
        }
        if (r.success && specialist && parseStructuredSongJson(r.text, req, outSong, parseErr)) {
            usedLocalLlm = true;
            ai.setLastParseNote("Parsed structured JSON song successfully.");
            statusMsg = "Composed with local GGUF model (" + std::to_string(static_cast<int>(r.tokensPerSec)) + " tok/s).";
            return true;
        }
        std::string reason = r.success ? (parseErr.empty() ? "No valid JSON or numeric MIDI note tokens found in model output." : parseErr) : r.error;
        ai.setLastParseNote("Fallback to Theory Composer — reason: " + reason);
        statusMsg = "GGUF output invalid (" + reason + ") -> used Theory Composer fallback (see AI Debug in Model Manager).";
    } else {
        statusMsg = "Theory Composer Fallback (No GGUF model loaded — load a model in Model Manager for LLM composition).";
    }
    outSong = buildTheorySong(req);
    return true;
}

bool AiComposer::composeLiveJamPhrase(LibInferEngine& ai, const CompositionRequest& req,
                                      uint32_t phraseIndex, bool useLocalLlm,
                                      MidiSong& outPhrase, std::string& statusMsg) {
    CompositionRequest sub = req;
    sub.durationBars = std::clamp(req.durationBars, 4, 8);
    sub.useIntro = false;
    sub.useVerse = true;
    sub.useChorus = (phraseIndex % 2 == 1);
    sub.useBridge = false;
    sub.useOutro = false;

    // Build rich genre/jazz backing band first so the live jam never drops rhythm or harmony
    MidiSong backing = buildTheorySong(sub, phraseIndex * 7919u + 1337u);
    backing.title = "Live Jam #" + std::to_string(phraseIndex + 1) + " — " + req.genre;

    if (useLocalLlm && ai.isModelLoaded()) {
        MidiSong llmLead;
        std::string msg;
        bool used = false;
        CompositionRequest llmReq = sub;
        llmReq.prompt = req.prompt + " (live phrase #" + std::to_string(phraseIndex + 1) + ")";
        if (composeSong(ai, llmReq, llmLead, msg, used) && used && !llmLead.tracks.empty() && !llmLead.tracks[0].notes.empty()) {
            // Splice AI's live-improvised lead melody over the tight live backing ensemble!
            if (!backing.tracks.empty()) {
                llmLead.tracks[0].channel = backing.tracks[0].channel;
                llmLead.tracks[0].program = backing.tracks[0].program;
                llmLead.tracks[0].engine = backing.tracks[0].engine;
                llmLead.tracks[0].name = "Live AI Solo (" + std::string(gmInstrumentNames()[backing.tracks[0].program & 0x7F]) + ")";
                backing.tracks[0] = std::move(llmLead.tracks[0]);
            }
            outPhrase = std::move(backing);
            statusMsg = "Live Jam Phrase #" + std::to_string(phraseIndex + 1) + " (Local AI + Ensemble)";
            return true;
        }
    }

    outPhrase = std::move(backing);
    statusMsg = "Live Jam Phrase #" + std::to_string(phraseIndex + 1) + " (" + req.genre + " Live Improv)";
    return true;
}

bool AiComposer::regenerateSection(LibInferEngine& ai, const CompositionRequest& req,
                                   const std::string& sectionName, MidiSong& song,
                                   std::string& statusMsg, bool& usedLocalLlm) {
    SongSection target;
    bool found = false;
    for (const auto& s : song.sections) {
        if (s.name == sectionName) { target = s; found = true; break; }
    }
    if (!found) {
        uint64_t half = song.totalTicks() / 2;
        target = {sectionName, half, song.totalTicks()};
    }
    const uint64_t ticksPerBar = static_cast<uint64_t>(song.ppq) * (song.timeSigs.empty() ? 4 : song.timeSigs.front().numerator);
    CompositionRequest sub = req;
    sub.durationBars = std::max(2, static_cast<int>((target.endTick - target.startTick) / std::max<uint64_t>(1, ticksPerBar)));
    sub.useIntro = sub.useVerse = sub.useChorus = sub.useBridge = sub.useOutro = false;
    sub.targetSectionOnly = sectionName;

    MidiSong fresh;
    usedLocalLlm = false;
    if (ai.isModelLoaded()) {
        composeSong(ai, sub, fresh, statusMsg, usedLocalLlm);
    } else {
        fresh = buildTheorySong(sub, static_cast<uint32_t>(target.startTick + song.nextNoteId));
        statusMsg = "Regenerated section '" + sectionName + "' (Theory Fallback).";
    }

    // Splice new section cleanly without disturbing notes outside [target.startTick, target.endTick)
    for (size_t ti = 0; ti < song.tracks.size() && ti < fresh.tracks.size(); ++ti) {
        auto& dstNotes = song.tracks[ti].notes;
        dstNotes.erase(std::remove_if(dstNotes.begin(), dstNotes.end(), [&](const MidiNote& n) {
            return n.startTick >= target.startTick && n.startTick < target.endTick;
        }), dstNotes.end());
        for (auto n : fresh.tracks[ti].notes) {
            n.id = song.allocateNoteId();
            n.startTick += target.startTick;
            if (n.startTick < target.endTick) dstNotes.push_back(n);
        }
        std::sort(dstNotes.begin(), dstNotes.end(), [](const MidiNote& a, const MidiNote& b) {
            return a.startTick < b.startTick;
        });
    }
    return true;
}

bool AiComposer::arrangeOrchestra(LibInferEngine& /*ai*/, const MidiSong& melodySong,
                                  MidiSong& arrangedSong, std::string& statusMsg) {
    auto analysis = analyzeMidiSong(melodySong);
    arrangedSong = melodySong;
    arrangedSong.title = melodySong.title + " (Orchestral Arrangement)";
    if (arrangedSong.tracks.empty()) { statusMsg = "No melody track to arrange."; return false; }

    const auto& srcTrack = melodySong.tracks.front();
    const uint64_t ticksPerBar = static_cast<uint64_t>(melodySong.ppq) * 4;
    uint64_t maxTick = melodySong.totalTicks();
    int bars = std::max(1, static_cast<int>((maxTick + ticksPerBar - 1) / ticksPerBar));

    MidiTrack strings{"Orchestral Strings", 1, 48, SynthEngineType::FluidSynth, "", 0.72f};
    MidiTrack brass{"French Horn / Brass", 2, 60, SynthEngineType::FluidSynth, "", 0.65f};
    MidiTrack bass{"Contrabass", 3, 43, SynthEngineType::FluidSynth, "", 0.80f};
    MidiTrack drums{"Orchestral Timpani & Kit", 9, 0, SynthEngineType::AdLibOPL, "", 0.75f};

    for (int b = 0; b < bars; ++b) {
        uint64_t bt = static_cast<uint64_t>(b) * ticksPerBar;
        // Find dominant pitch class in this bar's melody
        int anchorPc = analysis.keyRootPc;
        for (const auto& n : srcTrack.notes) {
            if (n.startTick >= bt && n.startTick < bt + ticksPerBar) { anchorPc = n.pitch % 12; break; }
        }
        int third = analysis.isMinor ? 3 : 4;
        for (int iv : {0, third, 7}) {
            strings.notes.push_back({arrangedSong.allocateNoteId(), bt, ticksPerBar - 20, 1,
                                     static_cast<uint8_t>(48 + anchorPc + iv), 76, false});
        }
        if (b % 2 == 1) {
            brass.notes.push_back({arrangedSong.allocateNoteId(), bt, ticksPerBar / 2, 2,
                                   static_cast<uint8_t>(55 + anchorPc), 82, false});
        }
        bass.notes.push_back({arrangedSong.allocateNoteId(), bt, ticksPerBar - 40, 3,
                              static_cast<uint8_t>(36 + anchorPc), 92, false});
        drums.notes.push_back({arrangedSong.allocateNoteId(), bt, 180, 9, 36, 95, false});
        drums.notes.push_back({arrangedSong.allocateNoteId(), bt + ticksPerBar / 2, 180, 9, 38, 78, false});
    }
    arrangedSong.tracks.push_back(std::move(strings));
    arrangedSong.tracks.push_back(std::move(brass));
    arrangedSong.tracks.push_back(std::move(bass));
    arrangedSong.tracks.push_back(std::move(drums));
    statusMsg = "Arranged into Piano + Strings + Brass + Contrabass + Drums in " + analysis.detectedKey + ".";
    return true;
}

std::string AiComposer::chatAboutMidi(LibInferEngine& ai, const MidiSong& song,
                                      const std::string& userQuestion,
                                      MidiSong* outTransformed, bool& didTransform) {
    didTransform = false;
    auto rep = analyzeMidiSong(song);
    std::string qLow = userQuestion;
    std::transform(qLow.begin(), qLow.end(), qLow.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    // Direct actionable musical transformations on the actual MIDI events
    if (outTransformed) {
        if (qLow.find("piano-only") != std::string::npos || qLow.find("piano only") != std::string::npos) {
            MidiSong p = song;
            p.title = song.title + " (Piano Only)";
            MidiTrack merged{"Solo Grand Piano", 0, 0, SynthEngineType::FluidSynth};
            for (const auto& t : song.tracks) {
                if (t.channel == 9) continue;
                for (auto n : t.notes) { n.channel = 0; n.id = p.allocateNoteId(); merged.notes.push_back(n); }
            }
            std::sort(merged.notes.begin(), merged.notes.end(), [](const MidiNote& a, const MidiNote& b) { return a.startTick < b.startTick; });
            p.tracks = {std::move(merged)};
            *outTransformed = std::move(p);
            didTransform = true;
            return "Created a Piano-Only version preserving all melodic/harmonic notes from " + song.title + ".";
        }
        if (qLow.find("adlib") != std::string::npos || qLow.find("opl") != std::string::npos) {
            MidiSong o = song;
            for (auto& t : o.tracks) t.engine = SynthEngineType::AdLibOPL;
            *outTransformed = std::move(o);
            didTransform = true;
            return "Switched all " + std::to_string(song.tracks.size()) + " tracks to AdLib OPL2/OPL3 FM synthesis.";
        }
        if (qLow.find("cinematic") != std::string::npos || qLow.find("bassline") != std::string::npos || qLow.find("drums") != std::string::npos) {
            std::string msg;
            if (arrangeOrchestra(ai, song, *outTransformed, msg)) { didTransform = true; return msg; }
        }
        if (qLow.find("similar") != std::string::npos || qLow.find("emotional") != std::string::npos) {
            CompositionRequest req;
            req.prompt = userQuestion + " (original composition inspired by mood, NOT copying melody)";
            req.bpm = (qLow.find("emotional") != std::string::npos) ? std::max(72.0, rep.bpm * 0.85) : rep.bpm;
            req.keyRootPc = rep.keyRootPc;
            req.scale = (rep.isMinor || qLow.find("emotional") != std::string::npos) ? "minor" : "major";
            req.genre = rep.inferredStyle;
            req.mood = (qLow.find("emotional") != std::string::npos) ? "Deeply Emotional" : "Original Companion";
            std::string st; bool used = false;
            composeSong(ai, req, *outTransformed, st, used);
            didTransform = true;
            return "Generated an original composition sharing key (" + rep.detectedKey + ") and atmosphere without reproducing the original melody. " + st;
        }
    }

    if (ai.isModelLoaded()) {
        std::string sys = "You are an expert music theorist analyzing factual MIDI telemetry. Never invent instruments or chords not present in the telemetry.";
        std::string prompt = "MIDI Telemetry:\n" + rep.summaryText + "\nInstruments: ";
        for (const auto& i : rep.instrumentation) prompt += i + "; ";
        prompt += "\nUser Question: " + userQuestion;
        auto r = ai.generateSync(sys, prompt);
        if (r.success) return r.text;
    }

    // Factual deterministic response from actual MIDI event analysis
    std::ostringstream ans;
    ans << "[Event-Level MIDI Analysis]\n" << rep.summaryText << "\nInstruments:\n";
    for (const auto& inst : rep.instrumentation) ans << " - " << inst << "\n";
    return ans.str();
}

std::vector<MidiRepairSuggestion> AiComposer::analyzeForRepairs(const MidiSong& song) {
    std::vector<MidiRepairSuggestion> sugs;
    auto rep = analyzeMidiSong(song);
    std::string scale = rep.isMinor ? "minor" : "major";
    uint64_t grid16 = std::max<uint64_t>(1, song.ppq / 4);

    for (int ti = 0; ti < static_cast<int>(song.tracks.size()); ++ti) {
        const auto& t = song.tracks[ti];
        if (t.channel == 9) continue;
        for (const auto& n : t.notes) {
            if (!MusicTheory::isPitchInScale(n.pitch, rep.keyRootPc, scale)) {
                uint8_t fixed = MusicTheory::snapPitchToScale(n.pitch, rep.keyRootPc, scale);
                sugs.push_back({ti, n.id, n.startTick,
                    "Out-of-key pitch " + MusicTheory::noteNameWithOctave(n.pitch) + " in " + rep.detectedKey +
                    " -> suggest " + MusicTheory::noteNameWithOctave(fixed),
                    fixed, n.startTick, n.durationTicks});
            }
            uint64_t qTick = ((n.startTick + grid16 / 2) / grid16) * grid16;
            uint64_t err = (n.startTick > qTick) ? (n.startTick - qTick) : (qTick - n.startTick);
            if (err > 15 && err < grid16 / 2) {
                sugs.push_back({ti, n.id, n.startTick, "Rhythmic drift (" + std::to_string(err) + " ticks off 1/16 grid)",
                                n.pitch, qTick, std::max<uint64_t>(60, n.durationTicks)});
            }
            if (n.durationTicks < 30) {
                sugs.push_back({ti, n.id, n.startTick, "Suspiciously short glitch note (" + std::to_string(n.durationTicks) + " ticks)",
                                n.pitch, n.startTick, static_cast<uint64_t>(song.ppq / 4)});
            }
        }
    }
    return sugs;
}

void AiComposer::applyRepair(MidiSong& song, const MidiRepairSuggestion& sug) {
    if (sug.trackIdx < 0 || sug.trackIdx >= static_cast<int>(song.tracks.size())) return;
    for (auto& n : song.tracks[sug.trackIdx].notes) {
        if (n.id == sug.noteId) {
            n.pitch = sug.suggestedPitch;
            n.startTick = sug.suggestedStartTick;
            n.durationTicks = sug.suggestedDuration;
            return;
        }
    }
}

MidiComparisonReport AiComposer::compareSongs(const MidiSong& a, const MidiSong& b) {
    MidiComparisonReport c;
    auto ra = analyzeMidiSong(a);
    auto rb = analyzeMidiSong(b);
    c.songAName = a.title; c.songBName = b.title;
    c.bpmDelta = rb.bpm - ra.bpm;
    c.keyCompare = ra.detectedKey + " vs " + rb.detectedKey;

    std::set<std::string> ca(ra.chordProgression.begin(), ra.chordProgression.end());
    std::set<std::string> cb(rb.chordProgression.begin(), rb.chordProgression.end());
    int shared = 0;
    for (const auto& x : ca) if (cb.count(x)) shared++;
    c.chordOverlapPct = (ca.size() + cb.size() == 0) ? 0.0 : (200.0 * shared / (ca.size() + cb.size()));

    double maxDens = std::max(0.1, std::max(ra.noteDensityPerSec, rb.noteDensityPerSec));
    c.rhythmSimilarityPct = std::clamp((1.0 - std::abs(ra.noteDensityPerSec - rb.noteDensityPerSec) / maxDens) * 100.0, 0.0, 100.0);

    // Pitch-interval contour overlap on Track 0
    auto getIntervals = [](const MidiSong& s) {
        std::vector<int> ivs;
        if (!s.tracks.empty() && s.tracks[0].notes.size() > 1) {
            for (size_t i = 1; i < std::min<size_t>(s.tracks[0].notes.size(), 64); ++i)
                ivs.push_back(static_cast<int>(s.tracks[0].notes[i].pitch) - s.tracks[0].notes[i - 1].pitch);
        }
        return ivs;
    };
    auto ia = getIntervals(a), ib = getIntervals(b);
    size_t cmpLen = std::min(ia.size(), ib.size());
    int matches = 0;
    for (size_t i = 0; i < cmpLen; ++i) if (ia[i] == ib[i]) matches++;
    c.melodySimilarityPct = cmpLen == 0 ? 0.0 : (100.0 * matches / cmpLen);

    std::ostringstream oss;
    oss << "BPM Delta: " << std::round(c.bpmDelta) << " | Keys: " << c.keyCompare
        << " | Melody Contour Match: " << std::round(c.melodySimilarityPct) << "%"
        << " | Chord Overlap: " << std::round(c.chordOverlapPct) << "%"
        << " | Rhythm Match: " << std::round(c.rhythmSimilarityPct) << "%";
    c.summary = oss.str();
    return c;
}

bool AiComposer::designInstrument(LibInferEngine& ai, const std::string& prompt,
                                  OplPatch& outOpl, CustomSynthPreset& outSynth,
                                  std::string& statusMsg, bool& usedLocalLlm) {
    usedLocalLlm = false;
    std::string low = prompt;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    // Start from musically tuned baseline derived from prompt keywords
    outSynth = CustomSynthPreset{};
    outOpl = OplPatch{};
    outSynth.name = prompt.substr(0, std::min<size_t>(28, prompt.size()));
    outOpl.name = "OPL " + outSynth.name;

    if (low.find("8-bit") != std::string::npos || low.find("chiptune") != std::string::npos || low.find("game") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Pulse; outSynth.osc2Wave = OscWave::Square; outSynth.osc2Semitone = 12;
        outSynth.attackSec = 0.002f; outSynth.decaySec = 0.18f; outSynth.sustainLevel = 0.65f; outSynth.releaseSec = 0.08f;
        outSynth.filterCutoffHz = 7200.0f;
        outOpl.mod = {2, 14, 15, 6, 4, 8, 6, 0, false, false, true, false};
        outOpl.car = {1, 0,  15, 4, 3, 8, 6, 0, false, false, true, false};
        outOpl.feedback = 5;
    } else if (low.find("bass") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Saw; outSynth.osc2Wave = OscWave::Square; outSynth.osc2Semitone = -12;
        outSynth.filterCutoffHz = 920.0f; outSynth.filterResonance = 0.45f; outSynth.filterEnvAmount = 0.7f;
        outSynth.attackSec = 0.006f; outSynth.decaySec = 0.25f; outSynth.sustainLevel = 0.6f; outSynth.releaseSec = 0.15f;
        outOpl.mod = {1, 10, 15, 7, 5, 7, 1, 0, false, false, true, false};
        outOpl.car = {1, 0,  15, 5, 3, 7, 0, 0, false, false, true, false};
        outOpl.feedback = 6;
    } else if (low.find("brass") != std::string::npos || low.find("orchestral") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Saw; outSynth.osc2Wave = OscWave::Pulse; outSynth.osc2DetuneCents = 11.0f; outSynth.osc2Semitone = 0;
        outSynth.attackSec = 0.055f; outSynth.decaySec = 0.25f; outSynth.sustainLevel = 0.82f; outSynth.releaseSec = 0.22f;
        outSynth.filterCutoffHz = 2400.0f; outSynth.filterEnvAmount = 0.72f;
        outOpl.mod = {1, 12, 10, 3, 3, 6, 2, 0, false, true, true, false};
        outOpl.car = {1, 0,  11, 2, 2, 6, 1, 0, false, false, true, false};
        outOpl.feedback = 6;
    } else if (low.find("piano") != std::string::npos || low.find("vintage") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Sine; outSynth.osc2Wave = OscWave::Triangle; outSynth.osc2Semitone = 12; outSynth.osc2Mix = 0.3f;
        outSynth.attackSec = 0.004f; outSynth.decaySec = 0.75f; outSynth.sustainLevel = 0.25f; outSynth.releaseSec = 0.45f;
        outSynth.filterCutoffHz = 3400.0f; outSynth.lfoRateHz = 4.2f; outSynth.lfoPitchDepth = 0.04f;
        outOpl.mod = {4, 24, 15, 6, 9, 5, 0, 1, false, true, false, true};
        outOpl.car = {1, 0,  15, 4, 7, 5, 0, 0, false, true, false, true};
        outOpl.feedback = 2;
    } else { // Futuristic anime synth / pad
        outSynth.osc1Wave = OscWave::Saw; outSynth.osc2Wave = OscWave::Saw; outSynth.osc2DetuneCents = 16.0f; outSynth.osc2Semitone = 12;
        outSynth.attackSec = 0.03f; outSynth.decaySec = 0.4f; outSynth.sustainLevel = 0.78f; outSynth.releaseSec = 0.55f;
        outSynth.filterCutoffHz = 4600.0f; outSynth.filterResonance = 0.42f; outSynth.lfoFilterDepth = 0.25f;
        outOpl.mod = {2, 16, 13, 4, 3, 5, 3, 0, true, true, true, false};
        outOpl.car = {1, 0,  13, 3, 2, 5, 2, 0, false, true, true, false};
        outOpl.feedback = 5;
    }

    if (ai.isModelLoaded()) {
        std::string sys =
            "You are a DSP synth & Yamaha OPL3 patch designer. Output ONLY JSON: "
            "{\"name\":\"...\",\"osc1\":0-5,\"osc2\":0-5,\"osc2Mix\":0-1,\"detune\":0-35,\"attack\":0.002-1.0,"
            "\"decay\":0.05-2.0,\"sustain\":0-1,\"release\":0.05-2.5,\"cutoff\":150-12000,\"resonance\":0-0.85,"
            "\"opl_mod_mult\":0-15,\"opl_mod_tl\":0-63,\"opl_car_wave\":0-7,\"opl_fb\":0-7}";
        auto r = ai.generateSync(sys, "Design playable synthesizer parameters for: " + prompt);
        std::string js = extractJsonObject(r.text);
        if (r.success && !js.empty()) {
            try {
                json j = json::parse(js);
                outSynth.name = j.value("name", outSynth.name);
                outOpl.name = "OPL " + outSynth.name;
                outSynth.osc1Wave = static_cast<OscWave>(std::clamp(j.value("osc1", (int)outSynth.osc1Wave), 0, 5));
                outSynth.osc2Wave = static_cast<OscWave>(std::clamp(j.value("osc2", (int)outSynth.osc2Wave), 0, 5));
                outSynth.osc2Mix = std::clamp(j.value("osc2Mix", outSynth.osc2Mix), 0.0f, 1.0f);
                outSynth.osc2DetuneCents = std::clamp(j.value("detune", outSynth.osc2DetuneCents), -40.0f, 40.0f);
                outSynth.attackSec = std::clamp(j.value("attack", outSynth.attackSec), 0.002f, 2.0f);
                outSynth.decaySec = std::clamp(j.value("decay", outSynth.decaySec), 0.02f, 3.0f);
                outSynth.sustainLevel = std::clamp(j.value("sustain", outSynth.sustainLevel), 0.0f, 1.0f);
                outSynth.releaseSec = std::clamp(j.value("release", outSynth.releaseSec), 0.02f, 4.0f);
                outSynth.filterCutoffHz = std::clamp(j.value("cutoff", outSynth.filterCutoffHz), 120.0f, 15000.0f);
                outSynth.filterResonance = std::clamp(j.value("resonance", outSynth.filterResonance), 0.0f, 0.88f);
                outOpl.mod.mult = static_cast<uint8_t>(std::clamp(j.value("opl_mod_mult", (int)outOpl.mod.mult), 0, 15));
                outOpl.mod.tl = static_cast<uint8_t>(std::clamp(j.value("opl_mod_tl", (int)outOpl.mod.tl), 0, 63));
                outOpl.car.waveform = static_cast<uint8_t>(std::clamp(j.value("opl_car_wave", (int)outOpl.car.waveform), 0, 7));
                outOpl.feedback = static_cast<uint8_t>(std::clamp(j.value("opl_fb", (int)outOpl.feedback), 0, 7));
                usedLocalLlm = true;
                statusMsg = "Synthesizer & OPL3 patch generated by local GGUF model!";
                return true;
            } catch (...) {}
        }
    }
    statusMsg = "Generated valid OPL3 & Subtractive Synth patch (Parametric Designer Fallback — load GGUF for LLM sound design).";
    return true;
}

} // namespace studio
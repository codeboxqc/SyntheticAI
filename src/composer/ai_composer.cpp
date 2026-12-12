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
    // Brace-balanced extractor: finds the first complete {...} JSON object even if extra text follows
    size_t start = text.find('{');
    while (start != std::string::npos) {
        int depth = 0;
        bool inStr = false;
        bool esc = false;
        for (size_t i = start; i < text.size(); ++i) {
            char c = text[i];
            if (inStr) {
                if (esc) { esc = false; continue; }
                if (c == '\\') { esc = true; continue; }
                if (c == '"') inStr = false;
            } else {
                if (c == '"') { inStr = true; continue; }
                if (c == '{') depth++;
                else if (c == '}') {
                    depth--;
                    if (depth == 0) return text.substr(start, i - start + 1);
                }
            }
        }
        start = text.find('{', start + 1);
    }
    return {};
}

std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

int parseKeyNameToPc(const std::string& k) {
    std::string u = k;
    while (!u.empty() && u.front() == ' ') u.erase(u.begin());
    if (u.empty()) return 0;
    char l = static_cast<char>(std::toupper(static_cast<unsigned char>(u[0])));
    int base = 0;
    switch (l) {
        case 'C': base = 0; break; case 'D': base = 2; break; case 'E': base = 4; break;
        case 'F': base = 5; break; case 'G': base = 7; break; case 'A': base = 9; break;
        case 'B': base = 11; break; default: return 0;
    }
    if (u.size() > 1) {
        if (u[1] == '#') base = (base + 1) % 12;
        else if (u[1] == 'b' || u[1] == 'B') base = (base + 11) % 12;
    }
    return base;
}

bool matchInstrumentKeyword(const std::string& textLow, uint8_t& outProg, bool& outIsDrums, std::string& outName) {
    outIsDrums = false;
    struct Kw { const char* word; uint8_t prog; bool drums; const char* label; };
    static constexpr Kw kTable[] = {
        {"drum", 0, true, "Orchestral / Live Drums"},
        {"percussion", 0, true, "Orchestral Percussion"},
        {"timpani", 47, false, "Timpani"},
        {"harpsichord", 6, false, "Harpsichord"},
        {"electric piano", 4, false, "Electric Piano 1"},
        {"rhodes", 4, false, "Electric Piano 1"},
        {"grand piano", 0, false, "Acoustic Grand Piano"},
        {"piano", 0, false, "Acoustic Grand Piano"},
        {"organ", 19, false, "Church Organ"},
        {"accordion", 21, false, "Accordion"},
        {"harmonica", 22, false, "Harmonica"},
        {"nylon guitar", 24, false, "Acoustic Guitar (nylon)"},
        {"acoustic guitar", 25, false, "Acoustic Guitar (steel)"},
        {"jazz guitar", 26, false, "Electric Guitar (jazz)"},
        {"electric guitar", 29, false, "Overdriven Guitar"},
        {"distortion guitar", 30, false, "Distortion Guitar"},
        {"guitar", 25, false, "Acoustic Guitar (steel)"},
        {"upright bass", 32, false, "Acoustic Bass"},
        {"acoustic bass", 32, false, "Acoustic Bass"},
        {"synth bass", 38, false, "Synth Bass 1"},
        {"bass", 33, false, "Electric Bass (finger)"},
        {"violin", 40, false, "Violin"},
        {"viola", 41, false, "Viola"},
        {"cello", 42, false, "Cello"},
        {"contrabass", 43, false, "Contrabass"},
        {"harp", 46, false, "Orchestral Harp"},
        {"strings", 48, false, "String Ensemble 1"},
        {"choir", 52, false, "Choir Aahs"},
        {"trumpet", 56, false, "Trumpet"},
        {"trombone", 57, false, "Trombone"},
        {"tuba", 58, false, "Tuba"},
        {"french horn", 60, false, "French Horn"},
        {"horn", 60, false, "French Horn"},
        {"brass", 61, false, "Brass Section"},
        {"alto sax", 65, false, "Alto Sax"},
        {"tenor sax", 66, false, "Tenor Sax"},
        {"sax", 65, false, "Alto Sax"},
        {"oboe", 68, false, "Oboe"},
        {"bassoon", 70, false, "Bassoon"},
        {"clarinet", 71, false, "Clarinet"},
        {"flute", 73, false, "Flute"},
        {"pan flute", 75, false, "Pan Flute"},
        {"synth lead", 81, false, "Lead 2 (sawtooth)"},
        {"lead", 81, false, "Lead 2 (sawtooth)"},
        {"pad", 89, false, "Pad 2 (warm)"},
        {"synth", 81, false, "Lead 2 (sawtooth)"},
        {"sitar", 104, false, "Sitar"},
        {"banjo", 105, false, "Banjo"},
        {"koto", 107, false, "Koto"},
        {"bell", 14, false, "Tubular Bells"},
        {"marimba", 12, false, "Marimba"},
        {"vibraphone", 11, false, "Vibraphone"},
        {"celesta", 8, false, "Celesta"}
    };
    for (const auto& kw : kTable) {
        if (textLow.find(kw.word) != std::string::npos) {
            outProg = kw.prog;
            outIsDrums = kw.drums;
            outName = kw.label;
            return true;
        }
    }
    return false;
}

std::string deriveCleanInstrumentName(const std::string& prompt) {
    std::string low = toLowerCopy(prompt);
    std::string adj;
    if (low.find("warm") != std::string::npos) adj = "Warm";
    else if (low.find("dream") != std::string::npos || low.find("ethereal") != std::string::npos) adj = "Dreamy";
    else if (low.find("crystal") != std::string::npos || low.find("glass") != std::string::npos || low.find("shimmer") != std::string::npos) adj = "Crystal";
    else if (low.find("vintage") != std::string::npos || low.find("retro") != std::string::npos) adj = "Vintage";
    else if (low.find("dark") != std::string::npos || low.find("deep") != std::string::npos) adj = "Deep";
    else if (low.find("cyber") != std::string::npos || low.find("future") != std::string::npos || low.find("neon") != std::string::npos) adj = "Neon";
    else if (low.find("8-bit") != std::string::npos || low.find("chiptune") != std::string::npos) adj = "8-Bit";
    else if (low.find("epic") != std::string::npos || low.find("orchestral") != std::string::npos) adj = "Grand";
    else if (low.find("soft") != std::string::npos || low.find("gentle") != std::string::npos) adj = "Velvet";
    else if (low.find("bright") != std::string::npos) adj = "Radiant";
    else if (low.find("acid") != std::string::npos || low.find("funk") != std::string::npos) adj = "Analog";
    else adj = "Studio";

    std::string noun = "Synth";
    if (low.find("electric piano") != std::string::npos || low.find("rhodes") != std::string::npos) noun = "Rhodes EP";
    else if (low.find("harpsichord") != std::string::npos) noun = "Harpsichord";
    else if (low.find("piano") != std::string::npos) noun = "Piano";
    else if (low.find("organ") != std::string::npos) noun = "Organ";
    else if (low.find("bell") != std::string::npos || low.find("chime") != std::string::npos || low.find("celesta") != std::string::npos) noun = "Bell";
    else if (low.find("harp") != std::string::npos) noun = "Harp";
    else if (low.find("pluck") != std::string::npos || low.find("koto") != std::string::npos) noun = "Pluck";
    else if (low.find("guitar") != std::string::npos) noun = "Guitar";
    else if (low.find("bass") != std::string::npos) noun = "Bass";
    else if (low.find("violin") != std::string::npos) noun = "Violin";
    else if (low.find("cello") != std::string::npos) noun = "Cello";
    else if (low.find("string") != std::string::npos) noun = "Strings";
    else if (low.find("brass") != std::string::npos || low.find("horn") != std::string::npos || low.find("trumpet") != std::string::npos) noun = "Brass";
    else if (low.find("flute") != std::string::npos || low.find("wind") != std::string::npos) noun = "Flute";
    else if (low.find("choir") != std::string::npos || low.find("voice") != std::string::npos) noun = "Choir";
    else if (low.find("pad") != std::string::npos || low.find("ambient") != std::string::npos) noun = "Pad";
    else if (low.find("lead") != std::string::npos) noun = "Lead";
    else if (low.find("chiptune") != std::string::npos || low.find("8-bit") != std::string::npos) noun = "Chip Lead";
    else if (low.find("marimba") != std::string::npos || low.find("mallet") != std::string::npos) noun = "Marimba";

    return adj + " " + noun;
}

int parseOscWaveJson(const json& j, const char* key, int fallback) {
    if (!j.contains(key)) return fallback;
    const auto& v = j[key];
    if (v.is_number()) return std::clamp(static_cast<int>(std::llround(v.get<double>())), 0, 5);
    if (v.is_string()) {
        std::string s = toLowerCopy(v.get<std::string>());
        if (s.find("sin") != std::string::npos) return 0;
        if (s.find("tri") != std::string::npos) return 1;
        if (s.find("saw") != std::string::npos) return 2;
        if (s.find("sqr") != std::string::npos || s.find("squ") != std::string::npos) return 3;
        if (s.find("pul") != std::string::npos) return 4;
        if (s.find("noi") != std::string::npos) return 5;
    }
    return fallback;
}

float jsonFloat(const json& j, const char* key, float fallback) {
    if (!j.contains(key)) return fallback;
    if (j[key].is_number()) return static_cast<float>(j[key].get<double>());
    return fallback;
}

int jsonInt(const json& j, const char* key, int fallback) {
    if (!j.contains(key)) return fallback;
    if (j[key].is_number()) return static_cast<int>(std::llround(j[key].get<double>()));
    return fallback;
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

        auto r = ai.generateSync(sys, up.str(), nullptr, /*enforceJsonGrammar=*/!specialist);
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

LiveJamPlan AiComposer::planLiveJamFromPrompt(LibInferEngine& ai, const std::string& prompt, bool allowLlm) {
    LiveJamPlan plan;
    std::string low = toLowerCopy(prompt);

    // 1. Style, BPM, Key, Scale, Chord Progression inference from prompt keywords
    bool isMozart    = low.find("mozart") != std::string::npos || low.find("mozard") != std::string::npos;
    bool isBeethoven = low.find("beethoven") != std::string::npos || low.find("betoven") != std::string::npos;
    bool isChopin    = low.find("chopin") != std::string::npos || low.find("nocturne") != std::string::npos;
    bool isBach      = low.find("bach") != std::string::npos || low.find("baroque") != std::string::npos || low.find("vivaldi") != std::string::npos;
    bool isClassical = isMozart || isBeethoven || isChopin || isBach || low.find("classical") != std::string::npos || low.find("sonata") != std::string::npos;
    bool isJazz      = low.find("jazz") != std::string::npos || low.find("swing") != std::string::npos || low.find("miles") != std::string::npos;
    bool isBlues     = low.find("blues") != std::string::npos;
    bool isRock      = low.find("rock") != std::string::npos || low.find("metal") != std::string::npos;
    bool isLofi      = low.find("lo-fi") != std::string::npos || low.find("lofi") != std::string::npos || low.find("chill") != std::string::npos;
    bool isDisco     = low.find("disco") != std::string::npos || low.find("funk") != std::string::npos;
    bool isAnime     = low.find("anime") != std::string::npos || low.find("ost") != std::string::npos || low.find("emotional") != std::string::npos;
    bool isSynth     = low.find("synthwave") != std::string::npos || low.find("cyber") != std::string::npos || low.find("electronic") != std::string::npos;

    if (isMozart && isBeethoven) {
        plan.style = "Mozart Classical Allegro + Beethoven Symphonic";
        plan.bpm = 132.0; plan.keyRootPc = 2; plan.scale = "major"; // D major
        plan.chordProgression = "I - V - vi - IV - ii - V - I - V";
    } else if (isMozart) {
        plan.style = "Mozart Classical Allegro";
        plan.bpm = 134.0; plan.keyRootPc = 0; plan.scale = "major"; // C major
        plan.chordProgression = "I - IV - V - I - vi - ii - V - I";
    } else if (isBeethoven) {
        plan.style = "Beethoven Dramatic Classical";
        plan.bpm = 124.0; plan.keyRootPc = 0; plan.scale = "harmonic_minor"; // C minor
        plan.chordProgression = "i - V - i - iv - VI - V - i - V";
    } else if (isChopin) {
        plan.style = "Chopin Romantic Nocturne";
        plan.bpm = 84.0; plan.keyRootPc = 3; plan.scale = "minor"; // Eb/D# minor
        plan.chordProgression = "i - iv - VII - III - VI - ii - V - i";
    } else if (isBach) {
        plan.style = "Baroque Counterpoint";
        plan.bpm = 118.0; plan.keyRootPc = 2; plan.scale = "harmonic_minor"; // D minor
        plan.chordProgression = "i - iv - V - i - VI - ii - V - i";
    } else if (isClassical) {
        plan.style = "Classical Concert";
        plan.bpm = 120.0; plan.keyRootPc = 7; plan.scale = "major"; // G major
        plan.chordProgression = "I - V - vi - iii - IV - I - IV - V";
    } else if (isJazz) {
        plan.style = "Modern Jazz Duo";
        plan.bpm = 116.0; plan.keyRootPc = 5; plan.scale = "dorian";
        plan.chordProgression = "ii7 - V7 - Imaj7 - vi7";
    } else if (isBlues) {
        plan.style = "Expressive Blues";
        plan.bpm = 96.0; plan.keyRootPc = 9; plan.scale = "pentatonic_minor";
        plan.chordProgression = "i - i - iv - i - V - iv - i - V";
    } else if (isRock) {
        plan.style = "Energetic Rock";
        plan.bpm = 136.0; plan.keyRootPc = 4; plan.scale = "minor";
        plan.chordProgression = "i - VII - VI - V";
    } else if (isLofi) {
        plan.style = "Lo-Fi Chill Groove";
        plan.bpm = 82.0; plan.keyRootPc = 5; plan.scale = "dorian";
        plan.chordProgression = "ii7 - V7 - Imaj7 - IVmaj7";
    } else if (isDisco) {
        plan.style = "Funk / Disco Groove";
        plan.bpm = 122.0; plan.keyRootPc = 9; plan.scale = "dorian";
        plan.chordProgression = "i - IV - i - VII";
    } else if (isSynth) {
        plan.style = "Neon Synthwave";
        plan.bpm = 118.0; plan.keyRootPc = 9; plan.scale = "minor";
        plan.chordProgression = "i - VI - III - VII";
    } else if (isAnime) {
        plan.style = "Emotional Anime OST";
        plan.bpm = 108.0; plan.keyRootPc = 9; plan.scale = "minor";
        plan.chordProgression = "VI - VII - i - III";
    } else {
        plan.style = "Expressive Concert Duo";
        plan.bpm = 118.0; plan.keyRootPc = 0; plan.scale = "major";
        plan.chordProgression = "I - V - vi - IV";
    }

    // 2. Parse 2 instruments from the prompt (split on "+", " and ", " with ", "&")
    std::string part1 = low, part2;
    size_t splitPos = low.find('+');
    if (splitPos == std::string::npos) splitPos = low.find(" with ");
    if (splitPos == std::string::npos) splitPos = low.find(" and ");
    if (splitPos == std::string::npos) splitPos = low.find('&');
    if (splitPos != std::string::npos) {
        part1 = low.substr(0, splitPos);
        part2 = low.substr(splitPos + 1);
    }

    uint8_t p1 = 0, p2 = 0;
    bool d1 = false, d2 = false;
    std::string n1, n2;
    bool got1 = matchInstrumentKeyword(part1, p1, d1, n1);
    bool got2 = !part2.empty() && matchInstrumentKeyword(part2, p2, d2, n2);

    if (!got1 && !got2) {
        // Check whole prompt for any single instrument, then pair smartly
        if (matchInstrumentKeyword(low, p1, d1, n1)) got1 = true;
    }
    if (got1) {
        plan.inst1Program = p1; plan.inst1IsDrums = d1; plan.inst1Name = n1;
    } else if (isJazz) {
        plan.inst1Program = 65; plan.inst1IsDrums = false; plan.inst1Name = "Alto Sax";
    } else if (isRock) {
        plan.inst1Program = 29; plan.inst1IsDrums = false; plan.inst1Name = "Overdriven Guitar";
    } else {
        plan.inst1Program = 0; plan.inst1IsDrums = false; plan.inst1Name = "Acoustic Grand Piano";
    }

    if (got2) {
        plan.inst2Program = p2; plan.inst2IsDrums = d2; plan.inst2Name = n2;
    } else if (low.find("drum") != std::string::npos || low.find("beat") != std::string::npos) {
        plan.inst2Program = 0; plan.inst2IsDrums = true; plan.inst2Name = isClassical ? "Symphonic Drums" : "Live Drum Kit";
    } else if (isJazz) {
        plan.inst2Program = 32; plan.inst2IsDrums = false; plan.inst2Name = "Acoustic Bass";
    } else if (isClassical) {
        plan.inst2Program = 42; plan.inst2IsDrums = false; plan.inst2Name = "Cello";
    } else {
        plan.inst2Program = 0; plan.inst2IsDrums = true; plan.inst2Name = "Live Drum Kit";
    }

    // If user put drums first and melodic second (e.g. "drums + piano"), put melodic in Inst 1 and drums in Inst 2
    if (plan.inst1IsDrums && !plan.inst2IsDrums) {
        std::swap(plan.inst1Program, plan.inst2Program);
        std::swap(plan.inst1IsDrums, plan.inst2IsDrums);
        std::swap(plan.inst1Name, plan.inst2Name);
    }

    // 3. Optional local chat GGUF refinement (fast single JSON call with grammar enforcement)
    if (allowLlm && ai.isModelLoaded() && !isMidiTokenSpecialistModel(ai.activeMeta())) {
        std::string sys =
            "You are a concert music director. Output ONLY a JSON object picking the style, tempo, key, scale, "
            "chords, and 2 instruments (GM program 0-127 or drums=true) for a live 2-instrument jam.\n"
            "Example: {\"style\":\"Mozart Classical Allegro\",\"bpm\":132,\"key\":\"D\",\"scale\":\"major\","
            "\"chords\":\"I - V - vi - IV\",\"inst1_name\":\"Acoustic Grand Piano\",\"inst1_program\":0,\"inst1_drums\":false,"
            "\"inst2_name\":\"Beethoven Symphonic Drums\",\"inst2_program\":0,\"inst2_drums\":true}";
        auto r = ai.generateSync(sys, "Plan a live 2-instrument performance for: " + prompt, nullptr, true, 220);
        std::string js = extractJsonObject(r.text);
        if (r.success && !js.empty()) {
            try {
                json j = json::parse(js);
                plan.style = j.value("style", plan.style);
                plan.bpm = std::clamp(static_cast<double>(jsonFloat(j, "bpm", static_cast<float>(plan.bpm))), 56.0, 192.0);
                if (j.contains("key") && j["key"].is_string()) plan.keyRootPc = parseKeyNameToPc(j["key"].get<std::string>());
                if (j.contains("scale") && j["scale"].is_string()) {
                    std::string sc = toLowerCopy(j["scale"].get<std::string>());
                    if (sc.find("harmonic") != std::string::npos) plan.scale = "harmonic_minor";
                    else if (sc.find("dorian") != std::string::npos) plan.scale = "dorian";
                    else if (sc.find("pentatonic") != std::string::npos) plan.scale = "pentatonic_minor";
                    else if (sc.find("minor") != std::string::npos) plan.scale = "minor";
                    else plan.scale = "major";
                }
                if (j.contains("chords") && j["chords"].is_string() && !j["chords"].get<std::string>().empty())
                    plan.chordProgression = j["chords"].get<std::string>();
                // Respect explicit instruments parsed from prompt, or adopt LLM's choices if not explicitly forced
                if (!got1) {
                    plan.inst1Program = static_cast<uint8_t>(std::clamp(jsonInt(j, "inst1_program", plan.inst1Program), 0, 127));
                    plan.inst1IsDrums = j.value("inst1_drums", plan.inst1IsDrums);
                    plan.inst1Name = j.value("inst1_name", std::string(gmInstrumentNames()[plan.inst1Program]));
                }
                if (!got2) {
                    plan.inst2Program = static_cast<uint8_t>(std::clamp(jsonInt(j, "inst2_program", plan.inst2Program), 0, 127));
                    plan.inst2IsDrums = j.value("inst2_drums", plan.inst2IsDrums);
                    plan.inst2Name = j.value("inst2_name", plan.inst2IsDrums ? std::string("Live Drums") : std::string(gmInstrumentNames()[plan.inst2Program]));
                }
                plan.plannedByLlm = true;
            } catch (...) {}
        }
    }
    return plan;
}

bool AiComposer::composeLiveJamDuoPhrase(LibInferEngine& ai, const LiveJamPlan& plan,
                                         const std::string& prompt, float soloComplexity,
                                         uint32_t phraseIndex, bool useLocalLlm,
                                         MidiSong& outPhrase, std::string& statusMsg,
                                         int barsOverride) {
    const int totalBars = std::clamp(barsOverride, 4, 8);
    const float comp = std::clamp(soloComplexity, 0.1f, 1.0f);
    const std::string sLow = toLowerCopy(plan.style + " " + prompt);
    const bool isMozart    = sLow.find("mozart") != std::string::npos || sLow.find("mozard") != std::string::npos;
    const bool isBeethoven = sLow.find("beethoven") != std::string::npos || sLow.find("betoven") != std::string::npos;
    const bool isClassical = isMozart || isBeethoven || sLow.find("classical") != std::string::npos ||
                             sLow.find("chopin") != std::string::npos || sLow.find("bach") != std::string::npos ||
                             sLow.find("baroque") != std::string::npos;
    const bool isJazz      = sLow.find("jazz") != std::string::npos || sLow.find("swing") != std::string::npos;
    const bool isMinor     = (plan.scale.find("minor") != std::string::npos || plan.scale == "dorian");

    MidiSong song;
    song.title = "Live AI Jam #" + std::to_string(phraseIndex + 1) + " — " + plan.style;
    song.ppq = 480;
    song.tempoMap = {{0, TempoEvent::bpmToUspq(plan.bpm)}};
    song.timeSigs = {{0, 4, 4}};
    song.keySigs = {{0, 0, isMinor}};

    const uint64_t tBeat = song.ppq;
    const uint64_t tBar = tBeat * 4;
    auto chords = parseProgressionDegrees(plan.chordProgression, isMinor);

    // Strictly 2 Tracks: Track 0 = Solo/Lead Instrument 1, Track 1 = Partner Instrument 2 (or Drums Ch 9)
    MidiTrack tr1;
    tr1.name = plan.inst1Name + " (Lead Solo)";
    tr1.channel = plan.inst1IsDrums ? 9 : 0;
    tr1.program = plan.inst1Program;
    tr1.engine = plan.inst1IsDrums ? SynthEngineType::AdLibOPL : SynthEngineType::FluidSynth;
    tr1.volume = 0.94f;

    MidiTrack tr2;
    tr2.name = plan.inst2Name + (plan.inst2IsDrums ? " (Live Ch 10)" : " (Partner)");
    tr2.channel = plan.inst2IsDrums ? 9 : 1;
    tr2.program = plan.inst2Program;
    tr2.engine = plan.inst2IsDrums ? SynthEngineType::AdLibOPL : SynthEngineType::FluidSynth;
    tr2.volume = plan.inst2IsDrums ? 0.84f : 0.78f;

    uint32_t seed = 2166136261u ^ (phraseIndex * 2654435761u + 97u);
    for (char c : prompt) seed = (seed ^ static_cast<uint8_t>(c)) * 16777619u;
    auto nextRand = [&]() -> uint32_t { seed = seed * 1664525u + 1013904223u; return seed; };

    auto scalePitch = [&](int rawPitch, int lo, int hi) -> uint8_t {
        return MusicTheory::snapPitchToScale(static_cast<uint8_t>(std::clamp(rawPitch, lo, hi)), plan.keyRootPc, plan.scale);
    };

    const bool inst1IsKeyboard = (!plan.inst1IsDrums && (plan.inst1Program <= 7 || plan.inst1Program == 19 || plan.inst1Program == 46));
    int curLeadPitch = 72 + plan.keyRootPc; // Start bright around C5-E5 for concert projection

    for (int bar = 0; bar < totalBars; ++bar) {
        const auto& ch = chords[(bar + static_cast<int>(phraseIndex * 2)) % chords.size()];
        const uint64_t barTick = static_cast<uint64_t>(bar) * tBar;
        const bool isCadenceBar = (bar == totalBars - 1) || (bar == totalBars / 2 - 1);
        const bool isClimax = (bar >= totalBars / 2 && bar < totalBars - 1);

        // --- TRACK 1: Virtuoso Solo / Lead (with Left-Hand Alberti accompaniment if solo piano!) ---
        if (inst1IsKeyboard && isClassical) {
            // Classic Mozart Alberti Bass pattern in Left Hand (root - fifth - third - fifth)
            uint8_t bassRoot  = static_cast<uint8_t>(std::clamp(48 + plan.keyRootPc + (ch[0] % 12), 40, 58));
            uint8_t bassThird = static_cast<uint8_t>(std::clamp(48 + plan.keyRootPc + (ch[std::min<size_t>(1, ch.size() - 1)] % 12), 43, 62));
            uint8_t bassFifth = static_cast<uint8_t>(std::clamp(48 + plan.keyRootPc + (ch.back() % 12), 46, 65));
            if (bassThird <= bassRoot) bassThird += 12;
            if (bassFifth <= bassThird) bassFifth += 12;
            uint8_t alberti[4] = {bassRoot, bassFifth, bassThird, bassFifth};
            int lhSteps = (comp > 0.45f) ? 8 : 4;
            uint64_t lhStepT = tBar / static_cast<uint64_t>(lhSteps);
            for (int s = 0; s < lhSteps; ++s) {
                uint8_t vel = static_cast<uint8_t>((s % 4 == 0 ? 78 : 60) + (isClimax ? 8 : 0));
                tr1.notes.push_back({song.allocateNoteId(), barTick + s * lhStepT, lhStepT - 25,
                                     tr1.channel, alberti[s % 4], vel, false});
            }
        }

        // Right-hand / Main Solo Phrasing — scales smoothly from lyrical melody to sparkling 16th-note runs!
        int subdiv = (comp >= 0.72f) ? 4 : ((comp >= 0.38f) ? 2 : 1); // 16ths / 8ths / quarters
        int steps = 4 * subdiv;
        uint64_t stepT = tBar / static_cast<uint64_t>(steps);

        // Pick a coherent bar motif style: 0 = scalar run, 1 = broken chord arpeggio, 2 = lyrical turn/trill
        int motif = static_cast<int>((bar + phraseIndex + (nextRand() % 2)) % 3);
        int runDir = ((bar + phraseIndex) % 2 == 0) ? 1 : -1;

        for (int s = 0; s < steps; ++s) {
            uint64_t t = barTick + static_cast<uint64_t>(s) * stepT;
            if (isJazz && subdiv == 2 && (s % 2 == 1)) t += stepT / 6; // Tasteful swing feel

            // On cadence bar, land on a strong resolving tonic/chord tone on beat 3 and breathe on beat 4
            if (isCadenceBar && s >= (steps * 3) / 4) continue;
            if (isCadenceBar && s == steps / 2) {
                uint8_t resolveP = scalePitch(72 + plan.keyRootPc + ch[0], 60, 88);
                tr1.notes.push_back({song.allocateNoteId(), t, tBeat * 2 - 30, tr1.channel, resolveP, 108, false});
                curLeadPitch = resolveP;
                break;
            }

            // Phrase breathing rests (fewer rests when high complexity)
            if (s > 0 && (s % subdiv != 0) && (nextRand() % 100) < static_cast<uint32_t>(38 - comp * 28.0f)) continue;

            int nextP = curLeadPitch;
            if (s == 0) {
                // Strong downbeat chord tone anchor
                int ct = ch[nextRand() % ch.size()];
                nextP = 72 + plan.keyRootPc + ct + (isClimax ? 5 : 0);
                while (nextP > 88) nextP -= 12;
                while (nextP < 64) nextP += 12;
                nextP = scalePitch(nextP, 62, 88);
            } else if (motif == 0) {
                // Mozart-style stepwise scalar run with gentle turn-arounds
                int stepSemi = runDir * ((nextRand() % 3 == 0) ? 2 : 1);
                if (curLeadPitch > 85) runDir = -1;
                if (curLeadPitch < 65) runDir = 1;
                nextP = scalePitch(curLeadPitch + stepSemi * 2, 62, 89);
                if (nextP == curLeadPitch) nextP = scalePitch(curLeadPitch + runDir * 3, 62, 89);
            } else if (motif == 1) {
                // Sparkling broken-chord arpeggio across chord tones + octave leap
                int octShift = (s / std::max(1, static_cast<int>(ch.size()))) % 2 == 1 ? 12 : 0;
                nextP = scalePitch(60 + plan.keyRootPc + ch[s % ch.size()] + octShift, 60, 90);
            } else {
                // Expressive turn / trill / syncopated melody
                if (isClassical && subdiv >= 4 && (s % 4 == 1 || s % 4 == 2)) {
                    // Classical upper-neighbor trill/mordent ornament!
                    nextP = scalePitch(curLeadPitch + ((s % 2 == 1) ? 2 : -1), 62, 88);
                } else {
                    int delta = static_cast<int>(nextRand() % 5) - 2;
                    nextP = scalePitch(curLeadPitch + delta * 2, 62, 88);
                }
            }
            curLeadPitch = nextP;

            // Dynamic musical phrasing arch (crescendo towards beat 3, expressive accents on downbeats)
            double arch = std::sin(3.14159265 * (static_cast<double>(s) / std::max(1, steps)));
            int vel = static_cast<int>(82 + arch * 22 + (s % subdiv == 0 ? 10 : 0) + (isClimax ? 8 : 0));
            uint64_t dur = std::max<uint64_t>(75, stepT - (isClassical ? 18 : 12));
            tr1.notes.push_back({song.allocateNoteId(), t, dur, tr1.channel,
                                 static_cast<uint8_t>(std::clamp(nextP, 55, 93)),
                                 static_cast<uint8_t>(std::clamp(vel, 55, 124)), false});
        }

        // --- TRACK 2: Partner Instrument OR Beethoven / Style-Matched Live Drums ---
        if (plan.inst2IsDrums) {
            if (isBeethoven || isClassical) {
                // Beethoven-inspired dramatic symphonic drumming:
                // Heroic fate-motif accents (short-short-short-LONG on beat 1/3), crisp snare rolls, climax crashes!
                bool fateBar = (bar % 2 == 0);
                // Deep thunderous bass drum / timpani-feel pulse
                tr2.notes.push_back({song.allocateNoteId(), barTick, 150, 9, 36, static_cast<uint8_t>(isClimax ? 118 : 106), false});
                tr2.notes.push_back({song.allocateNoteId(), barTick + tBeat * 2, 150, 9, 36, 102, false});
                if (fateBar) {
                    // Dramatic Beethoven 3-eighth pickup + accent (da-da-da-DUM!)
                    uint64_t pickupBase = barTick + tBeat * 2 + tBeat / 2;
                    tr2.notes.push_back({song.allocateNoteId(), pickupBase, 90, 9, 38, 86, false});
                    tr2.notes.push_back({song.allocateNoteId(), pickupBase + tBeat / 2, 90, 9, 38, 94, false});
                    tr2.notes.push_back({song.allocateNoteId(), pickupBase + tBeat, 90, 9, 38, 104, false});
                } else {
                    // Crisp orchestral march snare backbeat + rhythmic subdivisions
                    tr2.notes.push_back({song.allocateNoteId(), barTick + tBeat, 110, 9, 38, 96, false});
                    tr2.notes.push_back({song.allocateNoteId(), barTick + tBeat * 3, 110, 9, 38, 100, false});
                }
                // High-complexity 16th snare crescendo roll into cadence/next phrase!
                if (isCadenceBar && comp >= 0.4f) {
                    int rollHits = (comp >= 0.7f) ? 8 : 4;
                    uint64_t rollStep = (tBeat * 2) / static_cast<uint64_t>(rollHits);
                    for (int r = 0; r < rollHits; ++r) {
                        uint8_t rv = static_cast<uint8_t>(64 + (r * 54) / std::max(1, rollHits - 1));
                        tr2.notes.push_back({song.allocateNoteId(), barTick + tBeat * 2 + r * rollStep,
                                             std::max<uint64_t>(55, rollStep - 10), 9, 38, rv, false});
                    }
                }
                // Subtle ride/hi-hat articulation + dramatic crash cymbal on bar 1 & climax
                for (int b = 0; b < 4; ++b) {
                    tr2.notes.push_back({song.allocateNoteId(), barTick + b * tBeat, 85, 9, 42, static_cast<uint8_t>(b == 0 ? 78 : 62), false});
                    if (comp >= 0.55f) {
                        tr2.notes.push_back({song.allocateNoteId(), barTick + b * tBeat + tBeat / 2, 75, 9, 42, 54, false});
                    }
                }
                if (bar == 0 || (isClimax && bar == totalBars / 2)) {
                    tr2.notes.push_back({song.allocateNoteId(), barTick, 240, 9, 49, 102, false}); // Crash cymbal
                }
            } else if (isJazz) {
                for (int b = 0; b < 4; ++b) {
                    uint64_t bt = barTick + b * tBeat;
                    tr2.notes.push_back({song.allocateNoteId(), bt, 110, 9, 51, 80, false});
                    if (b == 1 || b == 3) {
                        tr2.notes.push_back({song.allocateNoteId(), bt + (tBeat * 2) / 3, 90, 9, 51, 68, false});
                        tr2.notes.push_back({song.allocateNoteId(), bt, 95, 9, 44, 72, false});
                        if (comp > 0.5f) tr2.notes.push_back({song.allocateNoteId(), bt + tBeat / 3, 80, 9, 38, 62, false});
                    }
                    if (b == 0) tr2.notes.push_back({song.allocateNoteId(), bt, 110, 9, 36, 86, false});
                }
            } else {
                for (int b = 0; b < 4; ++b) {
                    uint64_t bt = barTick + b * tBeat;
                    if (b == 0 || b == 2) tr2.notes.push_back({song.allocateNoteId(), bt, 120, 9, 36, 108, false});
                    if (b == 1 || b == 3) tr2.notes.push_back({song.allocateNoteId(), bt, 120, 9, 38, 100, false});
                    tr2.notes.push_back({song.allocateNoteId(), bt, 85, 9, 42, 76, false});
                    tr2.notes.push_back({song.allocateNoteId(), bt + tBeat / 2, 85, 9, 42, 66, false});
                }
            }
        } else {
            // Melodic Partner Instrument 2 (Bass / Cello / Strings / Guitar / Harpsichord / etc.)
            bool isBassRange = (plan.inst2Program >= 32 && plan.inst2Program <= 43);
            int baseOct = isBassRange ? 36 : 48;
            for (int b = 0; b < 4; ++b) {
                uint8_t np = scalePitch(baseOct + plan.keyRootPc + ch[b % ch.size()], 32, 72);
                uint64_t dur = (isBassRange || isJazz) ? (tBeat - 25) : (tBeat * 2 - 25);
                if (!isBassRange && !isJazz && (b % 2 == 1)) continue;
                tr2.notes.push_back({song.allocateNoteId(), barTick + b * tBeat, dur, tr2.channel, np,
                                     static_cast<uint8_t>(b == 0 ? 92 : 78), false});
            }
        }
    }

    // Optional local GGUF improvisation splice on Track 1 (preserving exact 2 instruments, key, scale & style!)
    bool usedLlm = false;
    if (useLocalLlm && ai.isModelLoaded()) {
        CompositionRequest llmReq;
        llmReq.prompt = prompt + " (live phrase #" + std::to_string(phraseIndex + 1) +
                        ", soloist: " + plan.inst1Name + ", complexity " + std::to_string(static_cast<int>(comp * 100)) + "%)";
        llmReq.genre = plan.style;
        llmReq.bpm = plan.bpm;
        llmReq.keyRootPc = plan.keyRootPc;
        llmReq.scale = plan.scale;
        llmReq.durationBars = totalBars;
        llmReq.gmPrograms = {plan.inst1Program};
        llmReq.chordProgression = plan.chordProgression;

        MidiSong llmSolo;
        std::string msg;
        if (composeSong(ai, llmReq, llmSolo, msg, usedLlm) && usedLlm && !llmSolo.tracks.empty() && llmSolo.tracks[0].notes.size() >= 6) {
            // Keep AI solo notes cleanly clamped to phrase duration & track 1's exact channel/program
            MidiTrack mergedSolo = tr1;
            if (!inst1IsKeyboard || !isClassical) mergedSolo.notes.clear();
            else {
                // Preserve left-hand classical Alberti bass (<60) and replace right-hand solo with LLM solo!
                mergedSolo.notes.erase(
                    std::remove_if(mergedSolo.notes.begin(), mergedSolo.notes.end(),
                                   [](const MidiNote& n) { return n.pitch >= 60; }),
                    mergedSolo.notes.end());
            }
            const uint64_t maxTicks = static_cast<uint64_t>(totalBars) * tBar;
            for (auto n : llmSolo.tracks[0].notes) {
                if (n.startTick >= maxTicks) continue;
                n.id = song.allocateNoteId();
                n.channel = tr1.channel;
                if (inst1IsKeyboard && isClassical && n.pitch < 60) n.pitch = static_cast<uint8_t>(std::min(90, n.pitch + 12));
                mergedSolo.notes.push_back(n);
            }
            std::sort(mergedSolo.notes.begin(), mergedSolo.notes.end(),
                      [](const MidiNote& a, const MidiNote& b) { return a.startTick < b.startTick; });
            tr1 = std::move(mergedSolo);
        }
    }

    song.tracks.push_back(std::move(tr1));
    song.tracks.push_back(std::move(tr2));
    outPhrase = std::move(song);
    statusMsg = "Live #" + std::to_string(phraseIndex + 1) + " | " + plan.style + " | " +
                plan.inst1Name + " + " + plan.inst2Name + (usedLlm ? " (Local AI)" : "");
    return true;
}

bool AiComposer::composeLiveJamPhrase(LibInferEngine& ai, const CompositionRequest& req,
                                      uint32_t phraseIndex, bool useLocalLlm,
                                      MidiSong& outPhrase, std::string& statusMsg) {
    LiveJamPlan plan = planLiveJamFromPrompt(ai, req.prompt, false);
    plan.bpm = req.bpm;
    plan.keyRootPc = req.keyRootPc;
    plan.scale = req.scale;
    return composeLiveJamDuoPhrase(ai, plan, req.prompt, req.melodyComplexity, phraseIndex, useLocalLlm,
                                   outPhrase, statusMsg, std::clamp(req.durationBars, 4, 8));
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
    std::string low = toLowerCopy(prompt);

    // Deterministic prompt hash for organic micro-variation across distinct prompts
    uint32_t ph = 2166136261u;
    for (char c : low) ph = (ph ^ static_cast<uint8_t>(c)) * 16777619u;
    auto hash01 = [&](uint32_t salt) -> float {
        uint32_t x = (ph ^ (salt * 2654435761u)) * 1664525u + 1013904223u;
        return static_cast<float>(x & 0xFFFFu) / 65535.0f;
    };

    outSynth = CustomSynthPreset{};
    outOpl = OplPatch{};
    outSynth.name = deriveCleanInstrumentName(prompt);
    outOpl.name = "OPL " + outSynth.name;

    if (low.find("8-bit") != std::string::npos || low.find("chiptune") != std::string::npos || low.find("arcade") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Pulse; outSynth.osc2Wave = OscWave::Square; outSynth.osc2Semitone = 12; outSynth.osc2Mix = 0.35f;
        outSynth.attackSec = 0.002f; outSynth.decaySec = 0.16f; outSynth.sustainLevel = 0.65f; outSynth.releaseSec = 0.08f;
        outSynth.filterCutoffHz = 7800.0f; outSynth.filterResonance = 0.15f;
        outOpl.mod = {2, 14, 15, 6, 4, 8, 6, 0, false, false, true, false};
        outOpl.car = {1, 0,  15, 4, 3, 8, 6, 0, false, false, true, false};
        outOpl.feedback = 5;
    } else if (low.find("bell") != std::string::npos || low.find("chime") != std::string::npos || low.find("celesta") != std::string::npos || low.find("crystal") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Sine; outSynth.osc2Wave = OscWave::Triangle; outSynth.osc2Semitone = 19; outSynth.osc2Mix = 0.42f; outSynth.osc2DetuneCents = 4.5f;
        outSynth.attackSec = 0.003f; outSynth.decaySec = 1.15f; outSynth.sustainLevel = 0.08f; outSynth.releaseSec = 1.10f;
        outSynth.filterCutoffHz = 6800.0f; outSynth.filterResonance = 0.18f; outSynth.lfoRateHz = 5.2f; outSynth.lfoPitchDepth = 0.03f;
        outOpl.mod = {7, 20, 15, 7, 11, 5, 0, 1, false, true, false, true};
        outOpl.car = {1, 0,  15, 4, 12, 4, 0, 0, false, false, false, true};
        outOpl.feedback = 1;
    } else if (low.find("bass") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Saw; outSynth.osc2Wave = OscWave::Square; outSynth.osc2Semitone = -12; outSynth.osc2Mix = 0.52f;
        outSynth.filterCutoffHz = 860.0f + hash01(1) * 420.0f; outSynth.filterResonance = 0.42f; outSynth.filterEnvAmount = 0.72f;
        outSynth.attackSec = 0.006f; outSynth.decaySec = 0.28f; outSynth.sustainLevel = 0.58f; outSynth.releaseSec = 0.16f;
        outOpl.mod = {1, 10, 15, 7, 5, 7, 1, 0, false, false, true, false};
        outOpl.car = {1, 0,  15, 5, 3, 7, 0, 0, false, false, true, false};
        outOpl.feedback = 6;
    } else if (low.find("organ") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Square; outSynth.osc2Wave = OscWave::Sine; outSynth.osc2Semitone = 12; outSynth.osc2Mix = 0.45f;
        outSynth.attackSec = 0.012f; outSynth.decaySec = 0.08f; outSynth.sustainLevel = 0.92f; outSynth.releaseSec = 0.10f;
        outSynth.filterCutoffHz = 3600.0f; outSynth.lfoRateHz = 5.8f; outSynth.lfoPitchDepth = 0.05f;
        outOpl.mod = {2, 16, 14, 2, 2, 7, 1, 0, false, true, true, false};
        outOpl.car = {1, 0,  14, 1, 1, 7, 1, 0, false, true, true, false};
        outOpl.additive = true; outOpl.feedback = 3;
    } else if (low.find("brass") != std::string::npos || low.find("horn") != std::string::npos || low.find("trumpet") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Saw; outSynth.osc2Wave = OscWave::Pulse; outSynth.osc2DetuneCents = 10.0f; outSynth.osc2Semitone = 0; outSynth.osc2Mix = 0.45f;
        outSynth.attackSec = 0.052f; outSynth.decaySec = 0.25f; outSynth.sustainLevel = 0.82f; outSynth.releaseSec = 0.22f;
        outSynth.filterCutoffHz = 2400.0f; outSynth.filterEnvAmount = 0.72f; outSynth.filterResonance = 0.24f;
        outOpl.mod = {1, 12, 10, 3, 3, 6, 2, 0, false, true, true, false};
        outOpl.car = {1, 0,  11, 2, 2, 6, 1, 0, false, false, true, false};
        outOpl.feedback = 6;
    } else if (low.find("string") != std::string::npos || low.find("violin") != std::string::npos || low.find("cello") != std::string::npos || low.find("choir") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Saw; outSynth.osc2Wave = OscWave::Triangle; outSynth.osc2DetuneCents = 13.0f; outSynth.osc2Mix = 0.48f;
        outSynth.attackSec = 0.20f; outSynth.decaySec = 0.35f; outSynth.sustainLevel = 0.86f; outSynth.releaseSec = 0.65f;
        outSynth.filterCutoffHz = 2850.0f; outSynth.lfoRateHz = 5.0f; outSynth.lfoPitchDepth = 0.10f;
        outOpl.mod = {1, 18, 6, 2, 2, 5, 2, 0, true, true, true, false};
        outOpl.car = {1, 0,  6, 2, 1, 5, 1, 0, false, true, true, false};
        outOpl.feedback = 5;
    } else if (low.find("flute") != std::string::npos || low.find("wind") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Sine; outSynth.osc2Wave = OscWave::Triangle; outSynth.osc2Mix = 0.25f;
        outSynth.attackSec = 0.055f; outSynth.decaySec = 0.20f; outSynth.sustainLevel = 0.85f; outSynth.releaseSec = 0.24f;
        outSynth.filterCutoffHz = 3600.0f; outSynth.lfoRateHz = 5.4f; outSynth.lfoPitchDepth = 0.08f;
        outOpl.mod = {3, 28, 10, 3, 2, 6, 0, 0, false, true, true, false};
        outOpl.car = {1, 0,  10, 2, 1, 6, 0, 0, true, true, true, false};
        outOpl.feedback = 2;
    } else if (low.find("guitar") != std::string::npos || low.find("harp") != std::string::npos || low.find("pluck") != std::string::npos || low.find("koto") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Triangle; outSynth.osc2Wave = OscWave::Pulse; outSynth.osc2Semitone = 12; outSynth.osc2Mix = 0.32f;
        outSynth.attackSec = 0.003f; outSynth.decaySec = 0.55f; outSynth.sustainLevel = 0.14f; outSynth.releaseSec = 0.35f;
        outSynth.filterCutoffHz = 3900.0f; outSynth.filterEnvAmount = 0.45f;
        outOpl.mod = {3, 16, 15, 8, 10, 7, 2, 1, false, false, false, true};
        outOpl.car = {1, 0,  15, 5, 10, 6, 1, 0, false, false, false, true};
        outOpl.feedback = 5;
    } else if (low.find("piano") != std::string::npos || low.find("rhodes") != std::string::npos || low.find("vintage") != std::string::npos || low.find("harpsichord") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Triangle; outSynth.osc2Wave = OscWave::Sine; outSynth.osc2Semitone = 12; outSynth.osc2Mix = 0.28f; outSynth.osc2DetuneCents = 2.5f;
        outSynth.attackSec = 0.004f; outSynth.decaySec = 0.80f; outSynth.sustainLevel = 0.26f; outSynth.releaseSec = 0.48f;
        outSynth.filterCutoffHz = 3400.0f + hash01(2) * 800.0f; outSynth.filterEnvAmount = 0.38f;
        outSynth.lfoRateHz = 4.2f; outSynth.lfoPitchDepth = 0.03f;
        outOpl.mod = {4, 24, 15, 6, 9, 5, 0, 1, false, true, false, true};
        outOpl.car = {1, 0,  15, 4, 7, 5, 0, 0, false, true, false, true};
        outOpl.feedback = 2;
    } else if (low.find("pad") != std::string::npos || low.find("dream") != std::string::npos || low.find("ambient") != std::string::npos) {
        outSynth.osc1Wave = OscWave::Saw; outSynth.osc2Wave = OscWave::Triangle; outSynth.osc2DetuneCents = 16.0f; outSynth.osc2Semitone = 12; outSynth.osc2Mix = 0.45f;
        outSynth.attackSec = 0.32f; outSynth.decaySec = 0.55f; outSynth.sustainLevel = 0.84f; outSynth.releaseSec = 0.95f;
        outSynth.filterCutoffHz = 2100.0f + hash01(3) * 900.0f; outSynth.filterResonance = 0.28f; outSynth.lfoRateHz = 1.4f; outSynth.lfoFilterDepth = 0.35f;
        outOpl.mod = {2, 18, 6, 2, 2, 4, 3, 0, true, true, true, false};
        outOpl.car = {1, 0,  6, 2, 1, 4, 0, 0, true, true, true, false};
        outOpl.feedback = 3;
    } else {
        outSynth.osc1Wave = OscWave::Saw; outSynth.osc2Wave = OscWave::Saw; outSynth.osc2DetuneCents = 12.0f + hash01(4) * 10.0f; outSynth.osc2Semitone = 12; outSynth.osc2Mix = 0.42f;
        outSynth.attackSec = 0.015f; outSynth.decaySec = 0.38f; outSynth.sustainLevel = 0.72f; outSynth.releaseSec = 0.42f;
        outSynth.filterCutoffHz = 3800.0f + hash01(5) * 2200.0f; outSynth.filterResonance = 0.34f; outSynth.lfoFilterDepth = 0.22f;
        outOpl.mod = {2, 16, 13, 4, 3, 5, 3, 0, true, true, true, false};
        outOpl.car = {1, 0,  13, 3, 2, 5, 2, 0, false, true, true, false};
        outOpl.feedback = 5;
    }

    // Use local chat/general GGUF LLM with strict JSON GBNF grammar (skip MIDI-token-only models which emit note numbers)
    if (ai.isModelLoaded() && !isMidiTokenSpecialistModel(ai.activeMeta())) {
        std::string sys =
            "You are a DSP synthesizer and Yamaha OPL3 patch designer. Output ONLY a single valid JSON object "
            "(no markdown, no explanation). osc1/osc2 integers: 0=Sine, 1=Triangle, 2=Saw, 3=Square, 4=Pulse, 5=Noise.\n"
            "Example output:\n"
            "{\"name\":\"Velvet Rhodes Bell\",\"osc1\":1,\"osc2\":0,\"osc2Mix\":0.32,\"detune\":4.5,\"attack\":0.005,"
            "\"decay\":0.75,\"sustain\":0.28,\"release\":0.45,\"cutoff\":3600,\"resonance\":0.15,"
            "\"opl_mod_mult\":4,\"opl_mod_tl\":22,\"opl_car_wave\":0,\"opl_fb\":2}";
        auto r = ai.generateSync(sys, "Design a unique playable instrument with a short creative name for: " + prompt,
                                 nullptr, /*enforceJsonGrammar=*/true, /*maxTokensOverride=*/256);
        std::string js = extractJsonObject(r.text);
        if (r.success && !js.empty()) {
            try {
                json j = json::parse(js);
                if (j.contains("name") && j["name"].is_string() && !j["name"].get<std::string>().empty()) {
                    outSynth.name = j["name"].get<std::string>().substr(0, 32);
                }
                outOpl.name = "OPL " + outSynth.name;
                outSynth.osc1Wave = static_cast<OscWave>(parseOscWaveJson(j, "osc1", static_cast<int>(outSynth.osc1Wave)));
                outSynth.osc2Wave = static_cast<OscWave>(parseOscWaveJson(j, "osc2", static_cast<int>(outSynth.osc2Wave)));
                outSynth.osc2Mix = std::clamp(jsonFloat(j, "osc2Mix", outSynth.osc2Mix), 0.0f, 1.0f);
                outSynth.osc2DetuneCents = std::clamp(jsonFloat(j, "detune", outSynth.osc2DetuneCents), -40.0f, 40.0f);
                outSynth.attackSec = std::clamp(jsonFloat(j, "attack", outSynth.attackSec), 0.002f, 2.0f);
                outSynth.decaySec = std::clamp(jsonFloat(j, "decay", outSynth.decaySec), 0.02f, 3.0f);
                outSynth.sustainLevel = std::clamp(jsonFloat(j, "sustain", outSynth.sustainLevel), 0.0f, 1.0f);
                outSynth.releaseSec = std::clamp(jsonFloat(j, "release", outSynth.releaseSec), 0.02f, 4.0f);
                outSynth.filterCutoffHz = std::clamp(jsonFloat(j, "cutoff", outSynth.filterCutoffHz), 120.0f, 15000.0f);
                outSynth.filterResonance = std::clamp(jsonFloat(j, "resonance", outSynth.filterResonance), 0.0f, 0.88f);
                outOpl.mod.mult = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_mod_mult", outOpl.mod.mult), 0, 15));
                outOpl.mod.tl = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_mod_tl", outOpl.mod.tl), 0, 63));
                outOpl.car.waveform = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_car_wave", outOpl.car.waveform), 0, 7));
                outOpl.feedback = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_fb", outOpl.feedback), 0, 7));
                usedLocalLlm = true;
                ai.setLastParseNote("Parsed AI instrument JSON successfully: " + outSynth.name);
                statusMsg = outSynth.name + " (AI GGUF — ready to play on piano!)";
                return true;
            } catch (const std::exception& ex) {
                ai.setLastParseNote(std::string("Instrument JSON parse warning: ") + ex.what());
            }
        } else {
            ai.setLastParseNote("LLM instrument output fallback: " + (r.error.empty() ? std::string("no JSON returned") : r.error));
        }
    }
    statusMsg = outSynth.name + " (ready to play on piano!)";
    return true;
}

} // namespace studio
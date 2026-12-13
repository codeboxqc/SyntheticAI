#include "composer/ai_composer.hpp"
#include "midi/midi_file.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <random>
#include <set>
#include <sstream>
#include <utility>

using json = nlohmann::json;

namespace studio {

std::string LiveJamPlan::summaryInstruments() const {
    if (instruments.empty()) return "None";
    std::string out;
    for (size_t i = 0; i < instruments.size(); ++i) {
        if (i > 0) out += " + ";
        out += instruments[i].name;
    }
    return out;
}

bool LiveJamPlan::hasDrums() const {
    for (const auto& inst : instruments) {
        if (inst.isDrums || inst.channel == 9) return true;
    }
    return false;
}

namespace {

uint32_t freshRandomSeed() {
    static std::atomic<uint32_t> sCounter{1};
    uint32_t c = sCounter.fetch_add(1, std::memory_order_relaxed);
    uint64_t ticks = static_cast<uint64_t>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count());
    std::random_device rd;
    uint32_t r = rd();
    uint32_t seed = r ^ static_cast<uint32_t>(ticks) ^ static_cast<uint32_t>(ticks >> 32) ^ (c * 2654435761u);
    return (seed == 0) ? 0x9E3779B9u : seed;
}

struct StyleAntiRepeatHistory {
    std::mutex mtx;
    std::deque<int> recentKeys;
    std::deque<int> recentGrooves;
    std::deque<std::string> recentProgs;
    std::deque<int> recentBpmBuckets;
    std::deque<int> recentInstArchetypes;
};

StyleAntiRepeatHistory& styleHistory() {
    static StyleAntiRepeatHistory sHist;
    return sHist;
}

std::string extractJsonObject(const std::string& text) {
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

struct InstrumentMatch {
    uint8_t prog = 0;
    bool isDrums = false;
    std::string label;
    SynthEngineType preferredEngine = SynthEngineType::FluidSynth;
    bool forceEngine = false;
};

const std::vector<InstrumentMatch>& instrumentKeywordTable() {
    static const std::vector<InstrumentMatch> kTable = {
        {0,   true,  "Live Drum Kit",            SynthEngineType::AdLibOPL,   false},
        {47,  false, "Orchestral Timpani",       SynthEngineType::FluidSynth, false},
        {6,   false, "Baroque Harpsichord",      SynthEngineType::FluidSynth, false},
        {4,   false, "Vintage Rhodes EP",        SynthEngineType::FluidSynth, false},
        {5,   false, "Crystal FM Electric Piano",SynthEngineType::AdLibOPL,   false},
        {0,   false, "Acoustic Grand Piano",     SynthEngineType::FluidSynth, false},
        {19,  false, "Cathedral Pipe Organ",     SynthEngineType::FluidSynth, false},
        {18,  false, "Rock Hammond Organ",       SynthEngineType::FluidSynth, false},
        {21,  false, "Accordion",                SynthEngineType::FluidSynth, false},
        {22,  false, "Blues Harmonica",          SynthEngineType::FluidSynth, false},
        {24,  false, "Nylon Acoustic Guitar",    SynthEngineType::FluidSynth, false},
        {25,  false, "12-String Steel Guitar",   SynthEngineType::FluidSynth, false},
        {26,  false, "Warm Jazz Guitar",         SynthEngineType::FluidSynth, false},
        {27,  false, "Clean Electric Guitar",    SynthEngineType::FluidSynth, false},
        {29,  false, "Overdriven Lead Guitar",   SynthEngineType::FluidSynth, false},
        {30,  false, "Distortion Rock Guitar",   SynthEngineType::FluidSynth, false},
        {32,  false, "Upright Acoustic Bass",    SynthEngineType::FluidSynth, false},
        {38,  false, "Analog Synth Bass",        SynthEngineType::CustomSynth,false},
        {36,  false, "Funk Slap Bass",           SynthEngineType::FluidSynth, false},
        {33,  false, "Electric Finger Bass",     SynthEngineType::FluidSynth, false},
        {40,  false, "Solo Violin",              SynthEngineType::FluidSynth, false},
        {41,  false, "Solo Viola",               SynthEngineType::FluidSynth, false},
        {42,  false, "Expressive Cello",         SynthEngineType::FluidSynth, false},
        {43,  false, "Orchestral Contrabass",    SynthEngineType::FluidSynth, false},
        {46,  false, "Concert Harp",             SynthEngineType::FluidSynth, false},
        {48,  false, "Symphonic Strings",        SynthEngineType::FluidSynth, false},
        {52,  false, "Ethereal Choir Aahs",      SynthEngineType::FluidSynth, false},
        {56,  false, "Concert Trumpet",          SynthEngineType::FluidSynth, false},
        {57,  false, "Trombone",                 SynthEngineType::FluidSynth, false},
        {60,  false, "Heroic French Horn",       SynthEngineType::FluidSynth, false},
        {61,  false, "Brass Section",            SynthEngineType::FluidSynth, false},
        {65,  false, "Alto Saxophone",           SynthEngineType::FluidSynth, false},
        {66,  false, "Tenor Saxophone",          SynthEngineType::FluidSynth, false},
        {68,  false, "Orchestral Oboe",          SynthEngineType::FluidSynth, false},
        {71,  false, "Clarinet",                 SynthEngineType::FluidSynth, false},
        {73,  false, "Concert Flute",            SynthEngineType::FluidSynth, false},
        {75,  false, "Pan Flute",                SynthEngineType::FluidSynth, false},
        {77,  false, "Shakuhachi Flute",         SynthEngineType::FluidSynth, false},
        {80,  false, "Retro Square Synth Lead",  SynthEngineType::AdLibOPL,   true},
        {81,  false, "Neon Sawtooth Synth Lead", SynthEngineType::CustomSynth,true},
        {89,  false, "Warm Analog Synth Pad",    SynthEngineType::CustomSynth,true},
        {98,  false, "Crystal Shimmer Bell",     SynthEngineType::CustomSynth,false},
        {104, false, "Sitar",                    SynthEngineType::FluidSynth, false},
        {105, false, "Western Banjo",            SynthEngineType::FluidSynth, false},
        {107, false, "Japanese Koto",            SynthEngineType::FluidSynth, false},
        {108, false, "Kalimba",                  SynthEngineType::FluidSynth, false},
        {14,  false, "Tubular Bells",            SynthEngineType::FluidSynth, false},
        {12,  false, "Wooden Marimba",           SynthEngineType::FluidSynth, false},
        {11,  false, "Jazz Vibraphone",          SynthEngineType::FluidSynth, false},
        {10,  false, "Music Box",                SynthEngineType::FluidSynth, false},
        {8,   false, "Celesta",                  SynthEngineType::FluidSynth, false}
    };
    return kTable;
}

std::vector<InstrumentMatch> extractAllInstrumentsFromPrompt(const std::string& textLow) {
    struct Pattern { const char* kw; size_t tableIdx; };
    static constexpr Pattern kPatterns[] = {
        {"drum", 0}, {"percussion", 0}, {"beat", 0},
        {"timpani", 1}, {"harpsichord", 2},
        {"rhodes", 3}, {"electric piano", 3}, {"fm piano", 4},
        {"grand piano", 5}, {"piano", 5},
        {"pipe organ", 6}, {"hammond", 7}, {"organ", 7},
        {"accordion", 8}, {"harmonica", 9},
        {"nylon guitar", 10}, {"classical guitar", 10},
        {"12-string", 11}, {"acoustic guitar", 11}, {"steel guitar", 11},
        {"jazz guitar", 12}, {"clean guitar", 13},
        {"electric guitar", 14}, {"lead guitar", 14}, {"overdrive", 14},
        {"distortion guitar", 15}, {"metal guitar", 15},
        {"guitar", 11},
        {"upright bass", 16}, {"acoustic bass", 16},
        {"synth bass", 17}, {"sub bass", 17},
        {"slap bass", 18}, {"bass", 19},
        {"violin", 20}, {"fiddle", 20}, {"viola", 21},
        {"cello", 22}, {"contrabass", 23},
        {"harp", 24}, {"strings", 25}, {"string", 25},
        {"choir", 26}, {"vocal", 26},
        {"trumpet", 27}, {"trombone", 28}, {"french horn", 29}, {"horn", 29}, {"brass", 30},
        {"tenor sax", 32}, {"alto sax", 31}, {"sax", 31},
        {"oboe", 33}, {"clarinet", 34},
        {"shakuhachi", 37}, {"pan flute", 36}, {"flute", 35},
        {"8-bit", 38}, {"chiptune", 38}, {"adlib", 38},
        {"synth lead", 39}, {"supersaw", 39}, {"lead", 39},
        {"pad", 40}, {"synth", 39},
        {"crystal", 41}, {"sitar", 42}, {"banjo", 43},
        {"koto", 44}, {"kalimba", 45},
        {"bell", 46}, {"marimba", 47}, {"vibraphone", 48},
        {"music box", 49}, {"celesta", 50}
    };

    struct Hit { size_t pos; InstrumentMatch inst; };
    std::vector<Hit> hits;
    const auto& tbl = instrumentKeywordTable();
    std::set<int> usedKey; // (isDrums ? 1000 : prog)

    for (const auto& pat : kPatterns) {
        size_t p = textLow.find(pat.kw);
        if (p == std::string::npos) continue;
        // Skip "guitar" if already matched "electric guitar"/"acoustic guitar", or "piano" if "electric piano", etc.
        const auto& cand = tbl[pat.tableIdx];
        int key = cand.isDrums ? 1000 : static_cast<int>(cand.prog);
        if (pat.tableIdx == 11 && (usedKey.count(24) || usedKey.count(26) || usedKey.count(27) || usedKey.count(29) || usedKey.count(30))) continue;
        if (pat.tableIdx == 5 && (usedKey.count(4) || usedKey.count(5))) continue;
        if (pat.tableIdx == 19 && (usedKey.count(32) || usedKey.count(38) || usedKey.count(36))) continue;
        if (pat.tableIdx == 35 && (usedKey.count(75) || usedKey.count(77))) continue;
        if (usedKey.count(key)) continue;
        usedKey.insert(key);
        hits.push_back({p, cand});
    }

    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.pos < b.pos; });
    std::vector<InstrumentMatch> out;
    out.reserve(hits.size());
    for (const auto& h : hits) out.push_back(h.inst);
    return out;
}

// Parses explicit requested instrument count from prompt (e.g. "use 3 instruments", "5 instrument", "10 instruments", "trio", "quintet")
int parseExplicitInstrumentCount(const std::string& low) {
    // Check explicit digits before "instrument" / "instruments" / "inst" / "tracks" / "players"
    std::istringstream iss(low);
    std::vector<std::string> toks;
    std::string w;
    while (iss >> w) {
        while (!w.empty() && std::ispunct(static_cast<unsigned char>(w.back()))) w.pop_back();
        while (!w.empty() && std::ispunct(static_cast<unsigned char>(w.front()))) w.erase(w.begin());
        if (!w.empty()) toks.push_back(w);
    }

    auto wordToNum = [](const std::string& s) -> int {
        if (!s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); })) {
            return std::clamp(std::atoi(s.c_str()), 1, 15);
        }
        static const std::pair<const char*, int> kWords[] = {
            {"one", 1}, {"two", 2}, {"three", 3}, {"four", 4}, {"five", 5},
            {"six", 6}, {"seven", 7}, {"eight", 8}, {"nine", 9}, {"ten", 10},
            {"eleven", 11}, {"twelve", 12}
        };
        for (const auto& kv : kWords) if (s == kv.first) return kv.second;
        return 0;
    };

    for (size_t i = 0; i < toks.size(); ++i) {
        if (toks[i].rfind("instrument", 0) == 0 || toks[i].rfind("intru", 0) == 0 ||
            toks[i].rfind("track", 0) == 0 || toks[i].rfind("player", 0) == 0 ||
            toks[i].rfind("piece", 0) == 0) {
            if (i > 0) {
                int n = wordToNum(toks[i - 1]);
                if (n > 0) return std::clamp(n, 1, 15);
            }
            if (i >= 2) {
                int n = wordToNum(toks[i - 2]);
                if (n > 0) return std::clamp(n, 1, 15);
            }
        }
        if (toks[i] == "solo" || toks[i] == "only") {
            if (low.find("piano solo") == std::string::npos || low.find("solo piano") != std::string::npos || low.find("only") != std::string::npos) {
                if (low.find("plus") == std::string::npos && low.find("+") == std::string::npos && low.find(" and ") == std::string::npos && low.find(" with ") == std::string::npos)
                    return 1;
            }
        }
        if (toks[i] == "duo" || toks[i] == "duet") return 2;
        if (toks[i] == "trio") return 3;
        if (toks[i] == "quartet") return 4;
        if (toks[i] == "quintet") return 5;
        if (toks[i] == "sextet") return 6;
        if (toks[i] == "octet") return 8;
    }
    return 0;
}

double parseExplicitBpm(const std::string& low) {
    size_t pos = low.find("bpm");
    if (pos != std::string::npos && pos > 0) {
        size_t i = pos;
        while (i > 0 && low[i - 1] == ' ') --i;
        size_t end = i;
        while (i > 0 && (std::isdigit(static_cast<unsigned char>(low[i - 1])) || low[i - 1] == '.')) --i;
        if (end > i) {
            double v = std::atof(low.substr(i, end - i).c_str());
            if (v >= 40.0 && v <= 240.0) return v;
        }
    }
    return 0.0;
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
        if (r == "I"   || r == "Imaj7") return {0, 4, 7, 11};
        if (r == "i"   || r == "im7")   return {0, 3, 7, 10};
        if (r == "ii"  || r == "ii7")   return {2, 5, 9, 12};
        if (r == "iio" || r == "iidim") return {2, 5, 8};
        if (r == "II"  || r == "II7")   return {2, 6, 9};
        if (r == "III" || r == "bIII")  return {3, 7, 10};
        if (r == "iii" || r == "iii7")  return {4, 7, 11};
        if (r == "IV"  || r == "IVmaj7")return {5, 9, 12};
        if (r == "iv"  || r == "iv7")   return {5, 8, 12};
        if (r == "V"   || r == "V7")    return {7, 11, 14};
        if (r == "v"   || r == "vm7")   return {7, 10, 14};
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

// Rich, style-diverse music-theory song generator with 8 distinct accompaniment grooves & fresh random variation
MidiSong buildTheorySong(const CompositionRequest& req, uint32_t extraSeed = 0) {
    MidiSong song;
    song.title = req.genre + " — " + req.mood;
    song.ppq = 480;
    song.tempoMap = {{0, TempoEvent::bpmToUspq(req.bpm)}};
    song.timeSigs = {{0, req.timeSigNum, req.timeSigDen}};
    bool isMin = (req.scale.find("minor") != std::string::npos || req.scale == "dorian" ||
                  req.scale.find("japanese") != std::string::npos);
    song.keySigs = {{0, 0, isMin}};

    const uint64_t ticksPerBeat = song.ppq;
    const uint64_t ticksPerBar = ticksPerBeat * req.timeSigNum;
    const int totalBars = std::clamp(req.durationBars, 4, 480);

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

    std::string gLow = toLowerCopy(req.genre + " " + req.prompt);
    bool isJazz    = gLow.find("jazz") != std::string::npos || gLow.find("blues") != std::string::npos || gLow.find("cafe") != std::string::npos;
    bool isDisco   = gLow.find("disco") != std::string::npos || gLow.find("funk") != std::string::npos;
    bool isRock    = gLow.find("rock") != std::string::npos || gLow.find("metal") != std::string::npos || gLow.find("hotel california") != std::string::npos;
    bool isWestern = gLow.find("western") != std::string::npos || gLow.find("country") != std::string::npos;
    bool isGame    = gLow.find("game") != std::string::npos || gLow.find("8-bit") != std::string::npos || gLow.find("chiptune") != std::string::npos;
    bool isSynth   = gLow.find("synth") != std::string::npos || gLow.find("cyber") != std::string::npos || gLow.find("electronic") != std::string::npos;

    uint8_t defProgs[8] = {0, 48, 33, 73, 89, 25, 11, 0};
    if (isJazz)         { defProgs[0]=65; defProgs[1]=4;  defProgs[2]=32; defProgs[3]=56; defProgs[4]=49; defProgs[5]=26; defProgs[6]=11; }
    else if (isDisco)   { defProgs[0]=81; defProgs[1]=48; defProgs[2]=38; defProgs[3]=62; defProgs[4]=50; defProgs[5]=27; defProgs[6]=5;  }
    else if (isRock)    { defProgs[0]=29; defProgs[1]=25; defProgs[2]=33; defProgs[3]=30; defProgs[4]=18; defProgs[5]=27; defProgs[6]=48; }
    else if (isWestern) { defProgs[0]=22; defProgs[1]=25; defProgs[2]=32; defProgs[3]=105;defProgs[4]=40; defProgs[5]=24; defProgs[6]=46; }
    else if (isGame)    { defProgs[0]=80; defProgs[1]=81; defProgs[2]=38; defProgs[3]=82; defProgs[4]=88; defProgs[5]=7;  defProgs[6]=98; }
    else if (isSynth)   { defProgs[0]=81; defProgs[1]=89; defProgs[2]=38; defProgs[3]=80; defProgs[4]=50; defProgs[5]=5;  defProgs[6]=98; }

    for (size_t i = 0; i < std::min<size_t>(req.gmPrograms.size(), 7); ++i) {
        defProgs[i] = req.gmPrograms[i];
    }

    auto engineForSlot = [&](size_t idx, bool drums) -> SynthEngineType {
        if (idx < req.trackEngines.size()) return req.trackEngines[idx];
        if (drums) return SynthEngineType::AdLibOPL;
        if (isGame) return SynthEngineType::AdLibOPL;
        if (isSynth && (idx == 0 || idx == 2 || idx == 4)) return SynthEngineType::CustomSynth;
        return SynthEngineType::FluidSynth;
    };

    auto makeTrack = [&](const std::string& role, uint8_t ch, uint8_t prog, float vol, SynthEngineType eng) {
        MidiTrack tr;
        tr.name = role + " (" + std::string(gmInstrumentNames()[prog & 0x7F]) + ")";
        tr.channel = ch;
        tr.program = prog;
        tr.volume = vol;
        tr.engine = eng;
        return tr;
    };

    MidiTrack lead    = makeTrack("Lead Melody",     0, defProgs[0], 0.93f, engineForSlot(0, false));
    MidiTrack harm    = makeTrack("Harmony / Arp",   1, defProgs[1], 0.70f, engineForSlot(1, false));
    MidiTrack bass    = makeTrack("Bassline",        2, defProgs[2], 0.85f, engineForSlot(2, false));
    MidiTrack counter = makeTrack("Counter / Solo",  3, defProgs[3], 0.66f, engineForSlot(3, false));
    MidiTrack pad     = makeTrack("Atmosphere Pad",  4, defProgs[4], 0.56f, engineForSlot(4, false));
    MidiTrack comp    = makeTrack("Rhythm Comp",     5, defProgs[5], 0.65f, engineForSlot(5, false));
    MidiTrack sparkle = makeTrack("Crystal Accent",  6, defProgs[6], 0.58f, engineForSlot(6, false));

    MidiTrack drums;
    drums.name = "Drums (GM Ch 10)";
    drums.channel = 9;
    drums.program = 0;
    drums.engine = engineForSlot(7, true);
    drums.volume = 0.78f;

    uint32_t baseSeed = (req.variationSeed != 0 ? req.variationSeed : 2166136261u) ^ extraSeed;
    for (char c : req.prompt) baseSeed = (baseSeed ^ static_cast<uint8_t>(c)) * 16777619u;
    uint32_t h = (baseSeed == 0) ? 0xA5A5F00Du : baseSeed;
    auto nextRand = [&]() -> uint32_t { h = h * 1664525u + 1013904223u; return h; };

    const int groove = ((req.grooveStyle % 8) + 8) % 8;
    const bool soloPianoArrangement = (req.numInstruments == 1 && !req.includeDrums && defProgs[0] <= 7);

    int registerShift = (static_cast<int>(nextRand() % 3) - 1) * 12; // -12, 0, or +12 semitone colour
    if (registerShift < 0) registerShift = 0; // keep lead clear above accompaniment
    int prevMelodyPitch = 62 + req.keyRootPc + (registerShift > 0 ? 7 : 5);

    for (int bar = 0; bar < totalBars; ++bar) {
        const auto& ch = chords[bar % chords.size()];
        uint64_t barTick = static_cast<uint64_t>(bar) * ticksPerBar;

        std::string curSec = "Main";
        for (const auto& s : song.sections) {
            if (barTick >= s.startTick && barTick < s.endTick) { curSec = s.name; break; }
        }
        bool highEnergy = (curSec == "Chorus");
        bool sparse = (curSec == "Intro" || curSec == "Outro");

        // If solo piano (1 instrument), weave expressive left-hand accompaniment directly onto Track 0!
        MidiTrack& accTarget = soloPianoArrangement ? lead : harm;
        uint8_t accChan = soloPianoArrangement ? 0 : 1;

        if (soloPianoArrangement || req.numInstruments >= 2) {
            if (groove == 0 || groove == 6) {
                // Flowing anime / romantic broken-chord 8th-note arpeggio wave (root - 5th - 8ve - 10th - 5th...)
                int patternSteps = req.timeSigNum * 2;
                uint64_t st = ticksPerBar / static_cast<uint64_t>(patternSteps);
                int rootBase = 48 + req.keyRootPc + (ch[0] % 12);
                while (rootBase > 57) rootBase -= 12;
                int thirdIv = (ch.size() > 1) ? (ch[1] - ch[0]) : (isMin ? 3 : 4);
                int notesWave[8] = {
                    rootBase, rootBase + 7, rootBase + 12, rootBase + 12 + thirdIv,
                    rootBase + 7, rootBase + 12, rootBase + 7, rootBase + 12 + thirdIv
                };
                for (int s = 0; s < patternSteps; ++s) {
                    if (sparse && s % 2 == 1) continue;
                    uint8_t p = static_cast<uint8_t>(std::clamp(notesWave[s % 8], 36, 72));
                    accTarget.notes.push_back({song.allocateNoteId(), barTick + s * st,
                                               soloPianoArrangement ? (st * 2 - 20) : (st - 15),
                                               accChan, p, static_cast<uint8_t>((s == 0 ? 78 : 60) + (highEnergy ? 8 : 0)), false});
                }
            } else if (groove == 1) {
                // Nocturne / Cinema 16th-note gentle ripple arpeggio
                int patternSteps = req.timeSigNum * (sparse ? 2 : 4);
                uint64_t st = ticksPerBar / static_cast<uint64_t>(patternSteps);
                for (int s = 0; s < patternSteps; ++s) {
                    int deg = ch[s % ch.size()] + ((s / static_cast<int>(ch.size())) % 2) * 12;
                    uint8_t p = static_cast<uint8_t>(std::clamp(45 + req.keyRootPc + deg, 36, 71));
                    accTarget.notes.push_back({song.allocateNoteId(), barTick + s * st, st + st / 2,
                                               accChan, p, static_cast<uint8_t>(54 + (s % 4 == 0 ? 16 : 0)), false});
                }
            } else if (groove == 2 || groove == 5) {
                // Rhythmic pulsing ostinato chords (syncopated anime / rock / synthwave push)
                for (int b = 0; b < req.timeSigNum; ++b) {
                    uint64_t bt = barTick + static_cast<uint64_t>(b) * ticksPerBeat;
                    for (size_t ci = 0; ci < std::min<size_t>(3, ch.size()); ++ci) {
                        uint8_t p = static_cast<uint8_t>(std::clamp(48 + req.keyRootPc + ch[ci], 38, 72));
                        accTarget.notes.push_back({song.allocateNoteId(), bt, ticksPerBeat - 35,
                                                   accChan, p, static_cast<uint8_t>(b == 0 ? 82 : 66), false});
                    }
                }
            } else {
                // Lush sustained / staggered harp-like chord bloom
                for (size_t ci = 0; ci < ch.size(); ++ci) {
                    uint8_t p = static_cast<uint8_t>(std::clamp(48 + req.keyRootPc + ch[ci], 36, 74));
                    uint64_t offset = (groove == 3 || sparse) ? (ci * (ticksPerBeat / 3)) : 0;
                    uint64_t dur = (ticksPerBar > offset + 25) ? (ticksPerBar - offset - 25) : ticksPerBeat;
                    accTarget.notes.push_back({song.allocateNoteId(), barTick + offset, dur, accChan, p,
                                               static_cast<uint8_t>(highEnergy ? 84 : 66), false});
                }
            }
        }

        // Bassline
        if (req.includeBassline && req.numInstruments >= 3 && !sparse) {
            uint8_t rootBass = static_cast<uint8_t>(std::clamp(36 + req.keyRootPc + (ch[0] % 12), 28, 52));
            uint8_t fifthBass = static_cast<uint8_t>(std::clamp(rootBass + 7, 35, 59));
            if (isJazz || groove == 4) {
                for (int b = 0; b < req.timeSigNum; ++b) {
                    int deg = (b == 0) ? 0 : (b == 1 ? 3 : (b == 2 ? 7 : ((nextRand() % 2 == 0) ? 10 : -2)));
                    uint8_t bp = MusicTheory::snapPitchToScale(
                        static_cast<uint8_t>(std::clamp(static_cast<int>(rootBass) + deg, 28, 56)), req.keyRootPc, req.scale);
                    bass.notes.push_back({song.allocateNoteId(), barTick + static_cast<uint64_t>(b) * ticksPerBeat,
                                          ticksPerBeat - 30, 2, bp, 92, false});
                }
            } else if (isDisco || isSynth || groove == 5) {
                for (int s = 0; s < req.timeSigNum * 2; ++s) {
                    uint8_t bp = (s % 2 == 0) ? rootBass : static_cast<uint8_t>(std::min(60, rootBass + 12));
                    bass.notes.push_back({song.allocateNoteId(), barTick + static_cast<uint64_t>(s) * (ticksPerBeat / 2),
                                          ticksPerBeat / 2 - 20, 2, bp, static_cast<uint8_t>(s % 2 == 0 ? 102 : 86), false});
                }
            } else {
                bass.notes.push_back({song.allocateNoteId(), barTick, ticksPerBeat * 2 - 25, 2, rootBass, 94, false});
                if (req.timeSigNum >= 4) {
                    uint64_t syncOff = (groove == 3) ? (ticksPerBeat * 2 + ticksPerBeat / 2) : (ticksPerBeat * 2);
                    bass.notes.push_back({song.allocateNoteId(), barTick + syncOff, ticksPerBeat - 25, 2, fifthBass, 84, false});
                    bass.notes.push_back({song.allocateNoteId(), barTick + ticksPerBeat * 3, ticksPerBeat - 25, 2, rootBass, 88, false});
                }
            }
        }

        if (req.numInstruments >= 4 && !sparse) {
            for (int b = 0; b < req.timeSigNum; ++b) {
                if ((b + groove) % 2 == 0 || highEnergy) {
                    uint8_t ap = static_cast<uint8_t>(std::clamp(60 + req.keyRootPc + ch[(b + bar) % ch.size()], 50, 84));
                    counter.notes.push_back({song.allocateNoteId(),
                                             barTick + static_cast<uint64_t>(b) * ticksPerBeat + ticksPerBeat / 2,
                                             ticksPerBeat / 2 - 15, 3, ap, 74, false});
                }
            }
        }
        if (req.numInstruments >= 5) {
            uint8_t padRoot = static_cast<uint8_t>(std::clamp(48 + req.keyRootPc + ch[0], 40, 72));
            uint8_t padFifth = static_cast<uint8_t>(std::clamp(padRoot + 7, 45, 79));
            pad.notes.push_back({song.allocateNoteId(), barTick, ticksPerBar - 20, 4, padRoot, 60, false});
            pad.notes.push_back({song.allocateNoteId(), barTick, ticksPerBar - 20, 4, padFifth, 54, false});
        }
        if (req.numInstruments >= 6 && !sparse) {
            for (int b = 0; b < req.timeSigNum; ++b) {
                if (b % 2 == 1 || isDisco || isRock) {
                    uint8_t cp = static_cast<uint8_t>(std::clamp(52 + req.keyRootPc + ch[b % ch.size()], 44, 76));
                    comp.notes.push_back({song.allocateNoteId(),
                                          barTick + static_cast<uint64_t>(b) * ticksPerBeat + (isJazz ? ticksPerBeat * 2 / 3 : 0),
                                          ticksPerBeat / 2, 5, cp, 76, false});
                }
            }
        }
        if (req.numInstruments >= 7 && (highEnergy || bar % 2 == 0)) {
            uint8_t sp = static_cast<uint8_t>(std::clamp(72 + req.keyRootPc + ch[ch.size() - 1], 64, 96));
            sparkle.notes.push_back({song.allocateNoteId(), barTick, ticksPerBeat * 2, 6, sp, 70, false});
        }

        // Expressive Melodic Contour — varies rhythm motif (quarters, syncopated dotted-8th, triplet/16th runs) per groove & seed!
        int subdiv = (req.melodyComplexity > 0.72f || (highEnergy && groove % 2 == 1)) ? 4
                   : ((req.melodyComplexity > 0.38f || highEnergy) ? 2 : 1);
        int steps = req.timeSigNum * subdiv;
        uint64_t stepTicks = ticksPerBar / static_cast<uint64_t>(steps);
        int contourDir = ((bar + groove + static_cast<int>(nextRand() % 3)) % 2 == 0) ? 1 : -1;

        for (int s = 0; s < steps; ++s) {
            if (sparse && (s % subdiv != 0)) continue;
            // End-of-phrase cadence breathing on bar 3 / 7
            if ((bar % 4 == 3) && s >= (steps * 3) / 4) continue;
            uint32_t restChance = (subdiv >= 4) ? (highEnergy ? 38u : 52u) : (highEnergy ? 16u : 28u);
            if (s > 0 && (nextRand() % 100) < restChance) continue;

            int targetPitch = prevMelodyPitch;
            if (s == 0 || s == steps / 2) {
                int ct = ch[nextRand() % ch.size()];
                targetPitch = 60 + req.keyRootPc + ct + (highEnergy ? 12 : 12 * (groove % 2));
                while (targetPitch - prevMelodyPitch > 8) targetPitch -= 12;
                while (prevMelodyPitch - targetPitch > 8) targetPitch += 12;
            } else {
                int leap = (nextRand() % 7 == 0) ? (contourDir * 4) : (static_cast<int>(nextRand() % 5) - 2);
                targetPitch = MusicTheory::snapPitchToScale(
                    static_cast<uint8_t>(std::clamp(prevMelodyPitch + leap * 2, 58, 91)),
                    req.keyRootPc, req.scale);
            }
            targetPitch = MusicTheory::snapPitchToScale(
                static_cast<uint8_t>(std::clamp(targetPitch, 58, 91)), req.keyRootPc, req.scale);
            prevMelodyPitch = targetPitch;

            uint64_t durMult = (s + 1 < steps && (nextRand() % 3 == 0)) ? 2ULL : 1ULL;
            uint64_t dur = std::max<uint64_t>(110, std::min<uint64_t>(ticksPerBeat * 2, stepTicks * durMult - 15));
            uint8_t vel = static_cast<uint8_t>(std::clamp<int>((s % subdiv == 0 ? 102 : 84) + (highEnergy ? 12 : 0) +
                                                               static_cast<int>(nextRand() % 11) - 5, 52, 124));
            lead.notes.push_back({song.allocateNoteId(), barTick + static_cast<uint64_t>(s) * stepTicks,
                                  dur, 0, static_cast<uint8_t>(targetPitch), vel, false});
            if (durMult == 2ULL) ++s;
        }

        // Drums
        if (req.includeDrums && curSec != "Intro") {
            for (int b = 0; b < req.timeSigNum; ++b) {
                uint64_t bt = barTick + static_cast<uint64_t>(b) * ticksPerBeat;
                if (isDisco || b == 0 || (highEnergy && b == 2) || (groove == 5 && b == 2))
                    drums.notes.push_back({song.allocateNoteId(), bt, 120, 9, 36, static_cast<uint8_t>(isDisco ? 112 : 102), false});
                if (!isJazz && (b == 1 || b == 3))
                    drums.notes.push_back({song.allocateNoteId(), bt, 120, 9, 38, 95, false});
                if (isJazz || groove == 4) {
                    drums.notes.push_back({song.allocateNoteId(), bt, 110, 9, 51, 76, false});
                    if (b == 1 || b == 3) {
                        drums.notes.push_back({song.allocateNoteId(), bt + (ticksPerBeat * 2) / 3, 90, 9, 51, 64, false});
                        drums.notes.push_back({song.allocateNoteId(), bt, 90, 9, 38, 56, false});
                    }
                } else {
                    drums.notes.push_back({song.allocateNoteId(), bt, 90, 9, 42, 72, false});
                    if (highEnergy || groove % 2 == 1) {
                        drums.notes.push_back({song.allocateNoteId(), bt + ticksPerBeat / 2, 90, 9,
                                               static_cast<uint8_t>(isDisco ? 46 : 42), 64, false});
                    }
                }
            }
            if (highEnergy && bar % 4 == 0) {
                drums.notes.push_back({song.allocateNoteId(), barTick, 240, 9, 49, 98, false});
            }
        }
    }

    std::sort(lead.notes.begin(), lead.notes.end(), [](const MidiNote& a, const MidiNote& b) { return a.startTick < b.startTick; });
    song.tracks.push_back(std::move(lead));
    if (!soloPianoArrangement && req.numInstruments >= 2 && !harm.notes.empty()) song.tracks.push_back(std::move(harm));
    if (req.includeBassline && req.numInstruments >= 3 && !bass.notes.empty()) song.tracks.push_back(std::move(bass));
    if (req.numInstruments >= 4 && !counter.notes.empty()) song.tracks.push_back(std::move(counter));
    if (req.numInstruments >= 5 && !pad.notes.empty()) song.tracks.push_back(std::move(pad));
    if (req.numInstruments >= 6 && !comp.notes.empty()) song.tracks.push_back(std::move(comp));
    if (req.numInstruments >= 7 && !sparkle.notes.empty()) song.tracks.push_back(std::move(sparkle));
    if (req.includeDrums && !drums.notes.empty()) song.tracks.push_back(std::move(drums));
    return song;
}

// Native parser for slseanwu/MIDI-LLM_Llama-3.2-1B (AMT 55k multi-instrument tokens: time 0..9999, dur 10000..10999, note 11000..27511)
bool parseAmtMidiLlmTokens(const std::string& rawText, const CompositionRequest& req, MidiSong& outSong) {
    // Extract integers from <|midi_token_N|> / <midi_N> / raw integers >= 128256 or triplets
    std::vector<int> amtIds;
    for (size_t i = 0; i < rawText.size(); ++i) {
        bool tagged = false;
        if (rawText[i] == '<') {
            size_t close = rawText.find('>', i + 1);
            if (close != std::string::npos && close - i < 40) {
                std::string tag = toLowerCopy(rawText.substr(i + 1, close - i - 1));
                if (tag.find("midi") != std::string::npos || tag.find("amt") != std::string::npos || tag.find("tok") != std::string::npos) {
                    size_t d = 0;
                    while (d < tag.size() && !std::isdigit(static_cast<unsigned char>(tag[d]))) ++d;
                    if (d < tag.size()) {
                        long val = std::strtol(tag.c_str() + d, nullptr, 10);
                        if (val >= 128256 && val < 183286) val -= 128256;
                        if (val >= 0 && val < 55030) {
                            amtIds.push_back(static_cast<int>(val % 27512));
                            tagged = true;
                        }
                    }
                }
                if (tagged) { i = close; continue; }
            }
        }
    }
    if (amtIds.size() < 6) return false;

    struct DecodedNote { double onsetSec; double durSec; int instr; int pitch; };
    std::vector<DecodedNote> notes;
    int curTime = -1, curDur = -1;
    for (int id : amtIds) {
        if (id >= 0 && id < 10000) {
            curTime = id;
        } else if (id >= 10000 && id < 11000) {
            curDur = id - 10000;
        } else if (id >= 11000 && id < 27512) {
            int noteVal = id - 11000;
            int instr = noteVal / 128; // 0..127 = GM program, 128 = Drums
            int pitch = noteVal % 128;
            if (curTime >= 0 && pitch >= 21 && pitch <= 108) {
                double onset = curTime * 0.01;
                double dur = std::clamp((curDur > 0 ? curDur : 25) * 0.01, 0.06, 6.0);
                notes.push_back({onset, dur, instr, pitch});
            }
        }
    }
    if (notes.size() < 3) return false;

    double firstOnset = notes.front().onsetSec;
    MidiSong song;
    song.title = req.genre + " (MIDI-LLM)";
    song.ppq = 480;
    song.tempoMap = {{0, TempoEvent::bpmToUspq(req.bpm)}};
    song.timeSigs = {{0, req.timeSigNum, req.timeSigDen}};
    song.keySigs = {{0, 0, req.scale.find("minor") != std::string::npos}};

    const double beatsPerSec = std::max(40.0, req.bpm) / 60.0;
    std::map<int, MidiTrack> tracksByInstr;
    uint8_t nextFreeChan = 0;

    for (const auto& dn : notes) {
        double relSec = std::max(0.0, dn.onsetSec - firstOnset);
        uint64_t startTick = static_cast<uint64_t>(std::llround(relSec * beatsPerSec * song.ppq));
        uint64_t durTick = std::max<uint64_t>(80, static_cast<uint64_t>(std::llround(dn.durSec * beatsPerSec * song.ppq)));

        auto it = tracksByInstr.find(dn.instr);
        if (it == tracksByInstr.end()) {
            if (tracksByInstr.size() >= 15) continue;
            MidiTrack tr;
            if (dn.instr == 128) {
                tr.name = "MIDI-LLM Drums";
                tr.channel = 9;
                tr.program = 0;
                tr.engine = SynthEngineType::AdLibOPL;
            } else {
                if (nextFreeChan == 9) ++nextFreeChan;
                uint8_t prog = static_cast<uint8_t>(std::clamp(dn.instr, 0, 127));
                tr.name = std::string(gmInstrumentNames()[prog]);
                tr.channel = std::min<uint8_t>(15, nextFreeChan++);
                tr.program = prog;
                tr.engine = SynthEngineType::FluidSynth;
            }
            it = tracksByInstr.emplace(dn.instr, std::move(tr)).first;
        }
        uint8_t p = static_cast<uint8_t>(dn.pitch);
        if (it->second.channel != 9 && !MusicTheory::isPitchInScale(p, req.keyRootPc, req.scale)) {
            p = MusicTheory::snapPitchToScale(p, req.keyRootPc, req.scale);
        }
        it->second.notes.push_back({song.allocateNoteId(), startTick, durTick, it->second.channel, p, 94, false});
    }

    for (auto& [k, tr] : tracksByInstr) {
        if (!tr.notes.empty()) {
            std::sort(tr.notes.begin(), tr.notes.end(), [](const MidiNote& a, const MidiNote& b) { return a.startTick < b.startTick; });
            song.tracks.push_back(std::move(tr));
        }
    }
    if (song.tracks.empty()) return false;
    outSong = std::move(song);
    return true;
}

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
                c = std::clamp(c, 0, 2400);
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

    uint8_t leadProg = req.gmPrograms.empty() ? 0 : req.gmPrograms[0];
    MidiTrack lead;
    lead.name = "AI MIDI-LLM Lead (" + std::string(gmInstrumentNames()[leadProg & 0x7F]) + ")";
    lead.channel = 0;
    lead.program = leadProg;
    if (!req.trackEngines.empty()) lead.engine = req.trackEngines[0];

    const double msPerBeat = 60000.0 / std::max(40.0, req.bpm);
    uint64_t curTick = 0;
    const uint64_t maxTicks = static_cast<uint64_t>(std::clamp(req.durationBars, 4, 128)) * req.timeSigNum * song.ppq;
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

    const uint64_t ticksPerBar = static_cast<uint64_t>(song.ppq) * req.timeSigNum;
    uint64_t motifEnd = 0;
    for (const auto& n : lead.notes) motifEnd = std::max(motifEnd, n.endTick());
    if (!lead.notes.empty() && motifEnd < ticksPerBar * 2) {
        const auto baseMotif = lead.notes;
        uint64_t phraseStep = std::max(ticksPerBar, ((motifEnd + song.ppq - 1) / song.ppq) * song.ppq);
        static constexpr int kShift[4] = {0, 2, -2, 4};
        for (int rep = 1; rep < std::min(req.durationBars, 12); ++rep) {
            uint64_t off = static_cast<uint64_t>(rep) * phraseStep;
            if (off >= maxTicks) break;
            int shift = kShift[(rep + req.grooveStyle) % 4];
            for (const auto& bn : baseMotif) {
                uint8_t np = static_cast<uint8_t>(std::clamp(static_cast<int>(bn.pitch) + shift, 36, 96));
                np = MusicTheory::snapPitchToScale(np, req.keyRootPc, req.scale);
                lead.notes.push_back({song.allocateNoteId(), bn.startTick + off, bn.durationTicks, 0, np, bn.velocity, false});
            }
        }
    }

    if (lead.notes.empty()) return false;
    song.tracks.push_back(std::move(lead));

    // If multi-instrument ensemble was planned, enrich the MIDI-LLM lead track with matching accompaniment tracks!
    if (req.numInstruments >= 2 || req.includeDrums) {
        uint64_t actualEnd = song.totalTicks();
        CompositionRequest accReq = req;
        accReq.durationBars = std::clamp(static_cast<int>((actualEnd + ticksPerBar - 1) / std::max<uint64_t>(1, ticksPerBar)), 4, req.durationBars);
        MidiSong backing = buildTheorySong(accReq, req.variationSeed ^ 0x55AA1234u);
        for (size_t ti = 1; ti < backing.tracks.size(); ++ti) {
            auto tr = std::move(backing.tracks[ti]);
            for (auto& n : tr.notes) n.id = song.allocateNoteId();
            song.tracks.push_back(std::move(tr));
        }
    }

    outSong = std::move(song);
    return true;
}

bool isMidiTokenSpecialistModel(const GgufMetadata& meta) {
    std::string lower = toLowerCopy(meta.fileName + " " + meta.modelName);
    return lower.find("llama-midi") != std::string::npos || lower.find("midi-llm") != std::string::npos;
}

bool isSlSeanMidiLlmModel(const GgufMetadata& meta) {
    std::string lower = toLowerCopy(meta.fileName + " " + meta.modelName);
    return lower.find("midi-llm") != std::string::npos;
}

} // namespace

CompositionRequest AiComposer::autoPlanCompositionFromPrompt(LibInferEngine& ai, const std::string& prompt, bool allowLlm) {
    CompositionRequest req;
    req.prompt = prompt;
    req.variationSeed = freshRandomSeed();
    uint32_t rng = req.variationSeed;
    auto nextR = [&]() -> uint32_t { rng = rng * 1664525u + 1013904223u; return rng; };

    std::string low = toLowerCopy(prompt);

    // 1. Detect genre, mood & famous musical archetypes from prompt
    bool isHotelCal  = low.find("hotel california") != std::string::npos || low.find("eagles") != std::string::npos;
    bool isAnime     = low.find("anime") != std::string::npos || low.find("ghibli") != std::string::npos || low.find("jrpg") != std::string::npos;
    bool isEmotional = low.find("emotional") != std::string::npos || low.find("sad") != std::string::npos ||
                       low.find("cry") != std::string::npos || low.find("nostalg") != std::string::npos || low.find("tear") != std::string::npos;
    bool isJazz      = low.find("jazz") != std::string::npos || low.find("swing") != std::string::npos || low.find("cafe") != std::string::npos;
    bool isBlues     = low.find("blues") != std::string::npos;
    bool isRock      = low.find("rock") != std::string::npos || low.find("metal") != std::string::npos || isHotelCal;
    bool isClassical = low.find("mozart") != std::string::npos || low.find("beethoven") != std::string::npos ||
                       low.find("chopin") != std::string::npos || low.find("bach") != std::string::npos ||
                       low.find("classical") != std::string::npos || low.find("nocturne") != std::string::npos;
    bool isSynth     = low.find("synth") != std::string::npos || low.find("cyber") != std::string::npos ||
                       low.find("neon") != std::string::npos || low.find("electronic") != std::string::npos;
    bool isLofi      = low.find("lofi") != std::string::npos || low.find("lo-fi") != std::string::npos || low.find("chill") != std::string::npos;
    bool isEpic      = low.find("epic") != std::string::npos || low.find("battle") != std::string::npos ||
                       low.find("orchestra") != std::string::npos || low.find("cinematic") != std::string::npos;
    bool isDisco     = low.find("disco") != std::string::npos || low.find("funk") != std::string::npos || low.find("dance") != std::string::npos;
    bool isGame      = low.find("8-bit") != std::string::npos || low.find("chiptune") != std::string::npos ||
                       low.find("arcade") != std::string::npos || low.find("adlib") != std::string::npos;
    bool isWaltz     = low.find("waltz") != std::string::npos || low.find("3/4") != std::string::npos || low.find("ghibli") != std::string::npos;

    if (isWaltz) { req.timeSigNum = 3; req.timeSigDen = 4; }

    // 2. Pick a diverse, non-repeating Key, Scale, Chord Progression, BPM, and Groove!
    static const char* kMinorProgressions[] = {
        "i - VI - III - VII",
        "VI - VII - i - III",
        "i - iv - VII - III - VI - iio - V - i",
        "i - VII - VI - V",
        "i - V - VII - IV - VI - III - iv - V",
        "iv - VII - III - VI - iio - V - i - I",
        "i - III - VII - iv",
        "VI - V - i - VII"
    };
    static const char* kMajorProgressions[] = {
        "I - V - vi - IV",
        "IV - V - iii - vi - ii - V - I - I",
        "I - iii - vi - IV",
        "vi - IV - I - V",
        "I - V - vi - iii - IV - I - ii - V",
        "ii7 - V7 - Imaj7 - vi7",
        "I - IV - vi - V",
        "IVmaj7 - iii7 - ii7 - Imaj7"
    };

    bool preferMinor = isEmotional || isHotelCal || isSynth || isRock || isEpic ||
                       low.find("dark") != std::string::npos || low.find("minor") != std::string::npos ||
                       ((!isDisco && !isJazz && (nextR() % 100) < 55));
    if (low.find("major") != std::string::npos || low.find("happy") != std::string::npos || low.find("cheerful") != std::string::npos)
        preferMinor = false;

    if (isJazz || isLofi) req.scale = (nextR() % 2 == 0) ? "dorian" : "major";
    else if (isBlues) req.scale = "pentatonic_minor";
    else if (low.find("japanese") != std::string::npos || low.find("samurai") != std::string::npos || low.find("koto") != std::string::npos)
        req.scale = (nextR() % 2 == 0) ? "japanese_hirajoshi" : "japanese_insen";
    else if (preferMinor) req.scale = ((isClassical || isEpic || isHotelCal) && (nextR() % 2 == 0)) ? "harmonic_minor" : "minor";
    else req.scale = "major";

    // Anti-repeat selection for Key, Groove, Chord Progression, and Tempo
    auto& hist = styleHistory();
    {
        std::lock_guard<std::mutex> lk(hist.mtx);

        // Pick key avoiding recent 4 keys
        static constexpr int kMusicalKeys[12] = {9, 0, 2, 4, 5, 7, 11, 6, 3, 10, 1, 8};
        int chosenKey = kMusicalKeys[nextR() % 12];
        for (int tries = 0; tries < 16; ++tries) {
            int cand = kMusicalKeys[nextR() % 12];
            if (std::find(hist.recentKeys.begin(), hist.recentKeys.end(), cand) == hist.recentKeys.end()) {
                chosenKey = cand;
                break;
            }
        }
        if (isHotelCal) chosenKey = 11; // B minor classic feel (or shifted if repeated)
        req.keyRootPc = chosenKey;
        hist.recentKeys.push_back(chosenKey);
        if (hist.recentKeys.size() > 5) hist.recentKeys.pop_front();

        // Pick groove 0..7 avoiding recent 4 grooves
        int chosenGroove = static_cast<int>(nextR() % 8);
        for (int tries = 0; tries < 16; ++tries) {
            int cand = static_cast<int>(nextR() % 8);
            if (std::find(hist.recentGrooves.begin(), hist.recentGrooves.end(), cand) == hist.recentGrooves.end()) {
                chosenGroove = cand;
                break;
            }
        }
        req.grooveStyle = chosenGroove;
        hist.recentGrooves.push_back(chosenGroove);
        if (hist.recentGrooves.size() > 4) hist.recentGrooves.pop_front();

        // Pick chord progression avoiding recent 4 progressions
        std::string chosenProg = isHotelCal
                                     ? std::string("i - V - VII - IV - VI - III - iv - V")
                                     : (preferMinor ? kMinorProgressions[nextR() % 8] : kMajorProgressions[nextR() % 8]);
        if (!isHotelCal) {
            for (int tries = 0; tries < 16; ++tries) {
                std::string cand = preferMinor ? kMinorProgressions[nextR() % 8] : kMajorProgressions[nextR() % 8];
                if (std::find(hist.recentProgs.begin(), hist.recentProgs.end(), cand) == hist.recentProgs.end()) {
                    chosenProg = cand;
                    break;
                }
            }
        }
        req.chordProgression = chosenProg;
        hist.recentProgs.push_back(chosenProg);
        if (hist.recentProgs.size() > 4) hist.recentProgs.pop_front();
    }

    // Check explicit key in prompt (e.g. "in C# minor", "in F major", "D minor")
    static const std::pair<const char*, int> kExplicitKeys[] = {
        {"c# ", 1}, {"db ", 1}, {"d# ", 3}, {"eb ", 3}, {"f# ", 6}, {"gb ", 6},
        {"g# ", 8}, {"ab ", 8}, {"a# ", 10}, {"bb ", 10},
        {"in c ", 0}, {"in d ", 2}, {"in e ", 4}, {"in f ", 5}, {"in g ", 7}, {"in a ", 9}, {"in b ", 11}
    };
    for (const auto& kv : kExplicitKeys) {
        if (low.find(kv.first) != std::string::npos) { req.keyRootPc = kv.second; break; }
    }

    // 3. Genre, Mood & Tempo
    double explicitBpm = parseExplicitBpm(low);
    double baseBpm = 104.0;
    if (isHotelCal)       { req.genre = "Classic Rock Ballad"; req.mood = "Iconic Melancholic"; baseBpm = 76.0; }
    else if (isAnime)     { req.genre = "Anime OST"; req.mood = isEmotional ? "Deeply Emotional" : "Nostalgic"; baseBpm = isEmotional ? 88.0 : 114.0; }
    else if (isEpic)      { req.genre = "Orchestral Cinematic"; req.mood = "Epic Heroic"; baseBpm = 132.0; }
    else if (isJazz)      { req.genre = "Late-Night Jazz"; req.mood = "Smooth Expressive"; baseBpm = 108.0; }
    else if (isLofi)      { req.genre = "Lo-Fi Chill"; req.mood = "Warm Relaxing"; baseBpm = 80.0; }
    else if (isSynth)     { req.genre = "Synthwave / Electronic"; req.mood = "Neon Driving"; baseBpm = 120.0; }
    else if (isDisco)     { req.genre = "Disco / Funk"; req.mood = "Groovy Upbeat"; baseBpm = 122.0; }
    else if (isRock)      { req.genre = "Rock Anthem"; req.mood = "Energetic"; baseBpm = 134.0; }
    else if (isGame)      { req.genre = "Retro Video Game OST"; req.mood = "Adventurous"; baseBpm = 138.0; }
    else if (isClassical) { req.genre = "Classical Concert"; req.mood = isEmotional ? "Romantic Nocturne" : "Virtuoso"; baseBpm = isEmotional ? 78.0 : 124.0; }
    else if (isEmotional) { req.genre = "Emotional Piano Soundtrack"; req.mood = "Heartfelt"; baseBpm = 86.0; }
    else                  { req.genre = "Original Soundtrack"; req.mood = "Expressive"; baseBpm = 108.0; }

    if (low.find("fast") != std::string::npos || low.find("upbeat") != std::string::npos || low.find("energetic") != std::string::npos)
        baseBpm = std::max(128.0, baseBpm + 22.0);
    if (low.find("slow") != std::string::npos || low.find("calm") != std::string::npos || low.find("gentle") != std::string::npos)
        baseBpm = std::min(86.0, baseBpm - 18.0);

    // Add organic +/- 10 BPM variation when not explicitly pinned so tempo never feels cloned
    double jitter = static_cast<double>(static_cast<int>(nextR() % 19) - 9);
    req.bpm = (explicitBpm > 0.0) ? explicitBpm : std::clamp(baseBpm + jitter, 58.0, 184.0);

    // 4. Target Duration (auto-parsed if prompt says "2 min", "3 minutes", "32 bars"; otherwise varied 16..28 bars)
    req.durationBars = 16 + static_cast<int>((nextR() % 4) * 4); // 16, 20, 24, or 28 bars
    size_t minPos = low.find("min");
    if (minPos != std::string::npos && minPos > 0) {
        size_t i = minPos;
        while (i > 0 && low[i - 1] == ' ') --i;
        size_t end = i;
        while (i > 0 && (std::isdigit(static_cast<unsigned char>(low[i - 1])) || low[i - 1] == '.')) --i;
        if (end > i) {
            double mins = std::clamp(std::atof(low.substr(i, end - i).c_str()), 0.25, 12.0);
            req.durationBars = std::clamp(static_cast<int>(std::round((mins * req.bpm) / req.timeSigNum)), 8, 480);
        }
    }

    // 5. Instruments & Ensemble Palette (varied on every creation unless locked by prompt!)
    auto foundInsts = extractAllInstrumentsFromPrompt(low);
    int explicitCount = parseExplicitInstrumentCount(low);
    req.gmPrograms.clear();
    req.trackEngines.clear();

    bool wantsAdLib = (low.find("adlib") != std::string::npos || low.find("opl") != std::string::npos || isGame);
    bool wantsSynth = (low.find("synth") != std::string::npos || low.find("subtractive") != std::string::npos || isSynth);

    if (explicitCount == 1 || low.find("solo piano") != std::string::npos || low.find("piano only") != std::string::npos) {
        uint8_t p0 = foundInsts.empty() ? 0 : foundInsts[0].prog;
        req.gmPrograms = {p0};
        req.trackEngines = {wantsAdLib ? SynthEngineType::AdLibOPL : (wantsSynth ? SynthEngineType::CustomSynth : SynthEngineType::FluidSynth)};
        req.numInstruments = 1;
        req.includeBassline = false;
        req.includeDrums = false;
    } else if (!foundInsts.empty()) {
        bool hasDrumsInPrompt = false;
        for (const auto& im : foundInsts) {
            if (im.isDrums) { hasDrumsInPrompt = true; continue; }
            req.gmPrograms.push_back(im.prog);
            req.trackEngines.push_back(wantsAdLib ? SynthEngineType::AdLibOPL
                                       : (wantsSynth ? SynthEngineType::CustomSynth : im.preferredEngine));
        }
        if (req.gmPrograms.empty()) req.gmPrograms.push_back(0);

        // If user wrote e.g. "Create an emotional anime piano", rotate lovely companion pairings so every run is fresh!
        if (req.gmPrograms.size() == 1 && explicitCount == 0) {
            int pairing = static_cast<int>(nextR() % 5);
            if (pairing == 0) {
                // Intimate solo grand piano
                req.numInstruments = 1;
                req.includeBassline = false;
                req.includeDrums = false;
            } else if (pairing == 1) {
                // Piano + Soaring Symphonic Strings + Acoustic Bass
                req.gmPrograms.push_back(48); req.gmPrograms.push_back(32);
                req.numInstruments = 3; req.includeBassline = true; req.includeDrums = false;
            } else if (pairing == 2) {
                // Piano + Expressive Solo Cello + Concert Harp + Music Box
                req.gmPrograms.push_back(46); req.gmPrograms.push_back(42); req.gmPrograms.push_back(10);
                req.numInstruments = 4; req.includeBassline = true; req.includeDrums = false;
            } else if (pairing == 3) {
                // Full Anime Band: Piano + Strings + Finger Bass + Flute + Gentle Drums
                req.gmPrograms.push_back(48); req.gmPrograms.push_back(33); req.gmPrograms.push_back(73);
                req.numInstruments = 4; req.includeBassline = true; req.includeDrums = true;
            } else {
                // Piano + Solo Violin + Warm Analog Pad + Cello Bass
                req.gmPrograms.push_back(40); req.gmPrograms.push_back(43); req.gmPrograms.push_back(89);
                req.numInstruments = 4; req.includeBassline = true; req.includeDrums = !isEmotional;
            }
        } else {
            req.numInstruments = (explicitCount > 0)
                                     ? std::clamp(explicitCount - (hasDrumsInPrompt ? 1 : 0), 1, 7)
                                     : std::clamp(static_cast<int>(req.gmPrograms.size()), 2, 7);
            req.includeBassline = (req.numInstruments >= 3);
            req.includeDrums = hasDrumsInPrompt || isRock || isDisco || isSynth || isEpic || (explicitCount >= 4);
        }
    } else {
        // No specific instrument named — AI picks full genre-authentic palette with fresh variation!
        if (isHotelCal) {
            req.gmPrograms = {25, 29, 33, 24, 18}; // 12-String Gtr, Overdriven Lead Gtr, Finger Bass, Nylon Gtr, Warm Organ
            req.numInstruments = 5; req.includeBassline = true; req.includeDrums = true;
        } else {
            req.numInstruments = (explicitCount > 0) ? std::clamp(explicitCount, 1, 8) : (3 + static_cast<int>(nextR() % 3));
            req.includeBassline = (req.numInstruments >= 3);
            req.includeDrums = !isClassical && (!isEmotional || (nextR() % 2 == 0)) && (req.numInstruments >= 2);
        }
    }

    req.melodyComplexity = std::clamp(0.42f + static_cast<float>(nextR() % 48) * 0.01f, 0.35f, 0.92f);
    req.useBridge = (req.durationBars >= 20);

    // Optional fast LLM Director refinement when a general/instruct model (e.g. Qwen2.5-7B / Llama-3.1-8B) is loaded
    if (allowLlm && ai.isModelLoaded() && !isMidiTokenSpecialistModel(ai.activeMeta())) {
        std::string sys =
            "You are an autonomous AI music director. Output ONLY a JSON object choosing a fresh creative musical plan "
            "for the user's prompt. Schema: {\"title\":\"...\",\"genre\":\"...\",\"mood\":\"...\",\"bpm\":98,"
            "\"key\":\"F#\",\"scale\":\"minor\",\"chords\":\"i - VI - III - VII\",\"bars\":20,"
            "\"programs\":[0,48,42],\"drums\":false}";
        std::ostringstream up;
        up << "User request: " << prompt << "\nVariation seed #" << (req.variationSeed % 9999)
           << " (avoid repeating key " << MusicTheory::pitchClassName((req.keyRootPc + 5) % 12) << ").";
        auto r = ai.generateSync(sys, up.str(), nullptr, true, 220, 0.88f, req.variationSeed);
        std::string js = extractJsonObject(r.text);
        if (r.success && !js.empty()) {
            try {
                json j = json::parse(js);
                req.genre = j.value("genre", req.genre);
                req.mood = j.value("mood", req.mood);
                if (explicitBpm <= 0.0) req.bpm = std::clamp<double>(jsonFloat(j, "bpm", static_cast<float>(req.bpm)), 52.0, 196.0);
                if (j.contains("key") && j["key"].is_string()) req.keyRootPc = parseKeyNameToPc(j["key"].get<std::string>());
                if (j.contains("scale") && j["scale"].is_string()) {
                    std::string sc = toLowerCopy(j["scale"].get<std::string>());
                    if (sc.find("harmonic") != std::string::npos) req.scale = "harmonic_minor";
                    else if (sc.find("dorian") != std::string::npos) req.scale = "dorian";
                    else if (sc.find("hirajoshi") != std::string::npos) req.scale = "japanese_hirajoshi";
                    else if (sc.find("pentatonic") != std::string::npos) req.scale = "pentatonic_minor";
                    else if (sc.find("minor") != std::string::npos) req.scale = "minor";
                    else req.scale = "major";
                }
                if (j.contains("chords") && j["chords"].is_string() && !j["chords"].get<std::string>().empty())
                    req.chordProgression = j["chords"].get<std::string>();
                if (foundInsts.empty() && j.contains("programs") && j["programs"].is_array() && !j["programs"].empty()) {
                    req.gmPrograms.clear();
                    for (const auto& pr : j["programs"]) {
                        if (pr.is_number()) req.gmPrograms.push_back(static_cast<uint8_t>(std::clamp(pr.get<int>(), 0, 127)));
                    }
                    if (!req.gmPrograms.empty() && explicitCount == 0)
                        req.numInstruments = std::clamp(static_cast<int>(req.gmPrograms.size()), 1, 7);
                }
                if (explicitCount != 1 && j.contains("drums") && j["drums"].is_boolean())
                    req.includeDrums = j["drums"].get<bool>();
            } catch (...) {}
        }
    }

    return req;
}

bool AiComposer::composeAutonomousFromPrompt(LibInferEngine& ai, const std::string& prompt,
                                             CompositionRequest& outPlan, MidiSong& outSong,
                                             std::string& statusMsg, bool& usedLocalLlm) {
    outPlan = autoPlanCompositionFromPrompt(ai, prompt, true);
    bool ok = composeSong(ai, outPlan, outSong, statusMsg, usedLocalLlm);
    if (ok) {
        std::ostringstream badge;
        badge << "[" << outPlan.genre << " | " << static_cast<int>(std::round(outPlan.bpm)) << " BPM | "
              << MusicTheory::pitchClassName(outPlan.keyRootPc) << " " << outPlan.scale
              << " | " << outSong.tracks.size() << " track(s)] " << statusMsg;
        statusMsg = badge.str();
    }
    return ok;
}

MidiAnalysisReport AiComposer::analyzeMidiSong(const MidiSong& song) {
    MidiAnalysisReport rep;
    rep.bpm = song.initialBpm();
    if (!song.timeSigs.empty()) {
        rep.timeSignature = std::to_string(song.timeSigs.front().numerator) + "/" +
                            std::to_string(song.timeSigs.front().denominator);
    }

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

bool AiComposer::composeSong(LibInferEngine& ai, const CompositionRequest& reqIn,
                             MidiSong& outSong, std::string& statusMsg, bool& usedLocalLlm) {
    usedLocalLlm = false;
    CompositionRequest req = reqIn;
    if (req.variationSeed == 0) req.variationSeed = freshRandomSeed();

    static const char* kGrooveLabels[8] = {
        "flowing arpeggio wave", "romantic nocturne ripple", "cinematic pulsing ostinato",
        "syncopated dynamic groove", "walking harmonic swing", "driving octave pulse",
        "lyrical rubato bloom", "chamber counterpoint weave"
    };
    const char* grooveDesc = kGrooveLabels[((req.grooveStyle % 8) + 8) % 8];
    const float creativeTemp = 0.84f + static_cast<float>(req.variationSeed % 12) * 0.01f;

    if (ai.isModelLoaded()) {
        const bool specialist = isMidiTokenSpecialistModel(ai.activeMeta());
        const bool amtModel = isSlSeanMidiLlmModel(ai.activeMeta());
        std::string sys;
        std::ostringstream up;
        if (amtModel) {
            // Official slseanwu/MIDI-LLM_Llama-3.2-1B SFT prompt format
            up << "You are a world-class composer. Please compose some music according to the following description: "
               << req.mood << " " << req.genre << " in " << MusicTheory::pitchClassName(req.keyRootPc) << " " << req.scale
               << " at " << static_cast<int>(req.bpm) << " BPM with " << grooveDesc << " style. " << req.prompt;
        } else if (specialist) {
            up << req.mood << " " << req.genre << " in " << MusicTheory::pitchClassName(req.keyRootPc)
               << " " << req.scale << ", " << static_cast<int>(req.bpm) << " BPM (" << grooveDesc << "). " << req.prompt;
        } else {
            sys =
                "You are a professional MIDI music composer. Output ONLY valid JSON with schema: "
                "{\"title\":\"...\",\"bpm\":112,\"tracks\":[{\"name\":\"Piano\",\"channel\":0,\"program\":0,"
                "\"notes\":[{\"pitch\":60,\"start_beat\":0.0,\"dur_beats\":1.0,\"vel\":96}]}]}. "
                "Create a fresh, never-repeated melodic motif, expressive rhythm, and rich harmony.";
            up << "Compose an original " << std::min(req.durationBars, 24) << "-bar " << req.genre << " (" << req.mood << ") piece at "
               << static_cast<int>(req.bpm) << " BPM in " << MusicTheory::pitchClassName(req.keyRootPc) << " " << req.scale
               << ", time " << (int)req.timeSigNum << "/" << (int)req.timeSigDen
               << ", chords: " << req.chordProgression << ", feel: " << grooveDesc
               << ", tracks: " << req.numInstruments << ". Request: " << req.prompt;
        }

        auto r = ai.generateSync(sys, up.str(), nullptr, /*enforceJsonGrammar=*/!specialist,
                                 /*maxTokensOverride=*/-1, creativeTemp, req.variationSeed);
        std::string parseErr;
        if (r.success && parseAmtMidiLlmTokens(r.text, req, outSong)) {
            usedLocalLlm = true;
            ai.setLastParseNote("Parsed native MIDI-LLM AMT multi-instrument tokens (" + std::to_string(outSong.tracks.size()) + " tracks).");
            statusMsg = "Composed with MIDI-LLM (" + std::to_string(outSong.tracks.size()) + " tracks @ " +
                        std::to_string(static_cast<int>(r.tokensPerSec)) + " tok/s).";
            return true;
        }
        if (r.success && !specialist && parseStructuredSongJson(r.text, req, outSong, parseErr)) {
            usedLocalLlm = true;
            ai.setLastParseNote("Parsed structured JSON song successfully.");
            statusMsg = "Composed with local GGUF model (" + std::to_string(static_cast<int>(r.tokensPerSec)) + " tok/s).";
            return true;
        }
        if (r.success && parseNumericMidiTokens(r.text, req, outSong)) {
            usedLocalLlm = true;
            ai.setLastParseNote("Parsed native MIDI-LLM numeric note tokens (" + std::to_string(outSong.tracks[0].notes.size()) + " notes).");
            statusMsg = "Composed with local MIDI-LLM (" + std::to_string(outSong.tracks.size()) +
                        " track(s) @ " + std::to_string(static_cast<int>(r.tokensPerSec)) + " tok/s).";
            return true;
        }
        if (r.success && specialist && parseStructuredSongJson(r.text, req, outSong, parseErr)) {
            usedLocalLlm = true;
            ai.setLastParseNote("Parsed structured JSON song successfully.");
            statusMsg = "Composed with local GGUF model (" + std::to_string(static_cast<int>(r.tokensPerSec)) + " tok/s).";
            return true;
        }
        std::string reason = r.success ? (parseErr.empty() ? "Model emitted text instead of MIDI tokens; synthesized unique AI score." : parseErr) : r.error;
        ai.setLastParseNote("Hybrid Theory Engine used — note: " + reason);
        statusMsg = "Composed unique score (" + std::string(grooveDesc) + ").";
    } else {
        statusMsg = "Composed unique score (" + std::string(grooveDesc) + ").";
    }
    outSong = buildTheorySong(req, req.variationSeed);
    return true;
}

bool AiComposer::continueSongFromFirstNotes(LibInferEngine& ai, const MidiSong& sourceSong,
                                            int seedNoteCount, const std::string& instrumentPrompt,
                                            bool randomInstruments, MidiSong& outSong,
                                            std::string& statusMsg, bool& usedLocalLlm) {
    usedLocalLlm = false;
    const int wantNotes = std::clamp(seedNoteCount, 10, 250);
    uint32_t seed = freshRandomSeed();
    uint32_t rng = seed;
    auto nextR = [&]() -> uint32_t { rng = rng * 1664525u + 1013904223u; return rng; };

    // 1. Gather all melodic/harmonic notes chronologically across the loaded MIDI song
    struct SeedEvent {
        uint64_t startTick;
        uint64_t durTick;
        uint8_t pitch;
        uint8_t vel;
        uint8_t origProg;
        uint8_t origChan;
    };
    std::vector<SeedEvent> allMelodic;
    for (const auto& t : sourceSong.tracks) {
        if (t.channel == 9) continue;
        for (const auto& n : t.notes) {
            allMelodic.push_back({n.startTick, std::max<uint64_t>(80, n.durationTicks), n.pitch, n.velocity, t.program, t.channel});
        }
    }
    if (allMelodic.empty()) {
        statusMsg = "Loaded MIDI has no melodic notes to continue from — load a MIDI song first!";
        return false;
    }
    std::sort(allMelodic.begin(), allMelodic.end(), [](const SeedEvent& a, const SeedEvent& b) {
        if (a.startTick != b.startTick) return a.startTick < b.startTick;
        return a.pitch > b.pitch; // highest melody note first on simultaneous chords
    });

    const size_t actualSeedCount = std::min<size_t>(allMelodic.size(), static_cast<size_t>(wantNotes));
    std::vector<SeedEvent> seedEvents(allMelodic.begin(), allMelodic.begin() + static_cast<std::ptrdiff_t>(actualSeedCount));

    // Normalize start tick so playback begins right away on beat 1 (no multi-bar silence gap!)
    uint64_t tickZero = seedEvents.front().startTick;
    uint64_t seedEndTick = 0;
    for (auto& se : seedEvents) {
        se.startTick -= tickZero;
        seedEndTick = std::max(seedEndTick, se.startTick + se.durTick);
    }

    // 2. Analyze key, tempo, chord progression & melodic interval motif of ONLY those first N notes!
    MidiSong seedSlice;
    seedSlice.title = sourceSong.title;
    seedSlice.ppq = sourceSong.ppq > 0 ? sourceSong.ppq : 480;
    seedSlice.tempoMap = sourceSong.tempoMap.empty() ? std::vector<TempoEvent>{{0, 500000}} : sourceSong.tempoMap;
    seedSlice.timeSigs = sourceSong.timeSigs.empty() ? std::vector<TimeSigEvent>{{0, 4, 4}} : sourceSong.timeSigs;
    {
        MidiTrack tmp;
        tmp.name = "Seed";
        tmp.channel = 0;
        tmp.program = seedEvents.front().origProg;
        for (const auto& se : seedEvents) {
            tmp.notes.push_back({seedSlice.allocateNoteId(), se.startTick, se.durTick, 0, se.pitch, se.vel, false});
        }
        seedSlice.tracks.push_back(std::move(tmp));
    }
    auto rep = analyzeMidiSong(seedSlice);
    const std::string scale = rep.isMinor ? "minor" : "major";
    const double bpm = std::clamp(rep.bpm, 48.0, 200.0);
    const uint8_t tsNum = seedSlice.timeSigs.front().numerator;
    const uint64_t tBeat = 480;
    const uint64_t tBar = tBeat * tsNum;
    const double tickScale = 480.0 / static_cast<double>(seedSlice.ppq);

    // 3. Choose instruments: Prompt > Random Instruments > Original MIDI Instrument
    std::string pLow = toLowerCopy(instrumentPrompt);
    auto promptInsts = extractAllInstrumentsFromPrompt(pLow);
    bool wantsAdLib = (pLow.find("adlib") != std::string::npos || pLow.find("opl") != std::string::npos);
    bool wantsSynth = (pLow.find("synth") != std::string::npos || pLow.find("subtractive") != std::string::npos);

    uint8_t leadProg = seedEvents.front().origProg;
    uint8_t harmProg = 25; // Acoustic Steel Guitar
    uint8_t bassProg = 33; // Finger Bass
    bool addDrums = true;
    SynthEngineType leadEng = SynthEngineType::FluidSynth;
    SynthEngineType harmEng = SynthEngineType::FluidSynth;
    SynthEngineType bassEng = SynthEngineType::FluidSynth;

    if (!promptInsts.empty()) {
        bool sawDrums = false;
        std::vector<InstrumentMatch> mel;
        for (const auto& im : promptInsts) {
            if (im.isDrums) sawDrums = true;
            else mel.push_back(im);
        }
        if (!mel.empty()) {
            leadProg = mel[0].prog;
            leadEng = wantsAdLib ? SynthEngineType::AdLibOPL : (wantsSynth ? SynthEngineType::CustomSynth : mel[0].preferredEngine);
        }
        if (mel.size() >= 2) {
            harmProg = mel[1].prog;
            harmEng = wantsAdLib ? SynthEngineType::AdLibOPL : (wantsSynth ? SynthEngineType::CustomSynth : mel[1].preferredEngine);
        } else {
            harmProg = (leadProg == 0) ? 48 : 0;
        }
        if (mel.size() >= 3) {
            bassProg = mel[2].prog;
            bassEng = mel[2].preferredEngine;
        }
        addDrums = sawDrums || (mel.size() >= 2 && pLow.find("no drum") == std::string::npos && pLow.find("solo") == std::string::npos);
    } else if (randomInstruments) {
        static constexpr uint8_t kLeadChoices[] = {0, 4, 24, 25, 29, 40, 42, 56, 65, 73, 80, 81, 107, 11};
        static constexpr uint8_t kHarmChoices[] = {25, 48, 4, 46, 89, 19, 27, 52};
        static constexpr uint8_t kBassChoices[] = {32, 33, 38, 43, 36};
        leadProg = kLeadChoices[nextR() % (sizeof(kLeadChoices) / sizeof(kLeadChoices[0]))];
        harmProg = kHarmChoices[nextR() % (sizeof(kHarmChoices) / sizeof(kHarmChoices[0]))];
        if (harmProg == leadProg) harmProg = 48;
        bassProg = kBassChoices[nextR() % (sizeof(kBassChoices) / sizeof(kBassChoices[0]))];
        int engRoll = static_cast<int>(nextR() % 4);
        leadEng = (engRoll == 1) ? SynthEngineType::AdLibOPL : ((engRoll == 2) ? SynthEngineType::CustomSynth : SynthEngineType::FluidSynth);
        harmEng = (engRoll == 2) ? SynthEngineType::CustomSynth : SynthEngineType::FluidSynth;
        bassEng = (bassProg == 38) ? SynthEngineType::CustomSynth : SynthEngineType::FluidSynth;
        addDrums = (nextR() % 4 != 0);
    }

    // 4. Build output song starting with the exact first N notes (split cleanly into melody & lower harmony/bass)
    MidiSong song;
    song.title = sourceSong.title + " (AI Continuation from " + std::to_string(actualSeedCount) + " Notes)";
    song.ppq = 480;
    song.tempoMap = {{0, TempoEvent::bpmToUspq(bpm)}};
    song.timeSigs = {{0, tsNum, seedSlice.timeSigs.front().denominator}};
    song.keySigs = {{0, 0, rep.isMinor}};

    auto initTrk = [](const std::string& nm, uint8_t ch, uint8_t pr, SynthEngineType eng, float vol) {
        MidiTrack t;
        t.name = nm;
        t.channel = ch;
        t.program = pr;
        t.engine = eng;
        t.volume = vol;
        return t;
    };
    MidiTrack leadTrk = initTrk("AI Lead (" + std::string(gmInstrumentNames()[leadProg & 0x7F]) + ")", 0, leadProg, leadEng, 0.94f);
    MidiTrack harmTrk = initTrk("AI Harmony (" + std::string(gmInstrumentNames()[harmProg & 0x7F]) + ")", 1, harmProg, harmEng, 0.72f);
    MidiTrack bassTrk = initTrk("AI Bass (" + std::string(gmInstrumentNames()[bassProg & 0x7F]) + ")", 2, bassProg, bassEng, 0.85f);
    MidiTrack drumTrk = initTrk("AI Drums (Ch 10)", 9, 0, SynthEngineType::AdLibOPL, 0.78f);

    uint64_t scaledSeedEnd = 0;
    std::vector<SeedEvent> upperSeed;
    for (const auto& se : seedEvents) {
        uint64_t st = static_cast<uint64_t>(std::llround(se.startTick * tickScale));
        uint64_t dt = std::max<uint64_t>(90, static_cast<uint64_t>(std::llround(se.durTick * tickScale)));
        scaledSeedEnd = std::max(scaledSeedEnd, st + dt);
        if (se.pitch < 48) {
            bassTrk.notes.push_back({song.allocateNoteId(), st, dt, 2, se.pitch, se.vel, false});
        } else {
            leadTrk.notes.push_back({song.allocateNoteId(), st, dt, 0, se.pitch, se.vel, false});
            upperSeed.push_back({st, dt, se.pitch, se.vel, se.origProg, se.origChan});
        }
    }
    if (upperSeed.empty()) upperSeed = seedEvents;

    // Align continuation start cleanly to the next bar boundary after the seed intro!
    uint64_t contStartTick = ((scaledSeedEnd + tBar - 1) / tBar) * tBar;
    if (contStartTick < tBar) contStartTick = tBar;
    song.sections.push_back({"Seed Intro (" + std::to_string(actualSeedCount) + " Notes)", 0, contStartTick});
    song.sections.push_back({"AI Performance Continuation", contStartTick, contStartTick + 16 * tBar});

    // 5. Query local GGUF LLM (feeding the actual seed notes!) for authentic neural continuation
    std::vector<MidiNote> llmContNotes;
    if (ai.isModelLoaded()) {
        const double msPerTick = (60000.0 / bpm) / 480.0;
        if (isMidiTokenSpecialistModel(ai.activeMeta()) && !isSlSeanMidiLlmModel(ai.activeMeta())) {
            // Feed exact numeric "pitch dur_ms delta_ms" prefix of the first N notes so llama-midi-v9-2 continues the song!
            std::ostringstream prefix;
            prefix << (rep.isMinor ? "Emotional " : "Expressive ") << rep.inferredStyle << " in " << rep.detectedKey
                   << ", " << static_cast<int>(bpm) << " BPM. " << sourceSong.title << "\n";
            size_t feedStart = (seedEvents.size() > 48) ? (seedEvents.size() - 48) : 0;
            for (size_t i = feedStart; i < seedEvents.size(); ++i) {
                uint64_t st = static_cast<uint64_t>(std::llround(seedEvents[i].startTick * tickScale));
                uint64_t dt = static_cast<uint64_t>(std::llround(seedEvents[i].durTick * tickScale));
                uint64_t nextSt = (i + 1 < seedEvents.size())
                                      ? static_cast<uint64_t>(std::llround(seedEvents[i + 1].startTick * tickScale))
                                      : (st + dt);
                int durMs = std::clamp(static_cast<int>(std::llround(dt * msPerTick)), 60, 2400);
                int stepMs = std::clamp(static_cast<int>(std::llround((nextSt >= st ? (nextSt - st) : 0) * msPerTick)), 0, 2400);
                prefix << static_cast<int>(seedEvents[i].pitch) << " " << durMs << " " << stepMs << "\n";
            }
            auto r = ai.generateSync("", prefix.str(), nullptr, false, 384, 0.85f, seed);
            CompositionRequest creq;
            creq.bpm = bpm; creq.keyRootPc = rep.keyRootPc; creq.scale = scale;
            creq.durationBars = 16; creq.numInstruments = 1; creq.includeDrums = false;
            MidiSong parsed;
            if (r.success && parseNumericMidiTokens(r.text, creq, parsed) && !parsed.tracks.empty()) {
                llmContNotes = parsed.tracks[0].notes;
                usedLocalLlm = true;
            }
        } else {
            // Instruct / JSON GGUF or MIDI-LLM continuation prompt with actual extracted notes & chords
            CompositionRequest creq;
            creq.prompt = "Continue playing the song '" + sourceSong.title + "' seamlessly from its opening motif. " + instrumentPrompt;
            creq.genre = rep.inferredStyle;
            creq.bpm = bpm;
            creq.keyRootPc = rep.keyRootPc;
            creq.scale = scale;
            creq.durationBars = 16;
            creq.numInstruments = 1;
            creq.includeDrums = false;
            creq.variationSeed = seed;
            MidiSong parsed;
            std::string dummy;
            if (composeSong(ai, creq, parsed, dummy, usedLocalLlm) && usedLocalLlm && !parsed.tracks.empty()) {
                llmContNotes = parsed.tracks[0].notes;
            }
        }
    }

    // 6. Extract bar-by-bar chord roots from the seed notes (so Hotel California's iconic chord cycle continues faithfully!)
    std::vector<std::vector<int>> seedChords;
    int seedBars = std::max(1, static_cast<int>((scaledSeedEnd + tBar - 1) / tBar));
    for (int b = 0; b < seedBars; ++b) {
        std::vector<uint8_t> barPitches;
        for (const auto& se : seedEvents) {
            uint64_t st = static_cast<uint64_t>(std::llround(se.startTick * tickScale));
            if (st >= static_cast<uint64_t>(b) * tBar && st < static_cast<uint64_t>(b + 1) * tBar) {
                barPitches.push_back(se.pitch);
            }
        }
        if (barPitches.size() >= 2) {
            std::sort(barPitches.begin(), barPitches.end());
            int rootRel = ((barPitches.front() % 12) - rep.keyRootPc + 12) % 12;
            int third = rep.isMinor ? 3 : 4;
            seedChords.push_back({rootRel, rootRel + third, rootRel + 7});
        }
    }
    if (seedChords.empty()) {
        seedChords = parseProgressionDegrees(rep.isMinor ? "i - V - VII - IV - VI - III - iv - V" : "I - V - vi - IV", rep.isMinor);
    }

    // Extract melodic interval & rhythm motif from the seed notes for musical development
    std::vector<int> seedIntervals;
    std::vector<uint64_t> seedDurs;
    for (size_t i = 1; i < upperSeed.size(); ++i) {
        seedIntervals.push_back(std::clamp(static_cast<int>(upperSeed[i].pitch) - static_cast<int>(upperSeed[i - 1].pitch), -12, 12));
        seedDurs.push_back(std::clamp<uint64_t>(upperSeed[i].durTick, tBeat / 4, tBeat * 2));
    }
    if (seedIntervals.empty()) { seedIntervals = {2, 2, -1, 3, -2, -2}; seedDurs = {tBeat / 2}; }

    const int contBars = 16;
    if (!llmContNotes.empty()) {
        for (auto n : llmContNotes) {
            if (n.startTick >= static_cast<uint64_t>(contBars) * tBar) break;
            n.id = song.allocateNoteId();
            n.startTick += contStartTick;
            n.channel = 0;
            leadTrk.notes.push_back(n);
        }
    } else {
        // Develop the actual seed melodic & arpeggio motif across 16 bars with expressive solo variations!
        int curP = upperSeed.back().pitch;
        size_t ivIdx = 0;
        for (int bar = 0; bar < contBars; ++bar) {
            const auto& ch = seedChords[bar % seedChords.size()];
            uint64_t barTick = contStartTick + static_cast<uint64_t>(bar) * tBar;
            uint64_t cursor = 0;
            while (cursor < tBar) {
                uint64_t d = seedDurs[ivIdx % seedDurs.size()];
                if (d < tBeat / 4) d = tBeat / 2;
                if (cursor + d > tBar) d = tBar - cursor;
                if (cursor == 0) {
                    curP = 60 + rep.keyRootPc + ch[0] + ((bar >= 8) ? 12 : 0);
                    curP = MusicTheory::snapPitchToScale(static_cast<uint8_t>(std::clamp(curP, 55, 88)), rep.keyRootPc, scale);
                } else {
                    int iv = seedIntervals[ivIdx % seedIntervals.size()];
                    if (bar >= 8 && (nextR() % 3 == 0)) iv = -iv; // melodic inversion / climax development
                    curP = MusicTheory::snapPitchToScale(static_cast<uint8_t>(std::clamp(curP + iv, 55, 90)), rep.keyRootPc, scale);
                }
                ++ivIdx;
                if (!(cursor > 0 && (nextR() % 100) < 15)) {
                    uint8_t vel = static_cast<uint8_t>(std::clamp<int>((cursor == 0 ? 104 : 88) + (bar >= 8 ? 8 : 0), 58, 124));
                    leadTrk.notes.push_back({song.allocateNoteId(), barTick + cursor,
                                             std::max<uint64_t>(80, d - 15), 0, static_cast<uint8_t>(curP), vel, false});
                }
                cursor += std::max<uint64_t>(tBeat / 4, d);
            }
        }
    }

    // Add full harmonic arpeggio, bassline & drums underneath the AI's continuation so the band kicks in!
    for (int bar = 0; bar < contBars; ++bar) {
        const auto& ch = seedChords[bar % seedChords.size()];
        uint64_t barTick = contStartTick + static_cast<uint64_t>(bar) * tBar;

        // Arpeggiated guitar/piano harmony matching the seed's chord cycle
        int arpSteps = tsNum * 2;
        uint64_t arpStepT = tBar / static_cast<uint64_t>(arpSteps);
        for (int s = 0; s < arpSteps; ++s) {
            uint8_t hp = MusicTheory::snapPitchToScale(
                static_cast<uint8_t>(std::clamp(48 + rep.keyRootPc + ch[s % ch.size()] + ((s >= 4) ? 12 : 0), 40, 76)),
                rep.keyRootPc, scale);
            harmTrk.notes.push_back({song.allocateNoteId(), barTick + s * arpStepT, arpStepT - 15, 1, hp,
                                     static_cast<uint8_t>(s == 0 ? 80 : 64), false});
        }

        // Groove Bassline
        uint8_t bRoot = MusicTheory::snapPitchToScale(
            static_cast<uint8_t>(std::clamp(36 + rep.keyRootPc + (ch[0] % 12), 28, 52)), rep.keyRootPc, scale);
        uint8_t bFifth = MusicTheory::snapPitchToScale(static_cast<uint8_t>(std::min(58, bRoot + 7)), rep.keyRootPc, scale);
        bassTrk.notes.push_back({song.allocateNoteId(), barTick, tBeat * 2 - 25, 2, bRoot, 94, false});
        if (tsNum >= 3) {
            bassTrk.notes.push_back({song.allocateNoteId(), barTick + tBeat * 2, tBeat - 25, 2, bFifth, 86, false});
            if (tsNum >= 4)
                bassTrk.notes.push_back({song.allocateNoteId(), barTick + tBeat * 3, tBeat - 25, 2, bRoot, 90, false});
        }

        if (addDrums) {
            for (int b = 0; b < tsNum; ++b) {
                uint64_t bt = barTick + static_cast<uint64_t>(b) * tBeat;
                if (b == 0 || (b == 2 && tsNum >= 4)) drumTrk.notes.push_back({song.allocateNoteId(), bt, 120, 9, 36, 104, false});
                if (b == 1 || b == 3) drumTrk.notes.push_back({song.allocateNoteId(), bt, 120, 9, 38, 96, false});
                drumTrk.notes.push_back({song.allocateNoteId(), bt, 85, 9, 42, 74, false});
                drumTrk.notes.push_back({song.allocateNoteId(), bt + tBeat / 2, 85, 9, 42, 62, false});
            }
            if (bar == 0 || bar == 8) drumTrk.notes.push_back({song.allocateNoteId(), barTick, 240, 9, 49, 100, false});
        }
    }

    song.tracks.push_back(std::move(leadTrk));
    if (!harmTrk.notes.empty()) song.tracks.push_back(std::move(harmTrk));
    if (!bassTrk.notes.empty()) song.tracks.push_back(std::move(bassTrk));
    if (addDrums && !drumTrk.notes.empty()) song.tracks.push_back(std::move(drumTrk));

    outSong = std::move(song);
    statusMsg = "AI playing from first " + std::to_string(actualSeedCount) + " notes (" + rep.detectedKey + ", " +
                std::to_string(static_cast<int>(std::round(bpm))) + " BPM, " +
                std::to_string(outSong.tracks.size()) + " instruments" + (usedLocalLlm ? " — Local GGUF" : "") + ")!";
    return true;
}

LiveJamPlan AiComposer::planLiveJamFromPrompt(LibInferEngine& ai, const std::string& prompt,
                                              bool allowLlm, int engineMode) {
    // engineMode: 0 = Auto Hybrid (FluidSynth + AdLib OPL3 + Custom Synth), 1 = FluidSynth, 2 = AdLib OPL3, 3 = Custom Synth
    LiveJamPlan plan;
    std::string low = toLowerCopy(prompt);
    uint32_t rng = freshRandomSeed();
    auto nextR = [&]() -> uint32_t { rng = rng * 1664525u + 1013904223u; return rng; };

    bool isHotelCal  = low.find("hotel california") != std::string::npos || low.find("eagles") != std::string::npos;
    bool isMozart    = low.find("mozart") != std::string::npos || low.find("mozard") != std::string::npos;
    bool isBeethoven = low.find("beethoven") != std::string::npos || low.find("betoven") != std::string::npos;
    bool isChopin    = low.find("chopin") != std::string::npos || low.find("nocturne") != std::string::npos;
    bool isBach      = low.find("bach") != std::string::npos || low.find("baroque") != std::string::npos || low.find("vivaldi") != std::string::npos;
    bool isClassical = isMozart || isBeethoven || isChopin || isBach || low.find("classical") != std::string::npos || low.find("sonata") != std::string::npos;
    bool isJazz      = low.find("jazz") != std::string::npos || low.find("swing") != std::string::npos || low.find("miles") != std::string::npos;
    bool isBlues     = low.find("blues") != std::string::npos;
    bool isRock      = low.find("rock") != std::string::npos || low.find("metal") != std::string::npos || isHotelCal;
    bool isLofi      = low.find("lo-fi") != std::string::npos || low.find("lofi") != std::string::npos || low.find("chill") != std::string::npos;
    bool isDisco     = low.find("disco") != std::string::npos || low.find("funk") != std::string::npos;
    bool isAnime     = low.find("anime") != std::string::npos || low.find("ost") != std::string::npos || low.find("emotional") != std::string::npos;
    bool isSynth     = low.find("synth") != std::string::npos || low.find("cyber") != std::string::npos || low.find("electronic") != std::string::npos;
    bool isEpic      = low.find("epic") != std::string::npos || low.find("orchestra") != std::string::npos || low.find("cinematic") != std::string::npos;
    bool wantsAdLib  = (engineMode == 2) || low.find("adlib") != std::string::npos || low.find("opl") != std::string::npos || low.find("8-bit") != std::string::npos;
    bool wantsCustom = (engineMode == 3) || low.find("subtractive") != std::string::npos || low.find("custom synth") != std::string::npos;

    if (isHotelCal) {
        plan.style = "Spanish Classic Rock Ballad (Hotel California Vibe)";
        plan.bpm = 75.0; plan.keyRootPc = 11; plan.scale = "harmonic_minor"; // B minor
        plan.chordProgression = "i - V - VII - IV - VI - III - iv - V";
    } else if (isMozart && isBeethoven) {
        plan.style = "Mozart Classical Allegro + Beethoven Symphonic";
        plan.bpm = 132.0; plan.keyRootPc = 2; plan.scale = "major";
        plan.chordProgression = "I - V - vi - IV - ii - V - I - V";
    } else if (isMozart) {
        plan.style = "Mozart Classical Allegro";
        plan.bpm = 134.0; plan.keyRootPc = 0; plan.scale = "major";
        plan.chordProgression = "I - IV - V - I - vi - ii - V - I";
    } else if (isBeethoven) {
        plan.style = "Beethoven Dramatic Symphonic";
        plan.bpm = 124.0; plan.keyRootPc = 0; plan.scale = "harmonic_minor";
        plan.chordProgression = "i - V - i - iv - VI - V - i - V";
    } else if (isChopin) {
        plan.style = "Chopin Romantic Nocturne";
        plan.bpm = 84.0; plan.keyRootPc = 3; plan.scale = "minor";
        plan.chordProgression = "i - iv - VII - III - VI - ii - V - i";
    } else if (isBach) {
        plan.style = "Baroque Counterpoint";
        plan.bpm = 118.0; plan.keyRootPc = 2; plan.scale = "harmonic_minor";
        plan.chordProgression = "i - iv - V - i - VI - ii - V - i";
    } else if (isEpic) {
        plan.style = "Epic Cinematic Orchestra";
        plan.bpm = 128.0; plan.keyRootPc = 2; plan.scale = "minor";
        plan.chordProgression = "i - VI - III - VII - iv - i - V - i";
    } else if (isClassical) {
        plan.style = "Classical Chamber Ensemble";
        plan.bpm = 120.0; plan.keyRootPc = 7; plan.scale = "major";
        plan.chordProgression = "I - V - vi - iii - IV - I - IV - V";
    } else if (isJazz) {
        plan.style = "Modern Jazz Ensemble";
        plan.bpm = 116.0; plan.keyRootPc = 5; plan.scale = "dorian";
        plan.chordProgression = "ii7 - V7 - Imaj7 - vi7";
    } else if (isBlues) {
        plan.style = "Expressive Blues Band";
        plan.bpm = 96.0; plan.keyRootPc = 9; plan.scale = "pentatonic_minor";
        plan.chordProgression = "i - i - iv - i - V - iv - i - V";
    } else if (isRock) {
        plan.style = "Energetic Rock Band";
        plan.bpm = 134.0; plan.keyRootPc = 4; plan.scale = "minor";
        plan.chordProgression = "i - VII - VI - V";
    } else if (isLofi) {
        plan.style = "Lo-Fi Chill Groove";
        plan.bpm = 82.0; plan.keyRootPc = 5; plan.scale = "dorian";
        plan.chordProgression = "ii7 - V7 - Imaj7 - IVmaj7";
    } else if (isDisco) {
        plan.style = "Funk / Disco Band";
        plan.bpm = 122.0; plan.keyRootPc = 9; plan.scale = "dorian";
        plan.chordProgression = "i - IV - i - VII";
    } else if (isSynth) {
        plan.style = "Neon Synthwave Live";
        plan.bpm = 118.0; plan.keyRootPc = 9; plan.scale = "minor";
        plan.chordProgression = "i - VI - III - VII";
    } else if (isAnime) {
        plan.style = "Emotional Anime OST Ensemble";
        plan.bpm = 106.0; plan.keyRootPc = 9; plan.scale = "minor";
        plan.chordProgression = "VI - VII - i - III";
    } else {
        plan.style = "Autonomous AI Live Band";
        plan.bpm = 114.0; plan.keyRootPc = static_cast<int>((nextR() % 6) * 2); plan.scale = "minor";
        plan.chordProgression = "i - VI - III - VII";
    }

    double explicitBpm = parseExplicitBpm(low);
    if (explicitBpm > 0.0) plan.bpm = explicitBpm;

    // 2. Determine Instrument Count & Exact Ensemble!
    //    - If user explicitly wrote "use 3 instruments", "5 instruments", "10 instruments", STRICTLY enforce that count!
    //    - If user listed specific instruments ("piano + drums + cello"), include all of them!
    //    - If user wrote a song/vibe ("play hotel california"), AI decides how many & which instruments autonomously!
    int explicitCount = parseExplicitInstrumentCount(low);
    plan.requestedCount = explicitCount;
    auto namedInsts = extractAllInstrumentsFromPrompt(low);
    bool forbidDrums = (low.find("no drum") != std::string::npos || low.find("without drum") != std::string::npos);

    auto pickEngine = [&](const InstrumentMatch& im, size_t slotIdx) -> SynthEngineType {
        if (engineMode == 1) return im.isDrums ? SynthEngineType::AdLibOPL : SynthEngineType::FluidSynth;
        if (engineMode == 2 || wantsAdLib) return SynthEngineType::AdLibOPL;
        if (engineMode == 3 || wantsCustom) return im.isDrums ? SynthEngineType::AdLibOPL : SynthEngineType::CustomSynth;
        if (im.forceEngine) return im.preferredEngine;
        if (im.isDrums) return SynthEngineType::AdLibOPL;
        // Hybrid AI color: blend FluidSynth with CustomSynth/AdLib on synth/electronic/pad/bell slots!
        if (isSynth && (slotIdx % 2 == 0)) return SynthEngineType::CustomSynth;
        if (im.prog >= 80 && im.prog <= 103) return (slotIdx % 2 == 0) ? SynthEngineType::CustomSynth : SynthEngineType::AdLibOPL;
        return im.preferredEngine;
    };

    // Curated style-matched full instrument pool (up to 15 distinct instruments so 2, 3, 5, 10, or 15 instruments all sound rich!)
    std::vector<InstrumentMatch> stylePool;
    if (isHotelCal) {
        stylePool = {
            {25, false, "12-String Acoustic Guitar", SynthEngineType::FluidSynth, false},
            {29, false, "Overdriven Twin Lead Guitar", SynthEngineType::FluidSynth, false},
            {33, false, "Electric Finger Bass", SynthEngineType::FluidSynth, false},
            {0,  true,  "Live Rock Drum Kit", SynthEngineType::AdLibOPL, false},
            {24, false, "Spanish Nylon Guitar", SynthEngineType::FluidSynth, false},
            {18, false, "Warm Hammond Organ", SynthEngineType::CustomSynth, false},
            {48, false, "Warm Background Strings", SynthEngineType::FluidSynth, false},
            {27, false, "Clean Rhythm Guitar", SynthEngineType::FluidSynth, false},
            {89, false, "Warm Analog Pad", SynthEngineType::CustomSynth, true},
            {11, false, "Vibraphone Accent", SynthEngineType::FluidSynth, false}
        };
    } else if (isJazz) {
        stylePool = {
            {65, false, "Alto Saxophone", SynthEngineType::FluidSynth, false},
            {4,  false, "Vintage Rhodes EP", SynthEngineType::CustomSynth, false},
            {32, false, "Upright Acoustic Bass", SynthEngineType::FluidSynth, false},
            {0,  true,  "Jazz Brush Drum Kit", SynthEngineType::AdLibOPL, false},
            {56, false, "Muted Jazz Trumpet", SynthEngineType::FluidSynth, false},
            {26, false, "Hollowbody Jazz Guitar", SynthEngineType::FluidSynth, false},
            {11, false, "Jazz Vibraphone", SynthEngineType::FluidSynth, false},
            {71, false, "Clarinet", SynthEngineType::FluidSynth, false},
            {18, false, "Jazz Organ", SynthEngineType::AdLibOPL, false},
            {48, false, "Studio Strings", SynthEngineType::FluidSynth, false}
        };
    } else if (isSynth) {
        stylePool = {
            {81, false, "Neon Sawtooth Synth Lead", SynthEngineType::CustomSynth, true},
            {38, false, "Analog Synth Bass", SynthEngineType::CustomSynth, true},
            {0,  true,  "Electronic Drum Machine", SynthEngineType::AdLibOPL, false},
            {89, false, "Warm Juno Analog Pad", SynthEngineType::CustomSynth, true},
            {80, false, "AdLib FM Arpeggiator", SynthEngineType::AdLibOPL, true},
            {5,  false, "FM Crystal EP", SynthEngineType::AdLibOPL, false},
            {62, false, "Synth Brass", SynthEngineType::CustomSynth, false},
            {98, false, "Crystal Shimmer Bell", SynthEngineType::CustomSynth, false},
            {27, false, "Chorus Clean Guitar", SynthEngineType::FluidSynth, false},
            {50, false, "Synth Strings", SynthEngineType::CustomSynth, false}
        };
    } else if (isEpic || isClassical) {
        stylePool = {
            {0,  false, "Concert Grand Piano", SynthEngineType::FluidSynth, false},
            {48, false, "Symphonic Strings", SynthEngineType::FluidSynth, false},
            {42, false, "Expressive Solo Cello", SynthEngineType::FluidSynth, false},
            {60, false, "Heroic French Horn", SynthEngineType::FluidSynth, false},
            {0,  true,  "Symphonic Percussion & Drums", SynthEngineType::AdLibOPL, false},
            {40, false, "Solo Violin", SynthEngineType::FluidSynth, false},
            {73, false, "Concert Flute", SynthEngineType::FluidSynth, false},
            {43, false, "Orchestral Contrabass", SynthEngineType::FluidSynth, false},
            {46, false, "Concert Harp", SynthEngineType::FluidSynth, false},
            {52, false, "Ethereal Choir", SynthEngineType::FluidSynth, false},
            {56, false, "Orchestral Trumpet", SynthEngineType::FluidSynth, false},
            {68, false, "Orchestral Oboe", SynthEngineType::FluidSynth, false}
        };
    } else if (isRock || isBlues) {
        stylePool = {
            {29, false, "Overdriven Lead Guitar", SynthEngineType::FluidSynth, false},
            {30, false, "Rhythm Power Guitar", SynthEngineType::FluidSynth, false},
            {33, false, "Electric Rock Bass", SynthEngineType::FluidSynth, false},
            {0,  true,  "Live Rock Drum Kit", SynthEngineType::AdLibOPL, false},
            {18, false, "Rock Hammond Organ", SynthEngineType::AdLibOPL, false},
            {0,  false, "Rock Acoustic Piano", SynthEngineType::FluidSynth, false},
            {22, false, "Blues Harmonica", SynthEngineType::FluidSynth, false},
            {81, false, "Analog Synth Solo", SynthEngineType::CustomSynth, true},
            {48, false, "Arena Strings", SynthEngineType::FluidSynth, false},
            {25, false, "Acoustic Steel Guitar", SynthEngineType::FluidSynth, false}
        };
    } else {
        // Anime / Pop / Lo-Fi / General Concert Band
        stylePool = {
            {0,  false, "Acoustic Grand Piano", SynthEngineType::FluidSynth, false},
            {48, false, "Soaring Strings", SynthEngineType::FluidSynth, false},
            {33, false, "Warm Electric Bass", SynthEngineType::FluidSynth, false},
            {0,  true,  "Live Drum Kit", SynthEngineType::AdLibOPL, false},
            {25, false, "Acoustic Guitar", SynthEngineType::FluidSynth, false},
            {40, false, "Solo Violin", SynthEngineType::FluidSynth, false},
            {73, false, "Concert Flute", SynthEngineType::FluidSynth, false},
            {89, false, "Dreamy Synth Pad", SynthEngineType::CustomSynth, true},
            {46, false, "Orchestral Harp", SynthEngineType::FluidSynth, false},
            {10, false, "Crystal Music Box", SynthEngineType::AdLibOPL, false},
            {42, false, "Solo Cello", SynthEngineType::FluidSynth, false},
            {4,  false, "Vintage Electric Piano", SynthEngineType::CustomSynth, false}
        };
    }
    // Add extra fallback GM voices up to 15 slots
    static const InstrumentMatch kExtraFill[] = {
        {12, false, "Marimba", SynthEngineType::FluidSynth, false},
        {107,false, "Japanese Koto", SynthEngineType::FluidSynth, false},
        {61, false, "Brass Section", SynthEngineType::FluidSynth, false},
        {71, false, "Clarinet", SynthEngineType::FluidSynth, false},
        {19, false, "Pipe Organ", SynthEngineType::AdLibOPL, false}
    };
    for (const auto& ef : kExtraFill) stylePool.push_back(ef);

    // Decide target instrument count:
    int targetCount = explicitCount;
    if (targetCount <= 0) {
        if (!namedInsts.empty()) {
            // If user explicitly named instruments (e.g. "Mozart piano + Beethoven drums" = 2, or "piano, violin, cello, drums" = 4),
            // honor the exact instruments they named; if they only named 1 instrument in a general song prompt, build a 4-piece band around it!
            if (namedInsts.size() >= 2) targetCount = static_cast<int>(namedInsts.size());
            else targetCount = (low.find("solo") != std::string::npos) ? 1 : 4;
        } else if (isHotelCal || isEpic) {
            targetCount = 5; // Full 5-instrument band/ensemble autonomously!
        } else if (isJazz || isRock || isDisco || isSynth || isAnime) {
            targetCount = 4; // Autonomous 4-piece band
        } else {
            targetCount = 3 + static_cast<int>(nextR() % 3); // 3..5 instruments autonomously
        }
    }
    targetCount = std::clamp(targetCount, 1, 15);

    // Assemble final deduplicated instrument list (named prompt instruments FIRST, then filled from stylePool up to targetCount)
    std::vector<InstrumentMatch> chosen;
    bool hasDrumsChosen = false;
    std::set<int> usedProgs;

    for (const auto& nm : namedInsts) {
        if (static_cast<int>(chosen.size()) >= targetCount) break;
        if (nm.isDrums) {
            if (forbidDrums || hasDrumsChosen) continue;
            hasDrumsChosen = true;
            chosen.push_back(nm);
        } else {
            if (usedProgs.count(nm.prog)) continue;
            usedProgs.insert(nm.prog);
            chosen.push_back(nm);
        }
    }

    for (const auto& sp : stylePool) {
        if (static_cast<int>(chosen.size()) >= targetCount) break;
        if (sp.isDrums) {
            if (forbidDrums || hasDrumsChosen || (isChopin && explicitCount == 0)) continue;
            hasDrumsChosen = true;
            chosen.push_back(sp);
        } else {
            if (usedProgs.count(sp.prog)) continue;
            usedProgs.insert(sp.prog);
            chosen.push_back(sp);
        }
    }

    // Ensure at least 1 melodic instrument is first (if user wrote "drums + piano", put piano as slot 0 lead and drums after)
    for (size_t i = 0; i < chosen.size(); ++i) {
        if (!chosen[i].isDrums) {
            if (i != 0) std::swap(chosen[0], chosen[i]);
            break;
        }
    }

    // Optional LLM Director refinement for 3B/7B/8B models
    if (allowLlm && ai.isModelLoaded() && !isMidiTokenSpecialistModel(ai.activeMeta())) {
        std::ostringstream sys;
        sys << "You are a live band music director. Output ONLY valid JSON planning a live performance. "
            << "Schema: {\"style\":\"...\",\"bpm\":110,\"key\":\"B\",\"scale\":\"minor\","
            << "\"chords\":\"i - V - VII - IV\",\"instruments\":[{\"name\":\"12-String Guitar\",\"program\":25,\"drums\":false}]}";
        std::ostringstream up;
        up << "Plan a live performance for: \"" << prompt << "\". ";
        if (explicitCount > 0) up << "MUST use EXACTLY " << explicitCount << " instruments!";
        else up << "Decide the ideal number of instruments (between 2 and 8) and exact GM programs (0-127) yourself.";
        auto r = ai.generateSync(sys.str(), up.str(), nullptr, true, 320, 0.85f, rng);
        std::string js = extractJsonObject(r.text);
        if (r.success && !js.empty()) {
            try {
                json j = json::parse(js);
                plan.style = j.value("style", plan.style);
                if (explicitBpm <= 0.0) plan.bpm = std::clamp<double>(jsonFloat(j, "bpm", static_cast<float>(plan.bpm)), 52.0, 196.0);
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

                if (namedInsts.empty() && j.contains("instruments") && j["instruments"].is_array() && !j["instruments"].empty()) {
                    std::vector<InstrumentMatch> llmChosen;
                    bool llmDrums = false;
                    for (const auto& ji : j["instruments"]) {
                        bool isD = ji.value("drums", false) && !forbidDrums;
                        if (isD && llmDrums) continue;
                        if (isD) llmDrums = true;
                        uint8_t pr = static_cast<uint8_t>(std::clamp(jsonInt(ji, "program", 0), 0, 127));
                        std::string nm = ji.value("name", isD ? std::string("Live Drum Kit") : std::string(gmInstrumentNames()[pr]));
                        llmChosen.push_back({pr, isD, nm, isD ? SynthEngineType::AdLibOPL : SynthEngineType::FluidSynth, false});
                        if (static_cast<int>(llmChosen.size()) >= (explicitCount > 0 ? explicitCount : 12)) break;
                    }
                    if (!llmChosen.empty()) {
                        while (explicitCount > 0 && static_cast<int>(llmChosen.size()) < explicitCount) {
                            for (const auto& sp : stylePool) {
                                if (sp.isDrums && llmDrums) continue;
                                llmChosen.push_back(sp);
                                if (sp.isDrums) llmDrums = true;
                                break;
                            }
                        }
                        chosen = std::move(llmChosen);
                    }
                }
                plan.plannedByLlm = true;
            } catch (...) {}
        }
    }

    // Assign clean unique MIDI channels (0..8, 10..15 for melodic, 9 for Drums) & musical roles!
    static const char* kMelodicRoles[] = {
        "Lead Solo", "Arpeggio / Harmony", "Bassline", "Counter-Melody",
        "Ensemble Pad", "Rhythm Comp", "Brass / Winds", "Crystal Accent",
        "Harmony Layer 2", "Solo Partner", "Ostinato", "Sub / Low Strings",
        "High Voice", "Percussive Mallet", "Chorus Texture"
    };
    uint8_t nextMelChan = 0;
    size_t melRoleIdx = 0;
    bool assignedBassRole = false;

    for (size_t i = 0; i < chosen.size(); ++i) {
        const auto& c = chosen[i];
        LiveJamInstrumentSlot slot;
        slot.name = c.label;
        slot.program = c.prog;
        slot.isDrums = c.isDrums;
        slot.engine = pickEngine(c, i);
        if (c.isDrums) {
            slot.channel = 9;
            slot.role = "Drums";
        } else {
            if (nextMelChan == 9) ++nextMelChan;
            slot.channel = std::min<uint8_t>(15, nextMelChan++);
            bool isBassProg = (c.prog >= 32 && c.prog <= 39) || c.prog == 43 || c.prog == 58;
            if (i == 0 && !isBassProg) {
                slot.role = "Lead Solo";
                melRoleIdx = std::max<size_t>(melRoleIdx, 1);
            } else if (!assignedBassRole && (isBassProg || (i == 2 && chosen.size() >= 3))) {
                slot.role = "Bassline";
                assignedBassRole = true;
            } else {
                if (melRoleIdx == 2) ++melRoleIdx; // skip "Bassline" label if already handled
                slot.role = kMelodicRoles[std::min<size_t>(melRoleIdx++, 14)];
            }
        }
        plan.instruments.push_back(std::move(slot));
    }

    return plan;
}

bool AiComposer::composeLiveJamEnsemblePhrase(LibInferEngine& ai, const LiveJamPlan& plan,
                                              const std::string& prompt, float soloComplexity,
                                              uint32_t phraseIndex, bool useLocalLlm,
                                              MidiSong& outPhrase, std::string& statusMsg,
                                              int barsOverride) {
    const int totalBars = std::clamp(barsOverride, 4, 8);
    const float comp = std::clamp(soloComplexity, 0.1f, 1.0f);
    const std::string sLow = toLowerCopy(plan.style + " " + prompt);
    const bool isHotelCal  = sLow.find("hotel california") != std::string::npos || sLow.find("spanish") != std::string::npos;
    const bool isClassical = sLow.find("mozart") != std::string::npos || sLow.find("beethoven") != std::string::npos ||
                             sLow.find("classical") != std::string::npos || sLow.find("chopin") != std::string::npos ||
                             sLow.find("bach") != std::string::npos || sLow.find("baroque") != std::string::npos;
    const bool isJazz      = sLow.find("jazz") != std::string::npos || sLow.find("swing") != std::string::npos;
    const bool isDisco     = sLow.find("disco") != std::string::npos || sLow.find("funk") != std::string::npos || sLow.find("synth") != std::string::npos;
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

    std::vector<LiveJamInstrumentSlot> activeSlots = plan.instruments;
    if (activeSlots.empty()) {
        activeSlots.push_back({"Acoustic Grand Piano", "Lead Solo", 0, 0, false, SynthEngineType::FluidSynth});
    }

    uint32_t seed = freshRandomSeed() ^ (phraseIndex * 2654435761u + 97u);
    auto nextRand = [&]() -> uint32_t { seed = seed * 1664525u + 1013904223u; return seed; };

    // Evolve harmonic color & groove feel on every phrase so Live Jam NEVER repeats the same 20s loop!
    const int chordShift = static_cast<int>((phraseIndex * 2 + (nextRand() % 3)) % std::max<size_t>(1, chords.size()));
    const int bassStyle = static_cast<int>(nextRand() % 4);
    const int drumFeel = static_cast<int>(nextRand() % 3);

    auto scalePitch = [&](int rawPitch, int lo, int hi) -> uint8_t {
        return MusicTheory::snapPitchToScale(static_cast<uint8_t>(std::clamp(rawPitch, lo, hi)), plan.keyRootPc, plan.scale);
    };

    std::vector<MidiTrack> tracks;
    tracks.reserve(activeSlots.size());
    for (const auto& sl : activeSlots) {
        MidiTrack tr;
        tr.name = sl.name + " [" + sl.role + "]";
        tr.channel = sl.isDrums ? 9 : sl.channel;
        tr.program = sl.program;
        tr.engine = sl.engine;
        tr.volume = (sl.role == "Lead Solo") ? 0.94f : (sl.isDrums ? 0.82f : (sl.role == "Bassline" ? 0.86f : 0.70f));
        tracks.push_back(std::move(tr));
    }

    int curLeadPitch = 68 + plan.keyRootPc + static_cast<int>(nextRand() % 9);
    int curCounterPitch = 62 + plan.keyRootPc + static_cast<int>(nextRand() % 7);

    for (int bar = 0; bar < totalBars; ++bar) {
        const auto& ch = chords[(bar + chordShift + ((bar >= 4 && (nextRand() % 4 == 0)) ? 1 : 0)) % chords.size()];
        const uint64_t barTick = static_cast<uint64_t>(bar) * tBar;
        const bool isCadenceBar = (bar == totalBars - 1) || (bar == totalBars / 2 - 1);
        const bool isClimax = (bar >= totalBars / 2 && bar < totalBars - 1);

        for (size_t ti = 0; ti < activeSlots.size(); ++ti) {
            const auto& sl = activeSlots[ti];
            auto& tr = tracks[ti];

            if (sl.isDrums || tr.channel == 9) {
                // Live Drum Kit performance
                if (isClassical) {
                    tr.notes.push_back({song.allocateNoteId(), barTick, 150, 9, 36, static_cast<uint8_t>(isClimax ? 114 : 102), false});
                    tr.notes.push_back({song.allocateNoteId(), barTick + tBeat * 2, 150, 9, 36, 98, false});
                    tr.notes.push_back({song.allocateNoteId(), barTick + tBeat, 110, 9, 38, 92, false});
                    tr.notes.push_back({song.allocateNoteId(), barTick + tBeat * 3, 110, 9, 38, 96, false});
                    for (int b = 0; b < 4; ++b)
                        tr.notes.push_back({song.allocateNoteId(), barTick + b * tBeat, 85, 9, 42, 68, false});
                } else if (isJazz) {
                    for (int b = 0; b < 4; ++b) {
                        uint64_t bt = barTick + b * tBeat;
                        tr.notes.push_back({song.allocateNoteId(), bt, 110, 9, 51, 80, false});
                        if (b == 1 || b == 3) {
                            tr.notes.push_back({song.allocateNoteId(), bt + (tBeat * 2) / 3, 90, 9, 51, 68, false});
                            tr.notes.push_back({song.allocateNoteId(), bt, 95, 9, 44, 72, false});
                        }
                        if (b == 0) tr.notes.push_back({song.allocateNoteId(), bt, 110, 9, 36, 86, false});
                    }
                } else {
                    for (int b = 0; b < 4; ++b) {
                        uint64_t bt = barTick + b * tBeat;
                        if (isDisco || b == 0 || b == 2 || (drumFeel == 1 && b == 3 && (nextRand() % 2 == 0)))
                            tr.notes.push_back({song.allocateNoteId(), bt, 120, 9, 36, 106, false});
                        if (b == 1 || b == 3) tr.notes.push_back({song.allocateNoteId(), bt, 120, 9, 38, 98, false});
                        uint8_t hatP = (drumFeel == 2 || isClimax) ? 51 : 42;
                        tr.notes.push_back({song.allocateNoteId(), bt, 85, 9, hatP, 74, false});
                        if (drumFeel != 0 || (nextRand() % 3 != 0)) {
                            tr.notes.push_back({song.allocateNoteId(), bt + tBeat / 2, 85, 9,
                                                static_cast<uint8_t>(isDisco ? 46 : hatP), 64, false});
                        }
                    }
                    // Expressive tom fill into phrase boundary
                    if (bar == totalBars - 1 && comp >= 0.45f) {
                        uint8_t toms[4] = {48, 47, 45, 43};
                        for (int f = 0; f < 4; ++f) {
                            tr.notes.push_back({song.allocateNoteId(), barTick + tBeat * 3 + f * (tBeat / 4),
                                                90, 9, toms[f], static_cast<uint8_t>(88 + f * 7), false});
                        }
                    }
                }
                if (bar == 0 || (isClimax && bar == totalBars / 2)) {
                    tr.notes.push_back({song.allocateNoteId(), barTick, 240, 9, 49, 100, false});
                }
                continue;
            }

            if (ti == 0 || sl.role == "Lead Solo") {
                // Soloist Lead Track (also adds left-hand chords if solo 1-instrument keyboard!)
                bool soloKeyboard = (activeSlots.size() == 1 && (sl.program <= 7 || sl.program == 19));
                if (soloKeyboard) {
                    for (int s = 0; s < 8; ++s) {
                        uint8_t lp = scalePitch(48 + plan.keyRootPc + ch[s % ch.size()], 38, 59);
                        tr.notes.push_back({song.allocateNoteId(), barTick + s * (tBeat / 2), tBeat / 2 - 20,
                                            tr.channel, lp, static_cast<uint8_t>(s % 4 == 0 ? 76 : 58), false});
                    }
                }
                // For Hotel California 12-string lead intro on phrase 0, open with sparkling 16th/8th Spanish arpeggio before soaring solo!
                int subdiv = (comp >= 0.72f) ? 4 : ((comp >= 0.38f) ? 2 : 1);
                int steps = 4 * subdiv;
                uint64_t stepT = tBar / static_cast<uint64_t>(steps);
                int motif = static_cast<int>((bar + phraseIndex + (nextRand() % 3)) % 3);
                int runDir = ((bar + phraseIndex) % 2 == 0) ? 1 : -1;

                for (int s = 0; s < steps; ++s) {
                    uint64_t t = barTick + static_cast<uint64_t>(s) * stepT;
                    if (isJazz && subdiv == 2 && (s % 2 == 1)) t += stepT / 6;
                    if (isCadenceBar && s >= (steps * 3) / 4) continue;
                    if (isCadenceBar && s == (steps * 3) / 4 - 1) {
                        uint8_t resolveP = scalePitch(72 + plan.keyRootPc + ch[0], 60, 88);
                        tr.notes.push_back({song.allocateNoteId(), t, tBeat + tBeat / 2, tr.channel, resolveP, 106, false});
                        curLeadPitch = resolveP;
                        break;
                    }
                    if (s > 0 && (s % subdiv != 0) && (nextRand() % 100) < static_cast<uint32_t>(36 - comp * 24.0f)) continue;

                    int nextP = curLeadPitch;
                    if (isHotelCal && phraseIndex == 0 && bar < 4) {
                        // Iconic picked chord arpeggio rise & fall
                        int arpOrd[8] = {0, 1, 2, 1, 3 % static_cast<int>(ch.size()), 2, 1, 2};
                        int deg = ch[arpOrd[s % 8] % ch.size()] + ((s % 8 >= 3 && s % 8 <= 5) ? 12 : 0);
                        nextP = scalePitch(60 + plan.keyRootPc + deg, 58, 86);
                    } else if (s == 0) {
                        int ct = ch[nextRand() % ch.size()];
                        nextP = scalePitch(72 + plan.keyRootPc + ct + (isClimax ? 5 : 0), 62, 88);
                    } else if (motif == 0) {
                        int stepSemi = runDir * ((nextRand() % 3 == 0) ? 2 : 1);
                        if (curLeadPitch > 85) runDir = -1;
                        if (curLeadPitch < 65) runDir = 1;
                        nextP = scalePitch(curLeadPitch + stepSemi * 2, 62, 89);
                    } else if (motif == 1) {
                        int octShift = (s / std::max(1, static_cast<int>(ch.size()))) % 2 == 1 ? 12 : 0;
                        nextP = scalePitch(60 + plan.keyRootPc + ch[s % ch.size()] + octShift, 60, 90);
                    } else {
                        int delta = static_cast<int>(nextRand() % 5) - 2;
                        nextP = scalePitch(curLeadPitch + delta * 2, 62, 88);
                    }
                    curLeadPitch = nextP;
                    double arch = std::sin(3.14159265 * (static_cast<double>(s) / std::max(1, steps)));
                    int vel = static_cast<int>(82 + arch * 22 + (s % subdiv == 0 ? 10 : 0) + (isClimax ? 8 : 0));
                    tr.notes.push_back({song.allocateNoteId(), t, std::max<uint64_t>(75, stepT - 15), tr.channel,
                                        static_cast<uint8_t>(std::clamp(nextP, 55, 93)),
                                        static_cast<uint8_t>(std::clamp(vel, 55, 124)), false});
                }
            } else if (sl.role == "Bassline") {
                uint8_t rootB = scalePitch(36 + plan.keyRootPc + (ch[0] % 12), 28, 52);
                uint8_t fifthB = scalePitch(rootB + 7, 34, 58);
                if (isJazz) {
                    for (int b = 0; b < 4; ++b) {
                        int deg = (b == 0) ? 0 : (b == 1 ? 3 : (b == 2 ? 7 : 10));
                        tr.notes.push_back({song.allocateNoteId(), barTick + b * tBeat, tBeat - 25, tr.channel,
                                            scalePitch(rootB + deg, 28, 56), 92, false});
                    }
                } else if (isDisco) {
                    for (int s = 0; s < 8; ++s) {
                        uint8_t bp = (s % 2 == 0) ? rootB : static_cast<uint8_t>(std::min(60, rootB + 12));
                        tr.notes.push_back({song.allocateNoteId(), barTick + s * (tBeat / 2), tBeat / 2 - 18, tr.channel,
                                            bp, static_cast<uint8_t>(s % 2 == 0 ? 102 : 86), false});
                    }
                } else if (bassStyle == 1) {
                    for (int b = 0; b < 4; ++b) {
                        uint8_t bp = (b == 0) ? rootB : ((b == 2) ? fifthB : scalePitch(rootB + ch[b % ch.size()], 28, 56));
                        tr.notes.push_back({song.allocateNoteId(), barTick + b * tBeat, tBeat - 20, tr.channel, bp, 92, false});
                    }
                } else if (bassStyle == 2) {
                    tr.notes.push_back({song.allocateNoteId(), barTick, tBeat * 3 / 2 - 20, tr.channel, rootB, 98, false});
                    tr.notes.push_back({song.allocateNoteId(), barTick + tBeat * 3 / 2, tBeat / 2 - 15, tr.channel, fifthB, 86, false});
                    tr.notes.push_back({song.allocateNoteId(), barTick + tBeat * 2, tBeat - 20, tr.channel, rootB, 92, false});
                    tr.notes.push_back({song.allocateNoteId(), barTick + tBeat * 3, tBeat - 20, tr.channel, fifthB, 88, false});
                } else {
                    tr.notes.push_back({song.allocateNoteId(), barTick, tBeat * 2 - 25, tr.channel, rootB, 96, false});
                    tr.notes.push_back({song.allocateNoteId(), barTick + tBeat * 2, tBeat - 25, tr.channel, fifthB, 86, false});
                    tr.notes.push_back({song.allocateNoteId(), barTick + tBeat * 3, tBeat - 25, tr.channel, rootB, 90, false});
                }
            } else if (sl.role == "Arpeggio / Harmony" || ti == 1) {
                // Picked 8th-note arpeggio (essential for 12-string guitar / harp / piano partner!)
                for (int s = 0; s < 8; ++s) {
                    int deg = ch[s % ch.size()] + ((s >= 3 && s <= 5) ? 12 : 0);
                    uint8_t ap = scalePitch(48 + plan.keyRootPc + deg, 42, 76);
                    tr.notes.push_back({song.allocateNoteId(), barTick + s * (tBeat / 2), tBeat / 2 - 15, tr.channel,
                                        ap, static_cast<uint8_t>(s % 4 == 0 ? 80 : 64), false});
                }
            } else if (sl.role == "Counter-Melody" || sl.role == "Solo Partner") {
                for (int b = 0; b < 4; ++b) {
                    if ((b + bar) % 2 == 0 || isClimax) {
                        int delta = static_cast<int>(nextRand() % 5) - 2;
                        curCounterPitch = scalePitch(curCounterPitch + delta * 2, 55, 82);
                        tr.notes.push_back({song.allocateNoteId(), barTick + b * tBeat + tBeat / 2, tBeat - 20, tr.channel,
                                            static_cast<uint8_t>(curCounterPitch), 76, false});
                    }
                }
            } else if (sl.role == "Ensemble Pad" || sl.role == "Harmony Layer 2" || sl.role == "Chorus Texture") {
                for (size_t ci = 0; ci < std::min<size_t>(3, ch.size()); ++ci) {
                    uint8_t pp = scalePitch(48 + plan.keyRootPc + ch[ci], 40, 74);
                    tr.notes.push_back({song.allocateNoteId(), barTick, tBar - 25, tr.channel, pp, 60, false});
                }
            } else if (sl.role == "Rhythm Comp" || sl.role == "Ostinato") {
                for (int b = 0; b < 4; ++b) {
                    if (b % 2 == 1 || isDisco) {
                        for (size_t ci = 0; ci < std::min<size_t>(2, ch.size()); ++ci) {
                            uint8_t cp = scalePitch(52 + plan.keyRootPc + ch[(b + ci) % ch.size()], 44, 76);
                            tr.notes.push_back({song.allocateNoteId(), barTick + b * tBeat, tBeat / 2 - 10, tr.channel, cp, 72, false});
                        }
                    }
                }
            } else {
                // Brass / Winds / Crystal Accent / Additional Ensemble Voices (staggered entries so 10-instrument mixes stay crystal clear!)
                if ((bar + static_cast<int>(ti)) % 2 == 0 || isClimax) {
                    int baseOct = (sl.role == "Crystal Accent" || sl.role == "High Voice") ? 72 : 60;
                    uint8_t sp = scalePitch(baseOct + plan.keyRootPc + ch[ti % ch.size()], 48, 94);
                    uint64_t beatOff = static_cast<uint64_t>(ti % 4) * tBeat;
                    tr.notes.push_back({song.allocateNoteId(), barTick + beatOff, tBeat * 2 - 20, tr.channel, sp, 72, false});
                }
            }
        }
    }

    // Optional local GGUF improvisation splice onto Track 0 (Lead Solo) while keeping all N ensemble instruments locked in!
    bool usedLlm = false;
    if (useLocalLlm && ai.isModelLoaded() && !tracks.empty() && tracks[0].channel != 9) {
        static const char* kImprovMoods[8] = {
            "syncopated call-and-response with wide octave leaps",
            "fast virtuosic runs, grace notes, and expressive phrasing",
            "lyrical singing melody with unexpected rhythmic pauses",
            "bluesy chromatic passing tones and swinging triplets",
            "staccato rhythmic motif building to a soaring high climax",
            "cascading arpeggio waterfalls across two octaves",
            "playful melodic inversion and off-beat accents",
            "high-register sparkling ornaments and dramatic dynamic swells"
        };
        const int improvStyleIdx = static_cast<int>((phraseIndex + (nextRand() % 7)) % 8);
        const int regLow = (phraseIndex % 3 == 0) ? 58 : ((phraseIndex % 3 == 1) ? 64 : 69);
        const int regHigh = regLow + 22;
        const float improvTemp = 1.05f + static_cast<float>(nextRand() % 16) * 0.01f;

        CompositionRequest llmReq;
        llmReq.prompt = prompt + " — Improvise a completely NEW, non-repeating live solo (" +
                        kImprovMoods[improvStyleIdx] + ", register MIDI " + std::to_string(regLow) + "-" + std::to_string(regHigh) +
                        ", live take #" + std::to_string(phraseIndex + 1) + ")";
        llmReq.genre = plan.style;
        llmReq.mood = kImprovMoods[improvStyleIdx];
        llmReq.bpm = plan.bpm;
        llmReq.keyRootPc = plan.keyRootPc;
        llmReq.scale = plan.scale;
        llmReq.durationBars = totalBars;
        llmReq.numInstruments = 1;
        llmReq.includeDrums = false;
        llmReq.gmPrograms = {activeSlots[0].program};
        llmReq.chordProgression = plan.chordProgression;
        llmReq.grooveStyle = improvStyleIdx;
        llmReq.variationSeed = freshRandomSeed() ^ (phraseIndex * 0x9e3779b9u);

        MidiSong llmSolo;
        bool parsed = false;
        const bool specialist = isMidiTokenSpecialistModel(ai.activeMeta());
        if (specialist) {
            std::string msg;
            parsed = composeSong(ai, llmReq, llmSolo, msg, usedLlm) && usedLlm;
        } else {
            // Fast 480-token high-temperature live solo generation so Qwen2.5-7B finishes well before phrase end
            std::ostringstream sys, up;
            sys << "You are a live improvising " << activeSlots[0].name << " soloist. Output ONLY valid JSON: "
                << "{\"title\":\"Solo\",\"bpm\":" << static_cast<int>(plan.bpm)
                << ",\"tracks\":[{\"name\":\"Solo\",\"channel\":0,\"program\":" << static_cast<int>(activeSlots[0].program)
                << ",\"notes\":[{\"pitch\":67,\"start_beat\":0.0,\"dur_beats\":0.5,\"vel\":96}]}]}. "
                << "Never repeat previous phrases; invent fresh rhythms, syncopation, and melodic contours.";
            up << "Improvise an " << totalBars << "-bar (" << (totalBars * 4) << " beats) solo at "
               << static_cast<int>(plan.bpm) << " BPM in " << MusicTheory::pitchClassName(plan.keyRootPc) << " " << plan.scale
               << " (" << plan.style << "). Style: " << kImprovMoods[improvStyleIdx]
               << ". Range MIDI " << regLow << "-" << regHigh << ". Variation #" << (llmReq.variationSeed % 10000)
               << ". Prompt: " << prompt;
            auto r = ai.generateSync(sys.str(), up.str(), nullptr, /*enforceJsonGrammar=*/true,
                                     /*maxTokensOverride=*/480, improvTemp, llmReq.variationSeed);
            std::string perr;
            if (r.success && parseStructuredSongJson(r.text, llmReq, llmSolo, perr)) {
                parsed = true;
                usedLlm = true;
            }
        }

        if (parsed && !llmSolo.tracks.empty() && llmSolo.tracks[0].notes.size() >= 8) {
            MidiTrack mergedSolo = tracks[0];
            bool soloKeyboard = (activeSlots.size() == 1 && activeSlots[0].program <= 7);
            const uint64_t maxTicks = static_cast<uint64_t>(totalBars) * tBar;
            uint64_t llmMaxTick = 0;
            for (const auto& n : llmSolo.tracks[0].notes) {
                if (n.startTick < maxTicks) llmMaxTick = std::max(llmMaxTick, n.endTick());
            }
            if (!soloKeyboard) {
                // Keep theory-engine tail notes after llmMaxTick so the solo never drops silent mid-phrase
                mergedSolo.notes.erase(
                    std::remove_if(mergedSolo.notes.begin(), mergedSolo.notes.end(),
                                   [llmMaxTick](const MidiNote& n) { return n.startTick < llmMaxTick; }),
                    mergedSolo.notes.end());
            } else {
                mergedSolo.notes.erase(
                    std::remove_if(mergedSolo.notes.begin(), mergedSolo.notes.end(),
                                   [llmMaxTick](const MidiNote& n) { return n.pitch >= 60 && n.startTick < llmMaxTick; }),
                    mergedSolo.notes.end());
            }
            for (auto n : llmSolo.tracks[0].notes) {
                if (n.startTick >= maxTicks) continue;
                uint64_t maxDur = maxTicks - n.startTick;
                if (maxDur < 60) continue;
                n.durationTicks = std::clamp<uint64_t>(n.durationTicks, 60, maxDur);
                n.id = song.allocateNoteId();
                n.channel = tracks[0].channel;
                if (soloKeyboard && n.pitch < 60) n.pitch = static_cast<uint8_t>(std::min(90, n.pitch + 12));
                mergedSolo.notes.push_back(n);
            }
            std::sort(mergedSolo.notes.begin(), mergedSolo.notes.end(),
                      [](const MidiNote& a, const MidiNote& b) { return a.startTick < b.startTick; });
            tracks[0] = std::move(mergedSolo);
        }
    }

    const uint64_t phraseMaxTicks = static_cast<uint64_t>(totalBars) * tBar;
    for (auto& tr : tracks) {
        for (auto& n : tr.notes) {
            if (n.startTick < phraseMaxTicks && n.endTick() > phraseMaxTicks) {
                n.durationTicks = std::max<uint64_t>(60, phraseMaxTicks - n.startTick);
            }
        }
        tr.notes.erase(
            std::remove_if(tr.notes.begin(), tr.notes.end(),
                           [phraseMaxTicks](const MidiNote& n) { return n.startTick >= phraseMaxTicks; }),
            tr.notes.end());
        if (!tr.notes.empty()) song.tracks.push_back(std::move(tr));
    }
    outPhrase = std::move(song);
    statusMsg = "Live #" + std::to_string(phraseIndex + 1) + " | " + plan.style + " | " +
                std::to_string(outPhrase.tracks.size()) + " Inst (" + plan.summaryInstruments() + ")" +
                (usedLlm ? " [Local AI]" : "");
    return true;
}

bool AiComposer::composeLiveJamDuoPhrase(LibInferEngine& ai, const LiveJamPlan& plan,
                                         const std::string& prompt, float soloComplexity,
                                         uint32_t phraseIndex, bool useLocalLlm,
                                         MidiSong& outPhrase, std::string& statusMsg,
                                         int barsOverride) {
    return composeLiveJamEnsemblePhrase(ai, plan, prompt, soloComplexity, phraseIndex, useLocalLlm,
                                        outPhrase, statusMsg, barsOverride);
}

bool AiComposer::composeLiveJamPhrase(LibInferEngine& ai, const CompositionRequest& req,
                                      uint32_t phraseIndex, bool useLocalLlm,
                                      MidiSong& outPhrase, std::string& statusMsg) {
    LiveJamPlan plan = planLiveJamFromPrompt(ai, req.prompt, false);
    plan.bpm = req.bpm;
    plan.keyRootPc = req.keyRootPc;
    plan.scale = req.scale;
    return composeLiveJamEnsemblePhrase(ai, plan, req.prompt, req.melodyComplexity, phraseIndex, useLocalLlm,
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
    sub.variationSeed = freshRandomSeed();
    sub.grooveStyle = (req.grooveStyle + 1 + static_cast<int>(sub.variationSeed % 6)) % 8;
    sub.durationBars = std::max(2, static_cast<int>((target.endTick - target.startTick) / std::max<uint64_t>(1, ticksPerBar)));
    sub.useIntro = sub.useVerse = sub.useChorus = sub.useBridge = sub.useOutro = false;
    sub.targetSectionOnly = sectionName;

    MidiSong fresh;
    usedLocalLlm = false;
    if (ai.isModelLoaded()) {
        composeSong(ai, sub, fresh, statusMsg, usedLocalLlm);
    } else {
        fresh = buildTheorySong(sub, sub.variationSeed);
        statusMsg = "Regenerated section '" + sectionName + "' with fresh motif.";
    }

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

    auto makeArrTrack = [](const char* name, uint8_t ch, uint8_t prog, SynthEngineType eng, float vol) {
        MidiTrack t;
        t.name = name;
        t.channel = ch;
        t.program = prog;
        t.engine = eng;
        t.volume = vol;
        return t;
    };
    MidiTrack strings = makeArrTrack("Orchestral Strings", 1, 48, SynthEngineType::FluidSynth, 0.72f);
    MidiTrack brass   = makeArrTrack("French Horn / Brass", 2, 60, SynthEngineType::FluidSynth, 0.65f);
    MidiTrack bass    = makeArrTrack("Contrabass", 3, 43, SynthEngineType::FluidSynth, 0.80f);
    MidiTrack drums   = makeArrTrack("Orchestral Timpani & Kit", 9, 0, SynthEngineType::AdLibOPL, 0.75f);

    for (int b = 0; b < bars; ++b) {
        uint64_t bt = static_cast<uint64_t>(b) * ticksPerBar;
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
    std::string qLow = toLowerCopy(userQuestion);

    if (outTransformed) {
        if (qLow.find("piano-only") != std::string::npos || qLow.find("piano only") != std::string::npos) {
            MidiSong p = song;
            p.title = song.title + " (Piano Only)";
            MidiTrack merged;
            merged.name = "Solo Grand Piano";
            merged.channel = 0;
            merged.program = 0;
            merged.engine = SynthEngineType::FluidSynth;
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
            CompositionRequest req = autoPlanCompositionFromPrompt(ai, userQuestion, false);
            req.bpm = (qLow.find("emotional") != std::string::npos) ? std::max(72.0, rep.bpm * 0.85) : rep.bpm;
            req.keyRootPc = rep.keyRootPc;
            req.scale = (rep.isMinor || qLow.find("emotional") != std::string::npos) ? "minor" : "major";
            std::string st; bool used = false;
            composeSong(ai, req, *outTransformed, st, used);
            didTransform = true;
            return "Generated an original composition sharing key (" + rep.detectedKey + ") and mood. " + st;
        }
    }

    if (ai.isModelLoaded() && !isMidiTokenSpecialistModel(ai.activeMeta())) {
        std::string sys = "You are an expert music theorist analyzing factual MIDI telemetry. Never invent instruments or chords not present in the telemetry.";
        std::string prompt = "MIDI Telemetry:\n" + rep.summaryText + "\nInstruments: ";
        for (const auto& i : rep.instrumentation) prompt += i + "; ";
        prompt += "\nUser Question: " + userQuestion;
        auto r = ai.generateSync(sys, prompt);
        if (r.success) return r.text;
    }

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

    // Fresh high-entropy seed on EVERY generation so two runs NEVER output the same style/timbre!
    uint32_t seed = freshRandomSeed();
    uint32_t rng = seed;
    auto rand01 = [&]() -> float {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(rng & 0xFFFFu) / 65535.0f;
    };
    auto randRange = [&](float lo, float hi) -> float { return lo + (hi - lo) * rand01(); };

    static const char* kCreativePrefixes[] = {
        "Celestial", "Velvet", "Neon", "Obsidian", "Golden", "Crystal",
        "Analog", "Ethereal", "Midnight", "Radiant", "Sakura", "Prism",
        "Imperial", "Cyber", "Aurora", "Vintage"
    };
    int prefIdx = static_cast<int>((seed >> 5) % 16);
    {
        auto& hist = styleHistory();
        std::lock_guard<std::mutex> lk(hist.mtx);
        for (int t = 0; t < 16; ++t) {
            int cand = static_cast<int>((seed + t * 7) % 16);
            if (std::find(hist.recentInstArchetypes.begin(), hist.recentInstArchetypes.end(), cand) == hist.recentInstArchetypes.end()) {
                prefIdx = cand;
                break;
            }
        }
        hist.recentInstArchetypes.push_back(prefIdx);
        if (hist.recentInstArchetypes.size() > 6) hist.recentInstArchetypes.pop_front();
    }

    outSynth = CustomSynthPreset{};
    outOpl = OplPatch{};
    std::string baseNoun = "Synth";

    // High-accuracy acoustic & electronic DSP archetype matching (24 distinct physical/electronic models!)
    if (low.find("8-bit") != std::string::npos || low.find("chiptune") != std::string::npos || low.find("nes") != std::string::npos || low.find("arcade") != std::string::npos) {
        baseNoun = "Chip Pulse";
        outSynth.osc1Wave = (rand01() < 0.6f) ? OscWave::Pulse : OscWave::Square;
        outSynth.osc2Wave = OscWave::Square;
        outSynth.osc2Semitone = (rand01() < 0.5f) ? 12 : 7;
        outSynth.osc2Mix = randRange(0.22f, 0.45f);
        outSynth.osc2DetuneCents = randRange(1.0f, 5.0f);
        outSynth.attackSec = 0.002f; outSynth.decaySec = randRange(0.12f, 0.28f);
        outSynth.sustainLevel = randRange(0.45f, 0.72f); outSynth.releaseSec = randRange(0.05f, 0.14f);
        outSynth.filterCutoffHz = randRange(6500.0f, 11500.0f); outSynth.filterResonance = randRange(0.10f, 0.28f);
        outSynth.lfoRateHz = randRange(5.5f, 8.5f); outSynth.lfoPitchDepth = randRange(0.02f, 0.08f);
        outOpl.mod = {2, 14, 15, 6, 4, 8, 6, 0, false, false, true, false};
        outOpl.car = {1, 0,  15, 4, 3, 8, 6, 0, false, false, true, false};
        outOpl.feedback = 5;
    } else if (low.find("music box") != std::string::npos || low.find("celesta") != std::string::npos || low.find("bell") != std::string::npos ||
               low.find("chime") != std::string::npos || low.find("kalimba") != std::string::npos || low.find("crystal") != std::string::npos) {
        baseNoun = (low.find("kalimba") != std::string::npos) ? "Kalimba" : (low.find("music box") != std::string::npos ? "Music Box" : "Crystal Bell");
        outSynth.osc1Wave = OscWave::Sine;
        outSynth.osc2Wave = (rand01() < 0.5f) ? OscWave::Triangle : OscWave::Sine;
        static constexpr int kHarmIntervals[] = {12, 19, 24};
        outSynth.osc2Semitone = kHarmIntervals[static_cast<int>(rand01() * 2.99f)];
        outSynth.osc2Mix = randRange(0.28f, 0.52f);
        outSynth.osc2DetuneCents = randRange(2.5f, 8.5f);
        outSynth.attackSec = 0.002f; outSynth.decaySec = randRange(0.75f, 1.65f);
        outSynth.sustainLevel = randRange(0.02f, 0.12f); outSynth.releaseSec = randRange(0.70f, 1.50f);
        outSynth.filterCutoffHz = randRange(5400.0f, 9800.0f); outSynth.filterResonance = randRange(0.14f, 0.34f);
        outSynth.filterEnvAmount = randRange(0.25f, 0.55f);
        outSynth.lfoRateHz = randRange(3.8f, 6.2f); outSynth.lfoPitchDepth = randRange(0.01f, 0.05f);
        outOpl.mod = {static_cast<uint8_t>(5 + static_cast<int>(rand01() * 4)), 19, 15, 7, 11, 5, 0, 1, false, true, false, true};
        outOpl.car = {1, 0, 15, 4, 12, 5, 0, 0, false, false, false, true};
        outOpl.feedback = 1;
    } else if (low.find("303") != std::string::npos || low.find("acid") != std::string::npos) {
        baseNoun = "Acid 303 Bass";
        outSynth.osc1Wave = (rand01() < 0.65f) ? OscWave::Saw : OscWave::Square;
        outSynth.osc2Wave = OscWave::Pulse;
        outSynth.osc2Semitone = -12; outSynth.osc2Mix = randRange(0.18f, 0.38f);
        outSynth.attackSec = 0.003f; outSynth.decaySec = randRange(0.18f, 0.36f);
        outSynth.sustainLevel = randRange(0.15f, 0.35f); outSynth.releaseSec = 0.12f;
        outSynth.filterCutoffHz = randRange(420.0f, 980.0f);
        outSynth.filterResonance = randRange(0.62f, 0.84f);
        outSynth.filterEnvAmount = randRange(0.75f, 0.98f);
        outOpl.mod = {1, 8, 15, 8, 6, 7, 2, 0, false, false, false, true};
        outOpl.car = {1, 0, 15, 6, 4, 7, 1, 0, false, false, false, true};
        outOpl.feedback = 7;
    } else if (low.find("sub bass") != std::string::npos || low.find("808") != std::string::npos) {
        baseNoun = "808 Sub Bass";
        outSynth.osc1Wave = OscWave::Sine; outSynth.osc2Wave = OscWave::Triangle;
        outSynth.osc2Semitone = -12; outSynth.osc2Mix = randRange(0.30f, 0.50f);
        outSynth.attackSec = 0.004f; outSynth.decaySec = randRange(0.45f, 0.95f);
        outSynth.sustainLevel = randRange(0.35f, 0.60f); outSynth.releaseSec = randRange(0.20f, 0.45f);
        outSynth.filterCutoffHz = randRange(260.0f, 620.0f); outSynth.filterEnvAmount = 0.45f; outSynth.gain = 0.92f;
        outOpl.mod = {1, 22, 15, 6, 5, 6, 0, 0, false, false, true, false};
        outOpl.car = {0, 0,  15, 4, 3, 6, 0, 0, false, false, true, false};
        outOpl.feedback = 3;
    } else if (low.find("bass") != std::string::npos) {
        baseNoun = (low.find("reese") != std::string::npos) ? "Reese Bass" : "Analog Bass";
        outSynth.osc1Wave = OscWave::Saw;
        outSynth.osc2Wave = (low.find("reese") != std::string::npos) ? OscWave::Saw : OscWave::Square;
        outSynth.osc2Semitone = (low.find("reese") != std::string::npos) ? 0 : -12;
        outSynth.osc2DetuneCents = (low.find("reese") != std::string::npos) ? randRange(18.0f, 32.0f) : randRange(3.0f, 9.0f);
        outSynth.osc2Mix = randRange(0.42f, 0.56f);
        outSynth.filterCutoffHz = randRange(580.0f, 1380.0f); outSynth.filterResonance = randRange(0.32f, 0.58f);
        outSynth.filterEnvAmount = randRange(0.55f, 0.85f);
        outSynth.attackSec = 0.005f; outSynth.decaySec = randRange(0.22f, 0.42f);
        outSynth.sustainLevel = randRange(0.48f, 0.72f); outSynth.releaseSec = randRange(0.12f, 0.24f);
        outOpl.mod = {1, 11, 15, 7, 5, 7, 1, 0, false, false, true, false};
        outOpl.car = {1, 0,  15, 5, 3, 7, 0, 0, false, false, true, false};
        outOpl.feedback = 6;
    } else if (low.find("rhodes") != std::string::npos || low.find("electric piano") != std::string::npos || low.find("wurlitzer") != std::string::npos) {
        baseNoun = (low.find("wurlitzer") != std::string::npos) ? "Wurli EP" : "Rhodes EP";
        outSynth.osc1Wave = OscWave::Sine; outSynth.osc2Wave = OscWave::Triangle;
        outSynth.osc2Semitone = 12; outSynth.osc2Mix = randRange(0.22f, 0.40f);
        outSynth.osc2DetuneCents = randRange(2.0f, 6.5f);
        outSynth.attackSec = 0.004f; outSynth.decaySec = randRange(0.65f, 1.25f);
        outSynth.sustainLevel = randRange(0.22f, 0.38f); outSynth.releaseSec = randRange(0.42f, 0.78f);
        outSynth.filterCutoffHz = randRange(2200.0f, 4400.0f); outSynth.filterEnvAmount = randRange(0.32f, 0.56f);
        outSynth.lfoRateHz = randRange(3.2f, 5.4f); outSynth.lfoFilterDepth = randRange(0.10f, 0.26f);
        outOpl.mod = {14, 26, 15, 7, 9, 5, 0, 1, true, false, false, true};
        outOpl.car = {1,  0,  15, 4, 7, 5, 0, 0, true, false, false, true};
        outOpl.feedback = 2;
    } else if (low.find("piano") != std::string::npos || low.find("harpsichord") != std::string::npos) {
        bool isHarpsi = (low.find("harpsichord") != std::string::npos);
        bool isFelt = (low.find("felt") != std::string::npos || low.find("soft") != std::string::npos || low.find("intimate") != std::string::npos);
        baseNoun = isHarpsi ? "Harpsichord" : (isFelt ? "Felt Piano" : "Grand Piano");
        outSynth.osc1Wave = isHarpsi ? OscWave::Pulse : OscWave::Triangle;
        outSynth.osc2Wave = isHarpsi ? OscWave::Saw : OscWave::Sine;
        outSynth.osc2Semitone = 12; outSynth.osc2Mix = isHarpsi ? 0.45f : randRange(0.20f, 0.36f);
        outSynth.osc2DetuneCents = randRange(1.5f, 4.8f);
        outSynth.attackSec = isFelt ? 0.014f : 0.003f;
        outSynth.decaySec = randRange(0.65f, 1.15f);
        outSynth.sustainLevel = randRange(0.18f, 0.32f);
        outSynth.releaseSec = randRange(0.38f, 0.72f);
        outSynth.filterCutoffHz = isFelt ? randRange(1500.0f, 2400.0f) : (isHarpsi ? 6800.0f : randRange(3100.0f, 4800.0f));
        outSynth.filterEnvAmount = randRange(0.30f, 0.52f);
        outOpl.mod = {static_cast<uint8_t>(isHarpsi ? 3 : 4), static_cast<uint8_t>(isFelt ? 30 : 22), 15, 6, 9, 5, 0, 1, false, false, false, true};
        outOpl.car = {1, 0, 15, 4, 7, 5, static_cast<uint8_t>(isHarpsi ? 2 : 0), 0, false, false, false, true};
        outOpl.feedback = isHarpsi ? 5 : 2;
    } else if (low.find("organ") != std::string::npos || low.find("hammond") != std::string::npos) {
        baseNoun = (low.find("pipe") != std::string::npos || low.find("church") != std::string::npos) ? "Pipe Organ" : "Drawbar Organ";
        outSynth.osc1Wave = OscWave::Sine; outSynth.osc2Wave = OscWave::Square;
        outSynth.osc2Semitone = (rand01() < 0.5f) ? 12 : 19; outSynth.osc2Mix = randRange(0.35f, 0.55f);
        outSynth.attackSec = randRange(0.010f, 0.035f); outSynth.decaySec = 0.08f;
        outSynth.sustainLevel = 0.94f; outSynth.releaseSec = randRange(0.10f, 0.26f);
        outSynth.filterCutoffHz = randRange(3200.0f, 5600.0f);
        outSynth.lfoRateHz = randRange(5.6f, 6.8f); outSynth.lfoPitchDepth = randRange(0.04f, 0.11f);
        outOpl.mod = {2, 14, 14, 2, 1, 7, 1, 0, false, true, true, false};
        outOpl.car = {1, 0,  14, 1, 1, 7, 0, 0, false, true, true, false};
        outOpl.additive = true; outOpl.feedback = 3;
    } else if (low.find("guitar") != std::string::npos || low.find("harp") != std::string::npos ||
               low.find("pluck") != std::string::npos || low.find("koto") != std::string::npos || low.find("sitar") != std::string::npos) {
        bool isElec = (low.find("electric") != std::string::npos || low.find("overdrive") != std::string::npos || low.find("distort") != std::string::npos);
        baseNoun = isElec ? "Lead Guitar" : ((low.find("koto") != std::string::npos) ? "Koto Pluck" : (low.find("harp") != std::string::npos ? "Concert Harp" : "Acoustic Pluck"));
        outSynth.osc1Wave = isElec ? OscWave::Saw : OscWave::Triangle;
        outSynth.osc2Wave = isElec ? OscWave::Pulse : OscWave::Pulse;
        outSynth.osc2Semitone = isElec ? 0 : 12;
        outSynth.osc2DetuneCents = isElec ? randRange(7.0f, 15.0f) : randRange(1.5f, 4.5f);
        outSynth.osc2Mix = randRange(0.30f, 0.48f);
        outSynth.attackSec = 0.003f; outSynth.decaySec = isElec ? randRange(0.75f, 1.35f) : randRange(0.42f, 0.80f);
        outSynth.sustainLevel = isElec ? randRange(0.55f, 0.78f) : randRange(0.08f, 0.20f);
        outSynth.releaseSec = randRange(0.24f, 0.50f);
        outSynth.filterCutoffHz = isElec ? randRange(2800.0f, 5400.0f) : randRange(3400.0f, 5800.0f);
        outSynth.filterResonance = isElec ? randRange(0.35f, 0.56f) : 0.16f;
        outSynth.filterEnvAmount = randRange(0.40f, 0.70f);
        outOpl.mod = {3, static_cast<uint8_t>(isElec ? 10 : 18), 15, 7, 9, 7, 2, 1, false, isElec, isElec, true};
        outOpl.car = {1, 0, 15, 5, static_cast<uint8_t>(isElec ? 4 : 10), 6, 1, 0, false, isElec, isElec, true};
        outOpl.feedback = isElec ? 7 : 4;
    } else if (low.find("brass") != std::string::npos || low.find("horn") != std::string::npos || low.find("trumpet") != std::string::npos) {
        baseNoun = (low.find("horn") != std::string::npos) ? "French Horn" : "Analog Brass";
        outSynth.osc1Wave = OscWave::Saw; outSynth.osc2Wave = OscWave::Saw;
        outSynth.osc2DetuneCents = randRange(8.0f, 16.0f); outSynth.osc2Mix = 0.48f;
        outSynth.attackSec = randRange(0.040f, 0.085f); outSynth.decaySec = randRange(0.22f, 0.40f);
        outSynth.sustainLevel = randRange(0.75f, 0.88f); outSynth.releaseSec = randRange(0.18f, 0.35f);
        outSynth.filterCutoffHz = randRange(1600.0f, 2900.0f); outSynth.filterEnvAmount = randRange(0.65f, 0.90f);
        outSynth.filterResonance = randRange(0.18f, 0.34f);
        outOpl.mod = {1, 13, 11, 3, 3, 6, 2, 0, false, true, true, false};
        outOpl.car = {1, 0,  11, 2, 2, 6, 1, 0, false, true, true, false};
        outOpl.feedback = 6;
    } else if (low.find("flute") != std::string::npos || low.find("shakuhachi") != std::string::npos ||
               low.find("wind") != std::string::npos || low.find("sax") != std::string::npos) {
        bool isSax = (low.find("sax") != std::string::npos);
        baseNoun = isSax ? "Saxophone" : ((low.find("shakuhachi") != std::string::npos) ? "Shakuhachi" : "Airy Flute");
        outSynth.osc1Wave = isSax ? OscWave::Pulse : OscWave::Triangle;
        outSynth.osc2Wave = isSax ? OscWave::Saw : OscWave::Noise;
        outSynth.osc2Mix = isSax ? 0.38f : randRange(0.06f, 0.14f); // subtle breath chiff on flute!
        outSynth.attackSec = randRange(0.045f, 0.095f); outSynth.decaySec = 0.22f;
        outSynth.sustainLevel = 0.84f; outSynth.releaseSec = randRange(0.18f, 0.34f);
        outSynth.filterCutoffHz = isSax ? randRange(2400.0f, 3800.0f) : randRange(2800.0f, 4600.0f);
        outSynth.filterResonance = isSax ? 0.32f : 0.14f;
        outSynth.lfoRateHz = randRange(4.8f, 6.0f); outSynth.lfoPitchDepth = randRange(0.06f, 0.14f);
        outOpl.mod = {static_cast<uint8_t>(isSax ? 2 : 3), static_cast<uint8_t>(isSax ? 15 : 27), 10, 3, 2, 6, 0, 0, false, true, true, false};
        outOpl.car = {1, 0, 10, 2, 1, 6, static_cast<uint8_t>(isSax ? 1 : 0), 0, true, true, true, false};
        outOpl.feedback = isSax ? 5 : 2;
    } else if (low.find("violin") != std::string::npos || low.find("cello") != std::string::npos ||
               low.find("string") != std::string::npos || low.find("choir") != std::string::npos || low.find("voice") != std::string::npos) {
        bool isChoir = (low.find("choir") != std::string::npos || low.find("voice") != std::string::npos);
        baseNoun = isChoir ? "Choir" : ((low.find("cello") != std::string::npos) ? "Solo Cello" : (low.find("violin") != std::string::npos ? "Solo Violin" : "Symphony Strings"));
        outSynth.osc1Wave = OscWave::Saw;
        outSynth.osc2Wave = isChoir ? OscWave::Triangle : OscWave::Saw;
        outSynth.osc2DetuneCents = randRange(10.0f, 22.0f); outSynth.osc2Mix = 0.48f;
        outSynth.filterMode = isChoir ? FilterMode::BandPass : FilterMode::LowPass;
        outSynth.attackSec = randRange(0.14f, 0.36f); outSynth.decaySec = 0.40f;
        outSynth.sustainLevel = 0.86f; outSynth.releaseSec = randRange(0.55f, 1.05f);
        outSynth.filterCutoffHz = isChoir ? randRange(1100.0f, 2200.0f) : randRange(2600.0f, 4400.0f);
        outSynth.filterResonance = isChoir ? 0.38f : 0.18f;
        outSynth.lfoRateHz = randRange(4.4f, 5.8f); outSynth.lfoPitchDepth = randRange(0.07f, 0.15f);
        outOpl.mod = {1, 17, 6, 2, 2, 5, 2, 0, true, true, true, false};
        outOpl.car = {1, 0,  6, 2, 1, 5, 1, 0, false, true, true, false};
        outOpl.feedback = 5;
    } else if (low.find("pad") != std::string::npos || low.find("ambient") != std::string::npos || low.find("dream") != std::string::npos) {
        baseNoun = "Ambient Pad";
        outSynth.osc1Wave = OscWave::Saw; outSynth.osc2Wave = OscWave::Triangle;
        outSynth.osc2Semitone = (rand01() < 0.5f) ? 12 : 7;
        outSynth.osc2DetuneCents = randRange(14.0f, 26.0f); outSynth.osc2Mix = randRange(0.40f, 0.55f);
        outSynth.attackSec = randRange(0.28f, 0.75f); outSynth.decaySec = randRange(0.50f, 1.10f);
        outSynth.sustainLevel = randRange(0.78f, 0.92f); outSynth.releaseSec = randRange(0.90f, 1.85f);
        outSynth.filterCutoffHz = randRange(1500.0f, 3200.0f); outSynth.filterResonance = randRange(0.22f, 0.45f);
        outSynth.lfoRateHz = randRange(0.6f, 2.4f); outSynth.lfoFilterDepth = randRange(0.28f, 0.55f);
        outOpl.mod = {2, 18, 5, 2, 2, 4, 3, 0, true, true, true, false};
        outOpl.car = {1, 0,  5, 2, 1, 4, 0, 0, true, true, true, false};
        outOpl.feedback = 3;
    } else {
        baseNoun = "Supersaw Lead";
        outSynth.osc1Wave = OscWave::Saw;
        outSynth.osc2Wave = (rand01() < 0.5f) ? OscWave::Saw : OscWave::Pulse;
        outSynth.osc2Semitone = (rand01() < 0.5f) ? 12 : 0;
        outSynth.osc2DetuneCents = randRange(11.0f, 24.0f); outSynth.osc2Mix = randRange(0.38f, 0.52f);
        outSynth.attackSec = randRange(0.008f, 0.030f); outSynth.decaySec = randRange(0.28f, 0.55f);
        outSynth.sustainLevel = randRange(0.66f, 0.84f); outSynth.releaseSec = randRange(0.28f, 0.55f);
        outSynth.filterCutoffHz = randRange(3600.0f, 7200.0f); outSynth.filterResonance = randRange(0.25f, 0.48f);
        outSynth.filterEnvAmount = randRange(0.35f, 0.65f);
        outSynth.lfoRateHz = randRange(3.5f, 6.5f); outSynth.lfoFilterDepth = randRange(0.15f, 0.35f);
        outOpl.mod = {2, 15, 13, 4, 3, 5, 3, 0, true, true, true, false};
        outOpl.car = {1, 0,  13, 3, 2, 5, 2, 0, false, true, true, false};
        outOpl.feedback = 5;
    }

    // Apply fine semantic prompt modifiers accurately on top of any archetype!
    if (low.find("warm") != std::string::npos || low.find("dark") != std::string::npos || low.find("mellow") != std::string::npos) {
        outSynth.filterCutoffHz = std::clamp(outSynth.filterCutoffHz * 0.65f, 220.0f, 4500.0f);
    }
    if (low.find("bright") != std::string::npos || low.find("shimmer") != std::string::npos || low.find("glass") != std::string::npos) {
        outSynth.filterCutoffHz = std::clamp(outSynth.filterCutoffHz * 1.45f, 3500.0f, 13500.0f);
        if (outSynth.osc2Semitone == 0) outSynth.osc2Semitone = 12;
    }
    if (low.find("pluck") != std::string::npos || low.find("short") != std::string::npos || low.find("staccato") != std::string::npos) {
        outSynth.attackSec = 0.003f;
        outSynth.decaySec = std::min(outSynth.decaySec, 0.35f);
        outSynth.sustainLevel = std::min(outSynth.sustainLevel, 0.16f);
    }
    if (low.find("chorus") != std::string::npos || low.find("wide") != std::string::npos || low.find("detune") != std::string::npos) {
        outSynth.osc2DetuneCents = std::max(14.0f, outSynth.osc2DetuneCents);
        outSynth.osc2Mix = std::max(0.45f, outSynth.osc2Mix);
    }
    if (low.find("wobble") != std::string::npos || low.find("wah") != std::string::npos) {
        outSynth.lfoFilterDepth = std::max(0.65f, outSynth.lfoFilterDepth);
        outSynth.filterResonance = std::max(0.52f, outSynth.filterResonance);
    }

    outSynth.name = std::string(kCreativePrefixes[prefIdx]) + " " + baseNoun;
    outOpl.name = "OPL " + outSynth.name;

    // Upgrade with full-parameter GGUF LLM synthesis when a chat/instruct GGUF model (3B/7B/8B) is loaded!
    if (ai.isModelLoaded() && !isMidiTokenSpecialistModel(ai.activeMeta())) {
        std::string sys =
            "You are a master DSP synthesizer and Yamaha OPL3 FM sound designer. Output ONLY a single valid JSON object. "
            "osc1/osc2: 0=Sine, 1=Triangle, 2=Saw, 3=Square, 4=Pulse, 5=Noise. filterMode: 0=LowPass, 1=BandPass, 2=HighPass.\n"
            "Schema:\n"
            "{\"name\":\"Sakura Felt Piano\",\"osc1\":1,\"osc2\":0,\"osc2Mix\":0.30,\"detune\":3.5,\"osc2Semitone\":12,"
            "\"filterMode\":0,\"cutoff\":3200,\"resonance\":0.14,\"filterEnvAmount\":0.42,"
            "\"attack\":0.005,\"decay\":0.85,\"sustain\":0.26,\"release\":0.52,"
            "\"lfoRateHz\":4.2,\"lfoPitchDepth\":0.03,\"lfoFilterDepth\":0.08,\"gain\":0.82,"
            "\"opl_additive\":false,\"opl_fb\":2,\"opl_mod_mult\":4,\"opl_mod_tl\":22,\"opl_mod_ar\":15,\"opl_mod_dr\":6,"
            "\"opl_car_mult\":1,\"opl_car_ar\":15,\"opl_car_rr\":6,\"opl_car_wave\":0}";
        std::ostringstream up;
        up << "Design an ultra-accurate, expressive playable instrument (unique variation #" << (seed % 9999)
           << ", prefix style hint: " << kCreativePrefixes[prefIdx] << ") for prompt: " << prompt;
        auto r = ai.generateSync(sys, up.str(), nullptr, /*enforceJsonGrammar=*/true, /*maxTokensOverride=*/320, 0.88f, seed);
        std::string js = extractJsonObject(r.text);
        if (r.success && !js.empty()) {
            try {
                json j = json::parse(js);
                if (j.contains("name") && j["name"].is_string() && !j["name"].get<std::string>().empty()) {
                    outSynth.name = j["name"].get<std::string>().substr(0, 34);
                }
                outOpl.name = "OPL " + outSynth.name;
                outSynth.osc1Wave = static_cast<OscWave>(parseOscWaveJson(j, "osc1", static_cast<int>(outSynth.osc1Wave)));
                outSynth.osc2Wave = static_cast<OscWave>(parseOscWaveJson(j, "osc2", static_cast<int>(outSynth.osc2Wave)));
                outSynth.osc2Mix = std::clamp(jsonFloat(j, "osc2Mix", outSynth.osc2Mix), 0.0f, 1.0f);
                outSynth.osc2DetuneCents = std::clamp(jsonFloat(j, "detune", outSynth.osc2DetuneCents), -40.0f, 40.0f);
                outSynth.osc2Semitone = std::clamp(jsonInt(j, "osc2Semitone", outSynth.osc2Semitone), -24, 24);
                outSynth.filterMode = static_cast<FilterMode>(std::clamp(jsonInt(j, "filterMode", static_cast<int>(outSynth.filterMode)), 0, 2));
                outSynth.filterCutoffHz = std::clamp(jsonFloat(j, "cutoff", outSynth.filterCutoffHz), 120.0f, 15000.0f);
                outSynth.filterResonance = std::clamp(jsonFloat(j, "resonance", outSynth.filterResonance), 0.0f, 0.88f);
                outSynth.filterEnvAmount = std::clamp(jsonFloat(j, "filterEnvAmount", outSynth.filterEnvAmount), -1.0f, 1.0f);
                outSynth.attackSec = std::clamp(jsonFloat(j, "attack", outSynth.attackSec), 0.002f, 2.5f);
                outSynth.decaySec = std::clamp(jsonFloat(j, "decay", outSynth.decaySec), 0.02f, 3.5f);
                outSynth.sustainLevel = std::clamp(jsonFloat(j, "sustain", outSynth.sustainLevel), 0.0f, 1.0f);
                outSynth.releaseSec = std::clamp(jsonFloat(j, "release", outSynth.releaseSec), 0.02f, 4.0f);
                outSynth.lfoRateHz = std::clamp(jsonFloat(j, "lfoRateHz", outSynth.lfoRateHz), 0.1f, 16.0f);
                outSynth.lfoPitchDepth = std::clamp(jsonFloat(j, "lfoPitchDepth", outSynth.lfoPitchDepth), 0.0f, 1.0f);
                outSynth.lfoFilterDepth = std::clamp(jsonFloat(j, "lfoFilterDepth", outSynth.lfoFilterDepth), 0.0f, 1.0f);
                outSynth.gain = std::clamp(jsonFloat(j, "gain", outSynth.gain), 0.25f, 1.25f);

                if (j.contains("opl_additive") && j["opl_additive"].is_boolean()) outOpl.additive = j["opl_additive"].get<bool>();
                outOpl.feedback = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_fb", outOpl.feedback), 0, 7));
                outOpl.mod.mult = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_mod_mult", outOpl.mod.mult), 0, 15));
                outOpl.mod.tl = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_mod_tl", outOpl.mod.tl), 0, 63));
                outOpl.mod.ar = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_mod_ar", outOpl.mod.ar), 0, 15));
                outOpl.mod.dr = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_mod_dr", outOpl.mod.dr), 0, 15));
                outOpl.car.mult = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_car_mult", outOpl.car.mult), 0, 15));
                outOpl.car.ar = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_car_ar", outOpl.car.ar), 0, 15));
                outOpl.car.rr = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_car_rr", outOpl.car.rr), 0, 15));
                outOpl.car.waveform = static_cast<uint8_t>(std::clamp(jsonInt(j, "opl_car_wave", outOpl.car.waveform), 0, 7));

                usedLocalLlm = true;
                ai.setLastParseNote("Parsed full AI DSP + OPL3 JSON patch: " + outSynth.name);
                statusMsg = outSynth.name + " (AI GGUF — applied to Piano & Subtractive Synth!)";
                return true;
            } catch (const std::exception& ex) {
                ai.setLastParseNote(std::string("Instrument JSON parse warning: ") + ex.what());
            }
        }
    }

    statusMsg = outSynth.name + " (applied to Piano & Subtractive Synth — ready to play & tweak!)";
    return true;
}

bool AiComposer::designRandomInstrument(LibInferEngine& ai,
                                        OplPatch& outOpl, CustomSynthPreset& outSynth,
                                        std::string& outInventedConcept,
                                        std::string& statusMsg, bool& usedLocalLlm) {
    static const char* kDiceConcepts[] = {
        "Dreamy anime felt grand piano with warm tape chorus",
        "Shimmering crystal DX7 glass bell with celestial decay",
        "cyberpunk detuned neon supersaw lead with resonant filter sweep",
        "Squelchy analog acid 303 bass with punchy envelope bite",
        "Vintage warm Rhodes electric piano with subtle tremolo shimmer",
        "Japanese bamboo shakuhachi flute with airy breath vibrato",
        "Lush cinematic Oberheim analog string pad with slow filter movement",
        "Plucky traditional Japanese koto harp with bright harmonic overtones",
        "Retro 8-bit arcade chiptune pulse lead with crisp octave jump",
        "Deep 808 sub bass with warm harmonic saturation",
        "Expressive solo Stradivari cello with rich woody resonance",
        "Ethereal angelic cathedral choir pad with bandpass formant glow",
        "Funky Wurlitzer electric piano with bright bark",
        "Heroic brassy synth horn with analog filter swell",
        "Enchanted celesta music box chime with crystalline sparkle",
        "Smooth late-night jazz saxophone reed lead"
    };
    constexpr int kNumConcepts = static_cast<int>(sizeof(kDiceConcepts) / sizeof(kDiceConcepts[0]));
    uint32_t seed = freshRandomSeed();
    int pick = static_cast<int>(seed % kNumConcepts);
    {
        static std::atomic<int> sLastDice{-1};
        int prev = sLastDice.load(std::memory_order_relaxed);
        if (pick == prev) pick = (pick + 1 + static_cast<int>((seed >> 4) % (kNumConcepts - 1))) % kNumConcepts;
        sLastDice.store(pick, std::memory_order_relaxed);
    }
    outInventedConcept = kDiceConcepts[pick];
    return designInstrument(ai, outInventedConcept, outOpl, outSynth, statusMsg, usedLocalLlm);
}

} // namespace studio

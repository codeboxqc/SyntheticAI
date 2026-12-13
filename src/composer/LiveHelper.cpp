
#include "LiveHelper.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <numeric>
#include <set>
#include <sstream>

using json = nlohmann::json;

namespace studio {

namespace {

constexpr double kPi = 3.14159265358979323846;

std::string toLowerStr(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string trimStr(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool containsAnyToken(const std::string& haystackLow, const std::string& pipeOrCommaList) {
    if (haystackLow.empty() || pipeOrCommaList.empty()) return false;
    size_t pos = 0;
    while (pos < pipeOrCommaList.size()) {
        size_t sep = pipeOrCommaList.find_first_of("|,", pos);
        if (sep == std::string::npos) sep = pipeOrCommaList.size();
        std::string tok = toLowerStr(trimStr(pipeOrCommaList.substr(pos, sep - pos)));
        if (!tok.empty() && haystackLow.find(tok) != std::string::npos) return true;
        pos = sep + 1;
    }
    return false;
}

float tagOverlapScore(const std::string& tagsA, const std::string& tagsB) {
    if (tagsA.empty() || tagsB.empty()) return 0.0f;
    std::string lowB = toLowerStr(tagsB);
    int hits = 0, total = 0;
    size_t pos = 0;
    while (pos < tagsA.size()) {
        size_t sep = tagsA.find_first_of("|,", pos);
        if (sep == std::string::npos) sep = tagsA.size();
        std::string tok = toLowerStr(trimStr(tagsA.substr(pos, sep - pos)));
        if (!tok.empty()) {
            ++total;
            if (lowB.find(tok) != std::string::npos) ++hits;
        }
        pos = sep + 1;
    }
    return (total > 0) ? (static_cast<float>(hits) / static_cast<float>(total)) : 0.0f;
}

uint64_t fnv1a64(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

void hashCombine64(uint64_t& seed, uint64_t v) {
    seed ^= v + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
}

int parseKeyPcFromText(const std::string& raw) {
    std::string low = toLowerStr(raw);
    static const std::pair<const char*, int> kPatterns[] = {
        {"in c#", 1}, {"in db", 1}, {"in d#", 3}, {"in eb", 3}, {"in f#", 6}, {"in gb", 6},
        {"in g#", 8}, {"in ab", 8}, {"in a#", 10}, {"in bb", 10},
        {"in c ", 0}, {"in d ", 2}, {"in e ", 4}, {"in f ", 5}, {"in g ", 7}, {"in a ", 9}, {"in b ", 11},
        {"c# minor", 1}, {"c# major", 1}, {"db major", 1}, {"d# minor", 3}, {"eb major", 3}, {"eb minor", 3},
        {"f# minor", 6}, {"f# major", 6}, {"gb major", 6}, {"g# minor", 8}, {"ab major", 8}, {"bb major", 10}, {"bb minor", 10},
        {"c minor", 0}, {"c major", 0}, {"c dorian", 0}, {"d minor", 2}, {"d major", 2}, {"d dorian", 2},
        {"e minor", 4}, {"e major", 4}, {"e phrygian", 4}, {"f minor", 5}, {"f major", 5}, {"f lydian", 5},
        {"g minor", 7}, {"g major", 7}, {"g mixolydian", 7}, {"a minor", 9}, {"a major", 9}, {"a dorian", 9},
        {"b minor", 11}, {"b major", 11}
    };
    for (const auto& kv : kPatterns) {
        if (low.find(kv.first) != std::string::npos) return kv.second;
    }
    // Single key token e.g. "C#", "Eb", "D"
    std::string t = trimStr(raw);
    if (!t.empty() && t.size() <= 3) {
        char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(t[0])));
        int base = -1;
        switch (ch) {
            case 'C': base = 0; break; case 'D': base = 2; break; case 'E': base = 4; break;
            case 'F': base = 5; break; case 'G': base = 7; break; case 'A': base = 9; break;
            case 'B': base = 11; break; default: break;
        }
        if (base >= 0) {
            if (t.size() >= 2 && t[1] == '#') base = (base + 1) % 12;
            else if (t.size() >= 2 && (t[1] == 'b' || t[1] == 'B')) base = (base + 11) % 12;
            return base;
        }
    }
    return -1;
}

double parseBpmFromText(const std::string& raw) {
    std::string low = toLowerStr(raw);
    size_t pos = low.find("bpm");
    if (pos != std::string::npos && pos > 0) {
        size_t end = pos;
        while (end > 0 && std::isspace(static_cast<unsigned char>(low[end - 1]))) --end;
        size_t start = end;
        while (start > 0 && (std::isdigit(static_cast<unsigned char>(low[start - 1])) || low[start - 1] == '.')) --start;
        if (end > start) {
            double v = std::atof(low.substr(start, end - start).c_str());
            if (v >= 40.0 && v <= 240.0) return v;
        }
    }
    return 0.0;
}

size_t weightedPick(const std::vector<double>& weights, std::mt19937_64& rng) {
    if (weights.empty()) return 0;
    double total = 0.0;
    for (double w : weights) total += std::max(0.0001, w);
    std::uniform_real_distribution<double> dist(0.0, total);
    double target = dist(rng);
    double acc = 0.0;
    for (size_t i = 0; i < weights.size(); ++i) {
        acc += std::max(0.0001, weights[i]);
        if (acc >= target) return i;
    }
    return weights.size() - 1;
}

void replaceAllStr(std::string& s, const std::string& from, const std::string& to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

const char* roleName(InstrumentRole r) {
    switch (r) {
        case InstrumentRole::Lead:            return "Lead";
        case InstrumentRole::SupportBass:     return "Bass Support";
        case InstrumentRole::SupportChord:    return "Chord Support";
        case InstrumentRole::SupportArpeggio: return "Arpeggio Support";
        case InstrumentRole::SupportCounter:  return "Counter-Melody";
        case InstrumentRole::SupportPad:      return "Atmosphere Pad";
        case InstrumentRole::Percussion:      return "Percussion";
    }
    return "Support";
}

const char* dnaTransformName(DnaTransformType t) {
    switch (t) {
        case DnaTransformType::Faithful:          return "theme statement";
        case DnaTransformType::MelodicVariation:  return "melodic variation";
        case DnaTransformType::RhythmicVariation: return "rhythmic displacement";
        case DnaTransformType::Transposition:     return "sequential transposition";
        case DnaTransformType::Extension:         return "motif extension";
        case DnaTransformType::Inversion:         return "melodic inversion";
        case DnaTransformType::Retrograde:        return "retrograde echo";
        case DnaTransformType::CallAndResponse:   return "call-and-response dialogue";
        case DnaTransformType::Fragmentation:     return "motivic fragmentation";
        case DnaTransformType::ClimaxDevelopment: return "climax development";
        case DnaTransformType::Recapitulation:    return "theme return";
    }
    return "melodic variation";
}

bool isMidiLlmAmtModel(const GgufMetadata& meta) {
    std::string low = toLowerStr(meta.fileName + " " + meta.modelName);
    return low.find("midi-llm") != std::string::npos;
}

bool isLlamaMidiNumericModel(const GgufMetadata& meta) {
    std::string low = toLowerStr(meta.fileName + " " + meta.modelName);
    return low.find("llama-midi") != std::string::npos && !isMidiLlmAmtModel(meta);
}

// Strict MIDI note sanitizer: prevents zero-duration notes, out-of-range values,
// same-pitch overlaps on the same channel, and boundary-bleeding stuck notes.
void sanitizeTrackNotes(std::vector<MidiNote>& notes,
                        uint64_t sectionStartTick,
                        uint64_t sectionEndTick,
                        bool isDrums) {
    const uint64_t safeEnd = (sectionEndTick > sectionStartTick + 24) ? (sectionEndTick - 12) : sectionEndTick;
    notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const MidiNote& n) {
        return n.startTick < sectionStartTick || n.startTick + 32 >= safeEnd;
    }), notes.end());

    for (auto& n : notes) {
        n.pitch = isDrums
                      ? static_cast<uint8_t>(std::clamp<int>(n.pitch, 35, 81))
                      : static_cast<uint8_t>(std::clamp<int>(n.pitch, 21, 108));
        n.velocity = static_cast<uint8_t>(std::clamp<int>(n.velocity, 1, 127));
        uint64_t maxDur = (safeEnd > n.startTick) ? (safeEnd - n.startTick) : 40;
        n.durationTicks = std::clamp<uint64_t>(n.durationTicks, 40, std::max<uint64_t>(40, maxDur));
    }

    std::sort(notes.begin(), notes.end(), [](const MidiNote& a, const MidiNote& b) {
        if (a.startTick != b.startTick) return a.startTick < b.startTick;
        return a.pitch < b.pitch;
    });

    // Eliminate duplicate simultaneous same-pitch notes and shorten overlapping same-pitch notes
    std::vector<MidiNote> clean;
    clean.reserve(notes.size());
    std::array<int, 128> lastIdxForPitch;
    lastIdxForPitch.fill(-1);

    for (auto& n : notes) {
        int prevIdx = lastIdxForPitch[n.pitch];
        if (prevIdx >= 0) {
            auto& prev = clean[static_cast<size_t>(prevIdx)];
            if (prev.startTick == n.startTick) {
                prev.velocity = std::max(prev.velocity, n.velocity);
                prev.durationTicks = std::max(prev.durationTicks, n.durationTicks);
                continue;
            }
            if (prev.endTick() >= n.startTick) {
                uint64_t gap = (n.startTick > prev.startTick + 48) ? (n.startTick - prev.startTick - 8) : 40;
                prev.durationTicks = std::max<uint64_t>(40, gap);
            }
        }
        lastIdxForPitch[n.pitch] = static_cast<int>(clean.size());
        clean.push_back(n);
    }
    notes = std::move(clean);
}

// Parse native slseanwu/MIDI-LLM AMT tokens (<|midi_token_N|>) into lead MidiNotes
bool parseAmtTokensToLead(const std::string& rawText, double bpm, uint16_t ppq,
                          uint8_t channel, uint64_t& nextNoteId, std::vector<MidiNote>& out) {
    std::vector<int> ids;
    for (size_t i = 0; i < rawText.size(); ++i) {
        if (rawText[i] == '<') {
            size_t close = rawText.find('>', i + 1);
            if (close != std::string::npos && close - i < 40) {
                std::string tag = toLowerStr(rawText.substr(i + 1, close - i - 1));
                if (tag.find("midi") != std::string::npos || tag.find("amt") != std::string::npos || tag.find("tok") != std::string::npos) {
                    size_t d = 0;
                    while (d < tag.size() && !std::isdigit(static_cast<unsigned char>(tag[d]))) ++d;
                    if (d < tag.size()) {
                        long v = std::strtol(tag.c_str() + d, nullptr, 10);
                        if (v >= 128256 && v < 183286) v -= 128256;
                        if (v >= 0 && v < 55030) {
                            ids.push_back(static_cast<int>(v % 27512));
                            i = close;
                            continue;
                        }
                    }
                }
            }
        }
    }
    if (ids.size() < 9) return false;

    struct Raw { double onset; double dur; int instr; int pitch; };
    std::vector<Raw> decoded;
    int curTime = -1, curDur = -1;
    for (int id : ids) {
        if (id < 10000) curTime = id;
        else if (id < 11000) curDur = id - 10000;
        else if (id < 27512) {
            int nv = id - 11000;
            int instr = nv / 128;
            int pitch = nv % 128;
            if (curTime >= 0 && instr < 128 && pitch >= 36 && pitch <= 100) {
                decoded.push_back({curTime * 0.01, std::clamp((curDur > 0 ? curDur : 25) * 0.01, 0.06, 4.0), instr, pitch});
            }
        }
    }
    if (decoded.size() < 4) return false;

    // Pick the melodic instrument with highest mean pitch (Lead voice)
    std::map<int, std::vector<Raw>> byInst;
    for (const auto& d : decoded) byInst[d.instr].push_back(d);
    int bestInst = decoded.front().instr;
    double bestScore = -1e9;
    for (const auto& [inst, vec] : byInst) {
        if (vec.size() < 3) continue;
        double avgP = 0.0;
        for (const auto& r : vec) avgP += r.pitch;
        avgP /= vec.size();
        double sc = avgP + std::min<double>(30.0, vec.size() * 0.6);
        if (sc > bestScore) { bestScore = sc; bestInst = inst; }
    }

    const auto& chosen = byInst[bestInst];
    double t0 = chosen.front().onset;
    double beatsPerSec = std::max(40.0, bpm) / 60.0;
    out.clear();
    for (const auto& r : chosen) {
        uint64_t st = static_cast<uint64_t>(std::llround(std::max(0.0, r.onset - t0) * beatsPerSec * ppq));
        uint64_t dt = std::max<uint64_t>(60, static_cast<uint64_t>(std::llround(r.dur * beatsPerSec * ppq)));
        out.push_back({nextNoteId++, st, dt, channel, static_cast<uint8_t>(r.pitch), 94, false});
    }
    return out.size() >= 4;
}

// Parse llama-midi-v9-2 numeric lines ("pitch dur_ms step_ms")
bool parseNumericTokensToLead(const std::string& rawText, double bpm, uint16_t ppq,
                              uint8_t channel, uint64_t& nextNoteId, std::vector<MidiNote>& out) {
    struct Raw { int pitch; int durMs; int stepMs; };
    std::vector<Raw> rows;
    std::istringstream iss(rawText);
    std::string line;
    while (std::getline(iss, line)) {
        std::istringstream ls(line);
        int p = -1, d = 280, s = 280;
        if (ls >> p) {
            if (p >= 24 && p <= 108) {
                if (!(ls >> d)) d = 280;
                if (!(ls >> s)) s = d;
                rows.push_back({p, std::clamp(d, 55, 2400), std::clamp(s, 0, 2400)});
            }
        }
    }
    if (rows.size() < 4) return false;

    const double msPerBeat = 60000.0 / std::max(40.0, bpm);
    uint64_t curTick = 0;
    out.clear();
    for (const auto& r : rows) {
        uint64_t dt = std::max<uint64_t>(60, static_cast<uint64_t>(std::llround((r.durMs / msPerBeat) * ppq)));
        uint64_t stp = (r.stepMs == 0) ? 0ULL : std::max<uint64_t>(45, static_cast<uint64_t>(std::llround((r.stepMs / msPerBeat) * ppq)));
        out.push_back({nextNoteId++, curTick, dt, channel, static_cast<uint8_t>(r.pitch), 94, false});
        curTick += stp;
    }
    return out.size() >= 4;
}

} // namespace

// ============================================================================
// CREATIVITY PRESETS
// ============================================================================

CreativityConfig CreativityConfig::Conservative() {
    CreativityConfig c;
    c.randomness = 0.25f; c.creativity = 0.35f; c.musicalComplexity = 0.40f;
    c.harmonicExperimentation = 0.20f; c.rhythmicExperimentation = 0.22f;
    c.instrumentDiversity = 0.30f; c.genreDiversity = 0.15f;
    c.motifPreservation = 0.88f; c.musicalContinuity = 0.92f; c.evolutionSpeed = 0.28f;
    return c;
}

CreativityConfig CreativityConfig::Balanced() {
    return CreativityConfig{};
}

CreativityConfig CreativityConfig::Adventurous() {
    CreativityConfig c;
    c.randomness = 0.78f; c.creativity = 0.84f; c.musicalComplexity = 0.72f;
    c.harmonicExperimentation = 0.72f; c.rhythmicExperimentation = 0.75f;
    c.instrumentDiversity = 0.85f; c.genreDiversity = 0.75f;
    c.motifPreservation = 0.58f; c.musicalContinuity = 0.62f; c.evolutionSpeed = 0.78f;
    return c;
}

CreativityConfig CreativityConfig::AvantGarde() {
    CreativityConfig c;
    c.randomness = 0.92f; c.creativity = 0.95f; c.musicalComplexity = 0.88f;
    c.harmonicExperimentation = 0.92f; c.rhythmicExperimentation = 0.90f;
    c.instrumentDiversity = 0.95f; c.genreDiversity = 0.90f;
    c.motifPreservation = 0.42f; c.musicalContinuity = 0.45f; c.evolutionSpeed = 0.92f;
    return c;
}

// ============================================================================
// DATABASE 1: INSTRUMENT DATABASE (76 DISTINCT INSTRUMENTS)
// ============================================================================

InstrumentDatabase::InstrumentDatabase() {
    using F = InstrumentFamily;
    using E = SynthEngineType;
    auto add = [&](const char* name, uint8_t prog, bool drums, E eng, F fam,
                   uint8_t lo, uint8_t hi, uint8_t slo, uint8_t shi,
                   bool lead, bool sup, bool bass, bool chord, bool sust,
                   float vol, float pan, const char* kw, const char* tags) {
        InstrumentSpec s;
        s.id = static_cast<int>(items_.size());
        s.name = name; s.gmProgram = prog; s.isDrums = drums; s.preferredEngine = eng;
        s.family = fam; s.minPitch = lo; s.maxPitch = hi; s.sweetLow = slo; s.sweetHigh = shi;
        s.canLead = lead; s.canSupport = sup; s.isBass = bass; s.isChordal = chord; s.isSustained = sust;
        s.defaultVolume = vol; s.defaultPan = pan; s.keywords = kw; s.styleTags = tags;
        items_.push_back(std::move(s));
    };

    // Pianos & Keyboards (0..10)
    add("Acoustic Grand Piano",    0, false, E::FluidSynth, F::Acoustic,     28, 96, 52, 81, true,  true,  false, true,  false, 0.90f, -0.05f, "grand piano|piano",          "jazz|classical|pop|anime|cinematic|blues|ballad|gospel|latin|romantic");
    add("Bright Concert Piano",    1, false, E::FluidSynth, F::Acoustic,     33, 96, 55, 84, true,  true,  false, true,  false, 0.88f, -0.05f, "bright piano|upright piano", "rock|pop|ragtime|latin|salsa|house|gospel|swing");
    add("Honky-Tonk Piano",        3, false, E::FluidSynth, F::Folk,         36, 92, 52, 79, true,  true,  false, true,  false, 0.86f, -0.08f, "honky tonk|saloon piano",    "blues|ragtime|country|rock|swing");
    add("Rhodes Electric Piano",   4, false, E::FluidSynth, F::Electric,     36, 90, 50, 79, true,  true,  false, true,  false, 0.88f, -0.10f, "rhodes|electric piano|ep",   "jazz|fusion|lofi|neosoul|rnb|funk|soul|downtempo|smooth|deep house");
    add("Crystal FM Electric Piano",5,false, E::AdLibOPL,   F::Electronic,   40, 92, 53, 81, true,  true,  false, true,  false, 0.84f,  0.10f, "fm piano|dx7|crystal ep",    "synthwave|pop|rnb|smooth|ambient|anime|electronic");
    add("Baroque Harpsichord",     6, false, E::FluidSynth, F::Orchestral,   40, 88, 53, 79, true,  true,  false, true,  false, 0.84f, -0.10f, "harpsichord|baroque",        "baroque|classical|prog|cinematic|experimental");
    add("Funk Clavinet",           7, false, E::FluidSynth, F::Electric,     36, 84, 48, 74, true,  true,  false, true,  false, 0.88f,  0.12f, "clavinet|clav",              "funk|soul|disco|reggae|fusion|rnb");
    add("Hammond B3 Organ",       16, false, E::FluidSynth, F::Electric,     36, 88, 48, 77, true,  true,  false, true,  true,  0.86f,  0.12f, "hammond|drawbar organ|organ","jazz|blues|gospel|soul|funk|rock|reggae|ska");
    add("Rock Overdrive Organ",   18, false, E::FluidSynth, F::Electric,     36, 88, 50, 79, true,  true,  false, true,  true,  0.88f,  0.15f, "rock organ",                 "rock|hard rock|prog|blues|psychedelic|metal");
    add("Cathedral Pipe Organ",   19, false, E::FluidSynth, F::Orchestral,   28, 92, 48, 81, true,  true,  false, true,  true,  0.88f,  0.00f, "pipe organ|church organ",    "baroque|classical|cinematic|gospel|dark|ambient");
    add("Parisian Accordion",     21, false, E::FluidSynth, F::Folk,         45, 86, 55, 79, true,  true,  false, true,  true,  0.85f, -0.12f, "accordion|bandoneon",        "tango|folk|world|latin|celtic|swing|waltz");

    // Guitars & Plucked Folk/World (11..25)
    add("Nylon Classical Guitar", 24, false, E::FluidSynth, F::Acoustic,     40, 84, 52, 76, true,  true,  false, true,  false, 0.88f, -0.15f, "nylon guitar|classical guitar|spanish guitar","bossa|flamenco|classical|latin|folk|cinematic|ballad|tango");
    add("Acoustic Steel Guitar",  25, false, E::FluidSynth, F::Acoustic,     40, 86, 52, 77, true,  true,  false, true,  false, 0.88f, -0.14f, "acoustic guitar|steel guitar|12-string",      "folk|country|rock|pop|bluegrass|blues|indie|ballad");
    add("Hollowbody Jazz Guitar", 26, false, E::FluidSynth, F::Electric,     40, 86, 52, 79, true,  true,  false, true,  false, 0.90f, -0.12f, "jazz guitar|hollowbody",     "jazz|bebop|cool|swing|bossa|lofi|neosoul|smooth|fusion");
    add("Clean Electric Guitar",  27, false, E::FluidSynth, F::Electric,     40, 88, 53, 81, true,  true,  false, true,  false, 0.88f, -0.15f, "clean guitar|strat|tele",    "funk|indie|rock|reggae|ska|rnb|pop|soul|afrobeat|surf");
    add("Muted Funk Guitar",      28, false, E::FluidSynth, F::Electric,     43, 82, 52, 74, false, true,  false, true,  false, 0.84f,  0.18f, "muted guitar|funk guitar",   "funk|disco|afrobeat|reggae|rnb|fusion");
    add("Overdriven Electric Guitar",29,false,E::FluidSynth,F::Electric,     40, 90, 55, 84, true,  true,  false, true,  true,  0.90f, -0.10f, "electric guitar|overdrive|blues guitar","blues|rock|fusion|classic rock|psychedelic|soul|hard rock");
    add("Distortion Lead Guitar", 30, false, E::FluidSynth, F::Electric,     40, 92, 55, 86, true,  false, false, true,  true,  0.90f, -0.12f, "distortion guitar|metal guitar","metal|hard rock|prog|rock|psychedelic|industrial");
    add("Concert Harp",           46, false, E::FluidSynth, F::Orchestral,   36, 94, 52, 84, true,  true,  false, true,  false, 0.84f,  0.16f, "harp|concert harp",          "classical|cinematic|ambient|celtic|anime|romantic|dreamy");
    add("Indian Sitar",          104, false, E::FluidSynth, F::World,        48, 86, 55, 79, true,  false, false, false, false, 0.88f, -0.10f, "sitar",                      "indian|world|psychedelic|ambient|experimental|fusion");
    add("Bluegrass Banjo",       105, false, E::FluidSynth, F::Folk,         48, 84, 55, 77, true,  true,  false, true,  false, 0.86f, -0.16f, "banjo",                      "bluegrass|country|folk|swing|americana");
    add("Japanese Shamisen",     106, false, E::FluidSynth, F::World,        48, 84, 55, 77, true,  true,  false, false, false, 0.86f, -0.12f, "shamisen",                   "japanese|world|folk|rock|cinematic");
    add("Japanese Koto",         107, false, E::FluidSynth, F::World,        45, 88, 53, 81, true,  true,  false, true,  false, 0.86f,  0.14f, "koto",                       "japanese|world|ambient|anime|cinematic|experimental");
    add("Acoustic Mandolin",      25, false, E::FluidSynth, F::Folk,         55, 92, 60, 84, true,  true,  false, true,  false, 0.86f, -0.18f, "mandolin",                   "bluegrass|folk|country|celtic|italian|world");
    add("Pedal Steel Guitar",     26, false, E::FluidSynth, F::Folk,         45, 86, 55, 79, true,  true,  false, true,  true,  0.86f,  0.14f, "pedal steel",                "country|americana|ambient|blues|folk");
    add("African Kalimba",       108, false, E::FluidSynth, F::World,        55, 90, 60, 84, true,  true,  false, false, false, 0.84f,  0.16f, "kalimba|thumb piano",        "world|afrobeat|ambient|lofi|downtempo|experimental");

    // Basses (26..33)
    add("Upright Double Bass",    32, false, E::FluidSynth, F::Acoustic,     28, 58, 33, 52, false, true,  true,  false, false, 0.90f,  0.04f, "upright bass|double bass|acoustic bass","jazz|bebop|swing|blues|folk|bluegrass|bossa|tango|country|cool|modal");
    add("Electric Finger Bass",   33, false, E::FluidSynth, F::Electric,     28, 60, 33, 52, false, true,  true,  false, false, 0.90f,  0.04f, "electric bass|finger bass|bass","rock|funk|soul|rnb|pop|fusion|reggae|dub|latin|afrobeat|blues|indie");
    add("Electric Pick Bass",     34, false, E::FluidSynth, F::Electric,     28, 60, 33, 52, false, true,  true,  false, false, 0.90f,  0.04f, "pick bass|rock bass",        "rock|metal|punk|hard rock|prog|alternative|ska");
    add("Fretless Singing Bass",  35, false, E::FluidSynth, F::Electric,     30, 64, 36, 55, true,  true,  true,  false, true,  0.90f,  0.05f, "fretless bass",              "fusion|jazz|smooth|neosoul|ambient|world|prog");
    add("Funk Slap Bass",         36, false, E::FluidSynth, F::Electric,     28, 62, 33, 55, true,  true,  true,  false, false, 0.92f,  0.05f, "slap bass",                  "funk|disco|fusion|rnb|soul|pop");
    add("Analog Synth Bass",      38, false, E::CustomSynth,F::Synthesizer,  26, 58, 31, 50, false, true,  true,  false, false, 0.90f,  0.00f, "synth bass|analog bass|moog","synthwave|electronic|house|deep house|techno|trance|dnb|funk|pop|downtempo");
    add("Sub-Acid FM Bass",       39, false, E::AdLibOPL,   F::Electronic,   26, 58, 31, 50, false, true,  true,  false, false, 0.88f,  0.00f, "sub bass|acid bass|fm bass", "techno|trance|dnb|dub|trip hop|chiptune|electronic|experimental");
    add("Orchestral Contrabass",  43, false, E::FluidSynth, F::Orchestral,   28, 56, 33, 50, false, true,  true,  false, true,  0.88f,  0.10f, "contrabass|string bass",     "classical|baroque|romantic|cinematic|epic|ambient|film noir");

    // Orchestral Strings & Choir (34..42)
    add("Solo Violin",            40, false, E::FluidSynth, F::Orchestral,   55, 96, 62, 88, true,  true,  false, false, true,  0.88f, -0.14f, "violin",                     "classical|romantic|baroque|cinematic|anime|tango|folk|jazz|gypsy");
    add("Folk Fiddle",           110, false, E::FluidSynth, F::Folk,         55, 94, 62, 86, true,  true,  false, false, true,  0.88f, -0.14f, "fiddle",                     "bluegrass|country|celtic|folk|americana");
    add("Warm Solo Viola",        41, false, E::FluidSynth, F::Orchestral,   48, 84, 53, 76, true,  true,  false, false, true,  0.85f,  0.10f, "viola",                      "classical|romantic|cinematic|ambient|baroque");
    add("Expressive Solo Cello",  42, false, E::FluidSynth, F::Orchestral,   36, 76, 43, 69, true,  true,  true,  false, true,  0.90f,  0.14f, "cello",                      "classical|cinematic|romantic|baroque|folk|ambient|anime|tango|ballad");
    add("Pizzicato Strings",      45, false, E::FluidSynth, F::Orchestral,   43, 84, 50, 76, false, true,  false, true,  false, 0.84f,  0.15f, "pizzicato",                  "classical|cinematic|playful|trip hop|downtempo|experimental");
    add("Symphonic String Ensemble",48,false,E::FluidSynth, F::Orchestral,   40, 88, 50, 79, false, true,  false, true,  true,  0.78f,  0.08f, "strings|string ensemble",    "cinematic|classical|romantic|anime|disco|soul|pop|ballad|epic");
    add("Slow Legato Strings",    49, false, E::FluidSynth, F::Orchestral,   40, 86, 48, 76, false, true,  false, true,  true,  0.76f,  0.10f, "slow strings|legato strings","ambient|cinematic|romantic|film noir|downtempo|spiritual");
    add("Ethereal Choir Aahs",    52, false, E::FluidSynth, F::Orchestral,   48, 84, 55, 76, false, true,  false, true,  true,  0.76f,  0.00f, "choir|vocals|aahs",          "cinematic|epic|ambient|gospel|classical|spiritual|trance");
    add("Soft Voice Oohs",        53, false, E::FluidSynth, F::Orchestral,   50, 84, 57, 77, true,  true,  false, true,  true,  0.78f,  0.06f, "voice oohs|vocal pad",       "lofi|ambient|neosoul|dreamy|anime|downtempo|cinematic");

    // Brass (43..48)
    add("Jazz Concert Trumpet",   56, false, E::FluidSynth, F::Orchestral,   54, 88, 60, 81, true,  false, false, false, true,  0.88f, -0.12f, "trumpet",                    "jazz|bebop|hard bop|swing|big band|latin|salsa|funk|afrobeat|classical|cinematic");
    add("Muted Miles Trumpet",    59, false, E::FluidSynth, F::Orchestral,   55, 86, 62, 79, true,  false, false, false, true,  0.85f, -0.10f, "muted trumpet|harmon mute",  "cool|modal|jazz|film noir|lofi|downtempo|trip hop|blues");
    add("Warm Slide Trombone",    57, false, E::FluidSynth, F::Orchestral,   40, 76, 48, 69, true,  true,  false, false, true,  0.86f,  0.14f, "trombone",                   "jazz|big band|ska|reggae|salsa|funk|afrobeat|swing|classical");
    add("Heroic French Horn",     60, false, E::FluidSynth, F::Orchestral,   41, 77, 50, 71, true,  true,  false, false, true,  0.86f,  0.10f, "french horn|horn",           "cinematic|classical|romantic|epic|ambient|baroque");
    add("Brass Section",          61, false, E::FluidSynth, F::Orchestral,   45, 84, 53, 76, true,  true,  false, true,  true,  0.84f,  0.12f, "brass|horns",                "funk|soul|big band|salsa|afrobeat|disco|gospel|cinematic");
    add("Tuba Bass",              58, false, E::FluidSynth, F::Orchestral,   28, 56, 34, 48, false, true,  true,  false, true,  0.88f,  0.08f, "tuba",                       "big band|swing|classical|cinematic|folk|ska");

    // Woodwinds & Reeds (49..58)
    add("Soprano Saxophone",      64, false, E::FluidSynth, F::Acoustic,     56, 90, 62, 82, true,  false, false, false, true,  0.88f, -0.10f, "soprano sax",                "jazz|smooth|fusion|modal|world|bossa");
    add("Alto Saxophone",         65, false, E::FluidSynth, F::Acoustic,     50, 86, 58, 79, true,  false, false, false, true,  0.90f, -0.12f, "alto sax|saxophone|sax",     "jazz|bebop|hard bop|swing|funk|soul|rnb|smooth|blues|afrobeat");
    add("Tenor Saxophone",        66, false, E::FluidSynth, F::Acoustic,     46, 82, 53, 76, true,  true,  false, false, true,  0.90f, -0.10f, "tenor sax",                  "jazz|blues|soul|funk|swing|hard bop|film noir|rock|rnb");
    add("Baritone Saxophone",     67, false, E::FluidSynth, F::Acoustic,     36, 72, 43, 64, true,  true,  true,  false, true,  0.88f,  0.12f, "baritone sax|bari sax",      "funk|afrobeat|big band|jazz|ska|blues");
    add("Orchestral Oboe",        68, false, E::FluidSynth, F::Orchestral,   58, 88, 62, 81, true,  false, false, false, true,  0.85f, -0.12f, "oboe",                       "classical|baroque|cinematic|romantic|pastoral");
    add("Warm Jazz Clarinet",     71, false, E::FluidSynth, F::Orchestral,   50, 88, 58, 81, true,  true,  false, false, true,  0.86f, -0.10f, "clarinet",                   "swing|jazz|classical|folk|klezmer|tango|cinematic");
    add("Concert Silver Flute",   73, false, E::FluidSynth, F::Orchestral,   60, 96, 65, 88, true,  true,  false, false, true,  0.86f, -0.14f, "flute",                      "bossa|latin|classical|jazz|celtic|folk|anime|cinematic|ambient|fusion");
    add("Andean Pan Flute",       75, false, E::FluidSynth, F::World,        58, 92, 64, 84, true,  false, false, false, true,  0.85f, -0.12f, "pan flute",                  "world|folk|ambient|cinematic|spiritual|latin");
    add("Japanese Shakuhachi",    77, false, E::FluidSynth, F::World,        55, 88, 60, 81, true,  false, false, false, true,  0.86f, -0.10f, "shakuhachi|bamboo flute",    "japanese|world|ambient|cinematic|experimental|spiritual|downtempo");
    add("Blues Harmonica",        22, false, E::FluidSynth, F::Folk,         55, 88, 60, 81, true,  false, false, false, true,  0.88f, -0.10f, "harmonica|blues harp",       "blues|delta|chicago|country|folk|rock|americana");

    // Mallets & Tuned Percussion (59..64)
    add("Jazz Vibraphone",        11, false, E::FluidSynth, F::Acoustic,     53, 89, 58, 81, true,  true,  false, true,  false, 0.86f,  0.14f, "vibraphone|vibes",           "jazz|cool|bossa|lofi|downtempo|fusion|cinematic|smooth|modal");
    add("Wooden Marimba",         12, false, E::FluidSynth, F::World,        48, 88, 53, 79, true,  true,  false, true,  false, 0.86f, -0.14f, "marimba",                    "world|latin|afrobeat|minimalist|experimental|ambient|jazz|folk");
    add("Celesta Chime",           8, false, E::FluidSynth, F::Orchestral,   60, 96, 65, 88, true,  true,  false, true,  false, 0.84f,  0.12f, "celesta",                    "classical|cinematic|anime|dreamy|ambient|waltz");
    add("Enchanted Music Box",    10, false, E::FluidSynth, F::Acoustic,     62, 96, 67, 89, true,  true,  false, false, false, 0.82f,  0.16f, "music box",                  "anime|lofi|ambient|dreamy|cinematic|lullaby");
    add("Caribbean Steel Drums", 114, false, E::FluidSynth, F::World,        55, 88, 60, 81, true,  true,  false, true,  false, 0.86f, -0.12f, "steel drums|steel pan",      "reggae|dub|latin|world|funk|playful|tropical");
    add("Orchestral Timpani",     47, false, E::FluidSynth, F::Orchestral,   36, 58, 40, 53, false, true,  true,  false, false, 0.88f,  0.00f, "timpani",                    "cinematic|classical|epic|romantic|baroque");

    // Synthesizers & Experimental (65..74)
    add("Retro Square Synth Lead",80, false, E::AdLibOPL,   F::Electronic,   48, 92, 60, 84, true,  false, false, false, true,  0.86f, -0.08f, "square lead|8-bit|chiptune", "chiptune|electronic|synthwave|techno|fusion|experimental|funk");
    add("Neon Sawtooth Synth Lead",81,false, E::CustomSynth,F::Synthesizer,  48, 92, 58, 84, true,  false, false, false, true,  0.88f, -0.08f, "synth lead|sawtooth|supersaw","synthwave|trance|electronic|house|dnb|fusion|prog|rock|techno");
    add("Airy Calliope Lead",     82, false, E::CustomSynth,F::Synthesizer,  55, 92, 62, 84, true,  false, false, false, true,  0.84f, -0.10f, "calliope|flute synth",       "ambient|downtempo|synthwave|trance|new age|experimental");
    add("Polysynth Chords",       90, false, E::CustomSynth,F::Synthesizer,  42, 84, 50, 74, true,  true,  false, true,  true,  0.82f,  0.12f, "polysynth|juno|prophet",     "synthwave|house|deep house|electronic|pop|fusion|funk|disco");
    add("Warm Analog Synth Pad",  89, false, E::CustomSynth,F::Synthesizer,  40, 82, 48, 72, false, true,  false, true,  true,  0.74f,  0.00f, "synth pad|warm pad|analog pad","ambient|downtempo|trip hop|deep house|trance|synthwave|cinematic|lofi|neosoul");
    add("Bowed Glass Pad",        92, false, E::CustomSynth,F::Experimental, 44, 86, 52, 76, false, true,  false, true,  true,  0.74f,  0.14f, "glass pad|bowed pad",        "ambient|experimental|cinematic|futuristic|spiritual|downtempo");
    add("Crystal Shimmer Bell",   98, false, E::CustomSynth,F::Experimental, 58, 96, 64, 88, true,  true,  false, false, false, 0.80f,  0.18f, "crystal|shimmer|bell synth", "ambient|electronic|anime|experimental|trance|dreamy|futuristic");
    add("Sci-Fi Echoes Texture", 102, false, E::CustomSynth,F::Experimental, 48, 90, 56, 80, true,  true,  false, false, true,  0.78f, -0.16f, "echoes|sci-fi|experimental", "experimental|ambient|trip hop|techno|futuristic|psychedelic");
    add("Synth Brass Lead",       62, false, E::CustomSynth,F::Synthesizer,  46, 84, 54, 76, true,  true,  false, true,  true,  0.84f,  0.10f, "synth brass",                "synthwave|funk|disco|electronic|pop|fusion|house");
    add("AdLib FM Bell Pluck",    99, false, E::AdLibOPL,   F::Experimental, 52, 92, 60, 84, true,  true,  false, false, false, 0.82f, -0.14f, "adlib|opl|fm pluck",         "chiptune|electronic|synthwave|experimental|ambient|downtempo");

    // Percussion (75)
    add("Live Acoustic & Electronic Drums", 0, true, E::AdLibOPL, F::Percussion, 35, 81, 36, 59, false, true, false, false, false, 0.84f, 0.00f, "drums|drum kit|percussion|beat", "jazz|rock|funk|hiphop|lofi|latin|blues|pop|electronic|house|techno|dnb|reggae|afrobeat|metal|fusion|soul|gospel|swing");
}

const InstrumentSpec& InstrumentDatabase::byId(int id) const {
    if (id >= 0 && id < static_cast<int>(items_.size())) return items_[static_cast<size_t>(id)];
    return items_.front();
}

int InstrumentDatabase::findByKeyword(const std::string& lowerText, int excludeId) const {
    int bestId = -1;
    size_t bestLen = 0;
    for (const auto& inst : items_) {
        if (inst.id == excludeId) continue;
        size_t pos = 0;
        while (pos < inst.keywords.size()) {
            size_t sep = inst.keywords.find('|', pos);
            if (sep == std::string::npos) sep = inst.keywords.size();
            std::string kw = toLowerStr(trimStr(inst.keywords.substr(pos, sep - pos)));
            if (!kw.empty() && lowerText.find(kw) != std::string::npos && kw.size() > bestLen) {
                bestLen = kw.size();
                bestId = inst.id;
            }
            pos = sep + 1;
        }
    }
    return bestId;
}

std::vector<int> InstrumentDatabase::findAllMatchingKeywords(const std::string& lowerText) const {
    struct Hit { size_t pos; size_t len; int id; };
    std::vector<Hit> hits;
    for (const auto& inst : items_) {
        size_t pos = 0;
        size_t bestPos = std::string::npos;
        size_t bestLen = 0;
        while (pos < inst.keywords.size()) {
            size_t sep = inst.keywords.find('|', pos);
            if (sep == std::string::npos) sep = inst.keywords.size();
            std::string kw = toLowerStr(trimStr(inst.keywords.substr(pos, sep - pos)));
            if (!kw.empty()) {
                size_t found = lowerText.find(kw);
                if (found != std::string::npos && kw.size() > bestLen) {
                    bestPos = found;
                    bestLen = kw.size();
                }
            }
            pos = sep + 1;
        }
        if (bestPos != std::string::npos) hits.push_back({bestPos, bestLen, inst.id});
    }
    // Prefer longer keyword matches when overlapping at the same character position
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        if (a.pos != b.pos) return a.pos < b.pos;
        return a.len > b.len;
    });
    std::vector<int> result;
    std::vector<std::pair<size_t, size_t>> covered;
    for (const auto& h : hits) {
        bool overlaps = false;
        for (const auto& c : covered) {
            if (h.pos >= c.first && h.pos + h.len <= c.second) { overlaps = true; break; }
        }
        if (overlaps) continue;
        covered.push_back({h.pos, h.pos + h.len});
        result.push_back(h.id);
    }
    return result;
}

int InstrumentDatabase::addCustom(InstrumentSpec spec) {
    spec.id = static_cast<int>(items_.size());
    items_.push_back(std::move(spec));
    return items_.back().id;
}

// ============================================================================
// DATABASE 2: INSTRUMENT COMPATIBILITY DATABASE (62 CURATED PAIRINGS + SCORER)
// ============================================================================

InstrumentCompatibilityDatabase::InstrumentCompatibilityDatabase() {
    using R = InstrumentRole;
    auto pair = [&](int leadId, int supId, R role, float score, const char* tags, const char* note) {
        pairs_.push_back({leadId, supId, role, score, tags, note});
    };

    // Every canonical pairing + rich acoustic/electric/orchestral/world/synth duos
    pair(16, 27, R::SupportBass,     1.00f, "rock|blues|fusion|classic rock",       "Electric Guitar + Electric Bass");
    pair(12,  0, R::SupportChord,    0.98f, "folk|pop|ballad|anime|indie",          "Acoustic Guitar + Grand Piano");
    pair(13, 26, R::SupportBass,     1.00f, "jazz|bebop|cool|swing|bossa",          "Jazz Guitar + Upright Bass");
    pair(50,  0, R::SupportChord,    1.00f, "jazz|bebop|hard bop|swing|ballad",     "Alto Saxophone + Grand Piano");
    pair(51,  3, R::SupportChord,    0.99f, "jazz|smooth|neosoul|lofi|soul|rnb",    "Tenor Saxophone + Rhodes Piano");
    pair(43, 26, R::SupportBass,     0.99f, "jazz|bebop|cool|modal|swing",          "Trumpet + Double Bass");
    pair(44,  3, R::SupportChord,    0.98f, "cool|modal|lofi|film noir|downtempo",  "Muted Trumpet + Rhodes Piano");
    pair(34, 37, R::SupportCounter,  1.00f, "classical|romantic|baroque|cinematic", "Violin + Cello");
    pair(55, 11, R::SupportArpeggio, 0.99f, "bossa|classical|latin|folk|celtic",    "Flute + Classical Nylon Guitar");
    pair( 7, 16, R::SupportChord,    0.97f, "blues|soul|jazz|rock|funk|gospel",     "Hammond Organ + Electric Guitar");
    pair(16,  7, R::SupportChord,    0.97f, "blues|rock|soul|funk|jazz",            "Electric Guitar + Hammond Organ");
    pair(66, 31, R::SupportBass,     1.00f, "synthwave|electronic|house|trance|dnb","Synth Lead + Synth Bass");
    pair(65, 32, R::SupportBass,     0.98f, "chiptune|electronic|techno|synthwave", "Retro Square Lead + FM Sub Bass");
    pair( 0, 75, R::Percussion,      0.98f, "jazz|pop|rock|anime|gospel|latin",     "Piano + Live Drums");
    pair( 3, 75, R::Percussion,      0.97f, "lofi|neosoul|funk|jazz|rnb|deep house","Rhodes Electric Piano + Percussion");
    pair(23, 26, R::SupportBass,     0.98f, "bluegrass|folk|country|celtic",        "Mandolin + Acoustic Bass");
    pair(20, 35, R::SupportCounter,  0.98f, "bluegrass|country|folk",               "Banjo + Fiddle");
    pair(35, 20, R::SupportArpeggio, 0.98f, "bluegrass|country|folk",               "Fiddle + Banjo");
    pair(58, 12, R::SupportChord,    0.99f, "blues|delta|country|folk|rock",        "Harmonica + Acoustic Steel Guitar");
    pair(24, 27, R::SupportBass,     0.96f, "country|americana|blues|folk",         "Pedal Steel Guitar + Electric Bass");
    pair(60, 59, R::SupportChord,    0.97f, "world|jazz|minimalist|latin|ambient",  "Marimba + Vibraphone");
    pair( 3, 50, R::SupportCounter,  0.97f, "jazz|smooth|neosoul|soul|lofi",        "Rhodes Piano + Alto Saxophone");
    pair(11, 34, R::SupportCounter,  0.98f, "tango|classical|latin|cinematic|folk", "Nylon Guitar + Violin");
    pair(11, 37, R::SupportBass,     0.98f, "cinematic|classical|ballad|flamenco",  "Nylon Guitar + Cello");
    pair( 0, 37, R::SupportCounter,  0.99f, "anime|classical|cinematic|romantic",   "Grand Piano + Expressive Cello");
    pair( 0, 34, R::SupportCounter,  0.98f, "classical|romantic|anime|ballad",      "Grand Piano + Solo Violin");
    pair( 0, 26, R::SupportBass,     0.99f, "jazz|swing|bossa|cool|bebop",          "Grand Piano + Upright Double Bass");
    pair( 3, 30, R::SupportBass,     0.97f, "funk|fusion|rnb|disco|soul",           "Rhodes EP + Funk Slap Bass");
    pair( 6, 30, R::SupportBass,     0.99f, "funk|disco|soul|fusion|rnb",           "Funk Clavinet + Slap Bass");
    pair(14, 27, R::SupportBass,     0.98f, "funk|indie|reggae|ska|afrobeat|pop",   "Clean Electric Guitar + Electric Bass");
    pair(14, 75, R::Percussion,      0.95f, "funk|reggae|indie|rock|afrobeat",      "Clean Electric Guitar + Drums");
    pair(17, 28, R::SupportBass,     0.99f, "metal|hard rock|prog|rock",            "Distortion Guitar + Pick Bass");
    pair(17, 75, R::Percussion,      0.97f, "metal|hard rock|prog|rock",            "Distortion Guitar + Drums");
    pair( 5, 37, R::SupportBass,     0.98f, "baroque|classical",                    "Baroque Harpsichord + Cello");
    pair( 5, 34, R::SupportCounter,  0.96f, "baroque|classical",                    "Harpsichord + Baroque Violin");
    pair( 9, 39, R::SupportPad,      0.95f, "classical|cinematic|baroque|epic",     "Pipe Organ + Symphonic Strings");
    pair(10, 26, R::SupportBass,     0.98f, "tango|folk|waltz|world|swing",         "Accordion + Upright Bass");
    pair(10, 11, R::SupportChord,    0.96f, "tango|folk|latin|world",               "Accordion + Nylon Guitar");
    pair(19, 75, R::Percussion,      0.96f, "indian|world|psychedelic|fusion",      "Indian Sitar + Percussion");
    pair(19, 69, R::SupportPad,      0.95f, "indian|ambient|world|experimental",    "Indian Sitar + Warm Drone Pad");
    pair(22, 57, R::SupportCounter,  0.99f, "japanese|world|ambient|cinematic",     "Japanese Koto + Shakuhachi Flute");
    pair(57, 22, R::SupportArpeggio, 0.99f, "japanese|world|ambient|anime",         "Shakuhachi Flute + Japanese Koto");
    pair(21, 75, R::Percussion,      0.96f, "japanese|world|folk|rock",             "Shamisen + Percussion");
    pair(55, 18, R::SupportArpeggio, 0.98f, "classical|celtic|ambient|anime|dreamy","Concert Flute + Concert Harp");
    pair(53, 18, R::SupportArpeggio, 0.97f, "classical|cinematic|baroque|pastoral", "Orchestral Oboe + Concert Harp");
    pair(54,  0, R::SupportChord,    0.97f, "swing|jazz|classical|folk",            "Clarinet + Grand Piano");
    pair(54, 26, R::SupportBass,     0.96f, "swing|jazz|klezmer|folk",              "Clarinet + Upright Bass");
    pair(46, 39, R::SupportPad,      0.98f, "cinematic|epic|classical|romantic",    "Heroic French Horn + Strings");
    pair(46, 64, R::SupportBass,     0.95f, "cinematic|epic|classical",             "French Horn + Timpani");
    pair(47, 30, R::SupportBass,     0.98f, "funk|afrobeat|salsa|disco|soul",       "Brass Section + Slap Bass");
    pair(49, 29, R::SupportBass,     0.97f, "fusion|jazz|smooth|neosoul",           "Soprano Sax + Fretless Bass");
    pair(59, 26, R::SupportBass,     0.98f, "jazz|cool|bossa|lofi|modal",           "Jazz Vibraphone + Upright Bass");
    pair(59,  0, R::SupportChord,    0.96f, "jazz|bossa|lofi|cinematic|smooth",     "Vibraphone + Piano");
    pair(61, 40, R::SupportPad,      0.96f, "cinematic|anime|ambient|dreamy",       "Celesta + Slow Legato Strings");
    pair(62,  0, R::SupportArpeggio, 0.96f, "anime|lofi|ambient|dreamy",            "Music Box + Piano");
    pair(63, 27, R::SupportBass,     0.97f, "reggae|dub|latin|world|funk",          "Steel Drums + Electric Bass");
    pair(68, 31, R::SupportBass,     0.98f, "synthwave|house|deep house|electronic","Polysynth + Analog Synth Bass");
    pair(66, 69, R::SupportPad,      0.97f, "ambient|trance|synthwave|electronic",  "Sawtooth Synth Lead + Analog Pad");
    pair(71, 69, R::SupportPad,      0.98f, "ambient|electronic|experimental|dreamy","Crystal Shimmer Bell + Warm Pad");
    pair(72, 70, R::SupportPad,      0.95f, "experimental|ambient|trip hop|scifi",  "Sci-Fi Echoes + Bowed Glass Pad");
    pair(25, 69, R::SupportPad,      0.96f, "ambient|lofi|world|downtempo",         "African Kalimba + Warm Analog Pad");
    pair( 4, 31, R::SupportBass,     0.97f, "synthwave|pop|rnb|electronic|smooth",  "Crystal FM EP + Synth Bass");
}

float InstrumentCompatibilityDatabase::scorePair(const InstrumentSpec& lead,
                                                 const InstrumentSpec& support,
                                                 const GenreSpec& genre) const {
    if (lead.id == support.id) return 0.05f;
    if (!lead.canLead || !support.canSupport) return 0.15f;

    float score = 0.45f;
    // Check curated compatibility table
    for (const auto& p : pairs_) {
        if (p.leadInstrumentId == lead.id && p.supportInstrumentId == support.id) {
            score = std::max(score, p.compatibilityScore);
            if (tagOverlapScore(p.styleTags, genre.name + "|" + genre.familyTags) > 0.0f) score += 0.25f;
            break;
        }
    }
    // Register separation bonus (lead sits comfortably above support)
    int leadCenter = (lead.sweetLow + lead.sweetHigh) / 2;
    int supCenter  = (support.sweetLow + support.sweetHigh) / 2;
    if (support.isDrums) score += 0.12f * genre.drumAffinity;
    else if (support.isBass && !lead.isBass) score += 0.24f;
    else if (leadCenter - supCenter >= 7) score += 0.16f;
    else if (support.isChordal && !lead.isChordal) score += 0.18f;

    // Genre style tag fit
    std::string gKey = toLowerStr(genre.name + "|" + genre.familyTags);
    score += 0.20f * tagOverlapScore(lead.styleTags, gKey);
    score += 0.20f * tagOverlapScore(support.styleTags, gKey);
    return std::clamp(score, 0.05f, 1.50f);
}

InstrumentRole InstrumentCompatibilityDatabase::inferSupportRole(const InstrumentSpec& lead,
                                                                 const InstrumentSpec& support,
                                                                 const GenreSpec& genre) const {
    if (support.isDrums) return InstrumentRole::Percussion;
    for (const auto& p : pairs_) {
        if (p.leadInstrumentId == lead.id && p.supportInstrumentId == support.id) return p.supportRole;
    }
    if (support.isBass) return InstrumentRole::SupportBass;
    if (support.isChordal) {
        std::string gLow = toLowerStr(genre.name);
        if (gLow.find("classical") != std::string::npos || gLow.find("baroque") != std::string::npos ||
            gLow.find("folk") != std::string::npos || gLow.find("bossa") != std::string::npos ||
            gLow.find("flamenco") != std::string::npos || gLow.find("anime") != std::string::npos) {
            return InstrumentRole::SupportArpeggio;
        }
        return support.isSustained ? InstrumentRole::SupportPad : InstrumentRole::SupportChord;
    }
    return support.isSustained ? InstrumentRole::SupportCounter : InstrumentRole::SupportArpeggio;
}

// ============================================================================
// DATABASE 3: GENRE DATABASE (60 DISTINCT GENRES)
// ============================================================================

GenreDatabase::GenreDatabase() {
    auto add = [&](const char* name, const char* era, double bLo, double bHi, uint8_t num, uint8_t den,
                   float swing, float sync, float drum, const char* fam, const char* sc,
                   const char* grv, const char* md, const char* prg) {
        GenreSpec g;
        g.id = static_cast<int>(items_.size());
        g.name = name; g.era = era; g.bpmMin = bLo; g.bpmMax = bHi; g.timeSigNum = num; g.timeSigDen = den;
        g.swingBias = swing; g.syncopationBias = sync; g.drumAffinity = drum;
        g.familyTags = fam; g.scaleTags = sc; g.grooveTags = grv; g.moodTags = md; g.progTags = prg;
        items_.push_back(std::move(g));
    };

    // Jazz & Blues Family
    add("Jazz",                 "Mid-20th Century", 104, 148, 4, 4, 0.30f, 0.65f, 0.70f, "jazz|swing",          "dorian|mixolydian|major|bebop",        "swing|walking",        "jazzy|playful|romantic|introspective", "jazz|ii-v-i|turnaround");
    add("Bebop",                "1940s New York",   156, 200, 4, 4, 0.28f, 0.80f, 0.75f, "jazz|bebop",          "bebop|dorian|altered|mixolydian",      "hard swing|double",    "energetic|playful|urgent",             "jazz|rhythm|ii-v-i|coltrane");
    add("Hard Bop",             "1950s Blue Note",  126, 168, 4, 4, 0.32f, 0.72f, 0.78f, "jazz|hard bop|blues", "dorian|blues|bebop|mixolydian",        "hard swing|shuffle",   "groovy|energetic|soulful|dramatic",    "jazz|minor blues|ii-v-i");
    add("Cool Jazz",            "1950s West Coast",  86, 122, 4, 4, 0.24f, 0.48f, 0.55f, "jazz|cool",           "dorian|major|lydian|minor",            "swing|waltz|5/4",      "peaceful|introspective|dreamy|jazzy",  "jazz|modal|autumn");
    add("Modal Jazz",           "1959-1960s",        92, 136, 4, 4, 0.22f, 0.58f, 0.65f, "jazz|modal",          "dorian|lydian|phrygian|mixolydian",    "swing|walking|broken", "mysterious|hypnotic|spiritual|jazzy",  "modal|dorian|pedal");
    add("Jazz Fusion",          "1970s Electric",   106, 144, 4, 4, 0.08f, 0.82f, 0.85f, "fusion|jazz|funk",    "dorian|lydian|mixolydian|altered",     "funk|syncopated|7/8",  "energetic|futuristic|adventurous|groovy","fusion|modal|extended|jazz");
    add("Smooth Jazz",          "1980s-1990s",       84, 108, 4, 4, 0.05f, 0.45f, 0.60f, "smooth|jazz|rnb",     "major|dorian|pentatonic",              "straight|funk|bossa",  "romantic|sensual|peaceful|sunlit",     "neosoul|jazz|pop|extended");
    add("Swing",                "1930s Ballroom",   124, 166, 4, 4, 0.34f, 0.60f, 0.75f, "swing|jazz",          "major|mixolydian|bebop|blues",         "swing|walking|stride", "playful|uplifting|nostalgic|energetic","turnaround|rhythm|ii-v-i");
    add("Big Band",             "1940s Swing Era",  130, 176, 4, 4, 0.34f, 0.68f, 0.85f, "big band|swing|jazz", "major|mixolydian|blues|bebop",         "hard swing|walking",   "triumphant|energetic|playful|regal",   "rhythm|jazz|blues|turnaround");
    add("Blues",                "20th Century",      76, 118, 4, 4, 0.30f, 0.55f, 0.68f, "blues",               "blues|pentatonic|mixolydian",          "shuffle blues|12/8",   "emotional|melancholic|groovy|nostalgic","blues|12-bar|minor blues");
    add("Delta Blues",          "1920s Mississippi", 68, 102, 4, 4, 0.32f, 0.50f, 0.25f, "blues|delta|folk",    "blues|pentatonic|major blues",         "shuffle blues|rubato", "melancholic|brooding|nostalgic|tender","12-bar|blues");
    add("Chicago Blues",        "1950s Electric",    88, 126, 4, 4, 0.30f, 0.60f, 0.82f, "blues|chicago|rock",  "blues|mixolydian|pentatonic",          "shuffle blues|shuffle","groovy|energetic|rebellious|dramatic", "12-bar|quick-change|minor blues");

    // Rock & Metal Family
    add("Rock",                 "Classic-Modern",   112, 144, 4, 4, 0.00f, 0.45f, 0.85f, "rock",                "minor|pentatonic|mixolydian|major",    "straight|ostinato",    "energetic|adventurous|rebellious",     "rock|pop|mixolydian|andalusian");
    add("Classic Rock",         "1970s Arena",       98, 134, 4, 4, 0.04f, 0.42f, 0.85f, "classic rock|rock",   "mixolydian|pentatonic|minor|major",    "straight|shuffle",     "nostalgic|heroic|energetic|emotional", "rock|mixolydian|canon|andalusian");
    add("Progressive Rock",     "1970s Art Rock",   104, 148, 7, 8, 0.00f, 0.74f, 0.80f, "prog|rock|classical", "lydian|dorian|harmonic|phrygian",      "7/8|5/4|ostinato",     "adventurous|cinematic|mysterious|epic","cinematic|modal|chromatic|prog");
    add("Psychedelic Rock",     "Late 1960s",        92, 128, 4, 4, 0.04f, 0.55f, 0.72f, "psychedelic|rock",    "mixolydian|dorian|phrygian|blues",     "half-time|motorik",    "dreamy|hypnotic|mysterious|cosmic",    "modal|pedal|mixolydian");
    add("Hard Rock",            "1970s-1980s",      118, 152, 4, 4, 0.00f, 0.48f, 0.90f, "hard rock|rock",      "pentatonic|minor|blues|phrygian",      "straight|ostinato",    "aggressive|energetic|rebellious",      "rock|minor|pedal");
    add("Alternative Rock",     "1990s",            106, 138, 4, 4, 0.00f, 0.46f, 0.82f, "alternative|rock",    "minor|dorian|major",                   "straight|half-time",   "brooding|emotional|urgent|bittersweet","minor|pop|rock");
    add("Indie Rock",           "2000s-2020s",      108, 136, 4, 4, 0.00f, 0.42f, 0.78f, "indie|rock|folk",     "major|lydian|minor|pentatonic",        "straight|motorik",     "nostalgic|bittersweet|uplifting|sunlit","pop|post-rock|royal");
    add("Metal",                "1980s-Modern",     132, 178, 4, 4, 0.00f, 0.52f, 0.92f, "metal|hard rock",     "phrygian|harmonic|minor|locrian",      "double|ostinato",      "aggressive|dark|stormy|dramatic",      "andalusian|pedal|minor|epic");
    add("Heavy Metal",          "1980s NWOBHM",     128, 168, 4, 4, 0.00f, 0.48f, 0.92f, "metal|rock",          "minor|harmonic|phrygian|pentatonic",   "ostinato|straight",    "heroic|aggressive|energetic|dark",     "epic|minor|andalusian");
    add("Progressive Metal",    "1990s-Modern",     120, 162, 7, 8, 0.00f, 0.78f, 0.90f, "metal|prog",          "phrygian|harmonic|diminished|lydian",  "7/8|polyrhythm|double","dramatic|urgent|dark|futuristic",      "prog|chromatic|pedal|epic");

    // Folk, Country & Acoustic
    add("Folk",                 "Acoustic Tradition",84, 122, 4, 4, 0.02f, 0.28f, 0.28f, "folk|acoustic",       "major|dorian|mixolydian|pentatonic",   "arpeggio|waltz|6/8",   "peaceful|nostalgic|pastoral|tender",   "folk|canon|pop|modal");
    add("Country",              "Nashville",         92, 134, 4, 4, 0.06f, 0.32f, 0.62f, "country|folk",        "major|major blues|mixolydian|pentatonic","shuffle|straight|waltz","sunlit|nostalgic|playful|tender",      "country|pop|blues");
    add("Bluegrass",            "Appalachian",      132, 174, 4, 4, 0.04f, 0.45f, 0.20f, "bluegrass|folk|country","major|mixolydian|major blues|pentatonic","double|straight",    "energetic|playful|uplifting|sunlit",   "country|blues|folk");
    add("Celtic Folk",          "Irish/Scottish",   104, 142, 6, 8, 0.00f, 0.35f, 0.35f, "celtic|folk",         "dorian|mixolydian|major|pentatonic",   "6/8|waltz|arpeggio",   "adventurous|nostalgic|pastoral|whimsical","modal|folk|dorian");

    // Classical & Art Music
    add("Classical",            "1750-1820 Vienna",  96, 144, 4, 4, 0.00f, 0.25f, 0.20f, "classical|orchestral","major|harmonic|melodic|minor",         "alberti|waltz|straight","regal|uplifting|playful|dramatic",    "classical|canon|baroque");
    add("Baroque",              "1600-1750",        100, 138, 4, 4, 0.00f, 0.30f, 0.12f, "baroque|classical",   "harmonic|melodic|major|minor",         "baroque|arpeggio",     "regal|energetic|introspective|dramatic","baroque|circle|canon");
    add("Romantic",             "1820-1900",         68, 114, 3, 4, 0.00f, 0.32f, 0.22f, "romantic|classical",  "minor|harmonic|major|chromatic",       "rubato|waltz|arpeggio","romantic|emotional|melancholic|dramatic","romantic|chromatic|minor");
    add("Contemporary Classical","20th-21st Century", 76, 126, 4, 4, 0.00f, 0.50f, 0.30f, "classical|minimalist","lydian|whole-tone|dorian|octatonic",   "ostinato|broken|5/4",  "mysterious|introspective|atmospheric|haunting","chromatic|modal|lydian|minimalist");
    add("Impressionist",        "Late 1890s Paris",  66, 102, 3, 4, 0.00f, 0.38f, 0.10f, "classical|ambient",   "lydian|whole-tone|pentatonic|dorian",  "rubato|floating|waltz","dreamy|ethereal|peaceful|atmospheric", "whole-tone|lydian|chromatic");
    add("Minimalist",           "1970s-Modern",     104, 138, 4, 4, 0.00f, 0.62f, 0.35f, "minimalist|classical","major|dorian|lydian|pentatonic",       "ostinato|polyrhythm",  "hypnotic|meditative|futuristic|urgent","modal|pedal|post-rock");

    // Electronic & Ambient Family
    add("Ambient",              "1978-Modern",       60,  88, 4, 4, 0.00f, 0.20f, 0.15f, "ambient|electronic",  "lydian|major|dorian|pentatonic",       "floating|arpeggio",    "ethereal|peaceful|cosmic|meditative",  "lydian|modal|pedal|post-rock");
    add("Electronic",           "Modern Digital",   114, 138, 4, 4, 0.00f, 0.60f, 0.88f, "electronic|synthwave","minor|dorian|phrygian|major",          "four-on-floor|syncopated","futuristic|energetic|hypnotic|euphoric","minor|pop|modal");
    add("House",                "1980s Chicago",    118, 128, 4, 4, 0.08f, 0.62f, 0.94f, "house|electronic",    "dorian|minor|major|pentatonic",        "four-on-floor|funk",   "euphoric|groovy|uplifting|energetic",  "neosoul|dorian|pop|minor");
    add("Deep House",           "1990s-Modern",     116, 124, 4, 4, 0.10f, 0.58f, 0.90f, "deep house|house|lofi","dorian|minor|aeolian",                "four-on-floor|broken", "hypnotic|sensual|atmospheric|jazzy",   "neosoul|modal|jazz");
    add("Techno",               "1980s Detroit",    126, 142, 4, 4, 0.00f, 0.66f, 0.95f, "techno|electronic",   "phrygian|minor|locrian|diminished",    "four-on-floor|ostinato","dark|hypnotic|futuristic|urgent",     "pedal|modal|minor");
    add("Trance",               "1990s European",   130, 142, 4, 4, 0.00f, 0.50f, 0.92f, "trance|electronic",   "minor|harmonic|major|lydian",          "four-on-floor|arpeggio","euphoric|epic|cosmic|uplifting",      "epic|minor|royal");
    add("Drum and Bass",        "1990s UK",         162, 178, 4, 4, 0.00f, 0.86f, 0.96f, "dnb|electronic",      "minor|dorian|phrygian|pentatonic",     "dnb|broken",           "urgent|futuristic|energetic|atmospheric","minor|neosoul|modal");
    add("Downtempo",            "1990s Chillout",    76, 102, 4, 4, 0.10f, 0.54f, 0.68f, "downtempo|lofi|ambient","dorian|minor|lydian|pentatonic",     "half-time|boom-bap",   "dreamy|atmospheric|introspective|sensual","neosoul|modal|jazz");
    add("Trip Hop",             "1990s Bristol",     74,  96, 4, 4, 0.12f, 0.64f, 0.80f, "trip hop|downtempo",  "minor|phrygian|dorian|blues",          "half-time|boom-bap",   "dark|mysterious|brooding|haunting",    "film noir|minor|pedal");
    add("Synthwave",            "1980s Retro-Future",102,126, 4, 4, 0.00f, 0.45f, 0.88f, "synthwave|electronic","minor|major|dorian",                   "ostinato|straight",    "nostalgic|futuristic|cinematic|energetic","minor|pop|royal|epic");
    add("Lo-Fi Hip-Hop",        "2010s Beat Tape",   72,  92, 4, 4, 0.18f, 0.60f, 0.78f, "lofi|jazz|downtempo", "dorian|major|minor|pentatonic",        "boom-bap|swing",       "nostalgic|peaceful|dreamy|cozy|jazzy", "neosoul|jazz|ii-v-i");

    // Funk, Soul, R&B, Gospel, Reggae
    add("Funk",                 "1970s Groove",     100, 124, 4, 4, 0.12f, 0.88f, 0.92f, "funk|soul|disco",     "dorian|mixolydian|blues|pentatonic",   "funk|syncopated",      "groovy|playful|energetic|sunlit",      "funk|dorian|blues");
    add("Soul",                 "1960s-1970s",       78, 114, 4, 4, 0.16f, 0.56f, 0.80f, "soul|rnb|gospel",     "major|pentatonic|blues|dorian",        "shuffle|6/8|funk",     "emotional|romantic|uplifting|tender",  "gospel|neosoul|pop");
    add("R&B",                  "Modern Urban",      76, 108, 4, 4, 0.12f, 0.62f, 0.82f, "rnb|neosoul|soul",    "minor|dorian|pentatonic|major",        "half-time|boom-bap",   "sensual|romantic|smooth|introspective","neosoul|jazz|minor");
    add("Neo-Soul",             "1990s-2020s",       74,  98, 4, 4, 0.22f, 0.76f, 0.80f, "neosoul|jazz|rnb",    "dorian|minor|major|melodic",           "broken|boom-bap|swing","sensual|dreamy|jazzy|introspective",   "neosoul|extended|jazz");
    add("Gospel",               "Church Tradition",  76, 128, 4, 4, 0.24f, 0.64f, 0.82f, "gospel|soul",         "major|major blues|mixolydian|pentatonic","12/8|shuffle|funk",  "uplifting|spiritual|triumphant|emotional","gospel|turnaround|blues");
    add("Reggae",               "1970s Kingston",    72,  94, 4, 4, 0.16f, 0.78f, 0.88f, "reggae|dub",          "major|minor|dorian|pentatonic",        "reggae|dub",           "peaceful|sunlit|groovy|spiritual",     "reggae|modal|minor");
    add("Ska",                  "1960s Jamaica",    134, 168, 4, 4, 0.10f, 0.76f, 0.90f, "ska|reggae",          "major|mixolydian|minor",               "ska|straight",         "playful|energetic|sunlit|uplifting",   "pop|reggae|turnaround");
    add("Dub",                  "1970s Studio",      70,  88, 4, 4, 0.14f, 0.80f, 0.88f, "dub|reggae|ambient",  "minor|dorian|phrygian",                "dub|reggae|half-time", "hypnotic|mysterious|atmospheric|dark", "pedal|modal|reggae");

    // Latin, World, Cinematic & Experimental
    add("Latin Jazz",           "Afro-Cuban",       108, 148, 4, 4, 0.00f, 0.84f, 0.88f, "latin|jazz|salsa",    "dorian|mixolydian|harmonic|major",     "salsa|bossa|clave",    "energetic|groovy|playful|sunlit",      "latin|jazz|andalusian");
    add("Bossa Nova",           "1960s Rio",        104, 134, 4, 4, 0.00f, 0.72f, 0.68f, "bossa|latin|jazz",    "major|dorian|lydian|minor",            "bossa|clave",          "romantic|peaceful|sunlit|nostalgic",   "bossa|jazz|ii-v-i");
    add("Samba",                "Brazilian",        102, 132, 4, 4, 0.00f, 0.86f, 0.92f, "samba|latin",         "major|mixolydian|dorian",              "samba|clave",          "playful|euphoric|energetic|sunlit",    "bossa|latin|turnaround");
    add("Salsa",                "Cuban/NYC",        158, 194, 4, 4, 0.00f, 0.88f, 0.94f, "salsa|latin",         "minor|harmonic|major|mixolydian",      "salsa|clave",          "energetic|groovy|triumphant|playful",  "latin|andalusian");
    add("Tango",                "Buenos Aires",     108, 132, 4, 4, 0.00f, 0.64f, 0.45f, "tango|latin",         "harmonic|minor|phrygian",              "tango|ostinato",       "dramatic|sensual|melancholic|brooding","andalusian|minor|romantic");
    add("Flamenco",             "Andalusian Spain",  96, 142, 3, 4, 0.00f, 0.76f, 0.50f, "flamenco|latin|world","phrygian dominant|phrygian|harmonic",  "flamenco|arpeggio",    "dramatic|urgent|sensual|mysterious",   "andalusian|flamenco");
    add("Afrobeat",             "1970s Lagos",      104, 126, 4, 4, 0.04f, 0.90f, 0.94f, "afrobeat|funk|world", "dorian|mixolydian|pentatonic",         "afrobeat|polyrhythm",  "hypnotic|groovy|energetic|rebellious", "funk|modal|pedal");
    add("World Fusion",         "Global Acoustic",   88, 128, 4, 4, 0.04f, 0.62f, 0.62f, "world|japanese|indian","hirajoshi|hijaz|bhairav|dorian|lydian","polyrhythm|7/8|arpeggio","spiritual|mysterious|adventurous|ethereal","modal|pedal|flamenco");
    add("Cinematic",            "Film & Anime OST",  76, 132, 4, 4, 0.00f, 0.36f, 0.58f, "cinematic|anime|orchestral","minor|major|lydian|harmonic|hirajoshi","arpeggio|ostinato|rubato","cinematic|epic|emotional|heroic|nostalgic","epic|royal|cinematic|minor");
    add("Experimental",         "Avant-Garde",       72, 146, 5, 4, 0.08f, 0.78f, 0.55f, "experimental|ambient|electronic","whole-tone|diminished|altered|prometheus|insen","5/4|7/8|broken|polyrhythm","mysterious|futuristic|haunting|cosmic","chromatic|whole-tone|pedal|minimalist");
}

const GenreSpec& GenreDatabase::byId(int id) const {
    if (id >= 0 && id < static_cast<int>(items_.size())) return items_[static_cast<size_t>(id)];
    return items_.front();
}

int GenreDatabase::findByKeyword(const std::string& lowerText) const {
    int bestId = -1;
    size_t bestLen = 0;
    for (const auto& g : items_) {
        std::string nm = toLowerStr(g.name);
        if (lowerText.find(nm) != std::string::npos && nm.size() > bestLen) {
            bestLen = nm.size();
            bestId = g.id;
        }
    }
    if (bestId >= 0) return bestId;
    if (lowerText.find("anime") != std::string::npos || lowerText.find("soundtrack") != std::string::npos ||
        lowerText.find("ost") != std::string::npos || lowerText.find("ghibli") != std::string::npos) {
        return findByKeyword("cinematic");
    }
    if (lowerText.find("lofi") != std::string::npos || lowerText.find("chill") != std::string::npos) {
        return findByKeyword("lo-fi hip-hop");
    }
    if (lowerText.find("8-bit") != std::string::npos || lowerText.find("chiptune") != std::string::npos) {
        return findByKeyword("synthwave");
    }
    return -1;
}

int GenreDatabase::addCustom(GenreSpec spec) {
    spec.id = static_cast<int>(items_.size());
    items_.push_back(std::move(spec));
    return items_.back().id;
}

// ============================================================================
// DATABASE 4: SUBGENRE DATABASE (60 DISTINCT SUBGENRES & ERAS)
// ============================================================================

SubgenreDatabase::SubgenreDatabase() {
    auto add = [&](const char* name, const char* parent, const char* era,
                   double bOff, float eOff, float cOff, const char* desc) {
        items_.push_back({static_cast<int>(items_.size()), name, parent, era, bOff, eOff, cOff, desc});
    };

    add("Post-Bop Modern",        "Jazz",                 "1960s",         6,  0.10f,  0.18f, "sophisticated harmonic extensions and interactive rhythm");
    add("Gypsy Jazz Manouche",    "Jazz",                 "1930s Paris",  22,  0.16f,  0.14f, "agile la pompe acoustic drive and sparkling chromatic runs");
    add("Spiritual Modal Jazz",   "Modal Jazz",           "Late 1960s",   -6, -0.05f,  0.15f, "meditative vamps building into ecstatic saxophone-style arcs");
    add("Jazz-Rock Mahavishnu",   "Jazz Fusion",          "1970s",        14,  0.20f,  0.25f, "virtuosic odd-accent lines over tight electric interplay");
    add("Japanese City Fusion",   "Jazz Fusion",          "1980s Tokyo",   6,  0.12f,  0.12f, "glossy sunlit chord voicings and crisp syncopated leads");
    add("Noir Midnight Jazz",     "Cool Jazz",            "1950s",       -12, -0.18f,  0.08f, "smoky muted phrases with sparse nocturnal harmony");
    add("New Orleans Swing",      "Swing",                "1920s-1930s",   8,  0.14f,  0.10f, "polyphonic collective improvisation and joyous bounce");
    add("Slow 12/8 Blues Ballad", "Blues",                "1950s",       -16, -0.12f,  0.05f, "deep weeping bends and soulful triplet phrasing");
    add("Texas Electric Blues",   "Chicago Blues",        "1980s",        12,  0.18f,  0.10f, "fiery double-stops and driving Texas shuffle groove");
    add("Piedmont Fingerpicked",  "Delta Blues",          "1930s",         8,  0.04f,  0.10f, "alternating-thumb acoustic ragtime blues syncopation");
    add("Southern Rock Ballad",   "Classic Rock",         "1970s",       -14, -0.05f,  0.06f, "soaring twin-lead melodies over picked acoustic arpeggios");
    add("Arena Anthem Rock",      "Classic Rock",         "1980s",        10,  0.18f,  0.05f, "wide open power chords and singable stadium hooks");
    add("Symphonic Prog",         "Progressive Rock",     "1973",          4,  0.10f,  0.24f, "classical counterpoint fused with odd-meter rock dynamics");
    add("Space Rock Krautrock",   "Psychedelic Rock",     "1970s",         4,  0.02f,  0.12f, "hypnotic motorik pulse and echoing modal guitar sweeps");
    add("Stoner Desert Rock",     "Hard Rock",            "1990s",       -18,  0.10f, -0.05f, "fuzzy low-tuned pentatonic riffs with heavy swagger");
    add("Dream Pop Shoegaze",     "Indie Rock",           "1990s",        -8, -0.12f,  0.04f, "lush floating chords and wistful suspended melodies");
    add("Math Rock Intricate",    "Indie Rock",           "2000s",        12,  0.12f,  0.26f, "tapping-style clean arpeggios and playful rhythmic shifts");
    add("Post-Rock Crescendo",    "Alternative Rock",     "2000s",       -10,  0.05f,  0.10f, "patient trembling motifs swelling to cathartic climaxes");
    add("Neoclassical Metal",     "Heavy Metal",          "1980s",        14,  0.22f,  0.24f, "harmonic-minor baroque arpeggio sweeps at blistering pace");
    add("Djent Polyrhythmic",     "Progressive Metal",    "2010s",         6,  0.18f,  0.25f, "syncopated palm-muted grooves under ethereal lead lines");
    add("Appalachian Old-Time",   "Folk",                 "1920s",        10,  0.08f,  0.04f, "modal clawhammer bounce and rustic fiddle figures");
    add("Indie Acoustic Chamber", "Folk",                 "2010s",        -6, -0.12f,  0.10f, "intimate fingerpicked patterns paired with warm strings");
    add("Outlaw Honky-Tonk",      "Country",              "1970s",         4,  0.08f,  0.02f, "twangy walking bass and crying steel bends");
    add("Progressive Newgrass",   "Bluegrass",            "1980s",         8,  0.12f,  0.18f, "jazz-inflected acoustic flatpicking with rapid trades");
    add("Irish Reel & Jig",       "Celtic Folk",          "Traditional",  12,  0.18f,  0.10f, "lilting ornamental triplets and joyous modal dance motion");
    add("Viennese Sonata Allegro","Classical",            "1785",          8,  0.08f,  0.16f, "balanced classical phrasing with Alberti accompaniment");
    add("Baroque Fugue Subject",  "Baroque",              "1725",          0,  0.06f,  0.24f, "imitative two-voice counterpoint with clear motivic answer");
    add("Chopin Nocturne Poetic", "Romantic",             "1840",        -12, -0.20f,  0.15f, "singing cantabile melody with delicate arpeggiated left hand");
    add("Late Romantic Symphonic","Romantic",             "1890",          4,  0.16f,  0.20f, "rich chromatic mediants and sweeping emotional arches");
    add("Debussy Watercolors",    "Impressionist",        "1905",         -4, -0.16f,  0.18f, "whole-tone shimmers and parallel planing chords");
    add("Reich Phase Pulse",      "Minimalist",           "1976",          6,  0.06f,  0.16f, "interlocking rhythmic cells shifting gracefully over time");
    add("Space Dark Ambient",     "Ambient",              "1990s",        -8, -0.22f,  0.04f, "vast slowly breathing drones with distant crystalline notes");
    add("Organic Acoustic Ambient","Ambient",             "2020s",         0, -0.16f,  0.06f, "delicate plucked harmonics floating above warm sustained pads");
    add("French Filter House",    "House",                "1998",          4,  0.14f,  0.06f, "disco-infused funky chords with bouncy octave bass");
    add("Organic Melodic House",  "Deep House",           "2020s",         0,  0.04f,  0.10f, "warm melancholic synth arps and hypnotic deep grooves");
    add("Detroit Soulful Techno", "Techno",               "1988",         -2,  0.08f,  0.12f, "jazzy minor-9th chord stabs over crisp machine percussion");
    add("Acid 303 Techno",        "Techno",               "1991",          6,  0.18f,  0.10f, "squelchy resonant bass ostinatos and driving pulse");
    add("Uplifting Melodic Trance","Trance",              "2000s",         4,  0.18f,  0.12f, "soaring supersaw arpeggios and emotional breakdown arches");
    add("Liquid Jazzy DnB",       "Drum and Bass",        "2000s",        -2,  0.06f,  0.16f, "velvety Rhodes chords gliding over brisk breakbeats");
    add("Atmospheric Intelligent DnB","Drum and Bass",    "1996",         -4,  0.02f,  0.14f, "lush floating pads contrasting hyper-detailed rhythmic fills");
    add("Cinematic Chillhop",     "Downtempo",            "2010s",        -4, -0.10f,  0.08f, "warm dusty chords with expressive acoustic lead ornaments");
    add("Noir Cinematic Trip Hop","Trip Hop",             "1995",         -6, -0.08f,  0.12f, "brooding minor strings and sparse hypnotic sub-bass");
    add("Outrun Retro Synthwave", "Synthwave",            "1984",          8,  0.14f,  0.08f, "driving eighth-note analog bass with neon arpeggio sparkle");
    add("Dreamwave Chill Synth",  "Synthwave",            "2016",        -10, -0.12f,  0.06f, "nostalgic twilight pads and gentle wistful lead melodies");
    add("Rainy Cafe Lo-Fi",       "Lo-Fi Hip-Hop",        "2020s",        -4, -0.16f,  0.08f, "warm jazz-7th Rhodes voicings and lazy swung melody");
    add("P-Funk Groove Machine",  "Funk",                 "1975",         -4,  0.14f,  0.14f, "elastic slap bass pocket and razor-sharp clavinet stabs");
    add("70s Philly Disco Funk",  "Funk",                 "1977",          8,  0.18f,  0.10f, "soaring orchestral strings riding a sparkling octave groove");
    add("Motown Classic Soul",    "Soul",                 "1967",         10,  0.12f,  0.08f, "melodic walking basslines and joyous call-and-response");
    add("J Dilla Slanted Neo-Soul","Neo-Soul",            "2000s",        -4, -0.06f,  0.20f, "unquantized pocket swing and lush extended ninth chords");
    add("Roots One-Drop Reggae",  "Reggae",               "1976",         -4, -0.08f,  0.06f, "deep sub-heavy bass riffs and crisp off-beat skanks");
    add("Space Echo Dub",         "Dub",                  "1978",         -4, -0.10f,  0.10f, "spacious rhythmic dropouts and hypnotic bass meditation");
    add("Cuban Descarga Jam",     "Latin Jazz",           "1957",         10,  0.18f,  0.18f, "fiery montuno piano patterns and clave-locked solos");
    add("Rio Acoustic Bossa",     "Bossa Nova",           "1963",         -4, -0.12f,  0.14f, "silky nylon-guitar syncopation and breezy major-7th lyricism");
    add("Nuevo Tango Piazzolla",  "Tango",                "1970s",         4,  0.14f,  0.22f, "passionate 3+3+2 rhythmic accents and dramatic minor tension");
    add("Andalusian Solea",       "Flamenco",             "Traditional",  -6,  0.12f,  0.20f, "expressive Phrygian cadences and fiery picado flourishes");
    add("Lagos Horn Afrobeat",    "Afrobeat",             "1974",          4,  0.16f,  0.16f, "interlocking polyrhythmic guitars and punchy horn riffs");
    add("Kyoto Zen World Fusion", "World Fusion",         "Contemporary", -8, -0.14f,  0.14f, "pentatonic koto plucks answering airy shakuhachi breaths");
    add("Ghibli Emotional Anime", "Cinematic",            "1990s-2020s",  -6, -0.06f,  0.12f, "heartfelt sweeping piano-and-string melodies with bittersweet resolve");
    add("Epic Orchestral Trailer","Cinematic",            "Modern",       14,  0.24f,  0.16f, "thunderous ostinato momentum and heroic brass themes");
    add("Electro-Acoustic Avant", "Experimental",         "21st Century",  0,  0.04f,  0.26f, "unpredictable crystalline timbres and asymmetrical phrasing");
}

const SubgenreSpec& SubgenreDatabase::byId(int id) const {
    if (id >= 0 && id < static_cast<int>(items_.size())) return items_[static_cast<size_t>(id)];
    return items_.front();
}

std::vector<int> SubgenreDatabase::forGenre(const std::string& parentGenre) const {
    std::vector<int> out;
    std::string pLow = toLowerStr(parentGenre);
    for (const auto& s : items_) {
        if (toLowerStr(s.parentGenre) == pLow) out.push_back(s.id);
    }
    return out;
}

int SubgenreDatabase::findByKeyword(const std::string& lowerText) const {
    int bestId = -1;
    size_t bestLen = 0;
    for (const auto& s : items_) {
        std::string nm = toLowerStr(s.name);
        if (lowerText.find(nm) != std::string::npos && nm.size() > bestLen) {
            bestLen = nm.size();
            bestId = s.id;
        }
    }
    return bestId;
}

int SubgenreDatabase::addCustom(SubgenreSpec spec) {
    spec.id = static_cast<int>(items_.size());
    items_.push_back(std::move(spec));
    return items_.back().id;
}

// ============================================================================
// DATABASE 5: MOOD DATABASE (42 DISTINCT MOODS)
// ============================================================================

MoodDatabase::MoodDatabase() {
    auto add = [&](const char* name, float energy, float val, bool minor, uint8_t vel,
                   float gate, float dens, const char* dyn, const char* art, const char* tags) {
        items_.push_back({static_cast<int>(items_.size()), name, energy, val, minor, vel, gate, dens, dyn, art, tags});
    };

    add("Dreamy",          0.34f, 0.68f, false,  78, 1.02f, 0.42f, "soft mp swells",        "legato",       "dreamy|ambient|lofi|bossa|impressionist");
    add("Emotional",       0.52f, 0.35f, true,   88, 0.96f, 0.52f, "expressive mp-f arc",   "cantabile",    "emotional|anime|cinematic|romantic|ballad|blues");
    add("Mysterious",      0.42f, 0.32f, true,   80, 0.92f, 0.45f, "hushed pp-mf shadows",  "tenuto",       "mysterious|modal|experimental|trip hop|film noir");
    add("Uplifting",       0.74f, 0.88f, false,  98, 0.88f, 0.64f, "bright mf-f lift",      "marcato",      "uplifting|pop|gospel|trance|indie|classical");
    add("Melancholic",     0.36f, 0.22f, true,   80, 0.98f, 0.46f, "delicate p-mf sighs",   "legato",       "melancholic|blues|romantic|tango|cinematic");
    add("Peaceful",        0.26f, 0.76f, false,  72, 1.00f, 0.36f, "gentle p serenity",     "legato",       "peaceful|ambient|folk|cool|bossa|lofi");
    add("Energetic",       0.88f, 0.78f, false, 108, 0.78f, 0.78f, "driving f punch",       "marcato",      "energetic|rock|bebop|funk|salsa|dnb|bluegrass");
    add("Aggressive",      0.95f, 0.20f, true,  116, 0.72f, 0.82f, "ferocious ff attack",   "staccato",     "aggressive|metal|hard rock|techno|prog");
    add("Playful",         0.72f, 0.86f, false,  96, 0.74f, 0.66f, "bouncy mf accents",     "staccato",     "playful|swing|funk|ska|bluegrass|samba|jazz");
    add("Romantic",        0.44f, 0.70f, false,  84, 1.02f, 0.48f, "warm mp-mf rubato",     "cantabile",    "romantic|bossa|smooth|rnb|classical|jazz");
    add("Dark",            0.58f, 0.14f, true,   94, 0.88f, 0.56f, "brooding mf-ff weight", "marcato",      "dark|metal|techno|trip hop|dub|film noir");
    add("Cinematic",       0.68f, 0.52f, true,   96, 0.96f, 0.58f, "sweeping p-ff crescendo","legato",      "cinematic|epic|orchestral|synthwave|anime");
    add("Adventurous",     0.78f, 0.74f, false, 100, 0.84f, 0.68f, "bold mf-f leaps",       "articulate",   "adventurous|fusion|prog|celtic|world|rock");
    add("Hypnotic",        0.54f, 0.48f, true,   86, 0.88f, 0.60f, "steady mesmeric pulse", "tenuto",       "hypnotic|minimalist|techno|afrobeat|dub|modal|deep house");
    add("Futuristic",      0.70f, 0.60f, true,   94, 0.82f, 0.66f, "crisp neon dynamics",   "precision",    "futuristic|synthwave|electronic|dnb|fusion|experimental");
    add("Nostalgic",       0.46f, 0.54f, false,  84, 0.95f, 0.48f, "warm bittersweet mf",   "legato",       "nostalgic|lofi|synthwave|folk|indie|blues|swing");
    add("Atmospheric",     0.38f, 0.50f, true,   78, 1.04f, 0.40f, "spacious pp-mp wash",   "legato",       "atmospheric|ambient|downtempo|deep house|impressionist");
    add("Spiritual",       0.48f, 0.72f, false,  86, 0.98f, 0.48f, "reverent swelling mf",  "cantabile",    "spiritual|modal|gospel|world|reggae|ambient");
    add("Bittersweet",     0.44f, 0.42f, true,   84, 0.96f, 0.50f, "tender mp-mf tension",  "portato",      "bittersweet|anime|indie|alternative|romantic");
    add("Triumphant",      0.86f, 0.92f, false, 108, 0.88f, 0.70f, "majestic f-ff fanfare", "marcato",      "triumphant|epic|big band|gospel|salsa|classical");
    add("Brooding",        0.46f, 0.18f, true,   88, 0.90f, 0.46f, "simmering mp-f edge",   "tenuto",       "brooding|trip hop|blues|tango|alternative|dark");
    add("Whimsical",       0.62f, 0.82f, false,  90, 0.76f, 0.60f, "light capricious skips","staccato",     "whimsical|celtic|classical|jazz|playful");
    add("Introspective",   0.34f, 0.44f, true,   76, 0.96f, 0.42f, "intimate p-mp nuance",  "portato",      "introspective|cool|neosoul|downtempo|baroque|jazz");
    add("Urgent",          0.86f, 0.30f, true,  106, 0.76f, 0.78f, "relentless f drive",    "marcato",      "urgent|dnb|bebop|flamenco|prog|techno");
    add("Ethereal",        0.28f, 0.70f, false,  72, 1.06f, 0.36f, "floating ppp-mp halo",  "legato",       "ethereal|ambient|impressionist|world|dreamy");
    add("Sensual",         0.48f, 0.64f, true,   84, 0.96f, 0.50f, "velvety mp-mf glide",   "legato",       "sensual|rnb|neosoul|tango|smooth|deep house|flamenco");
    add("Haunting",        0.38f, 0.16f, true,   80, 0.98f, 0.40f, "chilling pp-mf echoes", "tenuto",       "haunting|experimental|trip hop|film noir|contemporary");
    add("Heroic",          0.84f, 0.80f, false, 106, 0.90f, 0.66f, "soaring f-ff nobility", "marcato",      "heroic|cinematic|epic|metal|classic rock");
    add("Pastoral",        0.32f, 0.78f, false,  76, 0.96f, 0.42f, "gentle sunlit mp",      "legato",       "pastoral|folk|celtic|classical|ambient");
    add("Groovy",          0.74f, 0.78f, false,  98, 0.78f, 0.68f, "pocket-locked mf-f",    "syncopated",   "groovy|funk|hard bop|afrobeat|house|reggae|blues");
    add("Meditative",      0.24f, 0.66f, false,  70, 1.04f, 0.34f, "calm breath-paced p",   "legato",       "meditative|ambient|minimalist|world|spiritual");
    add("Dramatic",        0.78f, 0.34f, true,  104, 0.90f, 0.64f, "high-contrast p-ff",    "marcato",      "dramatic|tango|flamenco|romantic|baroque|prog|hard bop");
    add("Euphoric",        0.88f, 0.94f, false, 108, 0.86f, 0.74f, "soaring radiant f",     "legato",       "euphoric|trance|house|samba|electronic");
    add("Suspenseful",     0.56f, 0.24f, true,   88, 0.84f, 0.50f, "taut creeping mp-f",    "staccato",     "suspenseful|film noir|cinematic|trip hop|experimental");
    add("Tender",          0.32f, 0.68f, false,  76, 1.00f, 0.40f, "fragile warm p-mp",     "cantabile",    "tender|ballad|folk|country|soul|delta");
    add("Rebellious",      0.84f, 0.46f, true,  106, 0.76f, 0.72f, "raw punchy f-ff",       "marcato",      "rebellious|rock|hard rock|afrobeat|chicago");
    add("Cosmic",          0.48f, 0.60f, false,  84, 1.02f, 0.48f, "expansive shimmering",  "legato",       "cosmic|ambient|psychedelic|trance|experimental");
    add("Whistful",        0.38f, 0.50f, true,   80, 0.96f, 0.44f, "soft longing mp",       "cantabile",    "whistful|nostalgic|anime|folk|bossa");
    add("Regal",           0.64f, 0.74f, false,  96, 0.88f, 0.58f, "poised stately mf-f",   "marcato",      "regal|baroque|classical|big band|epic");
    add("Jazzy Late-Night",0.44f, 0.56f, true,   84, 0.88f, 0.54f, "relaxed club mp-mf",    "swing",        "jazzy|jazz|cool|lofi|neosoul|modal");
    add("Sunlit",          0.66f, 0.90f, false,  94, 0.84f, 0.58f, "warm breezy mf",        "portato",      "sunlit|bossa|reggae|ska|samba|indie|country|smooth");
    add("Stormy",          0.84f, 0.18f, true,  108, 0.84f, 0.74f, "turbulent mf-ff gusts", "marcato",      "stormy|metal|romantic|cinematic|prog");
}

const MoodSpec& MoodDatabase::byId(int id) const {
    if (id >= 0 && id < static_cast<int>(items_.size())) return items_[static_cast<size_t>(id)];
    return items_.front();
}

int MoodDatabase::findByKeyword(const std::string& lowerText) const {
    for (const auto& m : items_) {
        if (lowerText.find(toLowerStr(m.name)) != std::string::npos) return m.id;
    }
    if (lowerText.find("sad") != std::string::npos || lowerText.find("cry") != std::string::npos) return 4;
    if (lowerText.find("happy") != std::string::npos || lowerText.find("joy") != std::string::npos) return 3;
    if (lowerText.find("calm") != std::string::npos || lowerText.find("relax") != std::string::npos) return 5;
    if (lowerText.find("epic") != std::string::npos) return 27;
    return -1;
}

int MoodDatabase::addCustom(MoodSpec spec) {
    spec.id = static_cast<int>(items_.size());
    items_.push_back(std::move(spec));
    return items_.back().id;
}

// ============================================================================
// DATABASE 6: GROOVE DATABASE (36 DISTINCT GROOVES)
// ============================================================================

GrooveDatabase::GrooveDatabase() {
    auto add = [&](const char* name, uint8_t num, uint8_t den, float swing, int sub, uint16_t mask,
                   int bass, int comp, int drum, const char* rlbl, const char* tags) {
        items_.push_back({static_cast<int>(items_.size()), name, num, den, swing, sub, mask, bass, comp, drum, rlbl, tags});
    };

    // bass: 0=root5, 1=walking, 2=octave, 3=sync-funk, 4=clave-tumbao, 5=pedal, 6=arpeggio, 7=stride
    // comp: 0=sustained, 1=offbeat-comp, 2=arp-wave, 3=alberti, 4=stabs, 5=montuno, 6=reggae-skank, 7=pad-bloom
    // drum: 0=none, 1=rock, 2=jazz-ride, 3=funk, 4=latin-clave, 5=4-on-floor, 6=shuffle-blues, 7=dnb, 8=waltz, 9=reggae, 10=orch, 11=afrobeat
    add("Jazz Swing",           4, 4, 0.32f, 2, 0x9555, 1, 1, 2, "triplet swing ride",         "swing|jazz|cool|modal");
    add("Hard Bop Swing",       4, 4, 0.34f, 2, 0xB55B, 1, 4, 2, "driving hard-bop ride",      "hard swing|bebop|hard bop|big band");
    add("Walking Bass Groove",  4, 4, 0.28f, 2, 0x9249, 1, 1, 2, "quarter-note walking pulse", "walking|jazz|swing|cool|blues");
    add("Shuffle Blues",        4, 4, 0.33f, 2, 0x9494, 1, 1, 6, "12/8 blues shuffle",         "shuffle blues|blues|chicago|delta");
    add("Rolling Shuffle",      4, 4, 0.28f, 2, 0xA4A4, 0, 4, 6, "bouncing triplet shuffle",   "shuffle|country|rock|soul|gospel");
    add("Straight Eighths",     4, 4, 0.00f, 2, 0xAAAA, 0, 4, 1, "crisp straight 8ths",        "straight|rock|pop|indie|country|classic rock");
    add("Syncopated Sixteenths",4, 4, 0.06f, 4, 0xB6AD, 3, 4, 3, "tight 16th syncopation",     "syncopated|funk|fusion|electronic|rnb");
    add("Funk Pocket",          4, 4, 0.12f, 4, 0xB5AD, 3, 4, 3, "16th-note pocket groove",    "funk|fusion|soul|disco|afrobeat");
    add("Half-Time Groove",     4, 4, 0.08f, 4, 0x8421, 5, 0, 1, "spacious half-time snare",   "half-time|trip hop|downtempo|rnb|psychedelic|dub");
    add("Double-Time Drive",    4, 4, 0.00f, 4, 0xFFFF, 2, 4, 1, "high-velocity double-time",  "double|metal|bebop|bluegrass|prog");
    add("Bossa Nova Clave",     4, 4, 0.00f, 4, 0xA592, 4, 2, 4, "3-2 bossa nova clave",       "bossa|latin|clave|smooth");
    add("Samba Surdo Groove",   4, 4, 0.00f, 4, 0xB6B5, 4, 5, 4, "syncopated samba surdo",     "samba|latin|clave");
    add("Salsa Montuno",        4, 4, 0.00f, 4, 0xD6B5, 4, 5, 4, "Afro-Cuban 2-3 montuno",     "salsa|latin|clave");
    add("Tango Habanera",       4, 4, 0.00f, 4, 0x9294, 4, 4, 4, "3+3+2 tango accent",         "tango|latin");
    add("Flamenco Compas",      3, 4, 0.00f, 4, 0xB5A4, 6, 2, 4, "passionate 3/4 compas",      "flamenco|latin|world");
    add("Afrobeat Polyrhythm",  4, 4, 0.04f, 4, 0xB56B, 3, 4, 11,"interlocking West African",   "afrobeat|funk|world|polyrhythm");
    add("Broken Beat",          4, 4, 0.14f, 4, 0x95A6, 3, 1, 3, "offset syncopated pocket",   "broken|neosoul|deep house|dnb|experimental");
    add("Polyrhythm 3-over-4",  4, 4, 0.00f, 4, 0x9249, 5, 2, 11,"cross-accented 3:4 pulse",    "polyrhythm|minimalist|world|prog|experimental");
    add("Driving Ostinato",     4, 4, 0.00f, 4, 0xEEEE, 2, 2, 1, "relentless 8th/16th pulse",  "ostinato|synthwave|cinematic|metal|rock|minimalist|techno");
    add("Classical Waltz 3/4",  3, 4, 0.00f, 2, 0x9249, 7, 2, 8, "graceful 1-2-3 waltz",       "waltz|classical|romantic|folk|country");
    add("Jazz Waltz 3/4",       3, 4, 0.28f, 2, 0xA94A, 1, 1, 8, "swinging 3/4 jazz waltz",    "waltz|cool|jazz");
    add("Compound 6/8 Ballad",  6, 8, 0.00f, 2, 0x9249, 6, 2, 8, "lilting 6/8 sway",           "6/8|celtic|soul|folk|ballad");
    add("Take-Five 5/4",        5, 4, 0.24f, 2, 0x9529, 1, 1, 2, "asymmetric 3+2 in 5/4",      "5/4|cool|prog|experimental|contemporary");
    add("Balkan 7/8 Groove",    7, 8, 0.00f, 2, 0xB54A, 3, 4, 11,"energized 2+2+3 in 7/8",      "7/8|prog|fusion|world|experimental");
    add("Reggae One-Drop",      4, 4, 0.16f, 2, 0x4924, 3, 6, 9, "one-drop beat-3 pocket",     "reggae|dub");
    add("Dub Steppers",         4, 4, 0.12f, 4, 0x8888, 5, 6, 9, "deep four-step dub pulse",   "dub|reggae");
    add("Ska Upbeat Skank",     4, 4, 0.08f, 2, 0x5555, 1, 6, 9, "brisk upbeat off-beats",     "ska|reggae");
    add("Four-on-the-Floor",    4, 4, 0.04f, 4, 0xAAAA, 2, 4, 5, "pulsing club 4/4 kick",      "four-on-floor|house|deep house|techno|trance|electronic|disco");
    add("DnB Breakbeat",        4, 4, 0.00f, 4, 0xD5A9, 5, 7, 7, "hyper-syncopated breakbeat", "dnb|electronic");
    add("Lo-Fi Boom-Bap",       4, 4, 0.20f, 4, 0x954A, 3, 1, 3, "dusty swung head-nod beat",  "boom-bap|lofi|downtempo|trip hop|neosoul");
    add("Alberti Classical",    4, 4, 0.00f, 4, 0xAAAA, 6, 3, 0, "articulate Alberti pulse",   "alberti|classical");
    add("Baroque Motoric",      4, 4, 0.00f, 4, 0xEEEE, 1, 3, 0, "continuous baroque flow",    "baroque|classical");
    add("Romantic Rubato",      4, 4, 0.00f, 2, 0x9124, 6, 2, 0, "breathing lyrical flow",     "rubato|romantic|impressionist|cinematic|delta");
    add("Ambient Floating",     4, 4, 0.00f, 2, 0x8102, 5, 7, 0, "weightless spacious drift",  "floating|ambient|impressionist|ethereal");
    add("Arpeggio Wave",        4, 4, 0.00f, 2, 0xA92A, 6, 2, 10,"flowing broken-chord wave",   "arpeggio|anime|cinematic|folk|celtic|trance");
    add("Gospel 12/8 Stride",   4, 4, 0.30f, 3, 0xB6B6, 7, 4, 6, "joyous rolling 12/8 sway",   "12/8|stride|gospel|soul|swing");
}

const GrooveSpec& GrooveDatabase::byId(int id) const {
    if (id >= 0 && id < static_cast<int>(items_.size())) return items_[static_cast<size_t>(id)];
    return items_.front();
}

int GrooveDatabase::findByKeyword(const std::string& lowerText) const {
    for (const auto& g : items_) {
        if (lowerText.find(toLowerStr(g.name)) != std::string::npos) return g.id;
    }
    if (lowerText.find("swing") != std::string::npos) return 0;
    if (lowerText.find("shuffle") != std::string::npos) return 3;
    if (lowerText.find("waltz") != std::string::npos || lowerText.find("3/4") != std::string::npos) return 19;
    if (lowerText.find("bossa") != std::string::npos) return 10;
    if (lowerText.find("funk") != std::string::npos) return 7;
    if (lowerText.find("5/4") != std::string::npos) return 22;
    if (lowerText.find("7/8") != std::string::npos) return 23;
    return -1;
}

int GrooveDatabase::addCustom(GrooveSpec spec) {
    spec.id = static_cast<int>(items_.size());
    items_.push_back(std::move(spec));
    return items_.back().id;
}




// ============================================================================
// DATABASE 7: SCALE DATABASE (32 DISTINCT SCALES INCLUDING WORLD SCALES)
// ============================================================================

ScaleDatabase::ScaleDatabase() {
    auto add = [&](const char* name, const char* alias, std::vector<int> ivs,
                   bool minor, float exotic, const char* tags) {
        items_.push_back({static_cast<int>(items_.size()), name, alias, std::move(ivs), minor, exotic, tags});
    };

    add("Major (Ionian)",           "major",              {0,2,4,5,7,9,11},         false, 0.00f, "major|pop|classical|folk|swing|bossa|gospel|country");
    add("Natural Minor (Aeolian)",  "minor",              {0,2,3,5,7,8,10},         true,  0.00f, "minor|aeolian|rock|cinematic|anime|synthwave|electronic|dnb");
    add("Harmonic Minor",           "harmonic_minor",     {0,2,3,5,7,8,11},         true,  0.22f, "harmonic|classical|baroque|tango|metal|flamenco|salsa");
    add("Melodic Minor",            "minor",              {0,2,3,5,7,9,11},         true,  0.26f, "melodic|jazz|classical|baroque|neosoul|fusion");
    add("Major Pentatonic",         "pentatonic_major",   {0,2,4,7,9},              false, 0.05f, "pentatonic|folk|country|gospel|soul|pop|ambient");
    add("Minor Pentatonic",         "pentatonic_minor",   {0,3,5,7,10},             true,  0.05f, "pentatonic|blues|rock|funk|metal|dnb|reggae");
    add("Blues Hexatonic",          "pentatonic_minor",   {0,3,5,6,7,10},           true,  0.14f, "blues|jazz|funk|rock|chicago|delta|hard bop");
    add("Major Blues",              "pentatonic_major",   {0,2,3,4,7,9},            false, 0.14f, "major blues|country|bluegrass|gospel|swing");
    add("Dorian",                   "dorian",             {0,2,3,5,7,9,10},         true,  0.12f, "dorian|jazz|funk|fusion|modal|lofi|neosoul|celtic|house|afrobeat");
    add("Phrygian",                 "minor",              {0,1,3,5,7,8,10},         true,  0.34f, "phrygian|metal|flamenco|techno|prog|trip hop|dark");
    add("Phrygian Dominant",        "harmonic_minor",     {0,1,4,5,7,8,10},         true,  0.48f, "phrygian dominant|flamenco|world|metal|latin|hijaz");
    add("Lydian",                   "major",              {0,2,4,6,7,9,11},         false, 0.24f, "lydian|cinematic|ambient|fusion|prog|impressionist|cool");
    add("Lydian Dominant",          "major",              {0,2,4,6,7,9,10},         false, 0.42f, "lydian|fusion|jazz|bebop|experimental");
    add("Mixolydian",               "major",              {0,2,4,5,7,9,10},         false, 0.14f, "mixolydian|rock|blues|funk|celtic|bluegrass|jazz|afrobeat");
    add("Locrian",                  "minor",              {0,1,3,5,6,8,10},         true,  0.62f, "locrian|metal|techno|experimental|dark");
    add("Half-Whole Diminished",    "minor",              {0,1,3,4,6,7,9,10},       true,  0.65f, "diminished|octatonic|jazz|prog|contemporary|experimental");
    add("Whole-Half Diminished",    "minor",              {0,2,3,5,6,8,9,11},       true,  0.65f, "diminished|octatonic|classical|jazz|experimental");
    add("Whole-Tone",               "major",              {0,2,4,6,8,10},           false, 0.72f, "whole-tone|impressionist|experimental|jazz|dreamy");
    add("Altered (Super Locrian)",  "minor",              {0,1,3,4,6,8,10},         true,  0.74f, "altered|bebop|fusion|jazz|experimental");
    add("Bebop Dominant",           "major",              {0,2,4,5,7,9,10,11},      false, 0.30f, "bebop|jazz|swing|hard bop|big band");
    add("Bebop Major",              "major",              {0,2,4,5,7,8,9,11},       false, 0.30f, "bebop|jazz|swing|big band");
    add("Hungarian Minor",          "harmonic_minor",     {0,2,3,6,7,8,11},         true,  0.56f, "world|tango|metal|cinematic|folk");
    add("Double Harmonic Byzantine","harmonic_minor",     {0,1,4,5,7,8,11},         true,  0.64f, "world|flamenco|cinematic|experimental");
    add("Hijaz Maqam",              "harmonic_minor",     {0,1,4,5,7,8,10},         true,  0.58f, "hijaz|world|flamenco|ambient|experimental");
    add("Japanese Hirajoshi",       "japanese_hirajoshi", {0,2,3,7,8},              true,  0.46f, "hirajoshi|japanese|world|anime|cinematic|ambient");
    add("Japanese Insen",           "japanese_insen",     {0,1,5,7,10},             true,  0.52f, "insen|japanese|world|experimental|ambient");
    add("Japanese Yo",              "pentatonic_major",   {0,2,5,7,9},              false, 0.36f, "japanese|world|folk|ambient|anime");
    add("Balinese Pelog",           "japanese_hirajoshi", {0,1,3,7,8},              true,  0.60f, "world|ambient|experimental|minimalist");
    add("Raga Bhairav",             "harmonic_minor",     {0,1,4,5,7,8,11},         true,  0.62f, "bhairav|indian|world|ambient|spiritual");
    add("Prometheus Mystic",        "major",              {0,2,4,6,9,10},           false, 0.70f, "prometheus|experimental|contemporary|impressionist");
    add("Acoustic Overtone",        "major",              {0,2,4,6,7,9,10},         false, 0.38f, "world|folk|jazz|fusion");
    add("Chromatic Passing",        "minor",              {0,1,2,3,4,5,6,7,8,9,10,11},true,0.85f, "chromatic|romantic|experimental|bebop");
}

const ScaleSpec& ScaleDatabase::byId(int id) const {
    if (id >= 0 && id < static_cast<int>(items_.size())) return items_[static_cast<size_t>(id)];
    return items_.front();
}

int ScaleDatabase::findByKeyword(const std::string& lowerText) const {
    int bestId = -1;
    size_t bestLen = 0;
    for (const auto& sc : items_) {
        std::string nm = toLowerStr(sc.name);
        if (lowerText.find(nm) != std::string::npos && nm.size() > bestLen) {
            bestLen = nm.size();
            bestId = sc.id;
        }
    }
    if (bestId >= 0) return bestId;
    static const std::pair<const char*, int> kAliases[] = {
        {"phrygian dominant", 10}, {"harmonic minor", 2}, {"melodic minor", 3},
        {"pentatonic minor", 5}, {"minor pentatonic", 5}, {"major pentatonic", 4},
        {"dorian", 8}, {"phrygian", 9}, {"lydian", 11}, {"mixolydian", 13},
        {"locrian", 14}, {"whole-tone", 17}, {"whole tone", 17}, {"diminished", 15},
        {"hirajoshi", 24}, {"insen", 25}, {"hijaz", 23}, {"bebop", 19},
        {"blues", 6}, {"minor", 1}, {"major", 0}
    };
    for (const auto& kv : kAliases) {
        if (lowerText.find(kv.first) != std::string::npos) return kv.second;
    }
    return -1;
}

bool ScaleDatabase::isPitchInScale(uint8_t midiPitch, int keyRootPc, int scaleId) const {
    const auto& sc = byId(scaleId);
    int rel = ((static_cast<int>(midiPitch) % 12) - ((keyRootPc % 12 + 12) % 12) + 12) % 12;
    return std::find(sc.intervals.begin(), sc.intervals.end(), rel) != sc.intervals.end();
}

uint8_t ScaleDatabase::snapToScale(uint8_t midiPitch, int keyRootPc, int scaleId) const {
    if (isPitchInScale(midiPitch, keyRootPc, scaleId)) return midiPitch;
    for (int d = 1; d <= 6; ++d) {
        if (midiPitch + d <= 127 && isPitchInScale(static_cast<uint8_t>(midiPitch + d), keyRootPc, scaleId))
            return static_cast<uint8_t>(midiPitch + d);
        if (midiPitch >= d && isPitchInScale(static_cast<uint8_t>(midiPitch - d), keyRootPc, scaleId))
            return static_cast<uint8_t>(midiPitch - d);
    }
    return midiPitch;
}

uint8_t ScaleDatabase::degreeToPitch(int baseOctaveMidi, int keyRootPc, int scaleId, int degree) const {
    const auto& ivs = byId(scaleId).intervals;
    const int n = std::max(1, static_cast<int>(ivs.size()));
    int octShift = 0;
    int idx = degree;
    while (idx < 0)  { idx += n; --octShift; }
    while (idx >= n) { idx -= n; ++octShift; }
    int raw = baseOctaveMidi + ((keyRootPc % 12 + 12) % 12) + octShift * 12 + ivs[static_cast<size_t>(idx)];
    return static_cast<uint8_t>(std::clamp(raw, 21, 108));
}

int ScaleDatabase::pitchToDegree(uint8_t midiPitch, int keyRootPc, int scaleId) const {
    const auto& ivs = byId(scaleId).intervals;
    const int n = std::max(1, static_cast<int>(ivs.size()));
    int relTotal = static_cast<int>(midiPitch) - 60 - ((keyRootPc % 12 + 12) % 12);
    int oct = (relTotal >= 0) ? (relTotal / 12) : ((relTotal - 11) / 12);
    int pc = ((relTotal % 12) + 12) % 12;
    int bestIdx = 0;
    int bestDist = 99;
    for (int i = 0; i < n; ++i) {
        int d = std::abs(ivs[static_cast<size_t>(i)] - pc);
        if (d < bestDist) { bestDist = d; bestIdx = i; }
    }
    return oct * n + bestIdx;
}

int ScaleDatabase::addCustom(ScaleSpec spec) {
    spec.id = static_cast<int>(items_.size());
    items_.push_back(std::move(spec));
    return items_.back().id;
}

// ============================================================================
// DATABASE 8: CHORD PROGRESSION DATABASE (48 PROGRESSIONS)
// ============================================================================

ChordProgressionDatabase::ChordProgressionDatabase() {
    auto add = [&](const char* name, const char* roman, bool minor, float comp,
                   std::vector<ChordStep> steps, const char* tags) {
        items_.push_back({static_cast<int>(items_.size()), name, roman, minor, comp, std::move(steps), tags});
    };

    const std::vector<int> MAJ{0,4,7}, MIN{0,3,7}, DIM{0,3,6}, AUG{0,4,8}, SUS2{0,2,7}, SUS4{0,5,7};
    const std::vector<int> MAJ7{0,4,7,11}, MIN7{0,3,7,10}, DOM7{0,4,7,10}, M7B5{0,3,6,10};
    const std::vector<int> MAJ9{0,4,7,11,14}, MIN9{0,3,7,10,14}, DOM9{0,4,7,10,14}, MIN11{0,3,7,10,17};

    // Jazz & Extended Harmony (0..13)
    add("Classic II-V-I",          "ii7 - V7 - Imaj7 - Imaj7",            false, 0.55f, {{2,MIN7,4,"ii7"},{7,DOM7,4,"V7"},{0,MAJ7,4,"Imaj7"},{0,MAJ9,4,"Imaj9"}}, "jazz|ii-v-i|swing|bossa|lofi");
    add("Jazz I-VI-II-V Turnaround","Imaj7 - vi7 - ii7 - V7",             false, 0.52f, {{0,MAJ7,4,"Imaj7"},{9,MIN7,4,"vi7"},{2,MIN7,4,"ii7"},{7,DOM7,4,"V7"}}, "jazz|turnaround|swing|rhythm|gospel");
    add("Rhythm Changes Bridge",   "III7 - VI7 - II7 - V7",               false, 0.72f, {{4,DOM7,4,"III7"},{9,DOM7,4,"VI7"},{2,DOM7,4,"II7"},{7,DOM7,4,"V7"}}, "rhythm|bebop|swing|big band|jazz");
    add("Minor II-V-i",            "ii7b5 - V7b9 - im7 - im9",            true,  0.65f, {{2,M7B5,4,"ii7b5"},{7,{0,4,7,10,13},4,"V7b9"},{0,MIN7,4,"im7"},{0,MIN9,4,"im9"}}, "jazz|minor|cool|film noir|tango");
    add("Autumn Leaves Cycle",     "ii7 - V7 - Imaj7 - IVmaj7 - vii7b5 - III7 - vi7 - vi7", false, 0.68f,
        {{2,MIN7,4,"ii7"},{7,DOM7,4,"V7"},{0,MAJ7,4,"Imaj7"},{5,MAJ7,4,"IVmaj7"},{11,M7B5,4,"vii7b5"},{4,DOM7,4,"III7"},{9,MIN7,4,"vi7"},{9,MIN7,4,"vi7"}}, "autumn|jazz|cool|bossa|baroque");
    add("Coltrane Giant Steps",    "Imaj7 - bIII7 - bVImaj7 - VII7",      false, 0.92f, {{0,MAJ7,4,"Imaj7"},{3,DOM7,4,"bIII7"},{8,MAJ7,4,"bVImaj7"},{11,DOM7,4,"VII7"}}, "coltrane|bebop|fusion|jazz");
    add("Modal Dorian Vamp",       "im7 - IV9 - im11 - IV7",              true,  0.48f, {{0,MIN7,4,"im7"},{5,DOM9,4,"IV9"},{0,MIN11,4,"im11"},{5,DOM7,4,"IV7"}}, "modal|dorian|funk|fusion|afrobeat|deep house");
    add("So What Modal Shift",     "im11 - im11 - bIIm11 - im11",         true,  0.62f, {{0,MIN11,4,"im11"},{0,MIN7,4,"im7"},{1,MIN11,4,"bIIm11"},{0,MIN11,4,"im11"}}, "modal|cool|jazz|experimental");
    add("Tritone Sub Jazz",        "ii9 - bII7 - Imaj9 - VI7",            false, 0.78f, {{2,MIN9,4,"ii9"},{1,DOM7,4,"bII7"},{0,MAJ9,4,"Imaj9"},{9,DOM7,4,"VI7"}}, "jazz|extended|fusion|neosoul");
    add("Neo-Soul Extended Drift", "IVmaj9 - iii7 - ii9 - Imaj9",         false, 0.66f, {{5,MAJ9,4,"IVmaj9"},{4,MIN7,4,"iii7"},{2,MIN9,4,"ii9"},{0,MAJ9,4,"Imaj9"}}, "neosoul|rnb|lofi|smooth|deep house");
    add("Neo-Soul Minor Glide",    "im9 - bVImaj9 - iv9 - V7sus4",        true,  0.68f, {{0,MIN9,4,"im9"},{8,MAJ9,4,"bVImaj9"},{5,MIN9,4,"iv9"},{7,SUS4,4,"V7sus4"}}, "neosoul|rnb|downtempo|dnb");
    add("Bossa Chromatic Descent", "Imaj7 - II7 - ii7 - bII7",            false, 0.70f, {{0,MAJ7,4,"Imaj7"},{2,DOM7,4,"II7"},{2,MIN7,4,"ii7"},{1,DOM7,4,"bII7"}}, "bossa|latin|jazz|smooth");
    add("Fusion Quartal Lift",     "im11 - bVIImaj7 - bVImaj7 - V7sus4",  true,  0.74f, {{0,MIN11,4,"im11"},{10,MAJ7,4,"bVIImaj7"},{8,MAJ7,4,"bVImaj7"},{7,SUS4,4,"V7sus4"}}, "fusion|modal|extended|prog");
    add("Film Noir Minor Maj7",    "imMaj7 - im7 - im6 - bVI7",           true,  0.72f, {{0,{0,3,7,11},4,"imMaj7"},{0,MIN7,4,"im7"},{0,{0,3,7,9},4,"im6"},{8,DOM7,4,"bVI7"}}, "film noir|cool|trip hop|cinematic");

    // Blues & Gospel (14..20)
    add("12-Bar Standard Blues",   "I7 - I7 - I7 - I7 - IV7 - IV7 - I7 - I7 - V7 - IV7 - I7 - V7", false, 0.36f,
        {{0,DOM7,4,"I7"},{0,DOM7,4,"I7"},{0,DOM7,4,"I7"},{0,DOM7,4,"I7"},{5,DOM7,4,"IV7"},{5,DOM7,4,"IV7"},{0,DOM7,4,"I7"},{0,DOM7,4,"I7"},{7,DOM7,4,"V7"},{5,DOM7,4,"IV7"},{0,DOM7,4,"I7"},{7,DOM7,4,"V7"}}, "blues|12-bar|chicago|delta");
    add("Quick-Change Blues",      "I7 - IV7 - I7 - I7 - IV7 - IV7 - I7 - VI7 - ii7 - V7 - I7 - V7", false, 0.48f,
        {{0,DOM7,4,"I7"},{5,DOM7,4,"IV7"},{0,DOM7,4,"I7"},{0,DOM7,4,"I7"},{5,DOM7,4,"IV7"},{5,DOM7,4,"IV7"},{0,DOM7,4,"I7"},{9,DOM7,4,"VI7"},{2,MIN7,4,"ii7"},{7,DOM7,4,"V7"},{0,DOM7,4,"I7"},{7,DOM7,4,"V7"}}, "quick-change|blues|jazz|swing");
    add("Minor Blues",             "im7 - im7 - iv7 - im7 - bVI7 - V7 - im7 - V7", true, 0.48f,
        {{0,MIN7,4,"im7"},{0,MIN7,4,"im7"},{5,MIN7,4,"iv7"},{0,MIN7,4,"im7"},{8,DOM7,4,"bVI7"},{7,DOM7,4,"V7"},{0,MIN7,4,"im7"},{7,DOM7,4,"V7"}}, "minor blues|blues|hard bop|chicago");
    add("Gospel Walkup",           "I - I/3 - IV - #ivdim - I/5 - V7 - I - V7", false, 0.56f,
        {{0,MAJ,4,"I"},{4,MIN,4,"iii"},{5,MAJ7,4,"IVmaj7"},{6,DIM,4,"#ivdim"},{0,MAJ,4,"I"},{7,DOM9,4,"V9"},{0,MAJ,4,"I"},{7,DOM7,4,"V7"}}, "gospel|soul|rnb");
    add("Soul I-iii-IV-V",         "I - iii7 - IVmaj7 - V7sus4",          false, 0.35f, {{0,MAJ,4,"I"},{4,MIN7,4,"iii7"},{5,MAJ7,4,"IVmaj7"},{7,SUS4,4,"V7sus4"}}, "soul|gospel|pop|country");
    add("Funk One-Chord Pocket",   "im9 - im7 - IV9 - bVII9",             true,  0.42f, {{0,MIN9,4,"im9"},{0,MIN7,4,"im7"},{5,DOM9,4,"IV9"},{10,DOM9,4,"bVII9"}}, "funk|afrobeat|disco|fusion");
    add("Mixolydian Country-Blues","I - bVII - IV - I",                   false, 0.28f, {{0,MAJ,4,"I"},{10,MAJ,4,"bVII"},{5,MAJ,4,"IV"},{0,MAJ,4,"I"}}, "mixolydian|rock|country|blues|classic rock");

    // Pop, Rock, Anime & Cinematic (21..35)
    add("Pop Axis",                "I - V - vi - IV",                     false, 0.22f, {{0,MAJ,4,"I"},{7,MAJ,4,"V"},{9,MIN,4,"vi"},{5,MAJ,4,"IV"}}, "pop|rock|country|indie|folk");
    add("Emotional Minor Cycle",   "i - bVI - bIII - bVII",               true,  0.28f, {{0,MIN,4,"i"},{8,MAJ,4,"bVI"},{3,MAJ,4,"bIII"},{10,MAJ,4,"bVII"}}, "minor|cinematic|epic|synthwave|trance|rock|electronic");
    add("Anime Royal Road",        "IVmaj7 - V7 - iii7 - vi7",            false, 0.45f, {{5,MAJ7,4,"IVmaj7"},{7,DOM7,4,"V7"},{4,MIN7,4,"iii7"},{9,MIN7,4,"vi7"}}, "royal|anime|cinematic|indie|trance|synthwave");
    add("Melancholic Anime Shift", "bVI - bVII - i - bIII",               true,  0.35f, {{8,MAJ,4,"bVI"},{10,MAJ,4,"bVII"},{0,MIN,4,"i"},{3,MAJ,4,"bIII"}}, "minor|anime|cinematic|epic|rock");
    add("Andalusian Cadence",      "i - bVII - bVI - V",                  true,  0.40f, {{0,MIN,4,"i"},{10,MAJ,4,"bVII"},{8,MAJ,4,"bVI"},{7,MAJ,4,"V"}}, "andalusian|flamenco|tango|rock|metal|latin|salsa");
    add("Spanish Classic Rock",    "i - V - bVII - IV - bVI - bIII - iv - V", true, 0.56f,
        {{0,MIN,4,"i"},{7,MAJ,4,"V"},{10,MAJ,4,"bVII"},{5,MAJ,4,"IV"},{8,MAJ,4,"bVI"},{3,MAJ,4,"bIII"},{5,MIN,4,"iv"},{7,MAJ,4,"V"}}, "classic rock|rock|andalusian|flamenco");
    add("Pachelbel Canon",         "I - V - vi - iii - IV - I - IV - V",  false, 0.34f,
        {{0,MAJ,4,"I"},{7,MAJ,4,"V"},{9,MIN,4,"vi"},{4,MIN,4,"iii"},{5,MAJ,4,"IV"},{0,MAJ,4,"I"},{5,MAJ,4,"IV"},{7,MAJ,4,"V"}}, "canon|baroque|classical|folk|pop|classic rock");
    add("Epic Heroic Ascent",      "i - bVI - bIII - bVII - iv - i - V - i", true, 0.50f,
        {{0,MIN,4,"i"},{8,MAJ,4,"bVI"},{3,MAJ,4,"bIII"},{10,MAJ,4,"bVII"},{5,MIN,4,"iv"},{0,MIN,4,"i"},{7,MAJ,4,"V"},{0,MIN,4,"i"}}, "epic|cinematic|metal|trance");
    add("Lydian Sci-Fi Wonder",    "Imaj7 - II - Imaj7 - II/I",           false, 0.54f, {{0,MAJ7,4,"Imaj7"},{2,MAJ,4,"II"},{0,MAJ9,4,"Imaj9"},{2,MAJ,4,"II"}}, "lydian|cinematic|ambient|prog|minimalist");
    add("Post-Rock Uplift",        "vi - IV - I - Vsus4",                 false, 0.32f, {{9,MIN,4,"vi"},{5,MAJ7,4,"IVmaj7"},{0,SUS2,4,"Isus2"},{7,SUS4,4,"Vsus4"}}, "post-rock|indie|ambient|cinematic");
    add("Classic Folk I-IV-V",     "I - IV - V - I",                      false, 0.18f, {{0,MAJ,4,"I"},{5,MAJ,4,"IV"},{7,MAJ,4,"V"},{0,MAJ,4,"I"}}, "folk|country|classical|reggae");
    add("Celtic Dorian Reel",      "i - bVII - i - IV",                   true,  0.30f, {{0,MIN,4,"i"},{10,MAJ,4,"bVII"},{0,MIN,4,"i"},{5,MAJ,4,"IV"}}, "folk|modal|dorian|celtic");
    add("Reggae Roots Minor",      "im7 - iv7 - im7 - bVIImaj7",          true,  0.34f, {{0,MIN7,4,"im7"},{5,MIN7,4,"iv7"},{0,MIN7,4,"im7"},{10,MAJ7,4,"bVIImaj7"}}, "reggae|dub|modal");
    add("Latin Montuno Minor",     "im - bVII - bVI - V7",                true,  0.46f, {{0,MIN,4,"im"},{10,MAJ,4,"bVII"},{8,MAJ,4,"bVI"},{7,DOM7,4,"V7"}}, "latin|salsa|tango");
    add("Flamenco Phrygian Fire",  "I - bII - bIII - bII",                true,  0.58f, {{0,MAJ,4,"I"},{1,MAJ,4,"bII"},{3,MAJ,4,"bIII"},{1,MAJ,4,"bII"}}, "flamenco|world|metal");

    // Classical, Romantic, Modal & Experimental (36..47)
    add("Classical Sonata Cadence","I - IV - I64 - V7 - I - vi - ii - V", false, 0.42f,
        {{0,MAJ,4,"I"},{5,MAJ,4,"IV"},{0,MAJ,4,"I"},{7,DOM7,4,"V7"},{0,MAJ,4,"I"},{9,MIN,4,"vi"},{2,MIN,4,"ii"},{7,MAJ,4,"V"}}, "classical|baroque");
    add("Baroque Circle of Fifths","i - iv - bVII - bIII - bVI - iio - V - i", true, 0.62f,
        {{0,MIN,4,"i"},{5,MIN,4,"iv"},{10,MAJ,4,"bVII"},{3,MAJ,4,"bIII"},{8,MAJ,4,"bVI"},{2,DIM,4,"iio"},{7,MAJ,4,"V"},{0,MIN,4,"i"}}, "baroque|circle|classical|metal");
    add("Romantic Chromatic Mediant","I - bVI - bIII - V7",               false, 0.72f, {{0,MAJ,4,"I"},{8,MAJ,4,"bVI"},{3,MAJ,4,"bIII"},{7,DOM7,4,"V7"}}, "romantic|chromatic|cinematic|prog");
    add("Dark Chromatic Mediant",  "i - bvi - bIII - V7",                 true,  0.76f, {{0,MIN,4,"i"},{8,MIN,4,"bvi"},{3,MAJ,4,"bIII"},{7,DOM7,4,"V7"}}, "chromatic|cinematic|prog|dark");
    add("Pedal Point Tension",     "i - bII/i - i - V7/i",                true,  0.58f, {{0,MIN,4,"i"},{1,MAJ,4,"bII"},{0,MIN,4,"i"},{7,DOM7,4,"V7"}}, "pedal|techno|dub|metal|world|modal");
    add("Suspended Ambient Drift", "Isus2 - IVmaj7 - vi7 - Vsus4",        false, 0.40f, {{0,SUS2,4,"Isus2"},{5,MAJ7,4,"IVmaj7"},{9,MIN7,4,"vi7"},{7,SUS4,4,"Vsus4"}}, "ambient|modal|post-rock|minimalist");
    add("Whole-Tone Dream",        "Iaug - IIaug - IIIaug - bVIaug",      false, 0.85f, {{0,AUG,4,"Iaug"},{2,AUG,4,"IIaug"},{4,AUG,4,"IIIaug"},{8,AUG,4,"bVIaug"}}, "whole-tone|impressionist|experimental");
    add("Minimalist Phase Cycle",  "Imaj7 - vi9 - IVmaj7 - ii9",          false, 0.46f, {{0,MAJ7,4,"Imaj7"},{9,MIN9,4,"vi9"},{5,MAJ7,4,"IVmaj7"},{2,MIN9,4,"ii9"}}, "minimalist|ambient|indie");
    add("Prog Odd-Shift Harmony",  "i - bIIImaj7 - bVI - #ivdim",         true,  0.80f, {{0,MIN,4,"i"},{3,MAJ7,4,"bIIImaj7"},{8,MAJ,4,"bVI"},{6,DIM,4,"#ivdim"}}, "prog|metal|experimental|cinematic");
    add("Japanese Modal Resolve",  "i - bII - bVI - i",                   true,  0.52f, {{0,MIN,4,"i"},{1,MAJ,4,"bII"},{8,MAJ,4,"bVI"},{0,MIN,4,"i"}}, "world|japanese|cinematic|modal");
    add("Tango Dramatic Minor",    "i - V7 - V7 - i - iv - i - V7 - i",   true,  0.50f,
        {{0,MIN,4,"i"},{7,DOM7,4,"V7"},{7,DOM7,4,"V7"},{0,MIN,4,"i"},{5,MIN,4,"iv"},{0,MIN,4,"i"},{7,DOM7,4,"V7"},{0,MIN,4,"i"}}, "tango|romantic|classical");
    add("House Uplifting Minor",   "im7 - bVImaj7 - bIIImaj7 - bVII",     true,  0.40f, {{0,MIN7,4,"im7"},{8,MAJ7,4,"bVImaj7"},{3,MAJ7,4,"bIIImaj7"},{10,MAJ,4,"bVII"}}, "house|deep house|electronic|dnb");
}

const ChordProgressionSpec& ChordProgressionDatabase::byId(int id) const {
    if (id >= 0 && id < static_cast<int>(items_.size())) return items_[static_cast<size_t>(id)];
    return items_.front();
}

int ChordProgressionDatabase::findByKeyword(const std::string& lowerText) const {
    for (const auto& p : items_) {
        if (lowerText.find(toLowerStr(p.name)) != std::string::npos) return p.id;
    }
    if (lowerText.find("ii-v-i") != std::string::npos || lowerText.find("2-5-1") != std::string::npos) return 0;
    if (lowerText.find("12-bar") != std::string::npos || lowerText.find("12 bar") != std::string::npos) return 14;
    if (lowerText.find("andalusian") != std::string::npos) return 25;
    if (lowerText.find("canon") != std::string::npos) return 27;
    return -1;
}

int ChordProgressionDatabase::addCustom(ChordProgressionSpec spec) {
    spec.id = static_cast<int>(items_.size());
    items_.push_back(std::move(spec));
    return items_.back().id;
}

// ============================================================================
// DATABASE 9: PLAYING TECHNIQUE DATABASE (32 TECHNIQUES)
// ============================================================================

PlayingTechniqueDatabase::PlayingTechniqueDatabase() {
    auto add = [&](const char* name, float gate, float orn, float chrom, float bend, int vSpread, const char* desc, const char* tags) {
        items_.push_back({static_cast<int>(items_.size()), name, gate, orn, chrom, bend, vSpread, desc, tags});
    };

    add("Expressive Bends & Slides",   0.95f, 0.25f, 0.18f, 0.45f, 18, "expressive pitch bends, slides, and vocal vibrato",      "blues|rock|fusion|country|jazz");
    add("Walking Bass Counterpoint",   0.92f, 0.10f, 0.22f, 0.00f, 12, "fluid chromatic walking approaches and steady pulse",    "jazz|swing|bebop|cool|blues");
    add("Syncopated Comping Stabs",    0.65f, 0.08f, 0.10f, 0.00f, 20, "crisp rhythmic chord stabs leaving space for the lead",  "funk|jazz|latin|reggae|soul");
    add("Fingerpicked Arpeggios",      0.98f, 0.12f, 0.06f, 0.00f, 14, "flowing fingerpicked arpeggio waves",                    "folk|bossa|classical|anime|cinematic");
    add("Classical Alberti Flow",      0.86f, 0.10f, 0.05f, 0.00f, 12, "balanced classical Alberti figures and poised cadence",  "classical|baroque");
    add("Legato Cantabile",            1.02f, 0.16f, 0.08f, 0.08f, 16, "singing legato phrasing with warm breathing arcs",       "romantic|cinematic|anime|bossa|ambient");
    add("Crisp Staccato Articulation", 0.55f, 0.12f, 0.10f, 0.00f, 22, "crisp detached staccato motifs and buoyant bounce",      "funk|ska|classical|playful|swing");
    add("Double-Stop Harmony",         0.88f, 0.22f, 0.12f, 0.18f, 18, "rich harmonized thirds, sixths, and blues double-stops", "blues|country|rock|bluegrass|folk");
    add("Tremolo Picking Flurry",      0.78f, 0.35f, 0.10f, 0.05f, 16, "rapid shimmering tremolo flourishes",                    "flamenco|metal|tango|folk|cinematic");
    add("Call-and-Response Phrasing",  0.90f, 0.18f, 0.12f, 0.10f, 20, "conversational call-and-response phrases with breaths",  "jazz|blues|gospel|soul|afrobeat|funk");
    add("Ghost-Note Pocket",           0.70f, 0.24f, 0.10f, 0.00f, 26, "subtle ghost-note subdivisions locked in the pocket",    "funk|neosoul|lofi|fusion|rnb");
    add("Grace-Note Ornaments",        0.92f, 0.42f, 0.16f, 0.12f, 16, "delicate grace-note acciaccaturas and expressive turns", "celtic|jazz|gospel|world|classical|blues");
    add("Baroque Trills & Mordents",   0.85f, 0.45f, 0.14f, 0.00f, 12, "ornate trills, mordents, and contrapuntal elegance",     "baroque|classical");
    add("Slap & Pop Percussion",       0.58f, 0.20f, 0.12f, 0.05f, 28, "percussive thumb slaps and bright popped octaves",       "funk|disco|fusion|rnb");
    add("Palm-Muted Driving Riff",     0.62f, 0.10f, 0.08f, 0.08f, 22, "tight muted rhythmic drive opening into sustained cries","rock|metal|hard rock|prog");
    add("Bowed Sul Tasto Whisper",     1.04f, 0.08f, 0.06f, 0.10f, 14, "airy velvety bowed swells over hushed harmonies",        "ambient|cinematic|romantic|classical");
    add("Pizzicato Rhythmic Pluck",    0.50f, 0.12f, 0.08f, 0.00f, 20, "nimble plucked rhythmic patterns",                       "classical|downtempo|trip hop|playful");
    add("Harp Glissando Sweeps",       0.98f, 0.30f, 0.08f, 0.00f, 16, "cascading sweeping scale runs and sparkling peaks",      "cinematic|ambient|classical|anime|dreamy");
    add("Bebop Chromatic Enclosures",  0.84f, 0.28f, 0.38f, 0.05f, 18, "agile bebop chromatic enclosures targeting chord tones", "bebop|hard bop|jazz|fusion");
    add("Quartal Modal Voicings",      0.92f, 0.10f, 0.14f, 0.00f, 14, "open modern fourth-based modal voicings",                "modal|fusion|cool|neosoul|contemporary");
    add("Locked-Hands Block Chords",   0.86f, 0.12f, 0.18f, 0.00f, 18, "rich parallel block-chord phrasing",                     "swing|jazz|gospel|big band");
    add("Hypnotic Ostinato Pulse",     0.82f, 0.08f, 0.06f, 0.00f, 14, "mesmeric pulsing ostinato with gradual accent shifts",   "minimalist|synthwave|techno|cinematic|metal");
    add("Rubato Expressive Breath",    1.02f, 0.18f, 0.10f, 0.08f, 22, "intimate rubato timing and heartfelt dynamic swells",    "romantic|ambient|ballad|delta|impressionist");
    add("Polyphonic Counterpoint",     0.90f, 0.14f, 0.14f, 0.00f, 14, "independent intertwining melodic voices",                "baroque|classical|prog|jazz");
    add("Bell-Like Harmonic Tones",    0.96f, 0.15f, 0.05f, 0.00f, 14, "crystalline chime-like upper-register articulation",     "ambient|anime|world|electronic|experimental");
    add("Blue-Note Micro-Inflections", 0.90f, 0.28f, 0.24f, 0.35f, 20, "soulful blue-note inflections and vocal phrasing",       "blues|soul|gospel|jazz|rnb");
    add("Stride Ragtime Bounce",       0.78f, 0.16f, 0.16f, 0.00f, 18, "buoyant bass-to-chord stride bounce",                    "swing|jazz|blues|country");
    add("Afro-Cuban Montuno Sync",     0.80f, 0.16f, 0.12f, 0.00f, 18, "interlocking octave montuno syncopations",               "salsa|latin|samba|bossa");
    add("Polyrhythmic Cross-Accent",   0.78f, 0.18f, 0.14f, 0.00f, 22, "shifted cross-bar accents creating buoyant tension",     "afrobeat|prog|fusion|minimalist|experimental");
    add("Pedal-Tone Modal Drone",      1.00f, 0.16f, 0.12f, 0.20f, 16, "resonant modal drones anchoring ornamental lead lines",  "world|indian|ambient|dub|psychedelic");
    add("Chromatic Approach Cascades", 0.84f, 0.26f, 0.32f, 0.06f, 18, "fluid chromatic neighbor-tone cascades",                 "jazz|tango|flamenco|romantic|fusion");
    add("Dynamic Swell Crescendo",     0.98f, 0.14f, 0.10f, 0.08f, 26, "patient dynamic builds rising into emotional climaxes",  "cinematic|epic|trance|post-rock|romantic");
}

const PlayingTechniqueSpec& PlayingTechniqueDatabase::byId(int id) const {
    if (id >= 0 && id < static_cast<int>(items_.size())) return items_[static_cast<size_t>(id)];
    return items_.front();
}

int PlayingTechniqueDatabase::findByKeyword(const std::string& lowerText) const {
    for (const auto& t : items_) {
        if (lowerText.find(toLowerStr(t.name)) != std::string::npos) return t.id;
    }
    return -1;
}

int PlayingTechniqueDatabase::addCustom(PlayingTechniqueSpec spec) {
    spec.id = static_cast<int>(items_.size());
    items_.push_back(std::move(spec));
    return items_.back().id;
}

// ============================================================================
// DATABASE 10: IMPROVISATION STYLE DATABASE (24 STRATEGIES)
// ============================================================================

ImprovisationDatabase::ImprovisationDatabase() {
    using T = DnaTransformType;
    auto add = [&](const char* name, T p, T s, float cr, float leap, float space, float climax, const char* desc, const char* tags) {
        items_.push_back({static_cast<int>(items_.size()), name, p, s, cr, leap, space, climax, desc, tags});
    };

    add("Motif Development",         T::MelodicVariation,  T::Extension,        0.55f, 0.32f, 0.22f, 0.55f, "organic development and reshaping of the opening 25-note motif", "jazz|classical|cinematic|rock");
    add("Call-and-Response",         T::CallAndResponse,   T::MelodicVariation, 0.90f, 0.36f, 0.32f, 0.50f, "conversational statement-and-answer phrases between players",    "blues|jazz|gospel|soul|funk|afrobeat");
    add("Rhythmic Displacement",     T::RhythmicVariation, T::Fragmentation,    0.45f, 0.30f, 0.24f, 0.55f, "shifting motif rhythms across beats and syncopated off-beats",   "fusion|funk|latin|neosoul|prog");
    add("Melodic Inversion Mirror",  T::Inversion,         T::MelodicVariation, 0.40f, 0.42f, 0.20f, 0.52f, "mirroring melodic contours upside-down around the tonal pivot",  "classical|baroque|jazz|contemporary");
    add("Retrograde Echo",           T::Retrograde,        T::Extension,        0.50f, 0.35f, 0.25f, 0.45f, "reflective backwards echoes of motif fragments",                 "ambient|experimental|contemporary|classical");
    add("Sequential Transposition",  T::Transposition,     T::ClimaxDevelopment,0.45f, 0.38f, 0.18f, 0.72f, "climbing harmonic sequences carrying the motif across chords",   "baroque|anime|cinematic|trance|rock");
    add("Tension & Release Climax",  T::ClimaxDevelopment, T::Extension,        0.50f, 0.54f, 0.16f, 0.92f, "gradual register ascent and rhythmic intensification to climax", "cinematic|rock|jazz|romantic|epic");
    add("Blues Lick Weaving",        T::CallAndResponse,   T::RhythmicVariation,0.78f, 0.34f, 0.30f, 0.62f, "soulful blue-note turns answering gritty pentatonic statements", "blues|rock|soul|funk|hard bop");
    add("Bebop Chromatic Enclosure", T::Extension,         T::RhythmicVariation,0.45f, 0.46f, 0.14f, 0.68f, "fast eighth-note chromatic enclosures resolving into guide tones","bebop|hard bop|jazz|swing|fusion");
    add("Modal Pedal Exploration",   T::Fragmentation,     T::MelodicVariation, 0.52f, 0.44f, 0.30f, 0.58f, "hypnotic color-tone exploration hovering above a modal pedal",   "modal|world|ambient|psychedelic|dub");
    add("Arpeggio Waterfall",        T::Extension,         T::Transposition,    0.35f, 0.62f, 0.12f, 0.70f, "cascading broken-chord runs spanning two expressive octaves",    "classical|anime|flamenco|metal|trance");
    add("Minimalist Phase Shift",    T::Fragmentation,     T::RhythmicVariation,0.40f, 0.22f, 0.16f, 0.48f, "tight repeating motivic cells slowly evolving note by note",     "minimalist|techno|house|ambient");
    add("Counterpoint Dialogue",     T::Inversion,         T::CallAndResponse,  0.80f, 0.35f, 0.20f, 0.56f, "interweaving two independent contrapuntal voices",               "baroque|classical|prog|jazz");
    add("Spacious Miles Cool",       T::Fragmentation,     T::CallAndResponse,  0.70f, 0.28f, 0.48f, 0.40f, "generous silence framing poignant, understated melodic gems",    "cool|lofi|ambient|film noir|downtempo");
    add("Lydian Floating Arc",       T::MelodicVariation,  T::Transposition,    0.45f, 0.48f, 0.34f, 0.60f, "weightless wide intervals highlighting raised-fourth shimmer",   "lydian|ambient|cinematic|impressionist");
    add("Octave-Soaring Solo",       T::ClimaxDevelopment, T::Transposition,    0.42f, 0.64f, 0.18f, 0.88f, "dramatic upward leaps into the upper singing register",          "rock|anime|romantic|epic|soul");
    add("Ornamented Cantabile",      T::MelodicVariation,  T::Extension,        0.55f, 0.26f, 0.24f, 0.54f, "lyrical stepwise melody adorned with grace notes and turns",     "romantic|bossa|folk|celtic|ballad");
    add("Trading Fours",             T::CallAndResponse,   T::Fragmentation,    0.95f, 0.42f, 0.36f, 0.66f, "alternating four-bar spotlights between lead and support",       "jazz|swing|bebop|funk|bluegrass");
    add("Virtuosic Run Cascade",     T::Extension,         T::ClimaxDevelopment,0.32f, 0.52f, 0.10f, 0.85f, "agile scalar flurries punctuating strong harmonic resolutions",  "bebop|metal|flamenco|fusion|bluegrass");
    add("Question & Answer Cadence", T::CallAndResponse,   T::Recapitulation,   0.85f, 0.30f, 0.28f, 0.52f, "open half-cadence questions answered by tonic resolutions",      "classical|folk|pop|anime|bossa");
    add("Fragmentation & Extension", T::Fragmentation,     T::Extension,        0.50f, 0.40f, 0.22f, 0.64f, "extracting a 4-note kernel from the DNA and spinning new tails", "jazz|prog|contemporary|cinematic");
    add("Augmentation & Diminution", T::RhythmicVariation, T::MelodicVariation, 0.45f, 0.32f, 0.26f, 0.58f, "stretching motif notes into broad hymns then compressing fast",  "classical|cinematic|romantic|experimental");
    add("Harmonic Pivot Glide",      T::Transposition,     T::MelodicVariation, 0.50f, 0.36f, 0.24f, 0.60f, "smooth common-tone pivots gliding into fresh harmonic colors",   "neosoul|jazz|romantic|bossa|fusion");
    add("Theme Recapitulation",      T::Recapitulation,    T::MelodicVariation, 0.60f, 0.30f, 0.22f, 0.72f, "returning triumphantly to the recognizable 25-note core theme",  "classical|cinematic|jazz|anime|rock");
}

const ImprovisationStyleSpec& ImprovisationDatabase::byId(int id) const {
    if (id >= 0 && id < static_cast<int>(items_.size())) return items_[static_cast<size_t>(id)];
    return items_.front();
}

int ImprovisationDatabase::addCustom(ImprovisationStyleSpec spec) {
    spec.id = static_cast<int>(items_.size());
    items_.push_back(std::move(spec));
    return items_.back().id;
}

// ============================================================================
// DATABASE 11: PROMPT TEMPLATE DATABASE (20 DIVERSE TEMPLATES)
// ============================================================================

PromptTemplateDatabase::PromptTemplateDatabase() {
    auto add = [&](const char* name, bool concise, const char* pat) {
        items_.push_back({static_cast<int>(items_.size()), name, pat, concise});
    };

    add("Jazz Live Dialogue", false,
        "Create a continuously evolving {mood} {genre} ({subgenre}) live improvisation in {key} {scale} at {bpm} BPM ({timesig}). "
        "{lead} performs expressive melodic lead lines using {technique} and {articulation} phrasing with {dynamics}. "
        "{support} complements with a distinct {support_role} anchored in a {groove} groove over {progression}. "
        "Develop the original 25-note musical motif ({dna}) via {improv}. {continuity}{user_hint}");
    add("Cinematic Atmosphere", false,
        "Compose an evolving {mood} {genre} continuation in {key} {scale} ({bpm} BPM). "
        "Pair {lead} on singing melody with {support} on {support_role}. "
        "Shape {progression} harmony with {harmonic_var}, {dynamics}, and {technique}. "
        "Weave variations of the 25-note DNA motif ({dna}) using {improv}. {continuity}{user_hint}");
    add("Concise Duo Groove", true,
        "{mood} {genre} ({era}) live jam in {key} {scale}, {bpm} BPM, {groove}. "
        "Lead: {lead} ({technique}, {improv}). Support: {support} ({support_role}). "
        "Chords: {progression}. Evolve 25-note DNA: {dna}. {continuity}{user_hint}");
    add("Improvisational Spotlight", false,
        "Continue this live {genre} ({subgenre}) session in {key} {scale} at {bpm} BPM. "
        "{lead} takes an inventive solo featuring {melodic_dir}, {articulation} articulation, and {improv}. "
        "{support} locks into a contrasting {groove} {support_role} without doubling the lead. "
        "Honor the 25-note motif ({dna}) while adding {harmonic_var}. {continuity}{user_hint}");
    add("Intimate Chamber Exchange", false,
        "Perform a {mood} {era} {genre} duo featuring {lead} and {support} in {key} {scale} at {bpm} BPM ({timesig}). "
        "Build conversational interplay through {improv}, {technique}, and {dynamics} over {progression}. "
        "Keep the 25-note musical DNA ({dna}) recognizable through fresh phrasing. {continuity}{user_hint}");
    add("Groove Pocket Session", false,
        "Lock into a {mood} {groove} groove ({genre} / {subgenre}) at {bpm} BPM in {key} {scale}. "
        "{support} lays down an infectious {support_role} over {progression}, while {lead} improvises above with {technique} and {articulation}. "
        "Transform the core 25-note motif ({dna}) using {improv}. {continuity}{user_hint}");
    add("Harmonic Evolution Cue", false,
        "Evolve the ongoing {genre} improvisation smoothly into a {mood} {subgenre} chapter in {key} {scale} at {bpm} BPM. "
        "Highlight {harmonic_var} across {progression}. {lead} crafts {melodic_dir} phrases derived from the 25-note DNA ({dna}); "
        "{support} anchors the texture with {support_role}. {continuity}{user_hint}");
    add("Compact MIDI-LLM SFT", true,
        "Live {mood} {genre} duet in {key} {scale} at {bpm} BPM ({timesig}, {groove}). "
        "{lead} soloing with {technique} over {support} {support_role} ({progression}). "
        "Develop motif ({dna}) via {improv}. {continuity}{user_hint}");
    add("Storytelling Phrase Arc", false,
        "Continue the live performance with a {mood} {genre} narrative in {key} {scale} ({bpm} BPM). "
        "Let {lead} breathe with {dynamics} and {melodic_dir}, developing the 25-note motif ({dna}) via {improv}. "
        "{support} provides a warm contrasting {support_role} following {progression} and {groove}. {continuity}{user_hint}");
    add("Virtuosic Studio Jam", false,
        "High-craft {genre} ({subgenre}, {era}) jam at {bpm} BPM in {key} {scale}. "
        "{lead} delivers agile {technique} phrases and {improv}; {support} drives a tight {groove} {support_role} across {progression}. "
        "Maintain DNA kinship ({dna}) with fresh rhythmic surprises. {continuity}{user_hint}");
    add("Nocturnal Late-Night Club", false,
        "Late-night {mood} {genre} interplay in {key} {scale} at {bpm} BPM. "
        "{lead} spins intimate {articulation} lines shaped by {improv} from the 25-note DNA ({dna}). "
        "{support} weaves subtle {support_role} harmony over {progression} with {harmonic_var}. {continuity}{user_hint}");
    add("World & Fusion Tapestry", false,
        "Blend {era} {genre} and {subgenre} colors in {key} {scale} ({timesig}, {bpm} BPM). "
        "{lead} explores {melodic_dir} using {technique}; {support} sustains a rich {groove} {support_role}. "
        "Reinterpret the 25-note motif ({dna}) through {improv}. {continuity}{user_hint}");
    add("Dynamic Climax Builder", false,
        "Build musical momentum in this {mood} {genre} continuation ({key} {scale}, {bpm} BPM). "
        "Start grounded in {progression} with {support} on {support_role}, then let {lead} soar using {improv}, {dynamics}, and {technique}. "
        "Anchor thematic unity to the 25-note DNA ({dna}). {continuity}{user_hint}");
    add("Minimalist Pulse Study", true,
        "{mood} {genre} evolution in {key} {scale}, {bpm} BPM, {groove}. "
        "{lead} and {support} interlock via {improv} and {technique} over {progression}. "
        "Motif DNA: {dna}. {continuity}{user_hint}");
    add("Acoustic Organic Duo", false,
        "Natural acoustic interplay: {lead} and {support} performing {mood} {genre} ({subgenre}) in {key} {scale} at {bpm} BPM. "
        "Focus on {articulation} nuance, {technique}, and organic {improv} around the 25-note DNA ({dna}) over {progression}. {continuity}{user_hint}");
    add("Electric Energy Exchange", false,
        "Electrified {mood} {genre} live section at {bpm} BPM in {key} {scale} ({groove}). "
        "{lead} cuts through with {technique} and {melodic_dir}; {support} propels the {support_role} over {progression} with {harmonic_var}. "
        "Evolve the 25-note theme ({dna}) via {improv}. {continuity}{user_hint}");
    add("Counterpoint & Symmetry", false,
        "Craft an intricate {mood} {genre} passage in {key} {scale} ({timesig}, {bpm} BPM). "
        "Let {lead} and {support} engage in complementary {improv} over {progression}, avoiding unison doubling. "
        "Transform the 25-note DNA ({dna}) with {technique} and {dynamics}. {continuity}{user_hint}");
    add("Modal Color Drift", false,
        "Drift into a {mood} {subgenre} texture in {key} {scale} at {bpm} BPM. "
        "Use {harmonic_var} across {progression} while {support} holds a {groove} {support_role}. "
        "{lead} floats expressive {articulation} variations of the 25-note motif ({dna}). {continuity}{user_hint}");
    add("Brief Continuation Seed", true,
        "Continue seamlessly in {key} {scale} at {bpm} BPM: {mood} {genre} ({groove}) with {lead} + {support}. "
        "Use {improv} on 25-note DNA ({dna}) over {progression}. {continuity}{user_hint}");
    add("Theme Return Finale", false,
        "Bring back the spirit of the original 25-note motif ({dna}) inside a fresh {mood} {genre} ({subgenre}) arrangement in {key} {scale} at {bpm} BPM. "
        "{lead} states evolved {improv} phrases with {dynamics}; {support} elevates {progression} on {support_role}. {continuity}{user_hint}");
}

const PromptTemplateSpec& PromptTemplateDatabase::byId(int id) const {
    if (id >= 0 && id < static_cast<int>(items_.size())) return items_[static_cast<size_t>(id)];
    return items_.front();
}

int PromptTemplateDatabase::addCustom(PromptTemplateSpec spec) {
    spec.id = static_cast<int>(items_.size());
    items_.push_back(std::move(spec));
    return items_.back().id;
}

// ============================================================================
// DATABASE 12: MUSICAL MOTIF ARCHETYPE DATABASE (20 ARCHETYPES FOR 25-NOTE DNA)
// ============================================================================

MusicalMotifDatabase::MusicalMotifDatabase() {
    auto add = [&](const char* name, std::array<int, 25> degs, std::array<int, 25> durs, const char* tags) {
        items_.push_back({static_cast<int>(items_.size()), name, degs, durs, tags});
    };

    add("Lyrical Arch",
        {0,1,2,4,3,2,1, 2,4,5,6,5,4, 2,3,5,7,6,4, 3,2,4,2,1,0},
        {4,2,2,4,2,2,4, 2,2,4,2,2,4, 2,2,4,4,2,2, 2,2,4,2,2,6}, "lyrical|anime|cinematic|romantic|pop");
    add("Bebop Zigzag",
        {0,2,4,6,5,3,4, 2,1,0,2,4,5, 7,6,4,5,3,2, 4,3,1,2,0,0},
        {2,2,2,2,2,2,4, 2,2,2,2,2,4, 2,2,2,2,2,4, 2,2,2,2,2,4}, "jazz|bebop|hard bop|swing|fusion");
    add("Blues Call & Cry",
        {0,2,3,4,3,2,0, 0,3,4,5,4,2, 4,5,7,5,4,3, 2,3,2,0,-1,0},
        {3,1,2,4,2,2,6, 2,2,4,2,2,6, 2,2,4,2,2,4, 2,2,2,2,2,6}, "blues|soul|rock|gospel|funk");
    add("Baroque Subject",
        {0,2,1,3,2,4,3, 5,4,3,2,3,1, 2,0,4,3,5,4, 6,5,4,3,2,0},
        {4,2,2,2,2,2,2, 4,2,2,2,2,4, 2,2,4,2,2,2, 2,2,2,2,2,6}, "baroque|classical|prog|metal");
    add("Bossa Gentle Wave",
        {4,3,2,4,2,1,2, 5,4,3,5,3,2, 4,6,5,4,2,3, 2,1,3,2,1,0},
        {3,3,2,4,2,2,4, 3,3,2,4,2,4, 3,3,2,4,2,2, 3,1,4,2,2,6}, "bossa|latin|smooth|cool|lofi");
    add("Pentatonic Soar",
        {0,1,2,4,5,4,2, 4,5,6,7,6,5, 4,2,4,5,7,8, 7,5,4,2,1,0},
        {4,2,2,4,4,2,2, 2,2,4,4,2,2, 2,2,4,2,2,4, 2,2,4,2,2,6}, "pentatonic|folk|anime|world|rock");
    add("Modal Hypnotic Pulse",
        {0,0,2,3,2,0,4, 4,3,2,3,5,4, 3,2,0,4,5,4, 2,3,2,1,0,0},
        {2,2,4,2,2,4,4, 2,2,4,2,2,4, 2,2,4,2,2,4, 2,2,2,2,2,6}, "modal|funk|afrobeat|techno|dub|minimalist");
    add("Tango Passion",
        {0,4,3,2,4,5,4, 2,3,4,6,5,4, 7,6,5,4,3,2, 4,3,2,1,-1,0},
        {3,3,2,2,2,4,4, 3,3,2,4,2,4, 3,3,2,2,2,4, 3,1,2,2,2,6}, "tango|flamenco|latin|dramatic");
    add("Cinematic Horn Theme",
        {0,4,3,4,5,4,2, 0,4,5,7,6,4, 5,7,8,7,5,4, 2,4,5,4,2,0},
        {6,2,4,4,4,2,6, 4,4,4,6,2,4, 4,4,6,2,4,4, 4,4,4,2,2,8}, "cinematic|epic|heroic|ambient|classical");
    add("Funk Synco Hook",
        {0,2,0,3,4,2,0, 4,4,3,2,0,2, 5,4,3,2,4,2, 0,3,2,0,2,0},
        {2,1,1,2,2,4,4, 1,2,1,2,2,4, 2,1,1,2,2,4, 2,2,2,2,2,4}, "funk|disco|rnb|neosoul|fusion");
    add("Sighing Nocturne",
        {7,6,5,4,5,3,2, 5,4,3,2,3,1, 4,3,2,1,2,0, 3,2,1,2,1,0},
        {4,2,2,4,2,2,6, 4,2,2,4,2,6, 4,2,2,4,2,4, 4,2,2,2,2,8}, "romantic|melancholic|nocturne|emotional|ballad");
    add("Celtic Dance Lilt",
        {0,1,2,4,2,1,2, 4,5,4,2,1,0, 2,4,5,7,5,4, 2,4,2,1,2,0},
        {2,2,2,2,2,2,4, 2,2,2,2,2,4, 2,2,2,2,2,4, 2,2,2,2,2,4}, "celtic|folk|bluegrass|country|playful");
    add("Synthwave Arp Lead",
        {0,2,4,7,4,2,0, 2,4,6,7,6,4, 5,7,9,7,5,4, 2,4,5,4,2,0},
        {2,2,2,2,2,2,4, 2,2,2,2,2,4, 2,2,2,2,2,4, 2,2,2,2,2,4}, "synthwave|electronic|trance|house|chiptune");
    add("Noir Detective Walk",
        {0,2,3,4,3,2,1, 0,4,3,2,0,-1, 0,3,5,4,3,2, 1,2,0,-1,1,0},
        {4,2,2,4,2,2,6, 4,2,2,4,2,6, 4,2,2,4,2,4, 2,2,4,2,2,6}, "film noir|cool|trip hop|mysterious|dark");
    add("Kyoto Zen Pluck",
        {0,2,3,2,0,4,3, 2,0,5,4,3,2, 4,5,7,5,4,3, 2,3,2,0,1,0},
        {4,2,6,2,2,4,4, 4,2,4,2,2,6, 4,2,4,2,2,4, 4,2,4,2,2,8}, "japanese|world|ambient|meditative|experimental");
    add("Salsa Montuno Spark",
        {0,2,4,2,5,4,2, 4,6,5,4,2,4, 7,5,4,6,5,4, 2,4,5,4,2,0},
        {2,2,2,2,2,2,4, 2,2,2,2,2,4, 2,2,2,2,2,4, 2,2,2,2,2,4}, "salsa|samba|latin|afrobeat");
    add("Reggae Sunshine Skank",
        {0,2,4,4,2,0,2, 4,5,4,2,0,2, 5,5,4,2,4,2, 0,2,4,2,1,0},
        {4,2,2,4,2,2,4, 2,2,4,2,2,4, 4,2,2,4,2,2, 2,2,4,2,2,6}, "reggae|dub|ska|sunlit");
    add("Metal Gallop Hook",
        {0,0,1,3,1,0,4, 4,3,1,0,5,4, 3,1,0,7,6,4, 3,1,3,1,0,0},
        {2,1,1,2,2,4,4, 2,1,1,2,2,4, 2,1,1,4,2,2, 2,2,2,2,2,4}, "metal|hard rock|prog|aggressive");
    add("Impressionist Shimmer",
        {2,4,6,5,4,7,6, 4,5,7,9,7,6, 5,4,6,8,7,5, 4,6,5,3,2,0},
        {4,4,2,2,4,4,4, 4,2,2,4,4,4, 4,2,2,4,2,4, 4,2,2,2,2,8}, "impressionist|ambient|dreamy|lydian|whole-tone");
    add("Joyous Gospel Lift",
        {0,2,4,5,4,5,7, 5,4,2,4,5,7, 8,7,5,7,5,4, 2,4,5,4,2,0},
        {2,2,4,2,2,2,6, 2,2,4,2,2,4, 4,2,2,4,2,2, 2,2,4,2,2,6}, "gospel|soul|uplifting|triumphant");
}

const MotifArchetypeSpec& MusicalMotifDatabase::byId(int id) const {
    if (id >= 0 && id < static_cast<int>(items_.size())) return items_[static_cast<size_t>(id)];
    return items_.front();
}

int MusicalMotifDatabase::addCustom(MotifArchetypeSpec spec) {
    spec.id = static_cast<int>(items_.size());
    items_.push_back(std::move(spec));
    return items_.back().id;
}

// ============================================================================
// DATABASE 13: MUSICAL SEED DATABASE & UNIFIED REGISTRY
// ============================================================================

std::string MusicalSeed::summaryLine() const {
    std::ostringstream oss;
    oss << genre;
    if (!subgenre.empty()) oss << " / " << subgenre;
    oss << " | " << mood << " | " << MusicTheory::pitchClassName(keyRootPc) << " " << scale
        << " | " << static_cast<int>(std::round(tempoBpm)) << " BPM ("
        << static_cast<int>(timeSigNum) << "/" << static_cast<int>(timeSigDen) << ") | ";
    for (size_t i = 0; i < instruments.size(); ++i) {
        if (i) oss << " + ";
        oss << instruments[i].name;
    }
    return oss.str();
}

void MusicalSeedDatabase::recordSeed(const MusicalSeed& seed) {
    history_.push_back(seed);
    while (history_.size() > kMaxHistory) history_.pop_front();
}

bool MusicalSeedDatabase::wasRecentlyUsed(uint64_t comboHash, size_t window) const {
    size_t checked = 0;
    for (auto it = history_.rbegin(); it != history_.rend() && checked < window; ++it, ++checked) {
        if (it->combinationHash == comboHash) return true;
    }
    return false;
}

float MusicalSeedDatabase::genreRecencyPenalty(int genreId) const {
    float pen = 1.0f;
    int dist = 1;
    for (auto it = history_.rbegin(); it != history_.rend() && dist <= 8; ++it, ++dist) {
        if (it->genreId == genreId) pen *= std::clamp(0.18f + dist * 0.10f, 0.18f, 0.92f);
    }
    return pen;
}

float MusicalSeedDatabase::instrumentPairRecencyPenalty(int leadId, int supportId) const {
    float pen = 1.0f;
    int dist = 1;
    for (auto it = history_.rbegin(); it != history_.rend() && dist <= 10; ++it, ++dist) {
        if (it->instruments.size() >= 2) {
            int l = it->instruments[0].instrumentId;
            int s = it->instruments[1].instrumentId;
            if ((l == leadId && s == supportId) || (l == supportId && s == leadId)) {
                pen *= std::clamp(0.08f + dist * 0.08f, 0.08f, 0.85f);
            } else if (l == leadId || s == supportId) {
                pen *= std::clamp(0.45f + dist * 0.06f, 0.45f, 0.95f);
            }
        }
    }
    return pen;
}

float MusicalSeedDatabase::keyRecencyPenalty(int keyRootPc) const {
    float pen = 1.0f;
    int dist = 1;
    for (auto it = history_.rbegin(); it != history_.rend() && dist <= 6; ++it, ++dist) {
        if (it->keyRootPc == keyRootPc) pen *= std::clamp(0.35f + dist * 0.10f, 0.35f, 0.92f);
    }
    return pen;
}

float MusicalSeedDatabase::grooveRecencyPenalty(int grooveId) const {
    float pen = 1.0f;
    int dist = 1;
    for (auto it = history_.rbegin(); it != history_.rend() && dist <= 6; ++it, ++dist) {
        if (it->grooveId == grooveId) pen *= std::clamp(0.25f + dist * 0.12f, 0.25f, 0.92f);
    }
    return pen;
}

float MusicalSeedDatabase::progressionRecencyPenalty(int progId) const {
    float pen = 1.0f;
    int dist = 1;
    for (auto it = history_.rbegin(); it != history_.rend() && dist <= 6; ++it, ++dist) {
        if (it->chordProgressionId == progId) pen *= std::clamp(0.28f + dist * 0.11f, 0.28f, 0.92f);
    }
    return pen;
}

void MusicalSeedDatabase::clear() { history_.clear(); }

size_t MusicalStyleRegistry::totalEntryCount() const {
    return instruments.all().size()
         + compatibility.curatedPairs().size()
         + genres.all().size()
         + subgenres.all().size()
         + moods.all().size()
         + grooves.all().size()
         + scales.all().size()
         + progressions.all().size()
         + techniques.all().size()
         + improvStyles.all().size()
         + promptTemplates.all().size()
         + motifArchetypes.all().size();
}

bool MusicalStyleRegistry::loadExternalJson(const std::string& jsonPath, std::string& errorMsg) {
    std::ifstream ifs(jsonPath);
    if (!ifs) { errorMsg = "Cannot open external style database JSON: " + jsonPath; return false; }
    try {
        json root = json::parse(ifs);
        if (root.contains("genres") && root["genres"].is_array()) {
            for (const auto& jg : root["genres"]) {
                GenreSpec g;
                g.name = jg.value("name", "Custom Genre");
                g.era = jg.value("era", "Modern");
                g.bpmMin = jg.value("bpmMin", 90.0);
                g.bpmMax = jg.value("bpmMax", 130.0);
                g.timeSigNum = static_cast<uint8_t>(std::clamp(jg.value("timeSigNum", 4), 2, 12));
                g.timeSigDen = static_cast<uint8_t>(std::clamp(jg.value("timeSigDen", 4), 2, 16));
                g.familyTags = jg.value("familyTags", toLowerStr(g.name));
                g.scaleTags = jg.value("scaleTags", "major|minor|dorian");
                g.grooveTags = jg.value("grooveTags", "straight|syncopated");
                g.moodTags = jg.value("moodTags", "energetic|emotional");
                g.progTags = jg.value("progTags", "pop|minor");
                genres.addCustom(std::move(g));
            }
        }
        if (root.contains("moods") && root["moods"].is_array()) {
            for (const auto& jm : root["moods"]) {
                MoodSpec m;
                m.name = jm.value("name", "Custom Mood");
                m.energy = std::clamp(jm.value("energy", 0.5f), 0.0f, 1.0f);
                m.valence = std::clamp(jm.value("valence", 0.5f), 0.0f, 1.0f);
                m.preferMinor = jm.value("preferMinor", false);
                m.dynamics = jm.value("dynamics", "expressive mf");
                m.articulation = jm.value("articulation", "legato");
                m.tags = jm.value("tags", toLowerStr(m.name));
                moods.addCustom(std::move(m));
            }
        }
        if (root.contains("instruments") && root["instruments"].is_array()) {
            for (const auto& ji : root["instruments"]) {
                InstrumentSpec s;
                s.name = ji.value("name", "Custom Instrument");
                s.gmProgram = static_cast<uint8_t>(std::clamp(ji.value("gmProgram", 0), 0, 127));
                s.isDrums = ji.value("isDrums", false);
                s.minPitch = static_cast<uint8_t>(std::clamp(ji.value("minPitch", 40), 21, 108));
                s.maxPitch = static_cast<uint8_t>(std::clamp(ji.value("maxPitch", 88), 21, 108));
                s.sweetLow = static_cast<uint8_t>(std::clamp(ji.value("sweetLow", 52), 21, 108));
                s.sweetHigh = static_cast<uint8_t>(std::clamp(ji.value("sweetHigh", 79), 21, 108));
                s.canLead = ji.value("canLead", true);
                s.canSupport = ji.value("canSupport", true);
                s.isBass = ji.value("isBass", false);
                s.isChordal = ji.value("isChordal", false);
                s.keywords = ji.value("keywords", toLowerStr(s.name));
                s.styleTags = ji.value("styleTags", "jazz|rock|ambient|world");
                instruments.addCustom(std::move(s));
            }
        }
        if (root.contains("promptTemplates") && root["promptTemplates"].is_array()) {
            for (const auto& jt : root["promptTemplates"]) {
                PromptTemplateSpec pt;
                pt.name = jt.value("name", "Custom Template");
                pt.pattern = jt.value("pattern", "");
                pt.concise = jt.value("concise", false);
                if (!pt.pattern.empty()) promptTemplates.addCustom(std::move(pt));
            }
        }
        return true;
    } catch (const std::exception& e) {
        errorMsg = std::string("External style JSON error: ") + e.what();
        return false;
    }
}

// ============================================================================
// 25-NOTE MUSICAL DNA SYSTEM
// ============================================================================

std::string MusicalDna25::toNumericMidiTokens(double targetBpm, size_t maxNotes) const {
    if (!initialized) return {};
    const double msPerTick = (60000.0 / std::max(40.0, targetBpm)) / std::max<uint16_t>(1, ppq);
    const size_t nCount = std::min(kMotifLength, maxNotes);
    std::ostringstream oss;
    for (size_t i = 0; i < nCount; ++i) {
        const auto& dn = notes[i];
        int durMs = std::clamp(static_cast<int>(std::llround(dn.durationTicks * msPerTick)), 60, 2200);
        uint64_t nextOnset = (i + 1 < nCount) ? notes[i + 1].startTick : dn.endTick;
        uint64_t stepTicks = (nextOnset >= dn.startTick) ? (nextOnset - dn.startTick) : dn.durationTicks;
        int stepMs = std::clamp(static_cast<int>(std::llround(stepTicks * msPerTick)), 60, 2200);
        oss << static_cast<int>(dn.pitch) << " " << durMs << " " << stepMs << "\n";
    }
    return oss.str();
}

std::string MusicalDna25::toCompactMusicalSummary() const {
    if (!initialized) return "uninitialized motif";
    std::ostringstream oss;
    oss << "25-note DNA in " << MusicTheory::pitchClassName(keyRootPc) << " " << scaleName << " [";
    for (size_t i = 0; i < 8; ++i) {
        if (i) oss << "-";
        oss << MusicTheory::noteNameWithOctave(notes[i].pitch);
    }
    oss << "... contour " << contourSignature.substr(0, 10)
        << ", range " << MusicTheory::noteNameWithOctave(static_cast<uint8_t>(minPitch))
        << ".." << MusicTheory::noteNameWithOctave(static_cast<uint8_t>(maxPitch)) << "]";
    return oss.str();
}

std::string MusicalDna25::toJsonContext(size_t maxNotes) const {
    if (!initialized) return "[]";
    const size_t nCount = std::min(kMotifLength, maxNotes);
    std::ostringstream oss;
    oss << "[";
    for (size_t i = 0; i < nCount; ++i) {
        if (i) oss << ",";
        double beat = static_cast<double>(notes[i].startTick) / std::max<uint16_t>(1, ppq);
        double dur = static_cast<double>(notes[i].durationTicks) / std::max<uint16_t>(1, ppq);
        char buf[96];
        std::snprintf(buf, sizeof(buf), "{\"p\":%u,\"b\":%.2f,\"d\":%.2f,\"v\":%u}",
                      notes[i].pitch, beat, dur, notes[i].velocity);
        oss << buf;
    }
    oss << "]";
    return oss.str();
}

MusicalDna25 MusicalDnaEngine::generateInitialDna25(const MusicalStyleRegistry& reg,
                                                    const MusicalSeed& seed,
                                                    std::mt19937_64& rng,
                                                    uint16_t ppq) {
    MusicalDna25 dna;
    dna.initialized = true;
    dna.originSeed = seed.rngSeed;
    dna.keyRootPc = seed.keyRootPc;
    dna.scaleId = seed.scaleId;
    dna.scaleName = reg.scales.byId(seed.scaleId).name;
    dna.chordProgressionId = seed.chordProgressionId;
    dna.originBpm = seed.tempoBpm;
    dna.timeSigNum = seed.timeSigNum;
    dna.timeSigDen = seed.timeSigDen;
    dna.ppq = ppq;

    // Pick a genre-compatible motif archetype using weighted randomness
    const auto& archetypes = reg.motifArchetypes.all();
    std::vector<double> w(archetypes.size(), 1.0);
    std::string gKey = toLowerStr(seed.genre + "|" + seed.subgenre + "|" + seed.mood + "|" + seed.scale);
    for (size_t i = 0; i < archetypes.size(); ++i) {
        w[i] = 1.0 + 4.5 * tagOverlapScore(archetypes[i].tags, gKey);
    }
    int archId = static_cast<int>(weightedPick(w, rng));
    dna.motifArchetypeId = archId;
    const auto& arch = reg.motifArchetypes.byId(archId);
    const auto& prog = reg.progressions.byId(seed.chordProgressionId);
    const auto& mood = reg.moods.byId(seed.moodId);
    const auto& tech = reg.techniques.byId(seed.playingTechniqueId);
    const auto& groove = reg.grooves.byId(seed.grooveId);

    int leadLow = 60, leadHigh = 84;
    if (!seed.instruments.empty()) {
        const auto& li = reg.instruments.byId(seed.instruments[0].instrumentId);
        leadLow = std::clamp<int>(li.sweetLow + 2, 48, 72);
        leadHigh = std::clamp<int>(li.sweetHigh, leadLow + 12, 92);
    }
    int anchorOctave = ((leadLow + leadHigh) / 2 / 12) * 12;
    anchorOctave = std::clamp(anchorOctave, 48, 72);

    const uint64_t sixteenthTicks = std::max<uint64_t>(30, ppq / 4);
    const uint64_t barTicks = static_cast<uint64_t>(ppq) * seed.timeSigNum;
    uint64_t cursor = 0;
    double sumPitch = 0.0;
    int minP = 127, maxP = 0;
    std::string contour;

    std::uniform_int_distribution<int> degJitter(-1, 1);
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);

    for (size_t i = 0; i < MusicalDna25::kMotifLength; ++i) {
        int phraseIdx = (i < 7) ? 0 : ((i < 13) ? 1 : ((i < 19) ? 2 : 3));
        size_t chordIdx = static_cast<size_t>((cursor / std::max<uint64_t>(1, barTicks)) % std::max<size_t>(1, prog.steps.size()));
        const auto& chord = prog.steps[chordIdx];

        int deg = arch.degreeOffsets[i];
        // Mild unique creative inflection on inner notes so two jams with the same archetype still produce unique DNA
        if (i > 0 && i < 24 && u01(rng) < 0.25f) deg += degJitter(rng);

        uint8_t p = reg.scales.degreeToPitch(anchorOctave, seed.keyRootPc, seed.scaleId, deg);
        // Strong structural anchor notes (start of each sub-phrase & final note) land cleanly on chord tones
        bool isPhraseAnchor = (i == 0 || i == 7 || i == 13 || i == 19 || i == 24);
        bool chordTone = false;
        auto isPitchInChord = [&](uint8_t pitch) -> bool {
            int rel = ((static_cast<int>(pitch) % 12) - ((seed.keyRootPc + chord.rootSemitone) % 12) + 12) % 12;
            for (int iv : chord.intervals) if ((iv % 12) == rel) return true;
            return false;
        };
        if (isPhraseAnchor && !isPitchInChord(p)) {
            int bestP = p, bestDist = 99;
            for (int iv : chord.intervals) {
                for (int oct = -1; oct <= 2; ++oct) {
                    int cand = anchorOctave + seed.keyRootPc + chord.rootSemitone + iv + oct * 12;
                    if (cand >= leadLow && cand <= leadHigh) {
                        int d = std::abs(cand - static_cast<int>(p));
                        if (d < bestDist) { bestDist = d; bestP = cand; }
                    }
                }
            }
            p = static_cast<uint8_t>(std::clamp(bestP, leadLow, leadHigh));
        }
        while (p < leadLow && p + 12 <= leadHigh) p += 12;
        while (p > leadHigh && p >= leadLow + 12) p -= 12;
        chordTone = isPitchInChord(p);

        int dur16 = std::clamp(arch.durSixteenths[i], 1, 8);
        // Slightly stretch or tighten rhythm to match groove subdivision
        if (groove.subdivision == 4 && dur16 >= 4 && u01(rng) < 0.30f) dur16 -= 1;
        uint64_t ioi = static_cast<uint64_t>(dur16) * sixteenthTicks;
        // Phrase-end breath rest
        uint64_t restAfter = (i == 6 || i == 12 || i == 18) ? (sixteenthTicks * 2) : 0;
        uint64_t dur = std::max<uint64_t>(60, static_cast<uint64_t>(ioi * std::clamp(mood.gateScale * tech.gateMultiplier, 0.45f, 1.02f)));

        // Expressive velocity arch across the 25-note theme
        double archCurve = std::sin(kPi * (static_cast<double>(i) / 24.0));
        int vel = static_cast<int>(mood.baseVelocity + archCurve * 16.0 + (isPhraseAnchor ? 9 : 0) +
                                   static_cast<int>((u01(rng) - 0.5f) * tech.velocitySpread));
        vel = std::clamp(vel, 44, 122);

        DnaNote dn;
        dn.pitch = p;
        dn.velocity = static_cast<uint8_t>(vel);
        dn.startTick = cursor;
        dn.durationTicks = dur;
        dn.endTick = cursor + dur;
        dn.rhythmicIntervalTicks = (i == 0) ? static_cast<int64_t>(ioi)
                                            : static_cast<int64_t>(cursor - dna.notes[i - 1].startTick);
        dn.intervalFromPrevSemitones = (i == 0) ? 0 : (static_cast<int>(p) - static_cast<int>(dna.notes[i - 1].pitch));
        dn.scaleDegree = reg.scales.pitchToDegree(p, seed.keyRootPc, seed.scaleId);
        dn.isChordTone = chordTone;
        dn.phraseIndex = phraseIdx;
        dna.notes[i] = dn;

        if (i > 0) {
            if (dn.intervalFromPrevSemitones > 2) contour.push_back('U');
            else if (dn.intervalFromPrevSemitones > 0) contour.push_back('u');
            else if (dn.intervalFromPrevSemitones < -2) contour.push_back('D');
            else if (dn.intervalFromPrevSemitones < 0) contour.push_back('d');
            else contour.push_back('=');
        }
        sumPitch += p;
        minP = std::min<int>(minP, p);
        maxP = std::max<int>(maxP, p);
        cursor += ioi + restAfter;
    }

    dna.totalMotifTicks = std::max<uint64_t>(barTicks, cursor);
    dna.meanPitch = sumPitch / static_cast<double>(MusicalDna25::kMotifLength);
    dna.minPitch = minP;
    dna.maxPitch = maxP;
    dna.contourSignature = contour;
    dna.phraseStructure = "A(7) - A'(6) - B(6) - Cadence(6)";
    return dna;
}

std::vector<MidiNote> MusicalDnaEngine::deriveLeadSectionFromDna(const MusicalStyleRegistry& reg,
                                                                 const MusicalDna25& dna,
                                                                 const MusicalSeed& seed,
                                                                 const SectionMemoryEntry* prevSection,
                                                                 uint64_t sectionStartTick,
                                                                 int numBars,
                                                                 uint16_t ppq,
                                                                 uint8_t leadChannel,
                                                                 uint64_t& nextNoteId,
                                                                 std::mt19937_64& rng,
                                                                 const CreativityConfig& cfg) {
    std::vector<MidiNote> out;
    const uint64_t beatTicks = ppq;
    const uint64_t barTicks = beatTicks * std::max<uint8_t>(2, seed.timeSigNum);
    const uint64_t totalSectionTicks = static_cast<uint64_t>(std::max(1, numBars)) * barTicks;
    const uint64_t sectionEndTick = sectionStartTick + totalSectionTicks;

    const auto& prog = reg.progressions.byId(seed.chordProgressionId);
    const auto& groove = reg.grooves.byId(seed.grooveId);
    const auto& mood = reg.moods.byId(seed.moodId);
    const auto& tech = reg.techniques.byId(seed.playingTechniqueId);
    const auto& imp = reg.improvStyles.byId(seed.improvStyleId);

    int leadLow = 56, leadHigh = 86;
    if (!seed.instruments.empty()) {
        const auto& li = reg.instruments.byId(seed.instruments[0].instrumentId);
        leadLow = std::clamp<int>(li.sweetLow, 45, 72);
        leadHigh = std::clamp<int>(li.sweetHigh + 3, leadLow + 12, 95);
    }

    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    std::uniform_int_distribution<int> stepShift(-2, 2);

    // Build transformed DNA pitch-degree sequence + rhythm according to seed.dnaTransform
    const DnaTransformType xform = seed.dnaTransform;
    const int pivotDeg = dna.notes[0].scaleDegree;
    const int baseOctave = std::clamp(((leadLow + leadHigh) / 2 / 12) * 12, 48, 72);
    int prevPitch = prevSection ? static_cast<int>(prevSection->lastLeadPitch) : static_cast<int>(dna.notes[0].pitch);
    prevPitch = std::clamp(prevPitch, leadLow, leadHigh);

    // Helper: pick nearest chord tone for harmonic gravity on downbeats
    auto snapToChordTone = [&](int rawPitch, const ChordStep& chord) -> int {
        int bestP = rawPitch, bestDist = 99;
        for (int iv : chord.intervals) {
            for (int oct = -2; oct <= 3; ++oct) {
                int cand = baseOctave + seed.keyRootPc + chord.rootSemitone + iv + oct * 12;
                if (cand >= leadLow && cand <= leadHigh) {
                    int d = std::abs(cand - rawPitch);
                    if (d < bestDist) { bestDist = d; bestP = cand; }
                }
            }
        }
        return bestP;
    };

    // Walk across the entire section timeline weaving DNA cycles + improvisational responses
    uint64_t relCursor = 0;
    int cycle = 0;

    // Optional smooth voice-leading pickup note connecting previous section's last pitch to new phrase
    if (prevSection && u01(rng) < 0.65f * cfg.musicalContinuity) {
        int bridgeP = reg.scales.snapToScale(static_cast<uint8_t>(std::clamp(prevPitch + ((u01(rng) < 0.5f) ? 2 : -2), leadLow, leadHigh)),
                                             seed.keyRootPc, seed.scaleId);
        uint64_t bDur = beatTicks / 2;
        out.push_back({nextNoteId++, sectionStartTick, bDur - 15, leadChannel,
                       static_cast<uint8_t>(bridgeP), static_cast<uint8_t>(std::clamp<int>(mood.baseVelocity - 4, 48, 118)), false});
        prevPitch = bridgeP;
        relCursor = bDur;
    }

    while (relCursor + beatTicks / 2 < totalSectionTicks) {
        // Choose slice of DNA (full 25 notes on cycle 0 if Faithful/Recap, or sub-phrases for variation/call-and-response)
        size_t startIdx = 0;
        size_t endIdx = MusicalDna25::kMotifLength;
        bool reverseOrder = (xform == DnaTransformType::Retrograde && (cycle % 2 == 1));
        if (xform == DnaTransformType::Fragmentation) {
            size_t fragStart = static_cast<size_t>((cycle * 5) % 18);
            startIdx = fragStart;
            endIdx = std::min(MusicalDna25::kMotifLength, fragStart + 7);
        } else if (xform == DnaTransformType::CallAndResponse) {
            startIdx = (cycle % 2 == 0) ? 0 : 12;
            endIdx   = (cycle % 2 == 0) ? 12 : MusicalDna25::kMotifLength;
        }

        const int transposeDeg = (xform == DnaTransformType::Transposition)
                                     ? ((cycle % 3 == 1) ? 2 : ((cycle % 3 == 2) ? -2 : 4))
                                     : ((xform == DnaTransformType::ClimaxDevelopment && cycle >= 1) ? 3 : 0);

        for (size_t k = startIdx; k < endIdx && relCursor + 80 < totalSectionTicks; ++k) {
            size_t dnaIdx = reverseOrder ? (endIdx - 1 - (k - startIdx)) : k;
            const DnaNote& dn = dna.notes[dnaIdx];

            int barIdx = static_cast<int>(relCursor / barTicks);
            const auto& chord = prog.steps[static_cast<size_t>(barIdx) % std::max<size_t>(1, prog.steps.size())];
            double sectionProgress = static_cast<double>(relCursor) / static_cast<double>(std::max<uint64_t>(1, totalSectionTicks));
            bool inClimaxZone = (sectionProgress >= 0.55 && sectionProgress <= 0.88);
            bool nearCadence = (barIdx == numBars - 1 && (relCursor % barTicks) >= (barTicks * 3) / 4);

            // Space / breath rests for musical phrasing
            float restProb = imp.spaceRatio * (1.0f - 0.35f * seed.energy) * (1.0f - 0.35f * cfg.musicalComplexity);
            if (k > startIdx && !nearCadence && u01(rng) < restProb) {
                relCursor += std::max<uint64_t>(beatTicks / 4, static_cast<uint64_t>(dn.rhythmicIntervalTicks) / 2);
                continue;
            }

            // Compute target degree from DNA transformation
            int deg = dn.scaleDegree;
            if (xform == DnaTransformType::Inversion) {
                deg = pivotDeg - (dn.scaleDegree - pivotDeg);
            }
            deg += transposeDeg;

            // Controlled improvisational perturbation (inversely weighted by motifPreservation)
            float perturbChance = (1.0f - cfg.motifPreservation) * (0.30f + 0.55f * cfg.creativity);
            if (xform != DnaTransformType::Faithful && u01(rng) < perturbChance) {
                deg += stepShift(rng) + (u01(rng) < imp.leapiness ? ((u01(rng) < 0.5f) ? 2 : -2) : 0);
            }
            if (inClimaxZone && imp.climaxRamp > 0.55f) deg += 2;

            int pitch = static_cast<int>(reg.scales.degreeToPitch(baseOctave, seed.keyRootPc, seed.scaleId, deg));

            // Keep melodic continuity smooth across bar boundaries & avoid jarring 2-octave jumps
            while (pitch - prevPitch > 11 && pitch - 12 >= leadLow) pitch -= 12;
            while (prevPitch - pitch > 11 && pitch + 12 <= leadHigh) pitch += 12;

            // Downbeats & cadence resolutions gravitate cleanly toward active chord tones
            bool onDownbeat = (relCursor % barTicks) < (beatTicks / 4);
            if (onDownbeat || nearCadence) {
                int ct = snapToChordTone(pitch, chord);
                if (std::abs(ct - pitch) <= 4 || nearCadence) pitch = ct;
            } else if (u01(rng) < tech.chromaticChance * (0.4f + cfg.harmonicExperimentation)) {
                // Tasteful chromatic passing / enclosure tone approaching next scale degree
                int approach = std::clamp(pitch + ((pitch < prevPitch) ? 1 : -1), leadLow, leadHigh);
                pitch = approach;
            } else {
                pitch = reg.scales.snapToScale(static_cast<uint8_t>(std::clamp(pitch, leadLow, leadHigh)),
                                               seed.keyRootPc, seed.scaleId);
            }
            pitch = std::clamp(pitch, leadLow, leadHigh);

            // Compute rhythmic step & swing offset
            uint64_t ioi = static_cast<uint64_t>(std::max<int64_t>(beatTicks / 4, dn.rhythmicIntervalTicks));
            if (xform == DnaTransformType::RhythmicVariation || u01(rng) < cfg.rhythmicExperimentation * 0.45f) {
                double scaleFactor = (u01(rng) < 0.5f) ? 0.5 : ((u01(rng) < 0.65f) ? 1.5 : 1.0);
                ioi = std::clamp<uint64_t>(static_cast<uint64_t>(std::llround(ioi * scaleFactor)),
                                           beatTicks / 4, beatTicks * 2);
            }
            if (cfg.musicalComplexity > 0.70f && ioi >= beatTicks && u01(rng) < 0.35f) ioi /= 2;

            // Swing shift on offbeat eighths
            uint64_t swingOffset = 0;
            if (groove.swingAmount > 0.04f) {
                uint64_t inBeat = relCursor % beatTicks;
                if (inBeat >= beatTicks * 3 / 8 && inBeat <= beatTicks * 5 / 8) {
                    swingOffset = static_cast<uint64_t>(beatTicks * 0.16 * groove.swingAmount);
                }
            }

            uint64_t absStart = sectionStartTick + relCursor + swingOffset;
            if (absStart + 60 >= sectionEndTick) break;

            // Optional quick grace note ornament before strong notes
            if (u01(rng) < tech.ornamentChance * (0.4f + 0.6f * cfg.creativity) && ioi >= beatTicks / 2 && absStart > sectionStartTick + 55) {
                uint8_t graceP = reg.scales.snapToScale(static_cast<uint8_t>(std::clamp(pitch - 2, leadLow, leadHigh)),
                                                        seed.keyRootPc, seed.scaleId);
                if (graceP != pitch) {
                    out.push_back({nextNoteId++, absStart - 50, 46, leadChannel, graceP,
                                   static_cast<uint8_t>(std::clamp<int>(mood.baseVelocity - 16, 40, 110)), false});
                }
            }

            float gate = std::clamp(mood.gateScale * tech.gateMultiplier, 0.40f, 1.02f);
            uint64_t dur = std::max<uint64_t>(55, static_cast<uint64_t>(ioi * gate));
            if (nearCadence) dur = std::max(dur, beatTicks);
            if (absStart + dur >= sectionEndTick - 12) dur = (sectionEndTick - 12 > absStart) ? (sectionEndTick - 12 - absStart) : 45;

            // Phrase velocity contour with beat accent & climax ramp
            double phraseArch = std::sin(kPi * sectionProgress);
            int vel = static_cast<int>(mood.baseVelocity + phraseArch * 18.0 * imp.climaxRamp +
                                       (onDownbeat ? 10 : 0) + (inClimaxZone ? 8 : 0) +
                                       static_cast<int>((u01(rng) - 0.5f) * tech.velocitySpread));
            vel = std::clamp(vel, 44, 124);

            out.push_back({nextNoteId++, absStart, dur, leadChannel, static_cast<uint8_t>(pitch), static_cast<uint8_t>(vel), false});
            prevPitch = pitch;

            // Extension tail flourish on Extension/Climax styles
            if ((xform == DnaTransformType::Extension || xform == DnaTransformType::ClimaxDevelopment) &&
                k == endIdx - 1 && relCursor + ioi + beatTicks < totalSectionTicks) {
                uint64_t runCur = relCursor + ioi;
                int runDir = (pitch > (leadLow + leadHigh) / 2) ? -1 : 1;
                for (int r = 0; r < 4 && runCur + beatTicks / 4 < totalSectionTicks; ++r) {
                    int rp = reg.scales.snapToScale(static_cast<uint8_t>(std::clamp(prevPitch + runDir * 2, leadLow, leadHigh)),
                                                    seed.keyRootPc, seed.scaleId);
                    out.push_back({nextNoteId++, sectionStartTick + runCur, beatTicks / 4 - 12, leadChannel,
                                   static_cast<uint8_t>(rp), static_cast<uint8_t>(std::clamp(vel - 4 + r * 2, 50, 122)), false});
                    prevPitch = rp;
                    runCur += beatTicks / 4;
                }
                relCursor = runCur;
                break;
            }

            relCursor += ioi;
            if (nearCadence) {
                relCursor = totalSectionTicks; // resolve cleanly to section end
                break;
            }
        }

        // Breathe briefly between motif cycles (call-and-response space!)
        relCursor += (xform == DnaTransformType::CallAndResponse) ? beatTicks : (beatTicks / 2);
        ++cycle;
        if (cycle > 12) break;
    }

    sanitizeTrackNotes(out, sectionStartTick, sectionEndTick, false);
    return out;
}

double MusicalDnaEngine::validateAndBlendLlmLead(const MusicalStyleRegistry& reg,
                                                 const MusicalDna25& dna,
                                                 const MusicalSeed& seed,
                                                 const SectionMemoryEntry* prevSection,
                                                 std::vector<MidiNote>& llmNotes,
                                                 const std::vector<MidiNote>& dnaFallbackNotes,
                                                 uint64_t sectionStartTick,
                                                 uint64_t sectionEndTick,
                                                 uint8_t leadChannel,
                                                 uint64_t& nextNoteId,
                                                 const CreativityConfig& cfg) {
    if (llmNotes.empty()) {
        llmNotes = dnaFallbackNotes;
        return 1.0;
    }

    int leadLow = 50, leadHigh = 90;
    if (!seed.instruments.empty()) {
        const auto& li = reg.instruments.byId(seed.instruments[0].instrumentId);
        leadLow = std::clamp<int>(li.minPitch + 4, 42, 70);
        leadHigh = std::clamp<int>(li.maxPitch, leadLow + 16, 98);
    }

    // Build pitch-class histogram of 25-Note DNA for kinship scoring
    std::array<int, 12> dnaPcCount{};
    for (const auto& dn : dna.notes) dnaPcCount[dn.pitch % 12]++;

    int inScaleBefore = 0;
    int dnaKinHits = 0;
    int prevP = prevSection ? static_cast<int>(prevSection->lastLeadPitch) : static_cast<int>(dna.notes[0].pitch);

    for (auto& n : llmNotes) {
        n.channel = leadChannel;
        n.startTick += sectionStartTick;

        // Fold into lead instrument's natural register
        while (n.pitch < leadLow && n.pitch + 12 <= leadHigh) n.pitch += 12;
        while (n.pitch > leadHigh && n.pitch >= leadLow + 12) n.pitch -= 12;

        if (reg.scales.isPitchInScale(n.pitch, seed.keyRootPc, seed.scaleId)) {
            ++inScaleBefore;
        } else {
            // Allow tasteful chromatic passing tones only if harmonicExperimentation is high
            bool keepChromatic = (cfg.harmonicExperimentation >= 0.65f) && (std::abs(static_cast<int>(n.pitch) - prevP) == 1);
            if (!keepChromatic) {
                n.pitch = reg.scales.snapToScale(n.pitch, seed.keyRootPc, seed.scaleId);
            }
        }
        if (dnaPcCount[n.pitch % 12] > 0) ++dnaKinHits;
        prevP = n.pitch;
    }

    sanitizeTrackNotes(llmNotes, sectionStartTick, sectionEndTick, false);

    double scaleRatio = llmNotes.empty() ? 0.0 : static_cast<double>(inScaleBefore) / static_cast<double>(llmNotes.size());
    double dnaKinRatio = llmNotes.empty() ? 0.0 : static_cast<double>(dnaKinHits) / static_cast<double>(llmNotes.size());

    // Measure coverage across the section so LLM never leaves big silent holes at the end
    uint64_t llmMaxEnd = sectionStartTick;
    for (const auto& n : llmNotes) llmMaxEnd = std::max(llmMaxEnd, n.endTick());
    uint64_t sectionLen = (sectionEndTick > sectionStartTick) ? (sectionEndTick - sectionStartTick) : 1;
    double coverage = static_cast<double>(llmMaxEnd - sectionStartTick) / static_cast<double>(sectionLen);

    // If LLM output is too sparse or stops early, seamlessly stitch DNA continuation tail!
    if (llmNotes.size() < 6) {
        llmNotes = dnaFallbackNotes;
        return 0.85;
    }
    if (coverage < 0.72) {
        for (auto fn : dnaFallbackNotes) {
            if (fn.startTick >= llmMaxEnd + 60) {
                fn.id = nextNoteId++;
                fn.channel = leadChannel;
                llmNotes.push_back(fn);
            }
        }
        sanitizeTrackNotes(llmNotes, sectionStartTick, sectionEndTick, false);
    }

    // If motifPreservation is high and LLM drifted far from the 25-Note DNA, weave a recognizable DNA answer in the final 2 bars!
    if (cfg.motifPreservation >= 0.65f && dnaKinRatio < 0.45 && sectionLen >= 4 * 1920ULL) {
        uint64_t recapPoint = sectionStartTick + (sectionLen * 3) / 4;
        llmNotes.erase(std::remove_if(llmNotes.begin(), llmNotes.end(),
                                      [recapPoint](const MidiNote& n) { return n.startTick >= recapPoint; }),
                       llmNotes.end());
        for (auto fn : dnaFallbackNotes) {
            if (fn.startTick >= recapPoint) {
                fn.id = nextNoteId++;
                fn.channel = leadChannel;
                llmNotes.push_back(fn);
            }
        }
        sanitizeTrackNotes(llmNotes, sectionStartTick, sectionEndTick, false);
    }

    return std::clamp(0.45 * scaleRatio + 0.35 * dnaKinRatio + 0.20 * std::min(1.0, coverage), 0.1, 1.0);
}

// ============================================================================
// SUPPORTING MUSICIAN & MULTI-INSTRUMENT IMPROVISATION ENGINE
// ============================================================================

namespace {

std::vector<MidiNote> generateSupportTrackNotes(const MusicalStyleRegistry& reg,
                                                const MusicalSeed& seed,
                                                const LiveInstrumentAssignment& slot,
                                                const std::vector<MidiNote>& leadNotes,
                                                uint64_t sectionStartTick,
                                                int numBars,
                                                uint16_t ppq,
                                                uint64_t& nextNoteId,
                                                std::mt19937_64& rng,
                                                const CreativityConfig& cfg,
                                                uint8_t& outLastBassPitch) {
    std::vector<MidiNote> out;
    const uint64_t beatTicks = ppq;
    const uint64_t barTicks = beatTicks * std::max<uint8_t>(2, seed.timeSigNum);
    const uint64_t sectionEndTick = sectionStartTick + static_cast<uint64_t>(numBars) * barTicks;
    const auto& prog = reg.progressions.byId(seed.chordProgressionId);
    const auto& groove = reg.grooves.byId(seed.grooveId);
    const auto& mood = reg.moods.byId(seed.moodId);
    const auto& instSpec = reg.instruments.byId(slot.instrumentId);

    std::uniform_real_distribution<float> u01(0.0f, 1.0f);

    // Helper: detect if lead is busy at a given tick (so counter-melody answers during lead breaths!)
    auto isLeadBusyAt = [&](uint64_t tick) -> bool {
        for (const auto& ln : leadNotes) {
            if (ln.startTick <= tick + beatTicks / 4 && ln.endTick() >= tick) return true;
        }
        return false;
    };

    // ------------------------------------------------------------------------
    // PERCUSSION / DRUM KIT (GM Channel 10 -> index 9)
    // ------------------------------------------------------------------------
    if (slot.isDrums || slot.role == InstrumentRole::Percussion) {
        const int ds = groove.drumStyle;
        const int beats = std::max<int>(2, seed.timeSigNum);
        const uint8_t vBase = static_cast<uint8_t>(std::clamp<int>(mood.baseVelocity + 6, 62, 116));

        for (int bar = 0; bar < numBars; ++bar) {
            uint64_t bt = sectionStartTick + static_cast<uint64_t>(bar) * barTicks;
            bool climax = (bar >= numBars / 2);
            bool fillBar = (bar == numBars - 1 || (numBars >= 8 && bar == numBars / 2 - 1));

            for (int b = 0; b < beats; ++b) {
                uint64_t t = bt + static_cast<uint64_t>(b) * beatTicks;
                uint64_t swing8 = static_cast<uint64_t>(beatTicks * (0.5 + 0.16 * groove.swingAmount));

                if (ds == 2) { // Jazz Ride + Hi-Hat Chick
                    out.push_back({nextNoteId++, t, 90, 9, 51, static_cast<uint8_t>(vBase - 12), false});
                    if (b == 1 || b == 3) {
                        out.push_back({nextNoteId++, t + swing8, 70, 9, 51, static_cast<uint8_t>(vBase - 22), false});
                        out.push_back({nextNoteId++, t, 80, 9, 44, static_cast<uint8_t>(vBase - 18), false});
                    }
                    if (b == 0 || (climax && b == 2 && u01(rng) < 0.45f))
                        out.push_back({nextNoteId++, t, 100, 9, 36, static_cast<uint8_t>(vBase - 8), false});
                    if (u01(rng) < 0.25f * cfg.rhythmicExperimentation)
                        out.push_back({nextNoteId++, t + swing8, 75, 9, 38, static_cast<uint8_t>(vBase - 28), false});
                } else if (ds == 4 || ds == 11) { // Latin Clave / Afrobeat Polyrhythm
                    if (b == 0 || b == 2) out.push_back({nextNoteId++, t, 100, 9, 36, vBase, false});
                    if (b == 1 || b == 3) out.push_back({nextNoteId++, t + beatTicks / 2, 85, 9, 37, static_cast<uint8_t>(vBase - 10), false});
                    out.push_back({nextNoteId++, t, 70, 9, static_cast<uint8_t>(ds == 11 ? 56 : 70), static_cast<uint8_t>(vBase - 16), false});
                    out.push_back({nextNoteId++, t + beatTicks / 2, 70, 9, 42, static_cast<uint8_t>(vBase - 22), false});
                    if (b == 1 || b == 2) out.push_back({nextNoteId++, t + (beatTicks * 3) / 4, 80, 9, 63, static_cast<uint8_t>(vBase - 14), false});
                } else if (ds == 5) { // Four-on-the-Floor House / Techno / Trance
                    out.push_back({nextNoteId++, t, 110, 9, 36, static_cast<uint8_t>(std::min(122, vBase + 10)), false});
                    if (b == 1 || b == 3) out.push_back({nextNoteId++, t, 100, 9, 39, static_cast<uint8_t>(vBase - 2), false});
                    out.push_back({nextNoteId++, t + beatTicks / 2, 85, 9, 46, static_cast<uint8_t>(vBase - 14), false});
                    out.push_back({nextNoteId++, t + beatTicks / 4, 60, 9, 42, static_cast<uint8_t>(vBase - 26), false});
                } else if (ds == 7) { // DnB Breakbeat
                    if (b == 0) out.push_back({nextNoteId++, t, 110, 9, 36, static_cast<uint8_t>(std::min(124, vBase + 8)), false});
                    if (b == 2) out.push_back({nextNoteId++, t + beatTicks / 2, 100, 9, 36, vBase, false});
                    if (b == 1 || b == 3) out.push_back({nextNoteId++, t, 100, 9, 38, static_cast<uint8_t>(std::min(122, vBase + 6)), false});
                    for (int s = 0; s < 4; ++s)
                        out.push_back({nextNoteId++, t + s * (beatTicks / 4), 55, 9, 42, static_cast<uint8_t>(vBase - 20 + (s % 2 == 0 ? 8 : 0)), false});
                } else if (ds == 8) { // 3/4 Waltz or 6/8
                    if (b == 0) out.push_back({nextNoteId++, t, 110, 9, 36, vBase, false});
                    else out.push_back({nextNoteId++, t, 80, 9, 37, static_cast<uint8_t>(vBase - 18), false});
                    out.push_back({nextNoteId++, t, 75, 9, 51, static_cast<uint8_t>(vBase - 20), false});
                } else if (ds == 9) { // Reggae One-Drop
                    if (b == 2) {
                        out.push_back({nextNoteId++, t, 110, 9, 36, vBase, false});
                        out.push_back({nextNoteId++, t, 90, 9, 37, static_cast<uint8_t>(vBase - 6), false});
                    }
                    out.push_back({nextNoteId++, t, 70, 9, 42, static_cast<uint8_t>(vBase - 20), false});
                    out.push_back({nextNoteId++, t + swing8, 70, 9, 42, static_cast<uint8_t>(vBase - 26), false});
                } else if (ds == 10) { // Orchestral / Cinematic
                    if (b == 0) out.push_back({nextNoteId++, t, 150, 9, 36, vBase, false});
                    if (climax && b == 2) out.push_back({nextNoteId++, t, 130, 9, 41, static_cast<uint8_t>(vBase - 8), false});
                    if (b == 1 || b == 3) out.push_back({nextNoteId++, t, 90, 9, 45, static_cast<uint8_t>(vBase - 18), false});
                } else { // Rock (1), Funk (3), Shuffle Blues (6)
                    bool kickHit = (b == 0) || (b == 2 && (ds != 3 || climax)) || (ds == 3 && b == 2 && u01(rng) < 0.7f);
                    if (kickHit) out.push_back({nextNoteId++, t, 110, 9, 36, vBase, false});
                    if (ds == 3 && b == 0) out.push_back({nextNoteId++, t + (beatTicks * 3) / 4, 90, 9, 36, static_cast<uint8_t>(vBase - 10), false});
                    if (b == 1 || b == 3) out.push_back({nextNoteId++, t, 100, 9, 38, static_cast<uint8_t>(vBase - 4), false});
                    out.push_back({nextNoteId++, t, 75, 9, static_cast<uint8_t>(climax ? 51 : 42), static_cast<uint8_t>(vBase - 18), false});
                    out.push_back({nextNoteId++, t + swing8, 70, 9, 42, static_cast<uint8_t>(vBase - 24), false});
                }
            }
            if (bar == 0 || (climax && bar == numBars / 2)) {
                out.push_back({nextNoteId++, bt, 200, 9, 49, static_cast<uint8_t>(std::min<int>(118, vBase)), false});
            }
            if (fillBar && beats >= 3 && ds != 0) {
                static constexpr uint8_t kToms[4] = {48, 47, 45, 43};
                uint64_t fillStart = bt + static_cast<uint64_t>(beats - 1) * beatTicks;
                for (int f = 0; f < 4; ++f) {
                    out.push_back({nextNoteId++, fillStart + f * (beatTicks / 4), 80, 9, kToms[f],
                                   static_cast<uint8_t>(std::clamp<int>(vBase - 12 + f * 6, 55, 118)), false});
                }
            }
        }
        sanitizeTrackNotes(out, sectionStartTick, sectionEndTick, true);
        return out;
    }

    // ------------------------------------------------------------------------
    // MELODIC / HARMONIC SUPPORT ROLES (strictly separated from Lead!)
    // ------------------------------------------------------------------------
    const int lowP = instSpec.minPitch;
    const int highP = instSpec.maxPitch;
    const uint8_t velBase = static_cast<uint8_t>(std::clamp<int>(mood.baseVelocity - 10, 48, 106));
    const int beats = std::max<int>(2, seed.timeSigNum);

    auto chordRootInRange = [&](const ChordStep& cs, int targetCenter) -> uint8_t {
        int r = 36 + ((seed.keyRootPc + cs.rootSemitone) % 12);
        while (r < lowP) r += 12;
        while (r > highP - 7 && r >= lowP + 12) r -= 12;
        while (std::abs(r + 12 - targetCenter) < std::abs(r - targetCenter) && r + 12 <= highP) r += 12;
        return static_cast<uint8_t>(std::clamp(r, lowP, highP));
    };

    if (slot.role == InstrumentRole::SupportBass) {
        int bStyle = groove.bassStyle;
        for (int bar = 0; bar < numBars; ++bar) {
            const auto& cs = prog.steps[static_cast<size_t>(bar) % prog.steps.size()];
            const auto& nextCs = prog.steps[static_cast<size_t>(bar + 1) % prog.steps.size()];
            uint64_t bt = sectionStartTick + static_cast<uint64_t>(bar) * barTicks;
            uint8_t root = chordRootInRange(cs, (instSpec.sweetLow + instSpec.sweetHigh) / 2);
            uint8_t nextRoot = chordRootInRange(nextCs, (instSpec.sweetLow + instSpec.sweetHigh) / 2);
            uint8_t third = static_cast<uint8_t>(std::clamp<int>(root + (cs.intervals.size() > 1 ? cs.intervals[1] : 4), lowP, highP));
            uint8_t fifth = static_cast<uint8_t>(std::clamp<int>(root + (cs.intervals.size() > 2 ? cs.intervals[2] : 7), lowP, highP));

            if (bStyle == 1) { // Jazz Walking Bass with chromatic approach into next bar's root!
                for (int b = 0; b < beats; ++b) {
                    uint8_t p = root;
                    if (b == 1) p = third;
                    else if (b == 2) p = fifth;
                    else if (b == beats - 1) {
                        int approach = static_cast<int>(nextRoot) + ((nextRoot > root) ? -1 : 1);
                        p = static_cast<uint8_t>(std::clamp(approach, lowP, highP));
                    } else if (b > 2) {
                        p = reg.scales.snapToScale(static_cast<uint8_t>(std::clamp<int>(root + 9, lowP, highP)),
                                                   seed.keyRootPc, seed.scaleId);
                    }
                    out.push_back({nextNoteId++, bt + b * beatTicks, beatTicks - 28, slot.channel, p,
                                   static_cast<uint8_t>(b == 0 ? velBase + 10 : velBase), false});
                    outLastBassPitch = p;
                }
            } else if (bStyle == 2) { // Driving Octave Pump (Synthwave / Disco / Metal)
                int steps = beats * 2;
                for (int s = 0; s < steps; ++s) {
                    uint8_t p = (s % 2 == 0) ? root : static_cast<uint8_t>(std::min(highP, root + 12));
                    out.push_back({nextNoteId++, bt + s * (beatTicks / 2), beatTicks / 2 - 20, slot.channel, p,
                                   static_cast<uint8_t>(s % 2 == 0 ? velBase + 12 : velBase - 4), false});
                    outLastBassPitch = p;
                }
            } else if (bStyle == 3) { // Syncopated Funk / Reggae Pocket
                out.push_back({nextNoteId++, bt, beatTicks * 3 / 4 - 15, slot.channel, root, static_cast<uint8_t>(velBase + 12), false});
                out.push_back({nextNoteId++, bt + (beatTicks * 3) / 4, beatTicks / 2 - 15, slot.channel, fifth, velBase, false});
                if (beats >= 3) {
                    uint8_t oct = static_cast<uint8_t>(std::min(highP, root + 12));
                    out.push_back({nextNoteId++, bt + beatTicks * 2, beatTicks / 2 - 15, slot.channel, oct, static_cast<uint8_t>(velBase + 6), false});
                    out.push_back({nextNoteId++, bt + beatTicks * 2 + (beatTicks * 3) / 4, beatTicks / 2 - 15, slot.channel, third, velBase, false});
                    if (beats >= 4) {
                        uint8_t leadIn = static_cast<uint8_t>(std::clamp<int>(nextRoot - 2, lowP, highP));
                        out.push_back({nextNoteId++, bt + beatTicks * 3 + beatTicks / 2, beatTicks / 2 - 15, slot.channel, leadIn, velBase, false});
                    }
                }
                outLastBassPitch = root;
            } else if (bStyle == 4) { // Afro-Cuban Tumbao / Bossa Bass
                out.push_back({nextNoteId++, bt, beatTicks + beatTicks / 2 - 20, slot.channel, root, static_cast<uint8_t>(velBase + 8), false});
                out.push_back({nextNoteId++, bt + beatTicks + beatTicks / 2, beatTicks - 20, slot.channel, fifth, velBase, false});
                if (beats >= 4)
                    out.push_back({nextNoteId++, bt + beatTicks * 3, beatTicks - 20, slot.channel, fifth, static_cast<uint8_t>(velBase + 4), false});
                outLastBassPitch = fifth;
            } else if (bStyle == 5) { // Atmospheric / Dub Pedal
                out.push_back({nextNoteId++, bt, barTicks - 30, slot.channel, root, velBase, false});
                outLastBassPitch = root;
            } else if (bStyle == 6 || bStyle == 7) { // Arpeggio / Stride Bass
                int pat[4] = {0, 7, 12, 7};
                for (int b = 0; b < beats; ++b) {
                    uint8_t p = static_cast<uint8_t>(std::clamp<int>(root + pat[b % 4], lowP, highP));
                    out.push_back({nextNoteId++, bt + b * beatTicks, beatTicks - 25, slot.channel, p,
                                   static_cast<uint8_t>(b == 0 ? velBase + 8 : velBase - 4), false});
                    outLastBassPitch = p;
                }
            } else { // Classic Root-Fifth Groove
                out.push_back({nextNoteId++, bt, beatTicks * 2 - 25, slot.channel, root, static_cast<uint8_t>(velBase + 10), false});
                if (beats >= 3) out.push_back({nextNoteId++, bt + beatTicks * 2, beatTicks - 25, slot.channel, fifth, velBase, false});
                if (beats >= 4) out.push_back({nextNoteId++, bt + beatTicks * 3, beatTicks - 25, slot.channel,
                                               (u01(rng) < 0.4f ? third : root), static_cast<uint8_t>(velBase + 4), false});
                outLastBassPitch = root;
            }
        }
    } else if (slot.role == InstrumentRole::SupportArpeggio) {
        const int stepsPerBar = beats * ((cfg.musicalComplexity > 0.65f) ? 4 : 2);
        const uint64_t stTicks = barTicks / static_cast<uint64_t>(std::max(1, stepsPerBar));
        const int center = std::clamp((instSpec.sweetLow + instSpec.sweetHigh) / 2 - 4, lowP + 4, std::max(lowP + 4, highP - 12));
        for (int bar = 0; bar < numBars; ++bar) {
            const auto& cs = prog.steps[static_cast<size_t>(bar) % prog.steps.size()];
            uint64_t bt = sectionStartTick + static_cast<uint64_t>(bar) * barTicks;
            uint8_t root = chordRootInRange(cs, center);
            std::vector<uint8_t> tones;
            for (int iv : cs.intervals) tones.push_back(static_cast<uint8_t>(std::clamp<int>(root + iv, lowP, highP)));
            tones.push_back(static_cast<uint8_t>(std::clamp<int>(root + 12, lowP, highP)));
            for (int s = 0; s < stepsPerBar; ++s) {
                int idx = (groove.compStyle == 3) // Alberti: 0-2-1-2
                              ? ((s % 4 == 0) ? 0 : ((s % 4 == 2) ? 1 : std::min<int>(2, static_cast<int>(tones.size()) - 1)))
                              : ((s < stepsPerBar / 2) ? (s % static_cast<int>(tones.size()))
                                                       : ((stepsPerBar - 1 - s) % static_cast<int>(tones.size())));
                uint8_t p = tones[static_cast<size_t>(std::clamp(idx, 0, static_cast<int>(tones.size()) - 1))];
                uint64_t swingOff = (groove.swingAmount > 0.05f && (s % 2 == 1))
                                        ? static_cast<uint64_t>(stTicks * 0.25 * groove.swingAmount)
                                        : 0ULL;
                out.push_back({nextNoteId++, bt + static_cast<uint64_t>(s) * stTicks + swingOff,
                               static_cast<uint64_t>(stTicks * 1.15), slot.channel, p,
                               static_cast<uint8_t>(s == 0 ? velBase + 6 : velBase - 8), false});
            }
        }
    } else if (slot.role == InstrumentRole::SupportCounter) {
        // True contrapuntal partner: weaves contrary-motion harmony & fills the breaths between lead phrases!
        int center = std::clamp((instSpec.sweetLow + instSpec.sweetHigh) / 2 - 5, lowP + 4, std::max(lowP + 4, highP - 8));
        int prevCp = center;
        for (int bar = 0; bar < numBars; ++bar) {
            const auto& cs = prog.steps[static_cast<size_t>(bar) % prog.steps.size()];
            uint64_t bt = sectionStartTick + static_cast<uint64_t>(bar) * barTicks;
            uint8_t root = chordRootInRange(cs, center);
            for (int b = 0; b < beats; ++b) {
                uint64_t t = bt + static_cast<uint64_t>(b) * beatTicks;
                bool leadBusy = isLeadBusyAt(t);
                // Answer warmly when lead rests; play sustained contrary-motion chord tone when lead is active
                if (!leadBusy) {
                    int iv = cs.intervals[static_cast<size_t>((b + bar) % cs.intervals.size())];
                    int p = reg.scales.snapToScale(static_cast<uint8_t>(std::clamp<int>(root + iv, lowP, highP)),
                                                   seed.keyRootPc, seed.scaleId);
                    out.push_back({nextNoteId++, t, beatTicks - 20, slot.channel, static_cast<uint8_t>(p),
                                   static_cast<uint8_t>(velBase + 4), false});
                    // Gentle answering 8th note
                    if (u01(rng) < 0.65f) {
                        int p2 = reg.scales.snapToScale(static_cast<uint8_t>(std::clamp(p + ((p > prevCp) ? -2 : 2), lowP, highP)),
                                                        seed.keyRootPc, seed.scaleId);
                        out.push_back({nextNoteId++, t + beatTicks / 2, beatTicks / 2 - 15, slot.channel,
                                       static_cast<uint8_t>(p2), static_cast<uint8_t>(velBase - 2), false});
                        prevCp = p2;
                    } else {
                        prevCp = p;
                    }
                } else if (b == 0 || b == 2) {
                    int iv = cs.intervals[static_cast<size_t>(b % cs.intervals.size())];
                    uint8_t p = static_cast<uint8_t>(std::clamp<int>(root + iv, lowP, highP));
                    out.push_back({nextNoteId++, t, beatTicks * 2 - 30, slot.channel, p,
                                   static_cast<uint8_t>(velBase - 12), false});
                    prevCp = p;
                }
            }
        }
    } else if (slot.role == InstrumentRole::SupportPad) {
        int center = std::clamp((instSpec.sweetLow + instSpec.sweetHigh) / 2 - 6, lowP + 4, std::max(lowP + 4, highP - 12));
        for (int bar = 0; bar < numBars; ++bar) {
            const auto& cs = prog.steps[static_cast<size_t>(bar) % prog.steps.size()];
            uint64_t bt = sectionStartTick + static_cast<uint64_t>(bar) * barTicks;
            uint8_t root = chordRootInRange(cs, center);
            size_t voices = std::min<size_t>(4, cs.intervals.size());
            for (size_t vi = 0; vi < voices; ++vi) {
                uint8_t p = static_cast<uint8_t>(std::clamp<int>(root + cs.intervals[vi], lowP, highP));
                out.push_back({nextNoteId++, bt, barTicks - 24, slot.channel, p,
                               static_cast<uint8_t>(std::clamp<int>(velBase - 14 - static_cast<int>(vi) * 2, 40, 82)), false});
            }
        }
    } else { // SupportChord (Comping: Jazz offbeat, Funk stabs, Reggae skank, Montuno, or Sustained)
        int center = std::clamp((instSpec.sweetLow + instSpec.sweetHigh) / 2 - 5, lowP + 4, std::max(lowP + 4, highP - 12));
        const int csMode = groove.compStyle;
        for (int bar = 0; bar < numBars; ++bar) {
            const auto& cs = prog.steps[static_cast<size_t>(bar) % prog.steps.size()];
            uint64_t bt = sectionStartTick + static_cast<uint64_t>(bar) * barTicks;
            uint8_t root = chordRootInRange(cs, center);
            std::vector<uint8_t> voicing;
            for (size_t vi = 0; vi < std::min<size_t>(4, cs.intervals.size()); ++vi) {
                voicing.push_back(static_cast<uint8_t>(std::clamp<int>(root + cs.intervals[vi], lowP, highP)));
            }
            auto emitChord = [&](uint64_t tick, uint64_t dur, uint8_t v) {
                for (size_t i = 0; i < voicing.size(); ++i) {
                    uint64_t strum = (instSpec.gmProgram >= 24 && instSpec.gmProgram <= 31) ? (i * 14ULL) : 0ULL;
                    out.push_back({nextNoteId++, tick + strum, dur, slot.channel, voicing[i], v, false});
                }
            };
            if (csMode == 1) { // Jazz Charleston / Offbeat Comping
                uint64_t off1 = beatTicks + static_cast<uint64_t>(beatTicks * (0.5 + 0.16 * groove.swingAmount));
                emitChord(bt, beatTicks * 3 / 4, velBase);
                emitChord(bt + off1, beatTicks / 2, static_cast<uint8_t>(velBase - 8));
                if (beats >= 4 && u01(rng) < 0.55f)
                    emitChord(bt + beatTicks * 3, beatTicks / 2, static_cast<uint8_t>(velBase - 10));
            } else if (csMode == 6) { // Reggae / Ska Upbeat Skank
                for (int b = 0; b < beats; ++b) {
                    if (b % 2 == 1) emitChord(bt + b * beatTicks, beatTicks / 3, velBase);
                }
            } else if (csMode == 4 || csMode == 5) { // Funk Stabs / Latin Montuno
                emitChord(bt, beatTicks / 2 - 15, velBase);
                emitChord(bt + beatTicks + beatTicks / 2, beatTicks / 2 - 15, static_cast<uint8_t>(velBase - 6));
                if (beats >= 4) emitChord(bt + beatTicks * 3, beatTicks / 2 - 15, static_cast<uint8_t>(velBase - 4));
            } else { // Warm harmonic chords on beats 1 & 3 (or whole bar)
                emitChord(bt, (beats >= 4 ? beatTicks * 2 : barTicks) - 24, static_cast<uint8_t>(velBase - 6));
                if (beats >= 4) emitChord(bt + beatTicks * 2, beatTicks * 2 - 24, static_cast<uint8_t>(velBase - 10));
            }
        }
    }

    sanitizeTrackNotes(out, sectionStartTick, sectionEndTick, false);
    return out;
}

} // namespace

// ============================================================================
// MUSICAL MEMORY
// ============================================================================

void MusicalMemory::reset() {
    sections_.clear();
    recentPromptHashes_.clear();
    seedDb_.clear();
}

void MusicalMemory::recordSection(SectionMemoryEntry entry) {
    seedDb_.recordSeed(entry.seed);
    sections_.push_back(std::move(entry));
    while (sections_.size() > kMaxSections) sections_.pop_front();
}

void MusicalMemory::recordPromptHash(uint64_t h) {
    recentPromptHashes_.push_back(h);
    while (recentPromptHashes_.size() > kMaxPrompts) recentPromptHashes_.pop_front();
}

bool MusicalMemory::wasPromptRecentlyUsed(uint64_t h) const {
    return std::find(recentPromptHashes_.begin(), recentPromptHashes_.end(), h) != recentPromptHashes_.end();
}

// ============================================================================
// MEGA RANDOM MUSICAL SEED GENERATOR
// ============================================================================

uint64_t MegaSeedGenerator::freshEntropySeed() {
    static std::atomic<uint64_t> sCounter{1};
    uint64_t c = sCounter.fetch_add(1, std::memory_order_relaxed);
    uint64_t ns = static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count());
    std::random_device rd;
    uint64_t r = (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
    uint64_t s = r ^ ns ^ (c * 0x9e3779b97f4a7c15ULL);
    return (s == 0) ? 0xCAFEBABE12345678ULL : s;
}

uint64_t MegaSeedGenerator::computeCombinationHash(const MusicalSeed& s) {
    uint64_t h = 0xCBF29CE484222325ULL;
    hashCombine64(h, static_cast<uint64_t>(s.genreId));
    hashCombine64(h, static_cast<uint64_t>(s.subgenreId));
    hashCombine64(h, static_cast<uint64_t>(s.keyRootPc));
    hashCombine64(h, static_cast<uint64_t>(s.scaleId));
    hashCombine64(h, static_cast<uint64_t>(s.grooveId));
    hashCombine64(h, static_cast<uint64_t>(s.moodId));
    hashCombine64(h, static_cast<uint64_t>(s.chordProgressionId));
    hashCombine64(h, static_cast<uint64_t>(s.improvStyleId));
    for (const auto& inst : s.instruments) hashCombine64(h, static_cast<uint64_t>(inst.instrumentId));
    return h;
}

namespace {

static const std::array<const char*, 12> kMelodicDirections = {
    "soaring ascending arch", "lyrical wave motion", "conversational call-and-response",
    "graceful descending sigh", "stepwise cantabile singing", "angular rhythmic leaps",
    "pedal-point tension climb", "pendulum interval oscillation", "cascade waterfall runs",
    "rising sequential motif climb", "intimate mid-register narration", "octave-spanning heroic arc"
};

static const std::array<const char*, 12> kHarmonicVariations = {
    "lush ninth and eleventh extensions", "subtle modal interchange", "chromatic voice-leading bass",
    "suspended fourths resolving warmly", "secondary dominant turnarounds", "quartal modern jazz voicings",
    "dramatic chromatic mediant color", "pedal-tone harmonic suspension", "tritone substitution tension",
    "open fifths and luminous add9 chords", "bluesy dominant seventh inflection", "baroque passing-chord motion"
};

SynthEngineType resolveEngine(const InstrumentSpec& spec, int engineMode) {
    if (spec.isDrums) return SynthEngineType::AdLibOPL;
    if (engineMode == 1) return SynthEngineType::FluidSynth;
    if (engineMode == 2) return SynthEngineType::AdLibOPL;
    if (engineMode == 3) return SynthEngineType::CustomSynth;
    return spec.preferredEngine;
}

std::vector<LiveInstrumentAssignment> pickInstrumentsForGenre(const MusicalStyleRegistry& reg,
                                                              const GenreSpec& genre,
                                                              const std::vector<int>& forcedInstIds,
                                                              int desiredCount,
                                                              int engineMode,
                                                              const MusicalMemory& mem,
                                                              std::mt19937_64& rng) {
    const int targetCount = std::clamp(desiredCount, 1, 8);
    const auto& allInst = reg.instruments.all();
    std::vector<int> chosenIds;

    // 1. Honor explicit prompt instruments first
    for (int id : forcedInstIds) {
        if (static_cast<int>(chosenIds.size()) >= targetCount) break;
        if (std::find(chosenIds.begin(), chosenIds.end(), id) == chosenIds.end()) chosenIds.push_back(id);
    }

    // Ensure slot 0 is a melodic lead if possible
    for (size_t i = 0; i < chosenIds.size(); ++i) {
        const auto& sp = reg.instruments.byId(chosenIds[i]);
        if (sp.canLead && !sp.isDrums) {
            if (i != 0) std::swap(chosenIds[0], chosenIds[i]);
            break;
        }
    }

    // 2. If no lead yet, pick lead weighted by genre fit & anti-repetition
    if (chosenIds.empty()) {
        std::string gKey = toLowerStr(genre.name + "|" + genre.familyTags);
        std::vector<double> w(allInst.size(), 0.001);
        for (size_t i = 0; i < allInst.size(); ++i) {
            if (!allInst[i].canLead || allInst[i].isDrums) continue;
            double score = 0.25 + 4.0 * tagOverlapScore(allInst[i].styleTags, gKey);
            score *= mem.seedDb().instrumentPairRecencyPenalty(allInst[i].id, -1);
            w[i] = score;
        }
        chosenIds.push_back(static_cast<int>(weightedPick(w, rng)));
    }

    // 3. Pick complementary Supporting Musician (and optional extras up to targetCount)
    const auto& leadSpec = reg.instruments.byId(chosenIds[0]);
    while (static_cast<int>(chosenIds.size()) < targetCount) {
        std::vector<double> w(allInst.size(), 0.0001);
        bool alreadyHasDrums = false;
        bool alreadyHasBass = false;
        for (int cid : chosenIds) {
            if (reg.instruments.byId(cid).isDrums) alreadyHasDrums = true;
            if (reg.instruments.byId(cid).isBass) alreadyHasBass = true;
        }
        for (size_t i = 0; i < allInst.size(); ++i) {
            const auto& cand = allInst[i];
            if (std::find(chosenIds.begin(), chosenIds.end(), cand.id) != chosenIds.end()) continue;
            if (!cand.canSupport) continue;
            if (cand.isDrums && alreadyHasDrums) continue;
            double sc = reg.compatibility.scorePair(leadSpec, cand, genre);
            if (alreadyHasBass && cand.isBass) sc *= 0.25;
            sc *= mem.seedDb().instrumentPairRecencyPenalty(leadSpec.id, cand.id);
            w[i] = std::pow(std::max(0.01, sc), 2.2);
        }
        chosenIds.push_back(static_cast<int>(weightedPick(w, rng)));
    }

    // 4. Assign distinct complementary musical roles & stereo spread
    std::vector<LiveInstrumentAssignment> out;
    out.reserve(chosenIds.size());
    bool hasBassAssigned = false;
    for (size_t i = 0; i < chosenIds.size(); ++i) {
        const auto& sp = reg.instruments.byId(chosenIds[i]);
        LiveInstrumentAssignment a;
        a.instrumentId = sp.id;
        a.name = sp.name;
        a.family = sp.family;
        a.gmProgram = sp.gmProgram;
        a.isDrums = sp.isDrums;
        a.engine = resolveEngine(sp, engineMode);
        a.volume = sp.defaultVolume;
        a.pan = sp.defaultPan;

        if (sp.isDrums) {
            a.role = InstrumentRole::Percussion;
        } else if (i == 0) {
            a.role = InstrumentRole::Lead;
            a.volume = std::max(0.88f, sp.defaultVolume);
            a.pan = -0.10f;
        } else if (i == 1) {
            a.role = reg.compatibility.inferSupportRole(leadSpec, sp, genre);
            if (a.role == InstrumentRole::SupportBass) hasBassAssigned = true;
            a.pan = 0.14f;
        } else {
            if (!hasBassAssigned && sp.isBass) {
                a.role = InstrumentRole::SupportBass;
                hasBassAssigned = true;
            } else if (sp.isSustained && !sp.isChordal) {
                a.role = InstrumentRole::SupportCounter;
            } else if (sp.isSustained && sp.isChordal) {
                a.role = InstrumentRole::SupportPad;
            } else if (sp.isChordal) {
                a.role = (i % 2 == 0) ? InstrumentRole::SupportChord : InstrumentRole::SupportArpeggio;
            } else {
                a.role = InstrumentRole::SupportCounter;
            }
            a.volume = std::min(0.76f, sp.defaultVolume);
            a.pan = (i % 2 == 0) ? -0.22f : 0.22f;
        }
        out.push_back(std::move(a));
    }
    return out;
}

MusicalSeed assembleSeedCore(const MusicalStyleRegistry& reg,
                             int genreId, int subgenreId, int moodId, int keyPc, int scaleId,
                             int grooveId, int progId, double bpm,
                             const std::vector<int>& forcedInstIds,
                             const MegaSeedGenerator::UserOverrides& ov,
                             const CreativityConfig& cfg,
                             const MusicalMemory& mem,
                             uint32_t evoIdx,
                             std::mt19937_64& rng) {
    const auto& g = reg.genres.byId(genreId);
    const auto& sg = reg.subgenres.byId(subgenreId);
    const auto& md = reg.moods.byId(moodId);
    const auto& grv = reg.grooves.byId(grooveId);
    const auto& sc = reg.scales.byId(scaleId);
    const auto& prg = reg.progressions.byId(progId);

    // Pick playing technique matching genre & mood
    std::string styleKey = toLowerStr(g.name + "|" + g.familyTags + "|" + md.name);
    std::vector<double> techW(reg.techniques.all().size(), 0.2);
    for (size_t i = 0; i < reg.techniques.all().size(); ++i) {
        techW[i] = 0.25 + 3.0 * tagOverlapScore(reg.techniques.all()[i].tags, styleKey);
    }
    int techId = static_cast<int>(weightedPick(techW, rng));
    const auto& tech = reg.techniques.byId(techId);

    // Pick improvisation strategy
    std::vector<double> impW(reg.improvStyles.all().size(), 0.25);
    for (size_t i = 0; i < reg.improvStyles.all().size(); ++i) {
        impW[i] = 0.30 + 2.8 * tagOverlapScore(reg.improvStyles.all()[i].tags, styleKey);
    }
    int impId = static_cast<int>(weightedPick(impW, rng));
    const auto& imp = reg.improvStyles.byId(impId);

    MusicalSeed s;
    s.rngSeed = rng();
    s.evolutionIndex = evoIdx;
    s.genreId = g.id;
    s.genre = g.name;
    s.subgenreId = sg.id;
    s.subgenre = sg.name;
    s.musicalEra = sg.era.empty() ? g.era : sg.era;
    s.keyRootPc = ((keyPc % 12) + 12) % 12;
    s.scaleId = sc.id;
    s.scale = sc.name;
    s.tempoBpm = std::clamp(bpm, 52.0, 200.0);
    s.timeSigNum = grv.timeSigNum;
    s.timeSigDen = grv.timeSigDen;
    s.chordProgressionId = prg.id;
    s.chordProgression = prg.romanString;
    s.grooveId = grv.id;
    s.groove = grv.name;
    s.rhythmPattern = grv.rhythmLabel;
    s.moodId = md.id;
    s.mood = md.name;
    s.energy = std::clamp(md.energy + sg.energyOffset, 0.12f, 0.98f);
    s.dynamics = md.dynamics;
    s.articulation = md.articulation;
    s.playingTechniqueId = tech.id;
    s.playingTechnique = tech.name;
    s.musicalComplexity = std::clamp(cfg.musicalComplexity + sg.complexityOffset * 0.5f, 0.15f, 0.98f);
    s.improvStyleId = imp.id;
    s.improvisationStyle = imp.name;
    s.melodicDirection = kMelodicDirections[rng() % kMelodicDirections.size()];
    s.harmonicVariation = kHarmonicVariations[rng() % kHarmonicVariations.size()];
    s.dnaTransform = (evoIdx == 0) ? DnaTransformType::Faithful
                                   : ((evoIdx % 5 == 4) ? DnaTransformType::Recapitulation : imp.primaryTransform);
    s.instruments = pickInstrumentsForGenre(reg, g, forcedInstIds, ov.instrumentCount, ov.engineMode, mem, rng);
    s.combinationHash = MegaSeedGenerator::computeCombinationHash(s);
    return s;
}

} // namespace

MusicalSeed MegaSeedGenerator::generateInitialSeed(const MusicalStyleRegistry& reg,
                                                   const std::string& userPrompt,
                                                   JamOperatingMode mode,
                                                   const UserOverrides& ov,
                                                   const CreativityConfig& cfg,
                                                   const MusicalMemory& mem,
                                                   std::mt19937_64& rng) {
    std::string low = (mode == JamOperatingMode::UserPrompt) ? toLowerStr(userPrompt) : std::string();

    // 1. Genre & Subgenre
    int genreId = -1;
    if (!ov.forcedGenre.empty()) genreId = reg.genres.findByKeyword(toLowerStr(ov.forcedGenre));
    if (genreId < 0 && !low.empty()) genreId = reg.genres.findByKeyword(low);
    if (genreId < 0) {
        std::vector<double> w(reg.genres.all().size(), 1.0);
        for (size_t i = 0; i < reg.genres.all().size(); ++i) {
            w[i] = mem.seedDb().genreRecencyPenalty(static_cast<int>(i));
        }
        genreId = static_cast<int>(weightedPick(w, rng));
    }
    const auto& genre = reg.genres.byId(genreId);

    int subId = !low.empty() ? reg.subgenres.findByKeyword(low) : -1;
    if (subId < 0) {
        auto subs = reg.subgenres.forGenre(genre.name);
        subId = subs.empty() ? static_cast<int>(rng() % reg.subgenres.all().size())
                             : subs[rng() % subs.size()];
    }
    const auto& sub = reg.subgenres.byId(subId);

    // 2. Mood
    int moodId = !low.empty() ? reg.moods.findByKeyword(low) : -1;
    if (moodId < 0) {
        std::vector<double> w(reg.moods.all().size(), 0.25);
        for (size_t i = 0; i < reg.moods.all().size(); ++i) {
            w[i] = 0.20 + 3.5 * tagOverlapScore(reg.moods.all()[i].tags, genre.moodTags + "|" + genre.familyTags);
        }
        moodId = static_cast<int>(weightedPick(w, rng));
    }
    const auto& mood = reg.moods.byId(moodId);

    // 3. Key & Scale
    int keyPc = (ov.forcedKeyPc >= 0) ? ov.forcedKeyPc : (!low.empty() ? parseKeyPcFromText(low) : -1);
    if (keyPc < 0) {
        std::vector<double> kw(12, 1.0);
        for (int k = 0; k < 12; ++k) kw[static_cast<size_t>(k)] = mem.seedDb().keyRecencyPenalty(k);
        keyPc = static_cast<int>(weightedPick(kw, rng));
    }

    int scaleId = !ov.forcedScale.empty() ? reg.scales.findByKeyword(toLowerStr(ov.forcedScale)) : -1;
    if (scaleId < 0 && !low.empty()) scaleId = reg.scales.findByKeyword(low);
    if (scaleId < 0) {
        std::vector<double> sw(reg.scales.all().size(), 0.08);
        for (size_t i = 0; i < reg.scales.all().size(); ++i) {
            const auto& sc = reg.scales.all()[i];
            double w = 0.12 + 4.0 * tagOverlapScore(sc.tags, genre.scaleTags + "|" + genre.familyTags);
            if (sc.minorFlavor == mood.preferMinor) w *= 1.8;
            if (sc.exoticFactor > 0.45f) w *= (0.25 + 1.5 * cfg.harmonicExperimentation);
            sw[i] = w;
        }
        scaleId = static_cast<int>(weightedPick(sw, rng));
    }

    // 4. Groove & Chord Progression
    int grooveId = !low.empty() ? reg.grooves.findByKeyword(low) : -1;
    if (grooveId < 0) {
        std::vector<double> gw(reg.grooves.all().size(), 0.10);
        for (size_t i = 0; i < reg.grooves.all().size(); ++i) {
            double w = 0.10 + 4.2 * tagOverlapScore(reg.grooves.all()[i].tags, genre.grooveTags + "|" + genre.familyTags);
            w *= mem.seedDb().grooveRecencyPenalty(static_cast<int>(i));
            gw[i] = w;
        }
        grooveId = static_cast<int>(weightedPick(gw, rng));
    }

    int progId = !low.empty() ? reg.progressions.findByKeyword(low) : -1;
    if (progId < 0) {
        const bool wantMinor = reg.scales.byId(scaleId).minorFlavor;
        std::vector<double> pw(reg.progressions.all().size(), 0.08);
        for (size_t i = 0; i < reg.progressions.all().size(); ++i) {
            const auto& pr = reg.progressions.all()[i];
            double w = 0.12 + 3.8 * tagOverlapScore(pr.tags, genre.progTags + "|" + genre.familyTags);
            if (pr.minorFlavor == wantMinor) w *= 2.2;
            w *= mem.seedDb().progressionRecencyPenalty(static_cast<int>(i));
            pw[i] = w;
        }
        progId = static_cast<int>(weightedPick(pw, rng));
    }

    // 5. Tempo
    double bpm = (ov.forcedBpm > 0.0) ? ov.forcedBpm : (!low.empty() ? parseBpmFromText(low) : 0.0);
    if (bpm <= 0.0) {
        std::uniform_real_distribution<double> bDist(genre.bpmMin, genre.bpmMax);
        bpm = std::clamp(bDist(rng) + sub.bpmOffset * 0.6, 56.0, 192.0);
    }
    if (!low.empty()) {
        if (low.find("fast") != std::string::npos || low.find("upbeat") != std::string::npos) bpm = std::min(188.0, bpm + 14.0);
        if (low.find("slow") != std::string::npos || low.find("calm") != std::string::npos) bpm = std::max(58.0, bpm - 14.0);
    }

    // 6. Instruments parsed from prompt if UserPrompt mode
    std::vector<int> promptInsts = !low.empty() ? reg.instruments.findAllMatchingKeywords(low) : std::vector<int>{};

    return assembleSeedCore(reg, genreId, subId, moodId, keyPc, scaleId, grooveId, progId,
                            bpm, promptInsts, ov, cfg, mem, 0, rng);
}

MusicalSeed MegaSeedGenerator::evolveSeed(const MusicalStyleRegistry& reg,
                                          const MusicalSeed& prev,
                                          const std::string& userPrompt,
                                          JamOperatingMode mode,
                                          const UserOverrides& ov,
                                          const CreativityConfig& cfg,
                                          const MusicalMemory& mem,
                                          std::mt19937_64& rng) {
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    std::string low = (mode == JamOperatingMode::UserPrompt) ? toLowerStr(userPrompt) : std::string();

    // Try up to 8 candidate evolutions and pick the first non-repeated musically coherent one
    MusicalSeed best = prev;
    for (int attempt = 0; attempt < 8; ++attempt) {
        // 1. Genre evolution (respects musicalContinuity & genreDiversity)
        int genreId = prev.genreId;
        if (!ov.forcedGenre.empty()) {
            int fg = reg.genres.findByKeyword(toLowerStr(ov.forcedGenre));
            if (fg >= 0) genreId = fg;
        } else {
            float changeGenreProb = cfg.genreDiversity * cfg.evolutionSpeed * (1.0f - 0.55f * cfg.musicalContinuity);
            if (mode == JamOperatingMode::UserPrompt && !low.empty()) changeGenreProb *= 0.45f;
            if (u01(rng) < changeGenreProb) {
                const auto& curG = reg.genres.byId(prev.genreId);
                std::vector<double> gw(reg.genres.all().size(), 0.05);
                for (size_t i = 0; i < reg.genres.all().size(); ++i) {
                    const auto& cand = reg.genres.all()[i];
                    // Prefer genres with overlapping tempo & family tags for seamless musical continuity!
                    double bpmOverlap = (std::min(curG.bpmMax, cand.bpmMax) >= std::max(curG.bpmMin, cand.bpmMin) - 18.0) ? 2.5 : 0.4;
                    double tagSim = 0.4 + 3.5 * tagOverlapScore(cand.familyTags, curG.familyTags);
                    double w = bpmOverlap * (cfg.musicalContinuity * tagSim + (1.0f - cfg.musicalContinuity) * 1.5);
                    w *= mem.seedDb().genreRecencyPenalty(static_cast<int>(i));
                    if (static_cast<int>(i) == prev.genreId) w *= 0.25;
                    gw[i] = w;
                }
                genreId = static_cast<int>(weightedPick(gw, rng));
            }
        }
        const auto& genre = reg.genres.byId(genreId);

        // 2. Subgenre refresh
        auto subs = reg.subgenres.forGenre(genre.name);
        int subId = prev.subgenreId;
        if (!subs.empty()) {
            subId = subs[rng() % subs.size()];
            if (subId == prev.subgenreId && subs.size() > 1) subId = subs[(rng() + 1) % subs.size()];
        } else {
            subId = static_cast<int>(rng() % reg.subgenres.all().size());
        }

        // 3. Key continuity (keep key by default; modulate only to closely related keys when adventurous!)
        int keyPc = prev.keyRootPc;
        if (ov.forcedKeyPc >= 0) {
            keyPc = ov.forcedKeyPc;
        } else {
            float modProb = (1.0f - cfg.musicalContinuity) * cfg.harmonicExperimentation * cfg.evolutionSpeed;
            if (u01(rng) < modProb) {
                // Musically smooth modulations: relative (+3/-3), dominant (+7), subdominant (+5), whole-step (+2)
                static constexpr int kSmoothMods[5] = {7, 5, 3, 9, 2};
                keyPc = (prev.keyRootPc + kSmoothMods[rng() % 5]) % 12;
            }
        }

        // 4. Mood development
        int moodId = prev.moodId;
        if (u01(rng) < 0.45f + 0.45f * cfg.evolutionSpeed) {
            std::vector<double> mw(reg.moods.all().size(), 0.15);
            for (size_t i = 0; i < reg.moods.all().size(); ++i) {
                double w = 0.20 + 3.0 * tagOverlapScore(reg.moods.all()[i].tags, genre.moodTags + "|" + genre.familyTags);
                if (static_cast<int>(i) == prev.moodId) w *= 0.30;
                mw[i] = w;
            }
            moodId = static_cast<int>(weightedPick(mw, rng));
        }

        // 5. Scale continuity / modal color shift
        int scaleId = prev.scaleId;
        if (!ov.forcedScale.empty()) {
            int fs = reg.scales.findByKeyword(toLowerStr(ov.forcedScale));
            if (fs >= 0) scaleId = fs;
        } else if (u01(rng) < 0.35f + 0.45f * cfg.harmonicExperimentation) {
            const bool prevMinor = reg.scales.byId(prev.scaleId).minorFlavor;
            std::vector<double> sw(reg.scales.all().size(), 0.05);
            for (size_t i = 0; i < reg.scales.all().size(); ++i) {
                const auto& sc = reg.scales.all()[i];
                double w = 0.15 + 3.2 * tagOverlapScore(sc.tags, genre.scaleTags + "|" + genre.familyTags);
                if (sc.minorFlavor == prevMinor) w *= (1.2 + cfg.musicalContinuity);
                if (sc.exoticFactor > 0.45f) w *= (0.20 + 1.4 * cfg.harmonicExperimentation);
                sw[i] = w;
            }
            scaleId = static_cast<int>(weightedPick(sw, rng));
        }

        // 6. Groove variation (keep time signature steady unless rhythmicExperimentation is high!)
        int grooveId = prev.grooveId;
        if (u01(rng) < 0.40f + 0.45f * cfg.rhythmicExperimentation) {
            std::vector<double> gw(reg.grooves.all().size(), 0.05);
            for (size_t i = 0; i < reg.grooves.all().size(); ++i) {
                const auto& gr = reg.grooves.all()[i];
                double w = 0.15 + 3.5 * tagOverlapScore(gr.tags, genre.grooveTags + "|" + genre.familyTags);
                if (gr.timeSigNum == prev.timeSigNum) w *= (1.5 + 2.0 * cfg.musicalContinuity);
                w *= mem.seedDb().grooveRecencyPenalty(static_cast<int>(i));
                gw[i] = w;
            }
            grooveId = static_cast<int>(weightedPick(gw, rng));
        }

        // 7. Harmonic progression evolution
        int progId = prev.chordProgressionId;
        if (u01(rng) < 0.50f + 0.35f * cfg.harmonicExperimentation) {
            const bool wantMinor = reg.scales.byId(scaleId).minorFlavor;
            std::vector<double> pw(reg.progressions.all().size(), 0.08);
            for (size_t i = 0; i < reg.progressions.all().size(); ++i) {
                const auto& pr = reg.progressions.all()[i];
                double w = 0.15 + 3.5 * tagOverlapScore(pr.tags, genre.progTags + "|" + genre.familyTags);
                if (pr.minorFlavor == wantMinor) w *= 2.4;
                w *= mem.seedDb().progressionRecencyPenalty(static_cast<int>(i));
                pw[i] = w;
            }
            progId = static_cast<int>(weightedPick(pw, rng));
        }

        // 8. Smooth tempo continuity (nudge by at most +/- 6 BPM unless forced)
        double bpm = prev.tempoBpm;
        if (ov.forcedBpm > 0.0) {
            bpm = ov.forcedBpm;
        } else {
            double genreMid = 0.5 * (genre.bpmMin + genre.bpmMax);
            double maxStep = 2.0 + 7.0 * (1.0 - cfg.musicalContinuity) * cfg.evolutionSpeed;
            double delta = std::clamp(genreMid - prev.tempoBpm, -maxStep, maxStep);
            std::uniform_real_distribution<double> jit(-2.5, 2.5);
            bpm = std::clamp(prev.tempoBpm + delta + jit(rng) * cfg.randomness, 56.0, 192.0);
        }

        // 9. Instruments: evolve smoothly — rotate 1 or both instruments according to instrumentDiversity!
        std::vector<int> keptInsts;
        if (u01(rng) > cfg.instrumentDiversity && !prev.instruments.empty()) {
            // Keep one musician (either lead or support) for organic band handoff!
            keptInsts.push_back(prev.instruments[u01(rng) < 0.5f ? 0 : (prev.instruments.size() > 1 ? 1 : 0)].instrumentId);
        }
        // In UserPrompt mode with explicit instruments, keep at least one named instrument on half the evolutions
        if (mode == JamOperatingMode::UserPrompt && !low.empty() && u01(rng) < 0.55f) {
            auto named = reg.instruments.findAllMatchingKeywords(low);
            if (!named.empty() && keptInsts.empty()) keptInsts.push_back(named.front());
        }

        MusicalSeed cand = assembleSeedCore(reg, genreId, subId, moodId, keyPc, scaleId, grooveId, progId,
                                            bpm, keptInsts, ov, cfg, mem, prev.evolutionIndex + 1, rng);
        best = cand;
        if (!mem.seedDb().wasRecentlyUsed(cand.combinationHash, 24)) break;
    }
    return best;
}

// ============================================================================
// MEGA PROMPT GENERATOR
// ============================================================================

uint64_t MegaPromptGenerator::hashPrompt(const std::string& text) {
    return fnv1a64(text);
}

std::string MegaPromptGenerator::buildPrompt(const MusicalStyleRegistry& reg,
                                             const MusicalSeed& seed,
                                             const MusicalDna25& dna,
                                             const SectionMemoryEntry* prevSection,
                                             const std::string& userPrompt,
                                             JamOperatingMode mode,
                                             MusicalMemory& mem,
                                             std::mt19937_64& rng) {
    const auto& templates = reg.promptTemplates.all();
    const std::string keyName = MusicTheory::pitchClassName(seed.keyRootPc);
    const std::string tsStr = std::to_string(seed.timeSigNum) + "/" + std::to_string(seed.timeSigDen);
    const std::string bpmStr = std::to_string(static_cast<int>(std::round(seed.tempoBpm)));

    std::string leadName = seed.instruments.empty() ? "Acoustic Grand Piano" : seed.instruments[0].name;
    std::string supName = (seed.instruments.size() >= 2) ? seed.instruments[1].name : "Upright Double Bass";
    std::string supRole = (seed.instruments.size() >= 2) ? roleName(seed.instruments[1].role) : "Bass Support";
    if (seed.instruments.size() > 2) {
        for (size_t i = 2; i < seed.instruments.size(); ++i) supName += " & " + seed.instruments[i].name;
    }

    std::string continuityStr = prevSection
        ? ("Continue seamlessly from the previous " + prevSection->seed.genre + " phrase (ending near " +
           MusicTheory::noteNameWithOctave(prevSection->lastLeadPitch) + ") without restarting.")
        : "Establish the opening theme warmly and organically.";

    std::string userHintStr;
    if (mode == JamOperatingMode::UserPrompt && !trimStr(userPrompt).empty()) {
        userHintStr = " Honor the listener's creative request: \"" + trimStr(userPrompt) + "\".";
    }

    std::string finalPrompt;
    for (int attempt = 0; attempt < 8; ++attempt) {
        size_t tIdx = (rng() + static_cast<uint64_t>(attempt) * 3ULL) % templates.size();
        std::string p = templates[tIdx].pattern;
        replaceAllStr(p, "{genre}",        seed.genre);
        replaceAllStr(p, "{subgenre}",     seed.subgenre);
        replaceAllStr(p, "{era}",          seed.musicalEra);
        replaceAllStr(p, "{mood}",         toLowerStr(seed.mood));
        replaceAllStr(p, "{key}",          keyName);
        replaceAllStr(p, "{scale}",        seed.scale);
        replaceAllStr(p, "{bpm}",          bpmStr);
        replaceAllStr(p, "{timesig}",      tsStr);
        replaceAllStr(p, "{lead}",         leadName);
        replaceAllStr(p, "{support}",      supName);
        replaceAllStr(p, "{support_role}", toLowerStr(supRole));
        replaceAllStr(p, "{groove}",       toLowerStr(seed.groove));
        replaceAllStr(p, "{progression}",  seed.chordProgression);
        replaceAllStr(p, "{technique}",    toLowerStr(seed.playingTechnique));
        replaceAllStr(p, "{improv}",       toLowerStr(seed.improvisationStyle) + " (" + dnaTransformName(seed.dnaTransform) + ")");
        replaceAllStr(p, "{dynamics}",     seed.dynamics);
        replaceAllStr(p, "{articulation}", seed.articulation);
        replaceAllStr(p, "{melodic_dir}",  seed.melodicDirection);
        replaceAllStr(p, "{harmonic_var}", seed.harmonicVariation);
        replaceAllStr(p, "{dna}",          dna.toCompactMusicalSummary());
        replaceAllStr(p, "{continuity}",   continuityStr);
        replaceAllStr(p, "{user_hint}",    userHintStr);

        if (attempt > 0) p += " [Evolution chapter #" + std::to_string(seed.evolutionIndex + 1) + "]";
        uint64_t h = hashPrompt(p);
        finalPrompt = p;
        if (!mem.wasPromptRecentlyUsed(h)) {
            mem.recordPromptHash(h);
            break;
        }
    }
    return finalPrompt;
}

// ============================================================================
// LIVEHELPER: AUTONOMOUS LIVE JAM ENGINE IMPLEMENTATION
// ============================================================================

LiveHelper::LiveHelper() : conductorRng_(MegaSeedGenerator::freshEntropySeed()) {}

LiveHelper::LiveHelper(LibInferEngine* aiEngine, MidiSequencer* sequencer, MidiHardwareIO* hardwareIo)
    : ai_(aiEngine), sequencer_(sequencer), hardwareIo_(hardwareIo),
      conductorRng_(MegaSeedGenerator::freshEntropySeed()) {}

LiveHelper::~LiveHelper() {
    StopLiveJam();
}

void LiveHelper::AttachSystems(LibInferEngine* aiEngine, MidiSequencer* sequencer, MidiHardwareIO* hardwareIo) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    ai_ = aiEngine;
    sequencer_ = sequencer;
    hardwareIo_ = hardwareIo;
}

void LiveHelper::SetOnSongUpdatedCallback(OnSongUpdatedFn cb) {
    std::lock_guard<std::mutex> lk(cbMtx_);
    onSongUpdated_ = std::move(cb);
}

void LiveHelper::SetOnEvolutionCallback(OnEvolutionFn cb) {
    std::lock_guard<std::mutex> lk(cbMtx_);
    onEvolution_ = std::move(cb);
}

void LiveHelper::SetOnAllNotesOffCallback(OnAllNotesOffFn cb) {
    std::lock_guard<std::mutex> lk(cbMtx_);
    onAllNotesOff_ = std::move(cb);
}

uint8_t LiveHelper::channelForSlot(InstrumentRole role, SynthEngineType eng, int slotIndex, bool isDrums) const {
    if (isDrums || role == InstrumentRole::Percussion) return 9;
    // Fixed channel pools per SynthEngineType guarantee in-flight NoteOffs NEVER route to a wrong engine!
    if (eng == SynthEngineType::FluidSynth) {
        static constexpr uint8_t kFluidCh[5] = {0, 1, 2, 3, 8};
        return kFluidCh[static_cast<size_t>(slotIndex) % 5];
    }
    if (eng == SynthEngineType::CustomSynth) {
        static constexpr uint8_t kCustCh[3] = {4, 5, 10};
        return kCustCh[static_cast<size_t>(slotIndex) % 3];
    }
    // AdLib OPL3 melodic channels
    static constexpr uint8_t kOplCh[3] = {6, 7, 11};
    return kOplCh[static_cast<size_t>(slotIndex) % 3];
}

int LiveHelper::findOrCreateTrackLocked(const LiveInstrumentAssignment& inst) {
    for (int i = 0; i < static_cast<int>(liveSong_.tracks.size()); ++i) {
        if (liveSong_.tracks[static_cast<size_t>(i)].channel == inst.channel &&
            liveSong_.tracks[static_cast<size_t>(i)].engine == inst.engine) {
            return i;
        }
    }
    MidiTrack tr;
    tr.name = inst.name + " [" + roleName(inst.role) + "]";
    tr.channel = inst.channel;
    tr.program = inst.gmProgram;
    tr.engine = inst.engine;
    tr.volume = inst.volume;
    tr.pan = inst.pan;
    liveSong_.tracks.push_back(std::move(tr));
    return static_cast<int>(liveSong_.tracks.size()) - 1;
}

bool LiveHelper::StartLiveJam() {
    StopLiveJam();

    MidiSong initialSongCopy;
    LiveJamStatus initialStatusCopy;
    MidiSequencer* seqPtr = nullptr;

    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        if (!sequencer_) {
            lastError_ = "Cannot start Live Jam: MidiSequencer is not attached.";
            statusMessage_ = lastError_;
            return false;
        }
        seqPtr = sequencer_;

        // Seed RNG
        uint64_t seedVal = (masterSeed_ != 0) ? masterSeed_ : MegaSeedGenerator::freshEntropySeed();
        conductorRng_.seed(seedVal);

        // MODE A vs MODE B: empty prompt automatically activates Autonomous Mode
        operatingMode_ = trimStr(userPrompt_).empty() ? JamOperatingMode::Autonomous : JamOperatingMode::UserPrompt;
        memory_.reset();
        pendingPromptQueue_.clear();
        evolutionCount_ = 0;
        nextSectionIndex_ = 0;
        emergencyBridgesUsed_ = 0;
        inferenceTimeouts_ = 0;
        lastInferenceMs_ = 0.0;
        lastDnaAlignmentScore_ = 1.0;
        lastUsedLocalLlm_ = false;
        forceEvolveRequested_ = false;
        promptChangedPending_ = false;
        lastError_.clear();

        // 1. Generate opening MusicalSeed
        currentSeed_ = MegaSeedGenerator::generateInitialSeed(
            registry_, userPrompt_, operatingMode_, overrides_, creativity_, memory_, conductorRng_);
        for (size_t i = 0; i < currentSeed_.instruments.size(); ++i) {
            auto& inst = currentSeed_.instruments[i];
            inst.channel = channelForSlot(inst.role, inst.engine, static_cast<int>(i), inst.isDrums);
        }

        // 2. Establish the 25-Note Musical DNA at the start of the jam!
        currentDna_ = MusicalDnaEngine::generateInitialDna25(registry_, currentSeed_, conductorRng_, 480);
        activePrompt_ = MegaPromptGenerator::buildPrompt(
            registry_, currentSeed_, currentDna_, nullptr, userPrompt_, operatingMode_, memory_, conductorRng_);

        // 3. Initialize live MidiSong
        liveSong_ = MidiSong{};
        liveSong_.title = "Autonomous Live Jam — " + currentSeed_.genre;
        liveSong_.ppq = 480;
        liveSong_.tempoMap = {{0, TempoEvent::bpmToUspq(currentSeed_.tempoBpm)}};
        liveSong_.timeSigs = {{0, currentSeed_.timeSigNum, currentSeed_.timeSigDen}};
        liveSong_.keySigs = {{0, 0, registry_.scales.byId(currentSeed_.scaleId).minorFlavor}};
        bufferedEndTick_ = 0;
        bufferedEndSec_ = 0.0;
        nextEvolutionAtSec_ = evolutionIntervalSec_;

        // 4. Immediately synthesize Opening Section 0 (<2 ms) containing the 25-Note DNA so playback starts instantaneously!
        SectionBuildRequest openReq;
        openReq.sectionIndex = nextSectionIndex_++;
        openReq.evolutionIndex = 0;
        openReq.isEvolution = false;
        openReq.startTick = 0;
        double secPerBar = (60.0 / currentSeed_.tempoBpm) * currentSeed_.timeSigNum;
        openReq.numBars = std::clamp(static_cast<int>(std::round(std::min(16.0, evolutionIntervalSec_ * 0.55) / std::max(0.5, secPerBar))), 4, 8);
        openReq.seed = currentSeed_;
        openReq.dna = currentDna_;
        openReq.prompt = activePrompt_;
        openReq.creativity = creativity_;
        openReq.useLocalLlm = false; // Zero-latency opening statement; Section 1+ engages MIDI Llama asynchronously!
        openReq.rngSeed = conductorRng_();

        SectionBuildResult openRes = synthesizeSectionWorker(openReq);
        appendSectionToLiveSongLocked(openRes, 0, false);

        playbackState_ = JamPlaybackState::Playing;
        statusMessage_ = (operatingMode_ == JamOperatingMode::Autonomous ? "[AUTONOMOUS] " : "[USER PROMPT] ") +
                         currentSeed_.summaryLine();
        initialSongCopy = liveSong_;
        initialStatusCopy = buildStatusLocked();
    }

    // Start non-blocking continuous sequencer playback
    seqPtr->setLoop(false);
    seqPtr->setLiveHoldAtEnd(true);
    publishSnapshot(initialSongCopy, true, initialStatusCopy);
    seqPtr->restart();

    // Launch background Inference Worker & Jam Conductor threads
    {
        std::lock_guard<std::mutex> ilk(inferMtx_);
        inferHasJob_ = false;
        inferBusy_ = false;
        inferHasResult_ = false;
    }
    stopThreads_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);

    inferenceThread_ = std::thread(&LiveHelper::inferenceLoop, this);
    conductorThread_ = std::thread(&LiveHelper::conductorLoop, this);
    return true;
}

void LiveHelper::StopLiveJam() {
    running_.store(false, std::memory_order_release);
    stopThreads_.store(true, std::memory_order_release);

    if (ai_) ai_->cancelGeneration();
    conductorCv_.notify_all();
    inferCv_.notify_all();

    if (conductorThread_.joinable()) conductorThread_.join();
    if (inferenceThread_.joinable()) inferenceThread_.join();

    MidiSequencer* seqPtr = nullptr;
    MidiHardwareIO* hwPtr = nullptr;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        playbackState_ = JamPlaybackState::Stopped;
        statusMessage_ = "Live Jam stopped.";
        seqPtr = sequencer_;
        hwPtr = hardwareIo_;
    }

    if (seqPtr) {
        seqPtr->setLiveHoldAtEnd(false);
        seqPtr->stop();
    }
    if (hwPtr && hwPtr->isOutputOpen()) hwPtr->sendAllNotesOff();

    OnAllNotesOffFn offCb;
    {
        std::lock_guard<std::mutex> lk(cbMtx_);
        offCb = onAllNotesOff_;
    }
    if (offCb) offCb();
}

void LiveHelper::PauseLiveJam() {
    MidiSequencer* seqPtr = nullptr;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        if (playbackState_ != JamPlaybackState::Playing) return;
        playbackState_ = JamPlaybackState::Paused;
        statusMessage_ = "Live Jam paused.";
        seqPtr = sequencer_;
    }
    if (seqPtr) seqPtr->pause();
}

void LiveHelper::ResumeLiveJam() {
    MidiSequencer* seqPtr = nullptr;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        if (playbackState_ != JamPlaybackState::Paused) return;
        playbackState_ = JamPlaybackState::Playing;
        statusMessage_ = "Resumed: " + currentSeed_.summaryLine();
        seqPtr = sequencer_;
    }
    if (seqPtr) seqPtr->play();
    conductorCv_.notify_one();
}

void LiveHelper::SetLivePrompt(const std::string& prompt) {
    std::string clean = trimStr(prompt);
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        userPrompt_ = clean;
        if (clean.empty()) {
            operatingMode_ = JamOperatingMode::Autonomous;
        } else {
            operatingMode_ = JamOperatingMode::UserPrompt;
            pendingPromptQueue_.push_back(clean);
            if (pendingPromptQueue_.size() > 8) pendingPromptQueue_.pop_front();
            promptChangedPending_ = true;
        }
    }
    conductorCv_.notify_one();
}

void LiveHelper::ClearLivePrompt() {
    // Clearing prompt during playback switches seamlessly to Autonomous Mode WITHOUT stopping playback!
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        userPrompt_.clear();
        pendingPromptQueue_.clear();
        operatingMode_ = JamOperatingMode::Autonomous;
        if (playbackState_ == JamPlaybackState::Playing) {
            statusMessage_ = "[AUTONOMOUS] Prompt cleared — continuing autonomously.";
        }
    }
    conductorCv_.notify_one();
}

void LiveHelper::EnableAutonomousMode() {
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        operatingMode_ = JamOperatingMode::Autonomous;
        if (playbackState_ == JamPlaybackState::Playing) {
            statusMessage_ = "[AUTONOMOUS] Autonomous Jam Mode enabled.";
        }
    }
    conductorCv_.notify_one();
}

void LiveHelper::DisableAutonomousMode() {
    std::lock_guard<std::mutex> lk(stateMtx_);
    operatingMode_ = JamOperatingMode::UserPrompt;
}

void LiveHelper::SetEvolutionInterval(double seconds) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    evolutionIntervalSec_ = std::clamp(seconds, 6.0, 300.0);
    if (playbackState_ == JamPlaybackState::Playing && sequencer_) {
        double cur = sequencer_->currentSeconds();
        if (nextEvolutionAtSec_ > cur + evolutionIntervalSec_) {
            nextEvolutionAtSec_ = cur + evolutionIntervalSec_;
        }
    }
}

void LiveHelper::SetRandomness(float value) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    creativity_.randomness = std::clamp(value, 0.0f, 1.0f);
}

void LiveHelper::SetCreativity(float value) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    creativity_.creativity = std::clamp(value, 0.0f, 1.0f);
}

void LiveHelper::SetInstrumentCount(int count) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    overrides_.instrumentCount = std::clamp(count, 1, 8);
}

void LiveHelper::SetGenre(const std::string& genre) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    overrides_.forcedGenre = trimStr(genre);
}

void LiveHelper::SetTempo(double bpm) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    overrides_.forcedBpm = (bpm <= 0.0) ? 0.0 : std::clamp(bpm, 45.0, 210.0);
}

void LiveHelper::SetMusicalKey(int keyRootPc, const std::string& scale) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    overrides_.forcedKeyPc = (keyRootPc < 0) ? -1 : ((keyRootPc % 12 + 12) % 12);
    if (!scale.empty()) overrides_.forcedScale = trimStr(scale);
}

void LiveHelper::SetMusicalKey(const std::string& keyAndScaleName) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    std::string trimmed = trimStr(keyAndScaleName);
    if (trimmed.empty()) {
        overrides_.forcedKeyPc = -1;
        overrides_.forcedScale.clear();
        return;
    }
    int pc = parseKeyPcFromText(trimmed);
    if (pc >= 0) overrides_.forcedKeyPc = pc;
    int sc = registry_.scales.findByKeyword(toLowerStr(trimmed));
    if (sc >= 0) overrides_.forcedScale = registry_.scales.byId(sc).name;
}

std::string LiveHelper::GetCurrentMusicalPrompt() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    return activePrompt_;
}

std::vector<LiveInstrumentAssignment> LiveHelper::GetCurrentInstruments() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    return currentSeed_.instruments;
}

MusicalSeed LiveHelper::GetCurrentSeed() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    return currentSeed_;
}

LiveJamStatus LiveHelper::buildStatusLocked() const {
    LiveJamStatus st;
    st.playbackState = playbackState_;
    st.operatingMode = operatingMode_;
    st.dnaInitialized = currentDna_.initialized;
    st.lastSectionUsedLocalLlm = lastUsedLocalLlm_;
    st.evolutionCount = evolutionCount_;
    st.totalSectionsGenerated = nextSectionIndex_;
    st.emergencyBridgesUsed = emergencyBridgesUsed_;
    st.inferenceTimeouts = inferenceTimeouts_;
    st.evolutionIntervalSec = evolutionIntervalSec_;
    st.playheadSec = sequencer_ ? sequencer_->currentSeconds() : 0.0;
    st.bufferedEndSec = bufferedEndSec_;
    st.bufferedAheadSec = std::max(0.0, bufferedEndSec_ - st.playheadSec);
    st.secondsUntilNextEvolution = std::max(0.0, nextEvolutionAtSec_ - st.playheadSec);
    st.lastInferenceMs = lastInferenceMs_;
    st.lastDnaAlignmentScore = lastDnaAlignmentScore_;
    st.activePrompt = activePrompt_;
    st.userPrompt = userPrompt_;
    st.currentStyleSummary = currentSeed_.summaryLine();
    st.lastError = lastError_;
    st.statusMessage = statusMessage_;
    st.currentSeed = currentSeed_;
    st.currentInstruments = currentSeed_.instruments;
    return st;
}

LiveJamStatus LiveHelper::GetCurrentJamStatus() const {
    LiveJamStatus st;
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        st = buildStatusLocked();
    }
    {
        std::lock_guard<std::mutex> ilk(inferMtx_);
        st.inferenceInFlight = inferBusy_ || inferHasJob_;
    }
    return st;
}

void LiveHelper::SetCreativityConfig(const CreativityConfig& cfg) {
    std::lock_guard<std::mutex> lk(stateMtx_);
    creativity_ = cfg;
}

CreativityConfig LiveHelper::GetCreativityConfig() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    return creativity_;
}

void LiveHelper::SetMusicalComplexity(float v)      { std::lock_guard<std::mutex> lk(stateMtx_); creativity_.musicalComplexity = std::clamp(v, 0.0f, 1.0f); }
void LiveHelper::SetHarmonicExperimentation(float v){ std::lock_guard<std::mutex> lk(stateMtx_); creativity_.harmonicExperimentation = std::clamp(v, 0.0f, 1.0f); }
void LiveHelper::SetRhythmicExperimentation(float v){ std::lock_guard<std::mutex> lk(stateMtx_); creativity_.rhythmicExperimentation = std::clamp(v, 0.0f, 1.0f); }
void LiveHelper::SetInstrumentDiversity(float v)    { std::lock_guard<std::mutex> lk(stateMtx_); creativity_.instrumentDiversity = std::clamp(v, 0.0f, 1.0f); }
void LiveHelper::SetGenreDiversity(float v)         { std::lock_guard<std::mutex> lk(stateMtx_); creativity_.genreDiversity = std::clamp(v, 0.0f, 1.0f); }
void LiveHelper::SetMotifPreservation(float v)      { std::lock_guard<std::mutex> lk(stateMtx_); creativity_.motifPreservation = std::clamp(v, 0.0f, 1.0f); }
void LiveHelper::SetMusicalContinuity(float v)      { std::lock_guard<std::mutex> lk(stateMtx_); creativity_.musicalContinuity = std::clamp(v, 0.0f, 1.0f); }
void LiveHelper::SetEvolutionSpeed(float v)         { std::lock_guard<std::mutex> lk(stateMtx_); creativity_.evolutionSpeed = std::clamp(v, 0.0f, 1.0f); }
void LiveHelper::SetUseLocalLlm(bool enable)        { std::lock_guard<std::mutex> lk(stateMtx_); useLocalLlm_ = enable; }
void LiveHelper::SetEngineMode(int mode)            { std::lock_guard<std::mutex> lk(stateMtx_); overrides_.engineMode = std::clamp(mode, 0, 3); }
void LiveHelper::SetMasterSeed(uint64_t seed)       { std::lock_guard<std::mutex> lk(stateMtx_); masterSeed_ = seed; }
void LiveHelper::SetInferenceTimeoutSeconds(double s){ std::lock_guard<std::mutex> lk(stateMtx_); maxInferenceTimeoutSec_ = std::clamp(s, 3.0, 90.0); }

void LiveHelper::ForceEvolveNow() {
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        forceEvolveRequested_ = true;
    }
    conductorCv_.notify_one();
}

MusicalDna25 LiveHelper::GetMusicalDna25() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    return currentDna_;
}

MidiSong LiveHelper::GetLiveSongSnapshot() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    return liveSong_;
}

std::vector<SectionMemoryEntry> LiveHelper::GetSectionHistory() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    return std::vector<SectionMemoryEntry>(memory_.sections().begin(), memory_.sections().end());
}

void LiveHelper::publishSnapshot(const MidiSong& songCopy, bool notifyEvolution, const LiveJamStatus& statusCopy) {
    if (sequencer_) sequencer_->compileAndPublish(songCopy);
    OnSongUpdatedFn songCb;
    OnEvolutionFn evoCb;
    {
        std::lock_guard<std::mutex> lk(cbMtx_);
        songCb = onSongUpdated_;
        if (notifyEvolution) evoCb = onEvolution_;
    }
    if (songCb) songCb(songCopy);
    if (evoCb) evoCb(statusCopy);
}

// ============================================================================
// MIDI LLAMA INTEGRATION (ALL 3 EXISTING GGUF MODEL FAMILIES)
// ============================================================================

bool LiveHelper::queryMidiLlamaForLead(const SectionBuildRequest& req,
                                       std::vector<MidiNote>& outLeadNotes,
                                       std::string& outError) {
    if (!ai_ || !ai_->isModelLoaded() || !req.useLocalLlm || ai_->isBusy()) return false;

    const auto& meta = ai_->activeMeta();
    const uint16_t ppq = 480;
    const uint8_t leadCh = req.seed.instruments.empty() ? 0 : req.seed.instruments[0].channel;
    const uint8_t leadProg = req.seed.instruments.empty() ? 0 : req.seed.instruments[0].gmProgram;
    uint64_t tmpId = 1;
    const float temp = std::clamp(0.76f + 0.34f * req.creativity.creativity, 0.65f, 1.15f);
    const uint32_t seed32 = static_cast<uint32_t>(req.rngSeed ^ (req.rngSeed >> 32));

    // FAMILY 1: llama-midi-v9-2 — NATIVE NUMERIC MIDI CONTINUATION WITH ACTUAL 25-NOTE DNA + TAIL!
    if (isLlamaMidiNumericModel(meta)) {
        std::ostringstream prefix;
        prefix << req.prompt << "\n";
        // Feed actual 25-Note DNA + recent phrase tail notes directly in native "pitch dur_ms step_ms" token format
        prefix << req.dna.toNumericMidiTokens(req.seed.tempoBpm, 25);
        if (req.prevSection && !req.prevSection->tailMelodyNotes.empty()) {
            const double msPerTick = (60000.0 / std::max(40.0, req.seed.tempoBpm)) / ppq;
            const auto& tail = req.prevSection->tailMelodyNotes;
            size_t startTail = (tail.size() > 8) ? (tail.size() - 8) : 0;
            for (size_t i = startTail; i < tail.size(); ++i) {
                int durMs = std::clamp(static_cast<int>(std::llround(tail[i].durationTicks * msPerTick)), 60, 2200);
                uint64_t stepT = (i + 1 < tail.size() && tail[i + 1].startTick >= tail[i].startTick)
                                     ? (tail[i + 1].startTick - tail[i].startTick)
                                     : tail[i].durationTicks;
                int stepMs = std::clamp(static_cast<int>(std::llround(stepT * msPerTick)), 60, 2200);
                prefix << static_cast<int>(tail[i].pitch) << " " << durMs << " " << stepMs << "\n";
            }
        }
        auto r = ai_->generateSync("", prefix.str(), nullptr, /*enforceJsonGrammar=*/false, 320, temp, seed32);
        if (!r.success) { outError = r.error; return false; }
        if (parseNumericTokensToLead(r.text, req.seed.tempoBpm, ppq, leadCh, tmpId, outLeadNotes)) {
            ai_->setLastParseNote("LiveHelper: parsed llama-midi continuation (" + std::to_string(outLeadNotes.size()) + " notes).");
            return true;
        }
        outError = "llama-midi output contained insufficient numeric MIDI lines.";
        return false;
    }

    // FAMILY 2: slseanwu/MIDI-LLM_Llama-3.2-1B — OFFICIAL SFT TEXT PROMPT -> AMT TOKENS
    if (isMidiLlmAmtModel(meta)) {
        std::string sftPrompt =
            "You are a world-class composer. Please compose some music according to the following description: " +
            req.prompt;
        auto r = ai_->generateSync("", sftPrompt, nullptr, /*enforceJsonGrammar=*/false, 384, temp, seed32);
        if (!r.success) { outError = r.error; return false; }
        if (parseAmtTokensToLead(r.text, req.seed.tempoBpm, ppq, leadCh, tmpId, outLeadNotes) ||
            parseNumericTokensToLead(r.text, req.seed.tempoBpm, ppq, leadCh, tmpId, outLeadNotes)) {
            ai_->setLastParseNote("LiveHelper: parsed MIDI-LLM AMT tokens (" + std::to_string(outLeadNotes.size()) + " lead notes).");
            return true;
        }
        outError = "MIDI-LLM output did not contain parseable AMT tokens.";
        return false;
    }

    // FAMILY 3: GENERAL / INSTRUCT GGUF (Qwen2.5 / Llama-3.1 / Llama-3-MIDI-Composer) WITH GBNF JSON
    std::ostringstream sys, usr;
    sys << "You are a live improvising " << (req.seed.instruments.empty() ? "Lead" : req.seed.instruments[0].name)
        << " musician. Output ONLY valid JSON matching schema: "
        << "{\"title\":\"LiveSolo\",\"bpm\":" << static_cast<int>(std::round(req.seed.tempoBpm))
        << ",\"tracks\":[{\"name\":\"Lead\",\"channel\":" << static_cast<int>(leadCh)
        << ",\"program\":" << static_cast<int>(leadProg)
        << ",\"notes\":[{\"pitch\":67,\"start_beat\":0.0,\"dur_beats\":0.5,\"vel\":96}]}]}.";

    usr << req.prompt << "\nTotal length: " << req.numBars << " bars (" << (req.numBars * req.seed.timeSigNum)
        << " beats). Reference 25-note DNA (p=MIDI pitch, b=beat, d=dur, v=vel): "
        << req.dna.toJsonContext(16)
        << "\nGenerate fresh evolved lead notes across all " << (req.numBars * req.seed.timeSigNum) << " beats.";

    auto r = ai_->generateSync(sys.str(), usr.str(), nullptr, /*enforceJsonGrammar=*/true, 480, temp, seed32);
    if (!r.success) { outError = r.error; return false; }

    CompositionRequest parseReq;
    parseReq.bpm = req.seed.tempoBpm;
    parseReq.keyRootPc = req.seed.keyRootPc;
    parseReq.scale = registry_.scales.byId(req.seed.scaleId).musicTheoryAlias;
    parseReq.timeSigNum = req.seed.timeSigNum;
    parseReq.timeSigDen = req.seed.timeSigDen;
    MidiSong parsed;
    if (AiComposer::parseStructuredSongJson(r.text, parseReq, parsed, outError) && !parsed.tracks.empty()) {
        outLeadNotes = std::move(parsed.tracks[0].notes);
        ai_->setLastParseNote("LiveHelper: parsed GGUF JSON solo (" + std::to_string(outLeadNotes.size()) + " notes).");
        return !outLeadNotes.empty();
    }
    return false;
}

// ============================================================================
// SECTION SYNTHESIS (OFF-AUDIO-THREAD WORKER)
// ============================================================================

LiveHelper::SectionBuildResult LiveHelper::synthesizeSectionWorker(const SectionBuildRequest& req) {
    auto t0 = std::chrono::steady_clock::now();
    SectionBuildResult res;
    res.sectionIndex = req.sectionIndex;
    res.evolutionIndex = req.evolutionIndex;
    res.isEvolution = req.isEvolution;
    res.requestedStartTick = req.startTick;
    res.numBars = req.numBars;
    res.seed = req.seed;
    res.prompt = req.prompt;

    const uint16_t ppq = 480;
    const uint64_t barTicks = static_cast<uint64_t>(ppq) * std::max<uint8_t>(2, req.seed.timeSigNum);
    const uint64_t totalTicks = static_cast<uint64_t>(std::max(1, req.numBars)) * barTicks;

    std::mt19937_64 localRng(req.rngSeed ? req.rngSeed : MegaSeedGenerator::freshEntropySeed());
    uint64_t localId = 1;

    const SectionMemoryEntry* prevPtr = req.prevSection.has_value() ? &(*req.prevSection) : nullptr;
    uint8_t leadCh = req.seed.instruments.empty() ? 0 : req.seed.instruments[0].channel;

    // 1. Always compute DNA-based lead foundation (guarantees zero silence & serves as DNA reference)
    std::vector<MidiNote> dnaLead = MusicalDnaEngine::deriveLeadSectionFromDna(
        registry_, req.dna, req.seed, prevPtr, 0, req.numBars, ppq, leadCh, localId, localRng, req.creativity);

    // 2. Query MIDI Llama when enabled & loaded, then validate/blend with the 25-Note DNA layer!
    std::vector<MidiNote> finalLead = dnaLead;
    if (req.useLocalLlm && ai_ && ai_->isModelLoaded()) {
        std::vector<MidiNote> llmLead;
        std::string llmErr;
        if (queryMidiLlamaForLead(req, llmLead, llmErr)) {
            res.dnaAlignmentScore = MusicalDnaEngine::validateAndBlendLlmLead(
                registry_, req.dna, req.seed, prevPtr, llmLead, dnaLead,
                0, totalTicks, leadCh, localId, req.creativity);
            finalLead = std::move(llmLead);
            res.usedLocalLlm = true;
        } else if (!llmErr.empty()) {
            res.error = llmErr;
        }
    }

    // Extract lead phrase tail & ending pitch for seamless next-section continuity
    if (!finalLead.empty()) {
        res.lastLeadPitch = finalLead.back().pitch;
        size_t tailStart = (finalLead.size() > 12) ? (finalLead.size() - 12) : 0;
        res.tailMelodyNotes.assign(finalLead.begin() + static_cast<std::ptrdiff_t>(tailStart), finalLead.end());
    }

    // 3. Build Lead track + all Supporting Musician tracks (strictly distinct complementary roles!)
    uint8_t lastBass = prevPtr ? prevPtr->lastBassPitch : 43;
    for (size_t i = 0; i < req.seed.instruments.size(); ++i) {
        const auto& slot = req.seed.instruments[i];
        MidiTrack tr;
        tr.name = slot.name + " [" + roleName(slot.role) + "]";
        tr.channel = slot.channel;
        tr.program = slot.gmProgram;
        tr.engine = slot.engine;
        tr.volume = slot.volume;
        tr.pan = slot.pan;

        if (i == 0 && !slot.isDrums) {
            tr.notes = finalLead;
            // If solo 1-instrument keyboard jam, add gentle left-hand accompaniment automatically
            if (req.seed.instruments.size() == 1 && registry_.instruments.byId(slot.instrumentId).isChordal) {
                LiveInstrumentAssignment lhSlot = slot;
                lhSlot.role = InstrumentRole::SupportArpeggio;
                auto lhNotes = generateSupportTrackNotes(registry_, req.seed, lhSlot, finalLead,
                                                         0, req.numBars, ppq, localId, localRng, req.creativity, lastBass);
                for (auto& n : lhNotes) {
                    if (n.pitch >= 58) n.pitch -= 12;
                    n.velocity = static_cast<uint8_t>(std::max(38, static_cast<int>(n.velocity) - 14));
                    tr.notes.push_back(n);
                }
                sanitizeTrackNotes(tr.notes, 0, totalTicks, false);
            }
        } else {
            tr.notes = generateSupportTrackNotes(registry_, req.seed, slot, finalLead,
                                                 0, req.numBars, ppq, localId, localRng, req.creativity, lastBass);
        }
        res.sectionTracks.push_back(std::move(tr));
    }

    res.lastBassPitch = lastBass;
    res.generationMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return res;
}

// ============================================================================
// TIMELINE SPLICING, PRUNING (30-MIN MEMORY STABILITY) & SMOOTH TRANSITIONS
// ============================================================================

void LiveHelper::appendSectionToLiveSongLocked(const SectionBuildResult& res,
                                               uint64_t actualStartTick,
                                               bool isEmergencyBridge) {
    const uint64_t barTicks = static_cast<uint64_t>(liveSong_.ppq) * std::max<uint8_t>(2, res.seed.timeSigNum);
    const uint64_t sectionTicks = static_cast<uint64_t>(std::max(1, res.numBars)) * barTicks;
    const uint64_t actualEndTick = actualStartTick + sectionTicks;

    // Record smooth tempo event if BPM shifted
    if (liveSong_.tempoMap.empty() ||
        std::abs(liveSong_.tempoMap.back().bpm() - res.seed.tempoBpm) > 0.25) {
        if (!liveSong_.tempoMap.empty() && liveSong_.tempoMap.back().tick == actualStartTick) {
            liveSong_.tempoMap.back().microsecondsPerQuarter = TempoEvent::bpmToUspq(res.seed.tempoBpm);
        } else {
            liveSong_.tempoMap.push_back({actualStartTick, TempoEvent::bpmToUspq(res.seed.tempoBpm)});
        }
    }

    // Splice each instrument onto its fixed (channel, engine) track slot with clean boundary ProgramChange & CC resets
    for (size_t i = 0; i < res.sectionTracks.size() && i < res.seed.instruments.size(); ++i) {
        const auto& slot = res.seed.instruments[i];
        const auto& src = res.sectionTracks[i];
        int trIdx = findOrCreateTrackLocked(slot);
        auto& dst = liveSong_.tracks[static_cast<size_t>(trIdx)];
        dst.name = slot.name + " [" + roleName(slot.role) + "]";
        if (actualStartTick == 0) {
            dst.program = slot.gmProgram;
            dst.volume = slot.volume;
            dst.pan = slot.pan;
        }

        // Emit clean Program Change + Sustain Reset + Volume + Pan right on sectionStartTick
        if (!slot.isDrums) {
            dst.programs.push_back({actualStartTick, slot.channel, slot.gmProgram});
            dst.controls.push_back({actualStartTick, slot.channel, 64, 0}); // release sustain pedal cleanly
        }
        uint8_t volByte = static_cast<uint8_t>(std::clamp(slot.volume * 127.0f, 36.0f, 127.0f));
        uint8_t panByte = static_cast<uint8_t>(std::clamp(64.0f + slot.pan * 63.0f, 0.0f, 127.0f));
        dst.controls.push_back({actualStartTick, slot.channel, 7, volByte});
        dst.controls.push_back({actualStartTick, slot.channel, 10, panByte});

        for (auto n : src.notes) {
            n.id = liveSong_.allocateNoteId();
            n.startTick += actualStartTick;
            n.channel = slot.channel;
            if (n.endTick() >= actualEndTick - 10) {
                n.durationTicks = (actualEndTick - 12 > n.startTick) ? (actualEndTick - 12 - n.startTick) : 40;
            }
            dst.notes.push_back(n);
        }
        std::sort(dst.notes.begin(), dst.notes.end(), [](const MidiNote& a, const MidiNote& b) {
            return a.startTick != b.startTick ? a.startTick < b.startTick : a.pitch < b.pitch;
        });
    }

    double startSec = liveSong_.tickToSeconds(actualStartTick);
    double endSec = liveSong_.tickToSeconds(actualEndTick);

    std::string secLabel = (res.isEvolution ? "Evo #" + std::to_string(res.evolutionIndex) : "Cont")
                         + ": " + res.seed.genre + " (" + res.seed.mood + ")";
    liveSong_.sections.push_back({secLabel, actualStartTick, actualEndTick});
    if (liveSong_.sections.size() > 64) {
        liveSong_.sections.erase(liveSong_.sections.begin(),
                                 liveSong_.sections.begin() + static_cast<std::ptrdiff_t>(liveSong_.sections.size() - 64));
    }

    bufferedEndTick_ = actualEndTick;
    bufferedEndSec_ = endSec;
    liveSong_.title = "Live AI Jam — " + res.seed.genre + " (" + MusicTheory::pitchClassName(res.seed.keyRootPc) + " " + res.seed.scale + ")";

    // Update musical memory (bounded to 32 sections -> flat RAM forever)
    SectionMemoryEntry memEntry;
    memEntry.sectionIndex = res.sectionIndex;
    memEntry.evolutionIndex = res.evolutionIndex;
    memEntry.startTick = actualStartTick;
    memEntry.endTick = actualEndTick;
    memEntry.startSec = startSec;
    memEntry.endSec = endSec;
    memEntry.seed = res.seed;
    memEntry.prompt = res.prompt;
    memEntry.dnaTransform = res.seed.dnaTransform;
    memEntry.tailMelodyNotes = res.tailMelodyNotes;
    memEntry.lastLeadPitch = res.lastLeadPitch;
    memEntry.lastBassPitch = res.lastBassPitch;
    memEntry.usedLocalLlm = res.usedLocalLlm;
    memEntry.wasEmergencyBridge = isEmergencyBridge;
    memEntry.generationMs = res.generationMs;
    memory_.recordSection(std::move(memEntry));

    currentSeed_ = res.seed;
    activePrompt_ = res.prompt;
    lastInferenceMs_ = res.generationMs;
    lastDnaAlignmentScore_ = res.dnaAlignmentScore;
    lastUsedLocalLlm_ = res.usedLocalLlm;
    if (!res.error.empty()) lastError_ = res.error;
}

void LiveHelper::pruneOldSongHistoryLocked(uint64_t currentPlayheadTick) {
    // Keep ~45 seconds behind playhead so UI piano roll looks full while RAM stays strictly bounded for hours!
    double curSec = liveSong_.tickToSeconds(currentPlayheadTick);
    if (curSec <= retainHistorySec_ + 8.0) return;
    uint64_t pruneBeforeTick = liveSong_.secondsToTick(curSec - retainHistorySec_);

    for (auto& tr : liveSong_.tracks) {
        tr.notes.erase(std::remove_if(tr.notes.begin(), tr.notes.end(),
                                      [pruneBeforeTick](const MidiNote& n) { return n.endTick() < pruneBeforeTick; }),
                       tr.notes.end());
        tr.programs.erase(std::remove_if(tr.programs.begin(), tr.programs.end(),
                                         [pruneBeforeTick](const ProgramEvent& e) { return e.tick < pruneBeforeTick; }),
                          tr.programs.end());
        tr.controls.erase(std::remove_if(tr.controls.begin(), tr.controls.end(),
                                         [pruneBeforeTick](const ControlEvent& e) { return e.tick < pruneBeforeTick; }),
                          tr.controls.end());
        tr.pitchBends.erase(std::remove_if(tr.pitchBends.begin(), tr.pitchBends.end(),
                                           [pruneBeforeTick](const PitchBendEvent& e) { return e.tick < pruneBeforeTick; }),
                            tr.pitchBends.end());
    }
}

void LiveHelper::trimFutureBufferLocked(uint64_t cutTick) {
    // Safely removes ONLY unplayed future notes beyond cutTick (clamping any spanning notes cleanly before cutTick)
    for (auto& tr : liveSong_.tracks) {
        tr.notes.erase(std::remove_if(tr.notes.begin(), tr.notes.end(),
                                      [cutTick](const MidiNote& n) { return n.startTick >= cutTick; }),
                       tr.notes.end());
        for (auto& n : tr.notes) {
            if (n.endTick() >= cutTick - 10) {
                n.durationTicks = (cutTick - 12 > n.startTick) ? (cutTick - 12 - n.startTick) : 40;
            }
        }
        tr.programs.erase(std::remove_if(tr.programs.begin(), tr.programs.end(),
                                         [cutTick](const ProgramEvent& e) { return e.tick >= cutTick; }),
                          tr.programs.end());
        tr.controls.erase(std::remove_if(tr.controls.begin(), tr.controls.end(),
                                         [cutTick](const ControlEvent& e) { return e.tick >= cutTick; }),
                          tr.controls.end());
    }
    bufferedEndTick_ = cutTick;
    bufferedEndSec_ = liveSong_.tickToSeconds(cutTick);
}

// ============================================================================
// BACKGROUND THREADS: INFERENCE WORKER + NON-BLOCKING CONDUCTOR SUPERVISOR
// ============================================================================

void LiveHelper::inferenceLoop() {
    while (!stopThreads_.load(std::memory_order_acquire)) {
        SectionBuildRequest job;
        {
            std::unique_lock<std::mutex> lk(inferMtx_);
            inferCv_.wait(lk, [&]() {
                return stopThreads_.load(std::memory_order_acquire) || inferHasJob_;
            });
            if (stopThreads_.load(std::memory_order_acquire)) break;
            job = std::move(pendingJob_);
            inferHasJob_ = false;
            inferBusy_ = true;
            inferStartTime_ = std::chrono::steady_clock::now();
        }

        SectionBuildResult result = synthesizeSectionWorker(job);

        if (stopThreads_.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(inferMtx_);
            inferBusy_ = false;
            break;
        }
        {
            std::lock_guard<std::mutex> lk(inferMtx_);
            completedResult_ = std::move(result);
            inferHasResult_ = true;
            inferBusy_ = false;
        }
        conductorCv_.notify_one();
    }
}

void LiveHelper::conductorLoop() {
    while (!stopThreads_.load(std::memory_order_acquire)) {
        {
            std::unique_lock<std::mutex> lk(conductorCvMtx_);
            conductorCv_.wait_for(lk, std::chrono::milliseconds(100), [&]() {
                return stopThreads_.load(std::memory_order_acquire);
            });
        }
        if (stopThreads_.load(std::memory_order_acquire)) break;

        // 1. Check inference worker status (NEVER nest inferMtx_ inside stateMtx_)
        bool hasCompleted = false;
        bool isWorkerBusy = false;
        double workerElapsedSec = 0.0;
        SectionBuildResult readyResult;
        {
            std::lock_guard<std::mutex> ilk(inferMtx_);
            if (inferHasResult_) {
                readyResult = std::move(completedResult_);
                inferHasResult_ = false;
                hasCompleted = true;
            }
            isWorkerBusy = inferBusy_ || inferHasJob_;
            if (inferBusy_) {
                workerElapsedSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - inferStartTime_).count();
            }
        }

        // 2. Check timeout watchdog on slow MIDI Llama inference (TEST F safety)
        double maxTimeout = 20.0;
        {
            std::lock_guard<std::mutex> lk(stateMtx_);
            maxTimeout = maxInferenceTimeoutSec_;
        }
        if (isWorkerBusy && workerElapsedSec > maxTimeout && ai_) {
            ai_->cancelGeneration();
            std::lock_guard<std::mutex> lk(stateMtx_);
            inferenceTimeouts_++;
            lastError_ = "MIDI Llama inference exceeded " + std::to_string(static_cast<int>(maxTimeout)) + "s timeout — buffered playback maintained.";
        }

        bool needPublish = false;
        bool notifyEvo = false;
        MidiSong songToPublish;
        LiveJamStatus statusToPublish;
        std::optional<SectionBuildRequest> nextJobToDispatch;

        {
            std::lock_guard<std::mutex> lk(stateMtx_);
            if (playbackState_ != JamPlaybackState::Playing || !sequencer_) continue;

            const double curSec = sequencer_->currentSeconds();
            const uint64_t curTick = sequencer_->currentTick();

            // A. Splice completed background section cleanly at bufferedEndTick_
            if (hasCompleted) {
                // If user changed prompt mid-jam, splice promptly at the next safe bar boundary (+2 bars ahead)
                if (promptChangedPending_) {
                    uint64_t barTicks = static_cast<uint64_t>(liveSong_.ppq) * std::max<uint8_t>(2, currentSeed_.timeSigNum);
                    uint64_t safeCut = ((curTick + barTicks * 2) / barTicks) * barTicks;
                    if (safeCut > curTick + barTicks && safeCut < bufferedEndTick_) {
                        trimFutureBufferLocked(safeCut);
                    }
                    promptChangedPending_ = false;
                }
                appendSectionToLiveSongLocked(readyResult, bufferedEndTick_, false);
                if (readyResult.isEvolution) {
                    evolutionCount_ = readyResult.evolutionIndex;
                    nextEvolutionAtSec_ = std::max(curSec + evolutionIntervalSec_ * 0.5,
                                                   readyResult.seed.evolutionIndex * evolutionIntervalSec_ + evolutionIntervalSec_);
                    statusMessage_ = (operatingMode_ == JamOperatingMode::Autonomous ? "[EVO #" : "[PROMPT EVO #") +
                                     std::to_string(evolutionCount_) + "] " + readyResult.seed.summaryLine();
                    notifyEvo = true;
                }
                pruneOldSongHistoryLocked(curTick);
                songToPublish = liveSong_;
                statusToPublish = buildStatusLocked();
                needPublish = true;
            }

            // B. Emergency buffer protection (TEST F): if inference is slow & buffer runs low, append a seamless <1ms DNA bridge!
            double bufferedAhead = bufferedEndSec_ - curSec;
            if (isWorkerBusy && bufferedAhead < emergencyMarginSec_) {
                SectionBuildRequest bridgeReq;
                bridgeReq.sectionIndex = nextSectionIndex_++;
                bridgeReq.evolutionIndex = evolutionCount_;
                bridgeReq.isEvolution = false;
                bridgeReq.startTick = bufferedEndTick_;
                bridgeReq.numBars = 4; // 4-bar seamless continuity bridge
                bridgeReq.seed = currentSeed_;
                bridgeReq.seed.dnaTransform = DnaTransformType::CallAndResponse;
                bridgeReq.dna = currentDna_;
                if (const auto* last = memory_.latestSection()) bridgeReq.prevSection = *last;
                bridgeReq.prompt = activePrompt_;
                bridgeReq.creativity = creativity_;
                bridgeReq.useLocalLlm = false; // instant deterministic continuity bridge
                bridgeReq.rngSeed = conductorRng_();

                SectionBuildResult bridgeRes = synthesizeSectionWorker(bridgeReq);
                appendSectionToLiveSongLocked(bridgeRes, bufferedEndTick_, true);
                emergencyBridgesUsed_++;
                pruneOldSongHistoryLocked(curTick);
                songToPublish = liveSong_;
                statusToPublish = buildStatusLocked();
                needPublish = true;
                bufferedAhead = bufferedEndSec_ - curSec;
            }

            // C. Schedule next background section whenever lookahead buffer is below target (or user triggered prompt/evolution)
            bool userTriggeredUpdate = forceEvolveRequested_ || !pendingPromptQueue_.empty();
            if (!isWorkerBusy && (bufferedAhead < lookaheadTargetSec_ || userTriggeredUpdate)) {
                bool isEvolution = forceEvolveRequested_ || (bufferedEndSec_ + 2.0 >= nextEvolutionAtSec_);
                bool hasNewUserPrompt = !pendingPromptQueue_.empty();
                std::string activeUserText = userPrompt_;
                if (hasNewUserPrompt) {
                    activeUserText = pendingPromptQueue_.back();
                    pendingPromptQueue_.clear();
                    isEvolution = true;
                }
                forceEvolveRequested_ = false;

                MusicalSeed nextSeed = currentSeed_;
                if (hasNewUserPrompt && operatingMode_ == JamOperatingMode::UserPrompt) {
                    // Smoothly adopt user's new live prompt while maintaining key/tempo continuity where unpinned!
                    nextSeed = MegaSeedGenerator::generateInitialSeed(
                        registry_, activeUserText, JamOperatingMode::UserPrompt, overrides_, creativity_, memory_, conductorRng_);
                    nextSeed.evolutionIndex = evolutionCount_ + 1;
                    // Blend tempo smoothly if user didn't explicitly pin BPM
                    if (parseBpmFromText(activeUserText) <= 0.0 && overrides_.forcedBpm <= 0.0) {
                        nextSeed.tempoBpm = std::clamp(0.55 * currentSeed_.tempoBpm + 0.45 * nextSeed.tempoBpm, 56.0, 192.0);
                    }
                } else if (isEvolution) {
                    // 30-SECOND AUTONOMOUS MUSICAL EVOLUTION!
                    nextSeed = MegaSeedGenerator::evolveSeed(
                        registry_, currentSeed_, activeUserText, operatingMode_, overrides_, creativity_, memory_, conductorRng_);
                } else {
                    // Within-chapter continuation: keep current instruments/style, evolve motif transform & groove phrasing
                    static constexpr DnaTransformType kContTransforms[6] = {
                        DnaTransformType::MelodicVariation, DnaTransformType::CallAndResponse,
                        DnaTransformType::RhythmicVariation, DnaTransformType::Extension,
                        DnaTransformType::Transposition, DnaTransformType::Inversion
                    };
                    nextSeed.rngSeed = conductorRng_();
                    nextSeed.dnaTransform = kContTransforms[nextSectionIndex_ % 6];
                }

                for (size_t i = 0; i < nextSeed.instruments.size(); ++i) {
                    auto& inst = nextSeed.instruments[i];
                    inst.channel = channelForSlot(inst.role, inst.engine, static_cast<int>(i), inst.isDrums);
                }

                const auto* prevMem = memory_.latestSection();
                std::string nextPrompt = isEvolution
                    ? MegaPromptGenerator::buildPrompt(registry_, nextSeed, currentDna_, prevMem, activeUserText, operatingMode_, memory_, conductorRng_)
                    : activePrompt_;

                double secPerBar = (60.0 / nextSeed.tempoBpm) * nextSeed.timeSigNum;
                int bars = 8;
                if (!isEvolution && nextEvolutionAtSec_ > bufferedEndSec_) {
                    // Align phrase length cleanly to land right on the 30-second evolution mark!
                    double remToEvo = nextEvolutionAtSec_ - bufferedEndSec_;
                    bars = std::clamp(static_cast<int>(std::round(remToEvo / std::max(0.5, secPerBar))), 4, 8);
                } else {
                    bars = std::clamp(static_cast<int>(std::round(std::min(18.0, evolutionIntervalSec_ * 0.6) / std::max(0.5, secPerBar))), 4, 8);
                }

                SectionBuildRequest job;
                job.sectionIndex = nextSectionIndex_++;
                job.evolutionIndex = isEvolution ? (evolutionCount_ + 1) : evolutionCount_;
                job.isEvolution = isEvolution;
                job.startTick = bufferedEndTick_;
                job.numBars = bars;
                job.seed = std::move(nextSeed);
                job.dna = currentDna_;
                if (prevMem) job.prevSection = *prevMem;
                job.prompt = std::move(nextPrompt);
                job.creativity = creativity_;
                job.useLocalLlm = useLocalLlm_;
                job.rngSeed = conductorRng_();
                nextJobToDispatch = std::move(job);
            }
        }

        if (needPublish) {
            publishSnapshot(songToPublish, notifyEvo, statusToPublish);
        }

        if (nextJobToDispatch.has_value()) {
            {
                std::lock_guard<std::mutex> ilk(inferMtx_);
                if (!inferBusy_ && !inferHasJob_) {
                    pendingJob_ = std::move(*nextJobToDispatch);
                    inferHasJob_ = true;
                }
            }
            inferCv_.notify_one();
        }
    }
}

// ============================================================================
// BUILT-IN SELF-VALIDATION SUITE (TESTS A-H FROM SPECIFICATION)
// ============================================================================

bool LiveHelper::RunSelfValidationTests(std::string& outReport) {
    std::ostringstream log;
    bool allPassed = true;
    auto check = [&](const char* name, bool cond, const std::string& detail) {
        log << (cond ? "[PASS] " : "[FAIL] ") << name << " — " << detail << "\n";
        if (!cond) allPassed = false;
    };

    // Database size verification
    size_t dbEntries = registry_.totalEntryCount();
    check("Database Volume", dbEntries >= 400, "Total musical vocabulary entries = " + std::to_string(dbEntries));

    // TEST A & H: User Prompt Mode + 25-Note Musical DNA + Two Distinct Instrument Roles
    MidiSequencer testSeq;
    LiveHelper helper(nullptr, &testSeq, nullptr);
    helper.SetUseLocalLlm(false);
    helper.SetEvolutionInterval(6.0);
    helper.SetLivePrompt("Smooth late-night jazz fusion in D Dorian with jazz guitar and upright bass");
    bool startedA = helper.StartLiveJam();
    auto dna = helper.GetMusicalDna25();
    auto insts = helper.GetCurrentInstruments();
    auto songA = helper.GetLiveSongSnapshot();
    check("TEST A (User Prompt Start)", startedA && helper.GetCurrentJamStatus().operatingMode == JamOperatingMode::UserPrompt,
          "Prompt=" + helper.GetCurrentMusicalPrompt().substr(0, 72) + "...");
    check("TEST H (25-Note Musical DNA)", dna.initialized && dna.notes.size() == 25 && dna.totalMotifTicks > 0,
          dna.toCompactMusicalSummary());
    bool distinctRoles = (insts.size() == 2 && insts[0].role == InstrumentRole::Lead &&
                          insts[1].role != InstrumentRole::Lead && insts[0].instrumentId != insts[1].instrumentId);
    check("TEST G (Two-Instrument Distinct Roles)", distinctRoles && songA.tracks.size() >= 2,
          insts.size() >= 2 ? (insts[0].name + " [" + roleName(insts[0].role) + "] + " + insts[1].name + " [" + roleName(insts[1].role) + "]") : "missing");

    // TEST C: Clear Prompt mid-playback -> continues autonomously without stopping
    helper.ClearLivePrompt();
    auto stAfterClear = helper.GetCurrentJamStatus();
    check("TEST C (Clear Prompt Continues Autonomously)",
          stAfterClear.playbackState == JamPlaybackState::Playing &&
          stAfterClear.operatingMode == JamOperatingMode::Autonomous && testSeq.isPlaying(),
          "State=Playing, Mode=Autonomous");

    // TEST D: Forced evolution without stopping playback
    uint32_t evoBefore = stAfterClear.evolutionCount;
    helper.ForceEvolveNow();
    for (int i = 0; i < 20; ++i) {
        testSeq.advanceAudio(0.05, [](const ScheduledEvent&) {}, []() {});
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        if (helper.GetCurrentJamStatus().evolutionCount > evoBefore) break;
    }
    auto stAfterEvo = helper.GetCurrentJamStatus();
    check("TEST D (Seamless Evolution)",
          stAfterEvo.evolutionCount > evoBefore && testSeq.isPlaying(),
          "Evolution count " + std::to_string(evoBefore) + " -> " + std::to_string(stAfterEvo.evolutionCount));
    helper.StopLiveJam();

    // TEST B: Autonomous Mode with NO prompt
    helper.ClearLivePrompt();
    bool startedB = helper.StartLiveJam();
    check("TEST B (Autonomous Start with Empty Prompt)",
          startedB && helper.GetCurrentJamStatus().operatingMode == JamOperatingMode::Autonomous,
          helper.GetCurrentSeed().summaryLine());
    helper.StopLiveJam();

    // TEST E: 60 simulated 30-second evolutions (= 30 minutes!) — verify anti-repetition & bounded memory
    std::mt19937_64 simRng(123456789ULL);
    MusicalMemory simMem;
    MegaSeedGenerator::UserOverrides simOv;
    CreativityConfig simCfg = CreativityConfig::Balanced();
    MusicalSeed s = MegaSeedGenerator::generateInitialSeed(registry_, "", JamOperatingMode::Autonomous, simOv, simCfg, simMem, simRng);
    MusicalDna25 simDna = MusicalDnaEngine::generateInitialDna25(registry_, s, simRng);
    std::unordered_set<uint64_t> uniquePrompts;
    for (int e = 0; e < 60; ++e) {
        std::string p = MegaPromptGenerator::buildPrompt(registry_, s, simDna, simMem.latestSection(), "", JamOperatingMode::Autonomous, simMem, simRng);
        uniquePrompts.insert(MegaPromptGenerator::hashPrompt(p));
        SectionMemoryEntry me;
        me.sectionIndex = static_cast<uint32_t>(e);
        me.evolutionIndex = static_cast<uint32_t>(e);
        me.seed = s;
        me.prompt = p;
        simMem.recordSection(std::move(me));
        s = MegaSeedGenerator::evolveSeed(registry_, s, "", JamOperatingMode::Autonomous, simOv, simCfg, simMem, simRng);
    }
    check("TEST E (30-Min / 60-Evolution Diversity & Bounded Memory)",
          uniquePrompts.size() >= 55 && simMem.sections().size() <= 32,
          "Unique prompts=" + std::to_string(uniquePrompts.size()) + "/60, retained memory entries=" + std::to_string(simMem.sections().size()));

    outReport = log.str();
    return allPassed;
}

} // namespace studio 
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace studio {

enum class SynthEngineType : uint8_t {
    FluidSynth = 0,
    AdLibOPL   = 1,
    CustomSynth = 2
};

struct MidiNote {
    uint64_t id = 0;
    uint64_t startTick = 0;
    uint64_t durationTicks = 480;
    uint8_t  channel = 0;
    uint8_t  pitch = 60;      // 0..127
    uint8_t  velocity = 100;  // 1..127
    bool     selected = false;

    uint64_t endTick() const { return startTick + durationTicks; }
};

struct ControlEvent {
    uint64_t tick = 0;
    uint8_t  channel = 0;
    uint8_t  controller = 64; // e.g., 64 = sustain, 7 = volume, 10 = pan, 1 = mod
    uint8_t  value = 0;
};

struct ProgramEvent {
    uint64_t tick = 0;
    uint8_t  channel = 0;
    uint8_t  program = 0; // 0..127
};

struct PitchBendEvent {
    uint64_t tick = 0;
    uint8_t  channel = 0;
    int16_t  value = 0; // -8192..+8191
};

struct TempoEvent {
    uint64_t tick = 0;
    uint32_t microsecondsPerQuarter = 500000; // 120 BPM
    double bpm() const { return 60000000.0 / static_cast<double>(microsecondsPerQuarter); }
    static uint32_t bpmToUspq(double bpm) {
        bpm = std::clamp(bpm, 20.0, 320.0);
        return static_cast<uint32_t>(std::llround(60000000.0 / bpm));
    }
};

struct TimeSigEvent {
    uint64_t tick = 0;
    uint8_t  numerator = 4;
    uint8_t  denominator = 4; // actual denominator (2,4,8,16)
};

struct KeySigEvent {
    uint64_t tick = 0;
    int8_t   sharpsFlats = 0; // -7..+7
    bool     isMinor = false;
};

struct MidiTrack {
    std::string name = "Track";
    uint8_t channel = 0;
    uint8_t program = 0; // 0..127 GM program
    SynthEngineType engine = SynthEngineType::FluidSynth;
    std::string customPresetName;
    float volume = 1.0f;
    float pan = 0.0f; // -1..+1
    bool muted = false;
    bool solo = false;

    std::vector<MidiNote> notes;
    std::vector<ControlEvent> controls;
    std::vector<ProgramEvent> programs;
    std::vector<PitchBendEvent> pitchBends;
};

struct SongSection {
    std::string name; // Intro, Verse, Chorus, Bridge, Outro
    uint64_t startTick = 0;
    uint64_t endTick = 0;
};

struct MidiSong {
    std::string title = "Untitled Composition";
    std::string sourceFilePath;
    uint16_t ppq = 480; // ticks per quarter note
    std::vector<TempoEvent> tempoMap{{0, 500000}};
    std::vector<TimeSigEvent> timeSigs{{0, 4, 4}};
    std::vector<KeySigEvent> keySigs{{0, 0, false}};
    std::vector<SongSection> sections;
    std::vector<MidiTrack> tracks;
    uint64_t nextNoteId = 1;

    uint64_t allocateNoteId() { return nextNoteId++; }

    uint64_t totalTicks() const {
        uint64_t mx = static_cast<uint64_t>(ppq) * 4;
        for (const auto& t : tracks) {
            for (const auto& n : t.notes) mx = std::max(mx, n.endTick());
        }
        return mx;
    }

    double tickToSeconds(uint64_t targetTick) const {
        if (tempoMap.empty()) return (double)targetTick / (double)ppq * 0.5;
        double sec = 0.0;
        uint64_t prevTick = 0;
        uint32_t curUspq = tempoMap.front().microsecondsPerQuarter;
        for (const auto& te : tempoMap) {
            if (te.tick >= targetTick) break;
            if (te.tick > prevTick) {
                sec += (double)(te.tick - prevTick) / (double)ppq * (curUspq / 1e6);
                prevTick = te.tick;
            }
            curUspq = te.microsecondsPerQuarter;
        }
        if (targetTick > prevTick) {
            sec += (double)(targetTick - prevTick) / (double)ppq * (curUspq / 1e6);
        }
        return sec;
    }

    uint64_t secondsToTick(double targetSec) const {
        if (targetSec <= 0.0) return 0;
        if (tempoMap.empty()) return (uint64_t)std::llround(targetSec * 2.0 * ppq);
        double sec = 0.0;
        uint64_t prevTick = 0;
        uint32_t curUspq = tempoMap.front().microsecondsPerQuarter;
        for (size_t i = 0; i < tempoMap.size(); ++i) {
            uint64_t nextTick = (i + 1 < tempoMap.size()) ? tempoMap[i + 1].tick : UINT64_MAX;
            curUspq = tempoMap[i].microsecondsPerQuarter;
            double secPerTick = (curUspq / 1e6) / (double)ppq;
            if (nextTick == UINT64_MAX) {
                return prevTick + (uint64_t)std::llround((targetSec - sec) / secPerTick);
            }
            double segDur = (double)(nextTick - prevTick) * secPerTick;
            if (sec + segDur >= targetSec) {
                return prevTick + (uint64_t)std::llround((targetSec - sec) / secPerTick);
            }
            sec += segDur;
            prevTick = nextTick;
        }
        return prevTick;
    }

    double durationSeconds() const { return tickToSeconds(totalTicks()); }
    double initialBpm() const { return tempoMap.empty() ? 120.0 : tempoMap.front().bpm(); }
};

// Complete General MIDI 128 Program Names (0..127)
inline const std::array<const char*, 128>& gmInstrumentNames() {
    static const std::array<const char*, 128> kNames = {
        // 0-7 Piano
        "Acoustic Grand Piano", "Bright Acoustic Piano", "Electric Grand Piano", "Honky-Tonk Piano",
        "Electric Piano 1", "Electric Piano 2", "Harpsichord", "Clavinet",
        // 8-15 Chromatic Percussion
        "Celesta", "Glockenspiel", "Music Box", "Vibraphone",
        "Marimba", "Xylophone", "Tubular Bells", "Dulcimer",
        // 16-23 Organ
        "Drawbar Organ", "Percussive Organ", "Rock Organ", "Church Organ",
        "Reed Organ", "Accordion", "Harmonica", "Tango Accordion",
        // 24-31 Guitar
        "Acoustic Guitar (Nylon)", "Acoustic Guitar (Steel)", "Electric Guitar (Jazz)", "Electric Guitar (Clean)",
        "Electric Guitar (Muted)", "Overdriven Guitar", "Distortion Guitar", "Guitar Harmonics",
        // 32-39 Bass
        "Acoustic Bass", "Electric Bass (Finger)", "Electric Bass (Pick)", "Fretless Bass",
        "Slap Bass 1", "Slap Bass 2", "Synth Bass 1", "Synth Bass 2",
        // 40-47 Strings
        "Violin", "Viola", "Cello", "Contrabass",
        "Tremolo Strings", "Pizzicato Strings", "Orchestral Harp", "Timpani",
        // 48-55 Ensemble
        "String Ensemble 1", "String Ensemble 2", "Synth Strings 1", "Synth Strings 2",
        "Choir Aahs", "Voice Oohs", "Synth Voice", "Orchestra Hit",
        // 56-63 Brass
        "Trumpet", "Trombone", "Tuba", "Muted Trumpet",
        "French Horn", "Brass Section", "Synth Brass 1", "Synth Brass 2",
        // 64-71 Reed
        "Soprano Sax", "Alto Sax", "Tenor Sax", "Baritone Sax",
        "Oboe", "English Horn", "Bassoon", "Clarinet",
        // 72-79 Pipe
        "Piccolo", "Flute", "Recorder", "Pan Flute",
        "Blown Bottle", "Shakuhachi", "Whistle", "Ocarina",
        // 80-87 Synth Lead
        "Lead 1 (Square)", "Lead 2 (Sawtooth)", "Lead 3 (Calliope)", "Lead 4 (Chiff)",
        "Lead 5 (Charang)", "Lead 6 (Voice)", "Lead 7 (Fifths)", "Lead 8 (Bass + Lead)",
        // 88-95 Synth Pad
        "Pad 1 (New Age)", "Pad 2 (Warm)", "Pad 3 (Polysynth)", "Pad 4 (Choir)",
        "Pad 5 (Bowed)", "Pad 6 (Metallic)", "Pad 7 (Halo)", "Pad 8 (Sweep)",
        // 96-103 Synth Effects
        "FX 1 (Rain)", "FX 2 (Soundtrack)", "FX 3 (Crystal)", "FX 4 (Atmosphere)",
        "FX 5 (Brightness)", "FX 6 (Goblins)", "FX 7 (Echoes)", "FX 8 (Sci-Fi)",
        // 104-111 Ethnic
        "Sitar", "Banjo", "Shamisen", "Koto",
        "Kalimba", "Bagpipe", "Fiddle", "Shanai",
        // 112-119 Percussive
        "Tinkle Bell", "Agogo", "Steel Drums", "Woodblock",
        "Taiko Drum", "Melodic Tom", "Synth Drum", "Reverse Cymbal",
        // 120-127 Sound Effects
        "Guitar Fret Noise", "Breath Noise", "Seashore", "Bird Tweet",
        "Telephone Ring", "Helicopter", "Applause", "Gunshot"
    };
    return kNames;
}

inline const char* gmCategoryName(uint8_t program) {
    static const std::array<const char*, 16> kCats = {
        "Piano", "Chromatic Perc", "Organ", "Guitar", "Bass", "Strings",
        "Ensemble", "Brass", "Reed", "Pipe", "Synth Lead", "Synth Pad",
        "Synth FX", "Ethnic", "Percussive", "Sound FX"
    };
    return kCats[(program & 0x7F) / 8];
}

struct ChordMatch {
    std::string name;         // e.g. "Cmaj7", "Am/E"
    int rootPitchClass = 0;   // 0..11
    std::string quality;
    std::string inversion;
    std::vector<std::string> nextProgressions;
};

namespace MusicTheory {

inline std::string pitchClassName(int pc) {
    static const std::array<const char*, 12> kPC = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    return kPC[((pc % 12) + 12) % 12];
}

inline std::string noteNameWithOctave(uint8_t midiNote) {
    int octave = (static_cast<int>(midiNote) / 12) - 1;
    return pitchClassName(midiNote % 12) + std::to_string(octave);
}

inline double midiToFreq(uint8_t midiNote) {
    return 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
}

inline std::vector<int> scaleIntervals(const std::string& scaleName) {
    if (scaleName == "minor" || scaleName == "natural_minor") return {0, 2, 3, 5, 7, 8, 10};
    if (scaleName == "harmonic_minor") return {0, 2, 3, 5, 7, 8, 11};
    if (scaleName == "dorian") return {0, 2, 3, 5, 7, 9, 10};
    if (scaleName == "pentatonic_major") return {0, 2, 4, 7, 9};
    if (scaleName == "pentatonic_minor") return {0, 3, 5, 7, 10};
    if (scaleName == "japanese_hirajoshi") return {0, 2, 3, 7, 8};
    if (scaleName == "japanese_insen") return {0, 1, 5, 7, 10};
    return {0, 2, 4, 5, 7, 9, 11}; // major
}

inline bool isPitchInScale(uint8_t midiNote, int rootPc, const std::string& scaleName) {
    int rel = ((static_cast<int>(midiNote) % 12) - rootPc + 12) % 12;
    auto iv = scaleIntervals(scaleName);
    return std::find(iv.begin(), iv.end(), rel) != iv.end();
}

inline uint8_t snapPitchToScale(uint8_t midiNote, int rootPc, const std::string& scaleName) {
    if (isPitchInScale(midiNote, rootPc, scaleName)) return midiNote;
    for (int d = 1; d <= 6; ++d) {
        if (midiNote + d <= 127 && isPitchInScale(static_cast<uint8_t>(midiNote + d), rootPc, scaleName))
            return static_cast<uint8_t>(midiNote + d);
        if (midiNote >= d && isPitchInScale(static_cast<uint8_t>(midiNote - d), rootPc, scaleName))
            return static_cast<uint8_t>(midiNote - d);
    }
    return midiNote;
}

inline std::optional<ChordMatch> identifyChord(const std::vector<uint8_t>& pitches) {
    if (pitches.size() < 2) return std::nullopt;
    std::vector<uint8_t> sorted = pitches;
    std::sort(sorted.begin(), sorted.end());
    int bassPc = sorted.front() % 12;
    std::set<int> pcs;
    for (uint8_t p : sorted) pcs.insert(p % 12);
    if (pcs.size() < 2) return std::nullopt;

    struct Template { const char* suffix; std::vector<int> ivs; const char* quality; };
    static const std::vector<Template> kTemplates = {
        {"",      {0, 4, 7},     "Major"},
        {"m",     {0, 3, 7},     "Minor"},
        {"dim",   {0, 3, 6},     "Diminished"},
        {"aug",   {0, 4, 8},     "Augmented"},
        {"sus2",  {0, 2, 7},     "Sus2"},
        {"sus4",  {0, 5, 7},     "Sus4"},
        {"maj7",  {0, 4, 7, 11}, "Major 7th"},
        {"m7",    {0, 3, 7, 10}, "Minor 7th"},
        {"7",     {0, 4, 7, 10}, "Dominant 7th"},
        {"m7b5",  {0, 3, 6, 10}, "Half-Dim 7th"},
        {"add9",  {0, 2, 4, 7},  "Major Add9"},
        {"5",     {0, 7},        "Power Fifth"}
    };

    for (const auto& tmpl : kTemplates) {
        if (pcs.size() != tmpl.ivs.size()) continue;
        for (int root : pcs) {
            bool ok = true;
            for (int iv : tmpl.ivs) {
                if (!pcs.count((root + iv) % 12)) { ok = false; break; }
            }
            if (ok) {
                ChordMatch m;
                m.rootPitchClass = root;
                m.quality = tmpl.quality;
                std::string base = pitchClassName(root) + tmpl.suffix;
                if (bassPc == root) {
                    m.name = base;
                    m.inversion = "Root Position";
                } else {
                    m.name = base + "/" + pitchClassName(bassPc);
                    int bassRel = (bassPc - root + 12) % 12;
                    if (bassRel == 3 || bassRel == 4) m.inversion = "1st Inversion";
                    else if (bassRel == 7 || bassRel == 6 || bassRel == 8) m.inversion = "2nd Inversion";
                    else m.inversion = "3rd Inversion / Slash";
                }
                // Suggest musically compatible next chords
                std::string IV = pitchClassName((root + 5) % 12);
                std::string V  = pitchClassName((root + 7) % 12);
                std::string vi = pitchClassName((root + 9) % 12) + "m";
                std::string ii = pitchClassName((root + 2) % 12) + "m7";
                m.nextProgressions = {
                    base + " -> " + V + " -> " + vi + " -> " + IV,
                    base + " -> " + ii + " -> " + V + "7 -> " + base,
                    base + " -> " + IV + "maj7 -> " + V + " -> " + vi
                };
                return m;
            }
        }
    }
    return std::nullopt;
}

} // namespace MusicTheory
} // namespace studio
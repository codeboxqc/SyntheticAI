#pragma once
#include "ai/libinfer_engine.hpp"
#include "instruments/instrument_bank.hpp"
#include "midi/midi_types.hpp"
#include <string>
#include <vector>

namespace studio {

struct LiveJamPlan {
    std::string style = "Classical Allegro (Mozart / Beethoven)";
    double bpm = 132.0;
    int keyRootPc = 2; // D
    std::string scale = "major";
    std::string chordProgression = "I - V - vi - IV";
    std::string inst1Name = "Acoustic Grand Piano";
    uint8_t inst1Program = 0;
    bool inst1IsDrums = false;
    std::string inst2Name = "Orchestral Drums";
    uint8_t inst2Program = 0;
    bool inst2IsDrums = true;
    bool plannedByLlm = false;
};

struct CompositionRequest {
    std::string prompt = "Create an emotional anime piano soundtrack.";
    std::string genre = "Anime OST";
    std::string mood = "Emotional";
    double bpm = 112.0;
    int keyRootPc = 9; // A
    std::string scale = "minor";
    uint8_t timeSigNum = 4;
    uint8_t timeSigDen = 4;
    int durationBars = 16;
    int numInstruments = 3;
    std::vector<uint8_t> gmPrograms = {0, 48, 33}; // Piano, Strings, Finger Bass
    float melodyComplexity = 0.6f; // 0..1
    std::string chordProgression = "i - VI - III - VII";
    bool includeBassline = true;
    bool includeDrums = true;
    bool useIntro = true;
    bool useVerse = true;
    bool useChorus = true;
    bool useBridge = false;
    bool useOutro = true;
    std::string targetSectionOnly; // Non-empty -> regenerate only that section
};

struct MidiAnalysisReport {
    std::string detectedKey = "C major";
    int keyRootPc = 0;
    bool isMinor = false;
    double bpm = 120.0;
    std::string timeSignature = "4/4";
    std::vector<std::string> chordProgression;
    std::string mainMelodyTrack;
    std::string basslineTrack;
    std::vector<std::string> instrumentation;
    std::vector<std::string> sections;
    std::string inferredStyle;
    double noteDensityPerSec = 0.0;
    double syncopationRatio = 0.0;
    int totalNotes = 0;
    std::string summaryText;
};

struct MidiRepairSuggestion {
    int trackIdx = 0;
    uint64_t noteId = 0;
    uint64_t tick = 0;
    std::string issue;
    uint8_t suggestedPitch = 60;
    uint64_t suggestedStartTick = 0;
    uint64_t suggestedDuration = 240;
};

struct MidiComparisonReport {
    std::string songAName, songBName;
    double bpmDelta = 0.0;
    std::string keyCompare;
    double melodySimilarityPct = 0.0;
    double rhythmSimilarityPct = 0.0;
    double chordOverlapPct = 0.0;
    std::vector<std::string> instrumentationDiffs;
    std::string summary;
};

class AiComposer {
public:
    // Factual event-level MIDI analyzer (never guesses from filename!)
    static MidiAnalysisReport analyzeMidiSong(const MidiSong& song);

    // Structured AI composition (uses loaded GGUF via libinfer; falls back transparently to Theory Engine if unloaded)
    static bool composeSong(LibInferEngine& ai, const CompositionRequest& req,
                            MidiSong& outSong, std::string& statusMsg, bool& usedLocalLlm);

    // Autonomous AI Live Jam Director: infers style, BPM, key, scale, and 2 instruments from prompt alone
    static LiveJamPlan planLiveJamFromPrompt(LibInferEngine& ai, const std::string& prompt, bool allowLlm);

    // Live 2-instrument continuous improvisation phrase generator (Menu 12: Live AI Jam)
    static bool composeLiveJamDuoPhrase(LibInferEngine& ai, const LiveJamPlan& plan,
                                        const std::string& prompt, float soloComplexity,
                                        uint32_t phraseIndex, bool useLocalLlm,
                                        MidiSong& outPhrase, std::string& statusMsg,
                                        int barsOverride = 8);

    // Legacy Live continuous improvisation phrase generator (retained for compatibility)
    static bool composeLiveJamPhrase(LibInferEngine& ai, const CompositionRequest& req,
                                     uint32_t phraseIndex, bool useLocalLlm,
                                     MidiSong& outPhrase, std::string& statusMsg);

    // Regenerate a single named section without destroying the rest of the song
    static bool regenerateSection(LibInferEngine& ai, const CompositionRequest& req,
                                  const std::string& sectionName, MidiSong& song,
                                  std::string& statusMsg, bool& usedLocalLlm);

    // AI Orchestra Arranger: expands a single piano melody into Piano + Strings + Bass + Brass + Drums
    static bool arrangeOrchestra(LibInferEngine& ai, const MidiSong& melodySong,
                                 MidiSong& arrangedSong, std::string& statusMsg);

    // AI MIDI Chat & Transformation Assistant
    static std::string chatAboutMidi(LibInferEngine& ai, const MidiSong& song,
                                     const std::string& userQuestion,
                                     MidiSong* optionalTransformedSong, bool& didTransform);

    // AI Music Repair: inspects dissonances, timing glitches & short/overlapping notes without auto-mutating
    static std::vector<MidiRepairSuggestion> analyzeForRepairs(const MidiSong& song);
    static void applyRepair(MidiSong& song, const MidiRepairSuggestion& sug);

    // Compare two MIDI files objectively
    static MidiComparisonReport compareSongs(const MidiSong& a, const MidiSong& b);

    // Custom AI Instrument Creator -> real valid OplPatch AND CustomSynthPreset parameters
    static bool designInstrument(LibInferEngine& ai, const std::string& prompt,
                                 OplPatch& outOpl, CustomSynthPreset& outSynth,
                                 std::string& statusMsg, bool& usedLocalLlm);

    // Strict JSON->MIDI parser & music-theory validator (public for automated testing)
    static bool parseStructuredSongJson(const std::string& rawText, const CompositionRequest& req,
                                        MidiSong& outSong, std::string& err);
};

} // namespace studio
#pragma once
#include "ai/libinfer_engine.hpp"
#include "instruments/instrument_bank.hpp"
#include "midi/midi_types.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace studio {

struct LiveJamInstrumentSlot {
    std::string name = "Acoustic Grand Piano";
    std::string role = "Lead";
    uint8_t program = 0;
    uint8_t channel = 0;
    bool isDrums = false;
    SynthEngineType engine = SynthEngineType::FluidSynth;
};

struct LiveJamPlan {
    std::string style = "Classical Allegro (Mozart / Beethoven)";
    double bpm = 126.0;
    int keyRootPc = 2; // D
    std::string scale = "major";
    std::string chordProgression = "I - V - vi - IV";
    std::vector<LiveJamInstrumentSlot> instruments;
    int requestedCount = 0; // >0 when user explicitly asked for N instruments
    bool plannedByLlm = false;

    // Legacy convenience helpers
    std::string summaryInstruments() const;
    bool hasDrums() const;
};

struct CompositionRequest {
    std::string prompt = "Create an emotional anime piano";
    std::string genre = "Anime OST";
    std::string mood = "Emotional";
    double bpm = 104.0;
    int keyRootPc = 9; // A
    std::string scale = "minor";
    uint8_t timeSigNum = 4;
    uint8_t timeSigDen = 4;
    int durationBars = 20;
    int numInstruments = 3;
    std::vector<uint8_t> gmPrograms = {0, 48, 33};
    std::vector<SynthEngineType> trackEngines;
    float melodyComplexity = 0.65f; // 0..1
    std::string chordProgression = "i - VI - III - VII";
    int grooveStyle = 0;            // 0..7 distinct accompaniment/rhythmic feel styles
    uint32_t variationSeed = 0;     // Fresh non-repeating seed per generation
    bool includeBassline = true;
    bool includeDrums = true;
    bool useIntro = true;
    bool useVerse = true;
    bool useChorus = true;
    bool useBridge = false;
    bool useOutro = true;
    std::string targetSectionOnly;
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

    // Autonomous AI Composer Director: infers genre, mood, BPM, key, scale, length, chords & instruments from prompt alone,
    // guaranteeing every creation has a unique non-repeating musical style & arrangement!
    static CompositionRequest autoPlanCompositionFromPrompt(LibInferEngine& ai, const std::string& prompt, bool allowLlm = true);

    // Structured AI composition (uses loaded GGUF via libinfer; falls back transparently to Theory Engine if unloaded)
    static bool composeSong(LibInferEngine& ai, const CompositionRequest& req,
                            MidiSong& outSong, std::string& statusMsg, bool& usedLocalLlm);

    // One-call autonomous prompt -> full unique composition
    static bool composeAutonomousFromPrompt(LibInferEngine& ai, const std::string& prompt,
                                            CompositionRequest& outPlan, MidiSong& outSong,
                                            std::string& statusMsg, bool& usedLocalLlm);

    // AI MIDI Analyzer: Continue & perform a loaded song starting from its first N (e.g. 50 or 100) notes!
    static bool continueSongFromFirstNotes(LibInferEngine& ai, const MidiSong& sourceSong,
                                           int seedNoteCount, const std::string& instrumentPrompt,
                                           bool randomInstruments, MidiSong& outSong,
                                           std::string& statusMsg, bool& usedLocalLlm);

    // Autonomous AI Live Jam Director: enforces explicit instrument counts (2, 3, 5, 10, up to 15!) or decides autonomously
    static LiveJamPlan planLiveJamFromPrompt(LibInferEngine& ai, const std::string& prompt,
                                             bool allowLlm, int engineMode = 0);

    // Multi-instrument continuous Live AI Jam phrase generator (1..15 instruments across FluidSynth, AdLib OPL3 & Custom Synth)
    static bool composeLiveJamEnsemblePhrase(LibInferEngine& ai, const LiveJamPlan& plan,
                                             const std::string& prompt, float soloComplexity,
                                             uint32_t phraseIndex, bool useLocalLlm,
                                             MidiSong& outPhrase, std::string& statusMsg,
                                             int barsOverride = 8);

    // Backwards-compatible wrapper
    static bool composeLiveJamDuoPhrase(LibInferEngine& ai, const LiveJamPlan& plan,
                                        const std::string& prompt, float soloComplexity,
                                        uint32_t phraseIndex, bool useLocalLlm,
                                        MidiSong& outPhrase, std::string& statusMsg,
                                        int barsOverride = 8);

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

    // Custom AI Instrument Creator -> high-accuracy OplPatch AND CustomSynthPreset (never repeats same style!)
    static bool designInstrument(LibInferEngine& ai, const std::string& prompt,
                                 OplPatch& outOpl, CustomSynthPreset& outSynth,
                                 std::string& statusMsg, bool& usedLocalLlm);

    // Dice Button: AI invents a brand-new random playable instrument by itself (no prompt needed!)
    static bool designRandomInstrument(LibInferEngine& ai,
                                       OplPatch& outOpl, CustomSynthPreset& outSynth,
                                       std::string& outInventedConcept,
                                       std::string& statusMsg, bool& usedLocalLlm);

    // Strict JSON->MIDI parser & music-theory validator (public for automated testing)
    static bool parseStructuredSongJson(const std::string& rawText, const CompositionRequest& req,
                                        MidiSong& outSong, std::string& err);
};

} // namespace studio

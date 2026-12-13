#pragma once

#include "ai/libinfer_engine.hpp"
#include "composer/ai_composer.hpp"
#include "midi/midi_hardware.hpp"
#include "midi/midi_sequencer.hpp"
#include "midi/midi_types.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace studio {

// ============================================================================
// 1. CORE ENUMS & CONFIGURATION
// ============================================================================

enum class JamOperatingMode : uint8_t {
    UserPrompt = 0, // MODE A: follows user prompt & evolves every N seconds
    Autonomous = 1  // MODE B: fully autonomous exploration, never waits for user
};

enum class JamPlaybackState : uint8_t {
    Stopped = 0,
    Playing = 1,
    Paused  = 2
};

enum class InstrumentRole : uint8_t {
    Lead = 0,
    SupportBass,
    SupportChord,
    SupportArpeggio,
    SupportCounter,
    SupportPad,
    Percussion
};

enum class InstrumentFamily : uint8_t {
    Acoustic = 0,
    Electric,
    Synthesizer,
    Orchestral,
    World,
    Folk,
    Electronic,
    Experimental,
    Percussion
};

enum class DnaTransformType : uint8_t {
    Faithful = 0,
    MelodicVariation,
    RhythmicVariation,
    Transposition,
    Extension,
    Inversion,
    Retrograde,
    CallAndResponse,
    Fragmentation,
    ClimaxDevelopment,
    Recapitulation
};

struct CreativityConfig {
    float randomness              = 0.58f; // 0..1 overall stochastic exploration
    float creativity              = 0.65f; // 0..1 novel phrasing & timbral leaps
    float musicalComplexity       = 0.55f; // 0..1 rhythmic subdivision & harmonic density
    float harmonicExperimentation = 0.45f; // 0..1 modal interchange, extensions, chromaticism
    float rhythmicExperimentation = 0.48f; // 0..1 syncopation, polyrhythm, swing shift
    float instrumentDiversity     = 0.65f; // 0..1 willingness to rotate instruments at evolution
    float genreDiversity          = 0.50f; // 0..1 willingness to cross subgenres/genres
    float motifPreservation       = 0.72f; // 0..1 fidelity to the 25-Note Musical DNA
    float musicalContinuity       = 0.78f; // 0..1 key/tempo/voice-leading smoothness
    float evolutionSpeed          = 0.55f; // 0..1 magnitude of change every 30s evolution

    static CreativityConfig Conservative();
    static CreativityConfig Balanced();
    static CreativityConfig Adventurous();
    static CreativityConfig AvantGarde();
};

// ============================================================================
// 2. EXPANDABLE MUSICAL DATABASE STRUCTURES (13 MODULAR DATABASES)
// ============================================================================

struct InstrumentSpec {
    int id = 0;
    std::string name;
    uint8_t gmProgram = 0;
    bool isDrums = false;
    SynthEngineType preferredEngine = SynthEngineType::FluidSynth;
    InstrumentFamily family = InstrumentFamily::Acoustic;
    uint8_t minPitch = 40;
    uint8_t maxPitch = 88;
    uint8_t sweetLow = 52;
    uint8_t sweetHigh = 79;
    bool canLead = true;
    bool canSupport = true;
    bool isBass = false;
    bool isChordal = false;
    bool isSustained = false;
    float defaultVolume = 0.85f;
    float defaultPan = 0.0f;
    std::string keywords;
    std::string styleTags;
};

struct InstrumentPairSpec {
    int leadInstrumentId = 0;
    int supportInstrumentId = 1;
    InstrumentRole supportRole = InstrumentRole::SupportChord;
    float compatibilityScore = 0.95f;
    std::string styleTags;
    std::string pairNote;
};

struct GenreSpec {
    int id = 0;
    std::string name;
    std::string era;
    double bpmMin = 90.0;
    double bpmMax = 130.0;
    uint8_t timeSigNum = 4;
    uint8_t timeSigDen = 4;
    float swingBias = 0.0f;
    float syncopationBias = 0.35f;
    float drumAffinity = 0.6f;
    std::string familyTags;
    std::string scaleTags;
    std::string grooveTags;
    std::string moodTags;
    std::string progTags;
};

struct SubgenreSpec {
    int id = 0;
    std::string name;
    std::string parentGenre;
    std::string era;
    double bpmOffset = 0.0;
    float energyOffset = 0.0f;
    float complexityOffset = 0.0f;
    std::string descriptor;
};

struct MoodSpec {
    int id = 0;
    std::string name;
    float energy = 0.55f;
    float valence = 0.55f;
    bool preferMinor = false;
    uint8_t baseVelocity = 88;
    float gateScale = 0.85f;
    float densityBias = 0.5f;
    std::string dynamics;
    std::string articulation;
    std::string tags;
};

struct GrooveSpec {
    int id = 0;
    std::string name;
    uint8_t timeSigNum = 4;
    uint8_t timeSigDen = 4;
    float swingAmount = 0.0f;     // 0.0 = straight, 0.33 = jazz triplet swing
    int subdivision = 2;          // 2 = eighths, 3 = triplets, 4 = sixteenths
    uint16_t accentMask = 0x9249; // 16-step rhythmic accent bitmask
    int bassStyle = 0;            // 0..7 bassline generator profile
    int compStyle = 0;            // 0..7 accompaniment generator profile
    int drumStyle = 1;            // 0..11 drum pattern profile
    std::string rhythmLabel;
    std::string tags;
};

struct ScaleSpec {
    int id = 0;
    std::string name;
    std::string musicTheoryAlias; // closest alias for studio::MusicTheory
    std::vector<int> intervals;   // semitones in [0..11]
    bool minorFlavor = false;
    float exoticFactor = 0.0f;
    std::string tags;
};

struct ChordStep {
    int rootSemitone = 0; // relative to key root (0..11)
    std::vector<int> intervals{0, 4, 7};
    int beats = 4;
    std::string symbol = "I";
};

struct ChordProgressionSpec {
    int id = 0;
    std::string name;
    std::string romanString;
    bool minorFlavor = false;
    float complexity = 0.4f;
    std::vector<ChordStep> steps;
    std::string tags;
};

struct PlayingTechniqueSpec {
    int id = 0;
    std::string name;
    float gateMultiplier = 0.90f;
    float ornamentChance = 0.15f;
    float chromaticChance = 0.10f;
    float bendChance = 0.05f;
    int velocitySpread = 14;
    std::string phraseDescriptor;
    std::string tags;
};

struct ImprovisationStyleSpec {
    int id = 0;
    std::string name;
    DnaTransformType primaryTransform = DnaTransformType::MelodicVariation;
    DnaTransformType secondaryTransform = DnaTransformType::CallAndResponse;
    float callResponseWeight = 0.5f;
    float leapiness = 0.35f;
    float spaceRatio = 0.20f;
    float climaxRamp = 0.5f;
    std::string description;
    std::string tags;
};

struct PromptTemplateSpec {
    int id = 0;
    std::string name;
    std::string pattern;
    bool concise = false;
};

struct MotifArchetypeSpec {
    int id = 0;
    std::string name;
    std::array<int, 25> degreeOffsets{}; // relative diatonic contour steps
    std::array<int, 25> durSixteenths{}; // relative rhythmic duration in 16ths
    std::string tags;
};

// Individual Expandable Databases
class InstrumentDatabase {
public:
    InstrumentDatabase();
    const std::vector<InstrumentSpec>& all() const { return items_; }
    const InstrumentSpec& byId(int id) const;
    int findByKeyword(const std::string& lowerText, int excludeId = -1) const;
    std::vector<int> findAllMatchingKeywords(const std::string& lowerText) const;
    int addCustom(InstrumentSpec spec);
private:
    std::vector<InstrumentSpec> items_;
};

class InstrumentCompatibilityDatabase {
public:
    InstrumentCompatibilityDatabase();
    const std::vector<InstrumentPairSpec>& curatedPairs() const { return pairs_; }
    float scorePair(const InstrumentSpec& lead, const InstrumentSpec& support,
                    const GenreSpec& genre) const;
    InstrumentRole inferSupportRole(const InstrumentSpec& lead, const InstrumentSpec& support,
                                    const GenreSpec& genre) const;
    void addCuratedPair(const InstrumentPairSpec& pair) { pairs_.push_back(pair); }
private:
    std::vector<InstrumentPairSpec> pairs_;
};

class GenreDatabase {
public:
    GenreDatabase();
    const std::vector<GenreSpec>& all() const { return items_; }
    const GenreSpec& byId(int id) const;
    int findByKeyword(const std::string& lowerText) const;
    int addCustom(GenreSpec spec);
private:
    std::vector<GenreSpec> items_;
};

class SubgenreDatabase {
public:
    SubgenreDatabase();
    const std::vector<SubgenreSpec>& all() const { return items_; }
    const SubgenreSpec& byId(int id) const;
    std::vector<int> forGenre(const std::string& parentGenre) const;
    int findByKeyword(const std::string& lowerText) const;
    int addCustom(SubgenreSpec spec);
private:
    std::vector<SubgenreSpec> items_;
};

class MoodDatabase {
public:
    MoodDatabase();
    const std::vector<MoodSpec>& all() const { return items_; }
    const MoodSpec& byId(int id) const;
    int findByKeyword(const std::string& lowerText) const;
    int addCustom(MoodSpec spec);
private:
    std::vector<MoodSpec> items_;
};

class GrooveDatabase {
public:
    GrooveDatabase();
    const std::vector<GrooveSpec>& all() const { return items_; }
    const GrooveSpec& byId(int id) const;
    int findByKeyword(const std::string& lowerText) const;
    int addCustom(GrooveSpec spec);
private:
    std::vector<GrooveSpec> items_;
};

class ScaleDatabase {
public:
    ScaleDatabase();
    const std::vector<ScaleSpec>& all() const { return items_; }
    const ScaleSpec& byId(int id) const;
    int findByKeyword(const std::string& lowerText) const;
    bool isPitchInScale(uint8_t midiPitch, int keyRootPc, int scaleId) const;
    uint8_t snapToScale(uint8_t midiPitch, int keyRootPc, int scaleId) const;
    uint8_t degreeToPitch(int baseOctaveMidi, int keyRootPc, int scaleId, int degree) const;
    int pitchToDegree(uint8_t midiPitch, int keyRootPc, int scaleId) const;
    int addCustom(ScaleSpec spec);
private:
    std::vector<ScaleSpec> items_;
};

class ChordProgressionDatabase {
public:
    ChordProgressionDatabase();
    const std::vector<ChordProgressionSpec>& all() const { return items_; }
    const ChordProgressionSpec& byId(int id) const;
    int findByKeyword(const std::string& lowerText) const;
    int addCustom(ChordProgressionSpec spec);
private:
    std::vector<ChordProgressionSpec> items_;
};

class PlayingTechniqueDatabase {
public:
    PlayingTechniqueDatabase();
    const std::vector<PlayingTechniqueSpec>& all() const { return items_; }
    const PlayingTechniqueSpec& byId(int id) const;
    int findByKeyword(const std::string& lowerText) const;
    int addCustom(PlayingTechniqueSpec spec);
private:
    std::vector<PlayingTechniqueSpec> items_;
};

class ImprovisationDatabase {
public:
    ImprovisationDatabase();
    const std::vector<ImprovisationStyleSpec>& all() const { return items_; }
    const ImprovisationStyleSpec& byId(int id) const;
    int addCustom(ImprovisationStyleSpec spec);
private:
    std::vector<ImprovisationStyleSpec> items_;
};

class PromptTemplateDatabase {
public:
    PromptTemplateDatabase();
    const std::vector<PromptTemplateSpec>& all() const { return items_; }
    const PromptTemplateSpec& byId(int id) const;
    int addCustom(PromptTemplateSpec spec);
private:
    std::vector<PromptTemplateSpec> items_;
};

class MusicalMotifDatabase {
public:
    MusicalMotifDatabase();
    const std::vector<MotifArchetypeSpec>& all() const { return items_; }
    const MotifArchetypeSpec& byId(int id) const;
    int addCustom(MotifArchetypeSpec spec);
private:
    std::vector<MotifArchetypeSpec> items_;
};

// ============================================================================
// 3. MUSICAL SEED & 25-NOTE MUSICAL DNA SYSTEM
// ============================================================================

struct LiveInstrumentAssignment {
    int instrumentId = 0;
    std::string name;
    InstrumentRole role = InstrumentRole::Lead;
    InstrumentFamily family = InstrumentFamily::Acoustic;
    uint8_t gmProgram = 0;
    uint8_t channel = 0;
    bool isDrums = false;
    SynthEngineType engine = SynthEngineType::FluidSynth;
    float volume = 0.85f;
    float pan = 0.0f;
};

struct MusicalSeed {
    uint64_t rngSeed = 0;
    uint64_t combinationHash = 0;
    uint32_t evolutionIndex = 0;

    int genreId = 0;
    std::string genre;
    int subgenreId = 0;
    std::string subgenre;
    std::string musicalEra;

    std::vector<LiveInstrumentAssignment> instruments;

    int keyRootPc = 0; // 0..11 (C..B)
    int scaleId = 0;
    std::string scale;
    double tempoBpm = 112.0;
    uint8_t timeSigNum = 4;
    uint8_t timeSigDen = 4;

    int chordProgressionId = 0;
    std::string chordProgression;
    std::string rhythmPattern;
    int grooveId = 0;
    std::string groove;
    int moodId = 0;
    std::string mood;

    float energy = 0.6f;
    std::string dynamics;
    std::string articulation;
    int playingTechniqueId = 0;
    std::string playingTechnique;
    float musicalComplexity = 0.55f;
    int improvStyleId = 0;
    std::string improvisationStyle;
    std::string melodicDirection;
    std::string harmonicVariation;
    DnaTransformType dnaTransform = DnaTransformType::Faithful;

    std::string summaryLine() const;
};

class MusicalSeedDatabase {
public:
    void recordSeed(const MusicalSeed& seed);
    bool wasRecentlyUsed(uint64_t comboHash, size_t window = 24) const;
    float genreRecencyPenalty(int genreId) const;
    float instrumentPairRecencyPenalty(int leadId, int supportId) const;
    float keyRecencyPenalty(int keyRootPc) const;
    float grooveRecencyPenalty(int grooveId) const;
    float progressionRecencyPenalty(int progId) const;
    const std::deque<MusicalSeed>& history() const { return history_; }
    void clear();
private:
    static constexpr size_t kMaxHistory = 64;
    std::deque<MusicalSeed> history_;
};

// Unified expandable registry owning all 13 musical databases (500+ built-in entries)
struct MusicalStyleRegistry {
    InstrumentDatabase instruments;
    InstrumentCompatibilityDatabase compatibility;
    GenreDatabase genres;
    SubgenreDatabase subgenres;
    MoodDatabase moods;
    GrooveDatabase grooves;
    ScaleDatabase scales;
    ChordProgressionDatabase progressions;
    PlayingTechniqueDatabase techniques;
    ImprovisationDatabase improvStyles;
    PromptTemplateDatabase promptTemplates;
    MusicalMotifDatabase motifArchetypes;

    size_t totalEntryCount() const;
    // Optional runtime expansion from external JSON file (adds entries without recompiling)
    bool loadExternalJson(const std::string& jsonPath, std::string& errorMsg);
};

// The 25-Note Musical DNA System
struct DnaNote {
    uint8_t pitch = 60;
    uint8_t velocity = 92;
    uint64_t startTick = 0;
    uint64_t durationTicks = 240;
    uint64_t endTick = 240;
    int64_t rhythmicIntervalTicks = 240; // inter-onset interval from previous note
    int intervalFromPrevSemitones = 0;
    int scaleDegree = 0;
    bool isChordTone = true;
    int phraseIndex = 0; // 0..3
};

struct MusicalDna25 {
    static constexpr size_t kMotifLength = 25;

    bool initialized = false;
    uint64_t originSeed = 0;
    int keyRootPc = 0;
    int scaleId = 0;
    std::string scaleName;
    int chordProgressionId = 0;
    double originBpm = 112.0;
    uint8_t timeSigNum = 4;
    uint8_t timeSigDen = 4;
    uint16_t ppq = 480;
    int motifArchetypeId = 0;
    std::string contourSignature;
    std::string phraseStructure;

    std::array<DnaNote, kMotifLength> notes{};
    uint64_t totalMotifTicks = 0;
    double meanPitch = 66.0;
    int minPitch = 60;
    int maxPitch = 76;

    // Context serializers for all 3 MIDI Llama model families
    std::string toNumericMidiTokens(double targetBpm, size_t maxNotes = 25) const;
    std::string toCompactMusicalSummary() const;
    std::string toJsonContext(size_t maxNotes = 25) const;
};

// ============================================================================
// 4. MUSICAL MEMORY, PROMPT GENERATOR, DNA ENGINE & IMPROVISER
// ============================================================================

struct SectionMemoryEntry {
    uint32_t sectionIndex = 0;
    uint32_t evolutionIndex = 0;
    uint64_t startTick = 0;
    uint64_t endTick = 0;
    double startSec = 0.0;
    double endSec = 0.0;
    MusicalSeed seed;
    std::string prompt;
    DnaTransformType dnaTransform = DnaTransformType::Faithful;
    std::vector<MidiNote> tailMelodyNotes; // last 12 lead notes for voice-leading
    uint8_t lastLeadPitch = 67;
    uint8_t lastBassPitch = 43;
    bool usedLocalLlm = false;
    bool wasEmergencyBridge = false;
    double generationMs = 0.0;
};

class MusicalMemory {
public:
    void reset();
    void recordSection(SectionMemoryEntry entry);
    void recordPromptHash(uint64_t h);
    bool wasPromptRecentlyUsed(uint64_t h) const;

    const std::deque<SectionMemoryEntry>& sections() const { return sections_; }
    const SectionMemoryEntry* latestSection() const {
        return sections_.empty() ? nullptr : &sections_.back();
    }
    MusicalSeedDatabase& seedDb() { return seedDb_; }
    const MusicalSeedDatabase& seedDb() const { return seedDb_; }

private:
    static constexpr size_t kMaxSections = 32;
    static constexpr size_t kMaxPrompts = 64;
    std::deque<SectionMemoryEntry> sections_;
    std::deque<uint64_t> recentPromptHashes_;
    MusicalSeedDatabase seedDb_;
};

class MusicalDnaEngine {
public:
    static MusicalDna25 generateInitialDna25(const MusicalStyleRegistry& reg,
                                             const MusicalSeed& seed,
                                             std::mt19937_64& rng,
                                             uint16_t ppq = 480);

    static std::vector<MidiNote> deriveLeadSectionFromDna(const MusicalStyleRegistry& reg,
                                                          const MusicalDna25& dna,
                                                          const MusicalSeed& seed,
                                                          const SectionMemoryEntry* prevSection,
                                                          uint64_t sectionStartTick,
                                                          int numBars,
                                                          uint16_t ppq,
                                                          uint8_t leadChannel,
                                                          uint64_t& nextNoteId,
                                                          std::mt19937_64& rng,
                                                          const CreativityConfig& cfg);

    // Evaluates MIDI Llama notes against 25-Note DNA + current key/scale/chords and enforces musical quality
    static double validateAndBlendLlmLead(const MusicalStyleRegistry& reg,
                                          const MusicalDna25& dna,
                                          const MusicalSeed& seed,
                                          const SectionMemoryEntry* prevSection,
                                          std::vector<MidiNote>& llmNotes,
                                          const std::vector<MidiNote>& dnaFallbackNotes,
                                          uint64_t sectionStartTick,
                                          uint64_t sectionEndTick,
                                          uint8_t leadChannel,
                                          uint64_t& nextNoteId,
                                          const CreativityConfig& cfg);
};

class MegaSeedGenerator {
public:
    struct UserOverrides {
        std::string forcedGenre;
        double forcedBpm = 0.0;
        int forcedKeyPc = -1;
        std::string forcedScale;
        int instrumentCount = 2; // default 2: Lead + Support
        int engineMode = 0;      // 0=AutoHybrid, 1=FluidSynth, 2=AdLibOPL, 3=CustomSynth
    };

    static MusicalSeed generateInitialSeed(const MusicalStyleRegistry& reg,
                                           const std::string& userPrompt,
                                           JamOperatingMode mode,
                                           const UserOverrides& overrides,
                                           const CreativityConfig& cfg,
                                           const MusicalMemory& mem,
                                           std::mt19937_64& rng);

    static MusicalSeed evolveSeed(const MusicalStyleRegistry& reg,
                                  const MusicalSeed& previous,
                                  const std::string& userPrompt,
                                  JamOperatingMode mode,
                                  const UserOverrides& overrides,
                                  const CreativityConfig& cfg,
                                  const MusicalMemory& mem,
                                  std::mt19937_64& rng);

    static uint64_t computeCombinationHash(const MusicalSeed& s);
    static uint64_t freshEntropySeed();
};

class MegaPromptGenerator {
public:
    static std::string buildPrompt(const MusicalStyleRegistry& reg,
                                   const MusicalSeed& seed,
                                   const MusicalDna25& dna,
                                   const SectionMemoryEntry* prevSection,
                                   const std::string& userPrompt,
                                   JamOperatingMode mode,
                                   MusicalMemory& mem,
                                   std::mt19937_64& rng);

    static uint64_t hashPrompt(const std::string& text);
};

// ============================================================================
// 5. LIVE STATUS & AUTONOMOUS LIVE JAM ENGINE (LiveHelper)
// ============================================================================

struct LiveJamStatus {
    JamPlaybackState playbackState = JamPlaybackState::Stopped;
    JamOperatingMode operatingMode = JamOperatingMode::Autonomous;
    bool dnaInitialized = false;
    bool inferenceInFlight = false;
    bool lastSectionUsedLocalLlm = false;

    uint32_t evolutionCount = 0;
    uint32_t totalSectionsGenerated = 0;
    uint32_t emergencyBridgesUsed = 0;
    uint32_t inferenceTimeouts = 0;

    double evolutionIntervalSec = 30.0;
    double secondsUntilNextEvolution = 30.0;
    double playheadSec = 0.0;
    double bufferedEndSec = 0.0;
    double bufferedAheadSec = 0.0;
    double lastInferenceMs = 0.0;
    double lastDnaAlignmentScore = 1.0;

    std::string activePrompt;
    std::string userPrompt;
    std::string currentStyleSummary;
    std::string lastError;
    std::string statusMessage;

    MusicalSeed currentSeed;
    std::vector<LiveInstrumentAssignment> currentInstruments;
};

class LiveHelper {
public:
    using OnSongUpdatedFn  = std::function<void(const MidiSong&)>;
    using OnEvolutionFn    = std::function<void(const LiveJamStatus&)>;
    using OnAllNotesOffFn  = std::function<void()>;

    LiveHelper();
    explicit LiveHelper(LibInferEngine* aiEngine,
                        MidiSequencer* sequencer,
                        MidiHardwareIO* hardwareIo = nullptr);
    ~LiveHelper();

    LiveHelper(const LiveHelper&) = delete;
    LiveHelper& operator=(const LiveHelper&) = delete;

    // Attach existing application subsystems (safe to call before StartLiveJam)
    void AttachSystems(LibInferEngine* aiEngine,
                       MidiSequencer* sequencer,
                       MidiHardwareIO* hardwareIo = nullptr);

    void SetOnSongUpdatedCallback(OnSongUpdatedFn cb);
    void SetOnEvolutionCallback(OnEvolutionFn cb);
    void SetOnAllNotesOffCallback(OnAllNotesOffFn cb);

    // ------------------------------------------------------------------------
    // REQUIRED PUBLIC USER CONTROL API (Section 11)
    // ------------------------------------------------------------------------
    bool StartLiveJam();
    void StopLiveJam();
    void PauseLiveJam();
    void ResumeLiveJam();

    void SetLivePrompt(const std::string& prompt);
    void ClearLivePrompt();

    void EnableAutonomousMode();
    void DisableAutonomousMode();

    void SetEvolutionInterval(double seconds);
    void SetRandomness(float value);
    void SetCreativity(float value);
    void SetInstrumentCount(int count);
    void SetGenre(const std::string& genre);
    void SetTempo(double bpm);
    void SetMusicalKey(int keyRootPc, const std::string& scale = "");
    void SetMusicalKey(const std::string& keyAndScaleName);

    std::string GetCurrentMusicalPrompt() const;
    std::vector<LiveInstrumentAssignment> GetCurrentInstruments() const;
    MusicalSeed GetCurrentSeed() const;
    LiveJamStatus GetCurrentJamStatus() const;

    // ------------------------------------------------------------------------
    // EXTENDED CREATIVITY, ENGINE, DNA & DIAGNOSTIC CONTROLS (Section 12 & 17)
    // ------------------------------------------------------------------------
    void SetCreativityConfig(const CreativityConfig& cfg);
    CreativityConfig GetCreativityConfig() const;

    void SetMusicalComplexity(float value);
    void SetHarmonicExperimentation(float value);
    void SetRhythmicExperimentation(float value);
    void SetInstrumentDiversity(float value);
    void SetGenreDiversity(float value);
    void SetMotifPreservation(float value);
    void SetMusicalContinuity(float value);
    void SetEvolutionSpeed(float value);

    void SetUseLocalLlm(bool enable);
    void SetEngineMode(int mode); // 0=AutoHybrid, 1=FluidSynth, 2=AdLibOPL, 3=CustomSynth
    void SetMasterSeed(uint64_t seed); // 0 = hardware entropy
    void SetInferenceTimeoutSeconds(double seconds);
    void ForceEvolveNow();

    MusicalDna25 GetMusicalDna25() const;
    MidiSong GetLiveSongSnapshot() const;
    std::vector<SectionMemoryEntry> GetSectionHistory() const;
    MusicalStyleRegistry& StyleRegistry() { return registry_; }
    const MusicalStyleRegistry& StyleRegistry() const { return registry_; }

    // Runs automated in-process validation covering Tests A-H (no external model required)
    bool RunSelfValidationTests(std::string& outReport);

private:
    struct SectionBuildRequest {
        uint32_t sectionIndex = 0;
        uint32_t evolutionIndex = 0;
        bool isEvolution = false;
        uint64_t startTick = 0;
        int numBars = 8;
        MusicalSeed seed;
        MusicalDna25 dna;
        std::optional<SectionMemoryEntry> prevSection;
        std::string prompt;
        CreativityConfig creativity;
        bool useLocalLlm = true;
        uint64_t rngSeed = 0;
    };

    struct SectionBuildResult {
        uint32_t sectionIndex = 0;
        uint32_t evolutionIndex = 0;
        bool isEvolution = false;
        uint64_t requestedStartTick = 0;
        int numBars = 8;
        MusicalSeed seed;
        std::string prompt;
        std::vector<MidiTrack> sectionTracks; // relative ticks [0 .. numBars*barTicks)
        uint8_t lastLeadPitch = 67;
        uint8_t lastBassPitch = 43;
        std::vector<MidiNote> tailMelodyNotes;
        bool usedLocalLlm = false;
        bool timedOut = false;
        double generationMs = 0.0;
        double dnaAlignmentScore = 1.0;
        std::string error;
    };

    void conductorLoop();
    void inferenceLoop();

    SectionBuildResult synthesizeSectionWorker(const SectionBuildRequest& req);
    bool queryMidiLlamaForLead(const SectionBuildRequest& req,
                               std::vector<MidiNote>& outLeadNotes,
                               std::string& outError);

    void appendSectionToLiveSongLocked(const SectionBuildResult& res,
                                       uint64_t actualStartTick,
                                       bool isEmergencyBridge);
    void pruneOldSongHistoryLocked(uint64_t currentPlayheadTick);
    void trimFutureBufferLocked(uint64_t cutTick);
    void publishSnapshot(const MidiSong& songCopy, bool notifyEvolution, const LiveJamStatus& statusCopy);
    LiveJamStatus buildStatusLocked() const;
    uint8_t channelForSlot(InstrumentRole role, SynthEngineType eng, int slotIndex, bool isDrums) const;
    int findOrCreateTrackLocked(const LiveInstrumentAssignment& inst);

    // Subsystems (non-owning)
    LibInferEngine* ai_ = nullptr;
    MidiSequencer* sequencer_ = nullptr;
    MidiHardwareIO* hardwareIo_ = nullptr;

    // Expandable Musical Style Registry (500+ built-in entries)
    MusicalStyleRegistry registry_;

    // Callbacks
    mutable std::mutex cbMtx_;
    OnSongUpdatedFn onSongUpdated_;
    OnEvolutionFn onEvolution_;
    OnAllNotesOffFn onAllNotesOff_;

    // Core thread-safe live jam state (LOCK ORDER: stateMtx_ BEFORE inferMtx_ NEVER nested)
    mutable std::mutex stateMtx_;
    JamPlaybackState playbackState_ = JamPlaybackState::Stopped;
    JamOperatingMode operatingMode_ = JamOperatingMode::Autonomous;
    CreativityConfig creativity_ = CreativityConfig::Balanced();
    MegaSeedGenerator::UserOverrides overrides_;
    std::string userPrompt_;
    std::string activePrompt_;
    std::deque<std::string> pendingPromptQueue_;

    double evolutionIntervalSec_ = 30.0;
    double nextEvolutionAtSec_ = 30.0;
    double lookaheadTargetSec_ = 22.0;
    double emergencyMarginSec_ = 5.0;
    double retainHistorySec_ = 45.0;
    double maxInferenceTimeoutSec_ = 20.0;
    bool useLocalLlm_ = true;
    uint64_t masterSeed_ = 0;

    std::mt19937_64 conductorRng_;
    MusicalSeed currentSeed_;
    MusicalDna25 currentDna_;
    MusicalMemory memory_;
    MidiSong liveSong_;

    uint64_t bufferedEndTick_ = 0;
    double bufferedEndSec_ = 0.0;
    uint32_t nextSectionIndex_ = 0;
    uint32_t evolutionCount_ = 0;
    uint32_t emergencyBridgesUsed_ = 0;
    uint32_t inferenceTimeouts_ = 0;
    double lastInferenceMs_ = 0.0;
    double lastDnaAlignmentScore_ = 1.0;
    bool lastUsedLocalLlm_ = false;
    bool forceEvolveRequested_ = false;
    bool promptChangedPending_ = false;
    std::string lastError_;
    std::string statusMessage_ = "Idle";

    // Worker threads & inference synchronization
    std::atomic<bool> running_{false};
    std::atomic<bool> stopThreads_{false};
    std::thread conductorThread_;
    std::thread inferenceThread_;

    std::mutex conductorCvMtx_;
    std::condition_variable conductorCv_;

    mutable std::mutex inferMtx_;
    std::condition_variable inferCv_;
    bool inferHasJob_ = false;
    bool inferBusy_ = false;
    bool inferHasResult_ = false;
    std::chrono::steady_clock::time_point inferStartTime_{};
    SectionBuildRequest pendingJob_;
    SectionBuildResult completedResult_;
};

} // namespace studio
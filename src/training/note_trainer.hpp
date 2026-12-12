
#pragma once
#include "midi/midi_types.hpp"
#include <set>
#include <string>
#include <vector>

namespace studio {

enum class TrainingMode : uint8_t {
    ModeA_NoteDisplay = 0, // Reveals expected note name(s) and highlights target key(s)
    ModeB_Challenge   = 1  // Hides note name; user must identify & play exact pitch(es)
};

enum class TrainingScope : uint8_t {
    SingleTrack = 0,
    BothHands   = 1 // Combines two selected tracks (or all melodic tracks)
};

enum class KeyAttemptResult : uint8_t {
    Inactive = 0,
    PartialChordHit, // Hit one pitch of a chord; still waiting for remaining chord pitches
    StepCompleted,   // All required pitches hit -> advanced to next step!
    WrongNote,       // WRONG pitch -> DO NOT advance, record mistake, show indicator
    SessionCompleted // Final step completed!
};

struct TrainingStep {
    uint64_t tick = 0;
    double timeSec = 0.0;
    std::set<uint8_t> requiredPitches; // Simultaneous chord pitches (1+ pitches)
    uint8_t suggestedVelocity = 100;
};

struct PracticeSessionRecord {
    std::string songTitle;
    std::string timestamp;
    std::string modeName;
    int totalSteps = 0;
    int correctHits = 0;
    int mistakes = 0;
    float accuracyPct = 100.0f;
    int score = 0;
};

struct EarTrainingQuestion {
    enum class Kind : uint8_t { SingleNote = 0, Interval, Chord };
    Kind kind = Kind::SingleNote;
    std::vector<uint8_t> pitches;
    std::string answerLabel;
    std::vector<std::string> choices;
    int correctChoiceIdx = 0;
    int userChoiceIdx = -1;
};

class NoteByNoteTrainer {
public:
    // Configuration
    TrainingMode mode = TrainingMode::ModeA_NoteDisplay;
    TrainingScope scope = TrainingScope::SingleTrack;
    int primaryTrackIdx = 0;
    int secondaryTrackIdx = 1;
    bool useSectionRange = false;
    uint64_t sectionStartTick = 0;
    uint64_t sectionEndTick = 0;
    bool repeatSection = false;
    bool rhythmModeEnabled = false;
    double rhythmToleranceSec = 0.25;
    double noteTimeoutSec = 0.0; // 0 = unlimited wait

    // Build steps from loaded MIDI song
    bool prepareFromSong(const MidiSong& song);
    void start();
    void stop();
    void restart();

    // STRICT CORE RULE: Never auto-plays, never skips, never advances on wrong pitch!
    KeyAttemptResult onUserKeyPressed(uint8_t midiPitch, double nowSec);
    void update(double nowSec); // Updates visual indicator timers & optional timeout warning (never skips!)

    bool isActive() const { return active_; }
    bool isFinished() const { return finished_; }
    size_t currentStepIndex() const { return stepIdx_; }
    size_t totalSteps() const { return steps_.size(); }
    float progressRatio() const { return steps_.empty() ? 0.0f : static_cast<float>(stepIdx_) / steps_.size(); }

    const TrainingStep* currentStep() const {
        return (stepIdx_ < steps_.size()) ? &steps_[stepIdx_] : nullptr;
    }
    const std::set<uint8_t>& satisfiedInCurrentChord() const { return satisfiedPitches_; }

    // Feedback state for UI & Virtual Piano highlighting
    int lastWrongPitch() const { return wrongFlashTimer_ > 0.0 ? lastWrongPitch_ : -1; }
    int lastCorrectPitch() const { return correctFlashTimer_ > 0.0 ? lastCorrectPitch_ : -1; }
    const std::string& feedbackBanner() const { return feedbackBanner_; }
    bool lastAttemptWasWrong() const { return wrongFlashTimer_ > 0.0; }
    bool timeoutWarningActive() const { return timeoutWarning_; }

    int score() const { return score_; }
    int mistakes() const { return mistakes_; }
    int correctHits() const { return correctHits_; }
    int streak() const { return streak_; }
    float accuracyPercent() const {
        int tot = correctHits_ + mistakes_;
        return tot == 0 ? 100.0f : (100.0f * static_cast<float>(correctHits_) / static_cast<float>(tot));
    }

    const std::vector<PracticeSessionRecord>& history() const { return history_; }
    bool saveHistory(const std::string& path) const;
    bool loadHistory(const std::string& path);

    // Interactive Ear Training generator
    static EarTrainingQuestion generateEarQuestion(EarTrainingQuestion::Kind kind, uint32_t seed);

private:
    std::string songTitle_;
    std::vector<TrainingStep> steps_;
    size_t stepIdx_ = 0;
    std::set<uint8_t> satisfiedPitches_;

    bool active_ = false;
    bool finished_ = false;
    int score_ = 0;
    int mistakes_ = 0;
    int correctHits_ = 0;
    int streak_ = 0;

    int lastWrongPitch_ = -1;
    int lastCorrectPitch_ = -1;
    double wrongFlashTimer_ = 0.0;
    double correctFlashTimer_ = 0.0;
    double stepStartTimeSec_ = 0.0;
    double lastUpdateSec_ = 0.0;
    double expectedDeltaSec_ = 0.0;
    bool timeoutWarning_ = false;
    std::string feedbackBanner_ = "Load a MIDI song and press Start Training.";

    std::vector<PracticeSessionRecord> history_;
};

} // namespace studio
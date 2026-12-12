
#include "training/note_trainer.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <fstream>
#include <nlohmann/json.hpp>
#include <random>

using json = nlohmann::json;

namespace studio {

bool NoteByNoteTrainer::prepareFromSong(const MidiSong& song) {
    steps_.clear();
    satisfiedPitches_.clear();
    stepIdx_ = 0;
    finished_ = false;
    songTitle_ = song.title;

    struct RawNote { uint64_t tick; double sec; uint8_t pitch; uint8_t vel; };
    std::vector<RawNote> gathered;

    auto collectTrack = [&](int idx) {
        if (idx < 0 || idx >= static_cast<int>(song.tracks.size())) return;
        const auto& trk = song.tracks[idx];
        if (trk.channel == 9) return; // skip percussion for melodic piano training
        for (const auto& n : trk.notes) {
            if (useSectionRange && (n.startTick < sectionStartTick || n.startTick > sectionEndTick)) continue;
            gathered.push_back({n.startTick, song.tickToSeconds(n.startTick), n.pitch, n.velocity});
        }
    };

    if (scope == TrainingScope::SingleTrack) {
        collectTrack(primaryTrackIdx);
    } else {
        collectTrack(primaryTrackIdx);
        if (secondaryTrackIdx != primaryTrackIdx) collectTrack(secondaryTrackIdx);
        if (gathered.empty()) {
            for (int i = 0; i < static_cast<int>(song.tracks.size()); ++i) collectTrack(i);
        }
    }

    if (gathered.empty()) {
        feedbackBanner_ = "Selected track/section contains no playable melodic notes.";
        return false;
    }

    std::sort(gathered.begin(), gathered.end(), [](const RawNote& a, const RawNote& b) {
        return a.tick != b.tick ? a.tick < b.tick : a.pitch < b.pitch;
    });

    // Group simultaneous notes within 25 ms into a single Chord TrainingStep
    constexpr double kChordWindowSec = 0.025;
    for (const auto& rn : gathered) {
        if (!steps_.empty() && std::abs(rn.sec - steps_.back().timeSec) <= kChordWindowSec) {
            steps_.back().requiredPitches.insert(rn.pitch);
        } else {
            TrainingStep st;
            st.tick = rn.tick;
            st.timeSec = rn.sec;
            st.requiredPitches.insert(rn.pitch);
            st.suggestedVelocity = rn.vel;
            steps_.push_back(std::move(st));
        }
    }

    feedbackBanner_ = "Ready: " + std::to_string(steps_.size()) + " steps prepared.";
    return !steps_.empty();
}

void NoteByNoteTrainer::start() {
    if (steps_.empty()) return;
    active_ = true;
    finished_ = false;
    stepIdx_ = 0;
    satisfiedPitches_.clear();
    score_ = 0;
    mistakes_ = 0;
    correctHits_ = 0;
    streak_ = 0;
    wrongFlashTimer_ = 0.0;
    correctFlashTimer_ = 0.0;
    timeoutWarning_ = false;
    stepStartTimeSec_ = lastUpdateSec_;
    expectedDeltaSec_ = 0.0;
    feedbackBanner_ = "Play the highlighted note(s) to advance!";
}

void NoteByNoteTrainer::stop() {
    active_ = false;
    satisfiedPitches_.clear();
}

void NoteByNoteTrainer::restart() { start(); }

KeyAttemptResult NoteByNoteTrainer::onUserKeyPressed(uint8_t midiPitch, double nowSec) {
    if (!active_ || finished_ || stepIdx_ >= steps_.size()) return KeyAttemptResult::Inactive;

    const auto& step = steps_[stepIdx_];

    // STRICT CHECK: Is this pitch one of the EXACT required pitches for the current step?
    if (step.requiredPitches.find(midiPitch) == step.requiredPitches.end()) {
        // WRONG NOTE! NEVER advance, NEVER skip, keep current step active!
        mistakes_++;
        streak_ = 0;
        score_ = std::max(0, score_ - 15);
        lastWrongPitch_ = midiPitch;
        wrongFlashTimer_ = 0.85;

        std::string expectedStr;
        for (uint8_t p : step.requiredPitches) {
            if (!expectedStr.empty()) expectedStr += " + ";
            expectedStr += (mode == TrainingMode::ModeA_NoteDisplay)
                               ? MusicTheory::noteNameWithOctave(p)
                               : "???";
        }
        feedbackBanner_ = "WRONG NOTE (" + MusicTheory::noteNameWithOctave(midiPitch) +
                          ") — Expected: " + expectedStr + ". Try again!";
        return KeyAttemptResult::WrongNote;
    }

    // Correct pitch in current step!
    bool alreadyHit = satisfiedPitches_.count(midiPitch) > 0;
    if (!alreadyHit) {
        satisfiedPitches_.insert(midiPitch);
        correctHits_++;
        streak_++;
        lastCorrectPitch_ = midiPitch;
        correctFlashTimer_ = 0.45;
        wrongFlashTimer_ = 0.0;
        timeoutWarning_ = false;

        int pts = 100 + std::min(streak_ * 5, 100);
        if (rhythmModeEnabled && stepIdx_ > 0 && expectedDeltaSec_ > 0.01) {
            double actualDelta = nowSec - stepStartTimeSec_;
            double err = std::abs(actualDelta - expectedDeltaSec_);
            if (err <= rhythmToleranceSec) {
                pts += 50;
                feedbackBanner_ = "PERFECT TIMING! (" + MusicTheory::noteNameWithOctave(midiPitch) + ")";
            } else {
                pts -= 25;
                feedbackBanner_ = (actualDelta < expectedDeltaSec_)
                                      ? "Correct pitch, slightly EARLY."
                                      : "Correct pitch, slightly LATE.";
            }
        } else {
            feedbackBanner_ = "CORRECT! " + MusicTheory::noteNameWithOctave(midiPitch);
        }
        score_ += std::max(10, pts);
    }

    // In chord mode, ALL required pitches must be satisfied before advancing!
    if (satisfiedPitches_.size() < step.requiredPitches.size()) {
        int rem = static_cast<int>(step.requiredPitches.size() - satisfiedPitches_.size());
        feedbackBanner_ = "Chord in progress (" + std::to_string(rem) + " note(s) remaining)...";
        return KeyAttemptResult::PartialChordHit;
    }

    // ALL required pitches hit -> advance to next step!
    double prevStepSongTime = step.timeSec;
    satisfiedPitches_.clear();
    stepIdx_++;
    stepStartTimeSec_ = nowSec;

    if (stepIdx_ >= steps_.size()) {
        if (repeatSection) {
            stepIdx_ = 0;
            expectedDeltaSec_ = 0.0;
            feedbackBanner_ = "Section complete! Repeating section...";
            return KeyAttemptResult::StepCompleted;
        }
        finished_ = true;
        active_ = false;

        // Record completed practice session
        PracticeSessionRecord rec;
        rec.songTitle = songTitle_;
        std::time_t tt = std::time(nullptr);
        char tbuf[32]{};
        std::strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M", std::localtime(&tt));
        rec.timestamp = tbuf;
        rec.modeName = (mode == TrainingMode::ModeA_NoteDisplay) ? "Mode A (Display)" : "Mode B (Challenge)";
        rec.totalSteps = static_cast<int>(steps_.size());
        rec.correctHits = correctHits_;
        rec.mistakes = mistakes_;
        rec.accuracyPct = accuracyPercent();
        rec.score = score_;
        history_.push_back(rec);

        feedbackBanner_ = "SONG COMPLETED! Accuracy: " + std::to_string(static_cast<int>(rec.accuracyPct)) +
                          "% | Score: " + std::to_string(score_);
        return KeyAttemptResult::SessionCompleted;
    }

    expectedDeltaSec_ = std::max(0.0, steps_[stepIdx_].timeSec - prevStepSongTime);
    return KeyAttemptResult::StepCompleted;
}

void NoteByNoteTrainer::update(double nowSec) {
    double dt = (lastUpdateSec_ > 0.0 && nowSec >= lastUpdateSec_) ? (nowSec - lastUpdateSec_) : 0.0;
    lastUpdateSec_ = nowSec;
    if (wrongFlashTimer_ > 0.0) wrongFlashTimer_ = std::max(0.0, wrongFlashTimer_ - dt);
    if (correctFlashTimer_ > 0.0) correctFlashTimer_ = std::max(0.0, correctFlashTimer_ - dt);

    if (active_ && noteTimeoutSec > 0.0 && stepStartTimeSec_ > 0.0) {
        if (nowSec - stepStartTimeSec_ >= noteTimeoutSec) {
            timeoutWarning_ = true; // Alerts user without EVER skipping the note!
        }
    }
}

bool NoteByNoteTrainer::saveHistory(const std::string& path) const {
    json arr = json::array();
    for (const auto& r : history_) {
        arr.push_back({{"song", r.songTitle}, {"time", r.timestamp}, {"mode", r.modeName},
                       {"steps", r.totalSteps}, {"correct", r.correctHits},
                       {"mistakes", r.mistakes}, {"accuracy", r.accuracyPct}, {"score", r.score}});
    }
    std::ofstream ofs(path, std::ios::trunc);
    if (!ofs) return false;
    ofs << arr.dump(2);
    return ofs.good();
}

bool NoteByNoteTrainer::loadHistory(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs) return false;
    try {
        json arr = json::parse(ifs);
        history_.clear();
        for (const auto& j : arr) {
            history_.push_back({j.value("song", ""), j.value("time", ""), j.value("mode", ""),
                                j.value("steps", 0), j.value("correct", 0), j.value("mistakes", 0),
                                j.value("accuracy", 0.0f), j.value("score", 0)});
        }
        return true;
    } catch (...) { return false; }
}

EarTrainingQuestion NoteByNoteTrainer::generateEarQuestion(EarTrainingQuestion::Kind kind, uint32_t seed) {
    std::mt19937 rng(seed);
    EarTrainingQuestion q;
    q.kind = kind;
    uint8_t root = static_cast<uint8_t>(55 + (rng() % 18)); // G3..C5

    if (kind == EarTrainingQuestion::Kind::SingleNote) {
        q.pitches = {root};
        q.answerLabel = MusicTheory::noteNameWithOctave(root);
        q.choices = {q.answerLabel, MusicTheory::noteNameWithOctave(root + 2),
                     MusicTheory::noteNameWithOctave(root + 4), MusicTheory::noteNameWithOctave(root - 1)};
    } else if (kind == EarTrainingQuestion::Kind::Interval) {
        struct Iv { const char* name; int semis; };
        static const Iv kIvs[] = {{"Minor 3rd", 3}, {"Major 3rd", 4}, {"Perfect 4th", 5},
                                  {"Perfect 5th", 7}, {"Minor 6th", 8}, {"Major 6th", 9}, {"Octave", 12}};
        int pick = rng() % 7;
        q.pitches = {root, static_cast<uint8_t>(root + kIvs[pick].semis)};
        q.answerLabel = kIvs[pick].name;
        q.choices = {kIvs[pick].name, kIvs[(pick + 1) % 7].name, kIvs[(pick + 3) % 7].name, kIvs[(pick + 5) % 7].name};
    } else {
        struct Ch { const char* name; std::vector<int> ivs; };
        static const Ch kChs[] = {{"Major Triad", {0, 4, 7}}, {"Minor Triad", {0, 3, 7}},
                                  {"Diminished", {0, 3, 6}}, {"Major 7th", {0, 4, 7, 11}}, {"Dominant 7th", {0, 4, 7, 10}}};
        int pick = rng() % 5;
        for (int iv : kChs[pick].ivs) q.pitches.push_back(static_cast<uint8_t>(root + iv));
        q.answerLabel = kChs[pick].name;
        q.choices = {kChs[pick].name, kChs[(pick + 1) % 5].name, kChs[(pick + 2) % 5].name, kChs[(pick + 3) % 5].name};
    }

    std::shuffle(q.choices.begin(), q.choices.end(), rng);
    for (int i = 0; i < static_cast<int>(q.choices.size()); ++i) {
        if (q.choices[i] == q.answerLabel) q.correctChoiceIdx = i;
    }
    return q;
}

} // namespace studio
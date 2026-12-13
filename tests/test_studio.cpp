
#include "ai/libinfer_engine.hpp"
#include "audio/custom_synth.hpp"
#include "audio/opl_synth.hpp"
#include "composer/ai_composer.hpp"
#include "composer/LiveHelper.h"
#include "effects/audio_effects.hpp"
#include "instruments/instrument_bank.hpp"
#include "midi/midi_file.hpp"
#include "models/gguf_inspector.hpp"
#include "platform/hardware_info.hpp"
#include "project/project_manager.hpp"
#include "training/note_trainer.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

using namespace studio;
namespace fs = std::filesystem;

static int gFailures = 0;
#define EXPECT(cond, msg) do { \
    if (!(cond)) { std::cerr << "[FAIL] " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; gFailures++; } \
    else { std::cout << "[PASS] " << msg << "\n"; } \
} while (0)

static void writeSyntheticGgufV3(const std::string& path) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    auto w32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto w64 = [&](uint64_t v) { f.write(reinterpret_cast<const char*>(&v), 8); };
    auto wstr = [&](const std::string& s) { w64(s.size()); f.write(s.data(), static_cast<std::streamsize>(s.size())); };

    f.write("GGUF", 4);
    w32(3); // version 3
    w64(0); // tensors
    w64(6); // kv count

    wstr("general.architecture"); w32(8); wstr("llama");
    wstr("general.name");         w32(8); wstr("llama-3-8b-midi-composer");
    wstr("general.file_type");    w32(4); w32(15); // Q4_K_M
    wstr("llama.block_count");    w32(4); w32(32);
    wstr("llama.embedding_length"); w32(4); w32(4096);
    wstr("llama.attention.head_count_kv"); w32(4); w32(8);
}

int main() {
    fs::create_directories("test_tmp");

    // 1. MIDI Save / Load Round-Trip & Tempo-Change Timing Accuracy
    {
        MidiSong s;
        s.title = "Timing Test";
        s.ppq = 480;
        s.tempoMap = {{0, TempoEvent::bpmToUspq(120.0)}, {960, TempoEvent::bpmToUspq(60.0)}};
        s.timeSigs = {{0, 4, 4}};
        MidiTrack t{"Piano", 0, 0};
        t.notes.push_back({s.allocateNoteId(), 0, 480, 0, 60, 100});
        t.notes.push_back({s.allocateNoteId(), 960, 480, 0, 64, 96});
        t.controls.push_back({0, 0, 64, 127});
        s.tracks.push_back(t);

        // At 120 BPM (0.5s/beat), 960 ticks = 1.0s; at 60 BPM (1.0s/beat), next 480 ticks = +1.0s -> 2.0s total
        EXPECT(std::abs(s.tickToSeconds(960) - 1.0) < 1e-6, "Tempo map: tick 960 at 120 BPM == 1.0s");
        EXPECT(std::abs(s.tickToSeconds(1440) - 2.0) < 1e-6, "Tempo map: mid-song tempo change to 60 BPM == 2.0s");

        std::string err;
        EXPECT(MidiFileIO::save(s, "test_tmp/rt.mid", err), "SMF binary save");
        MidiSong loaded;
        EXPECT(MidiFileIO::load("test_tmp/rt.mid", loaded, err), "SMF binary load");
        EXPECT(loaded.tracks.size() == 1 && loaded.tracks[0].notes.size() == 2, "MIDI note count preserved");
        EXPECT(loaded.tempoMap.size() == 2 && std::abs(loaded.tickToSeconds(1440) - 2.0) < 1e-4, "MIDI tempo changes preserved");
    }

    // 2. All 128 GM Programs & OPL Patch Mapping
    {
        InstrumentBank bank;
        EXPECT(gmInstrumentNames().size() == 128, "All 128 GM instrument names present");
        EXPECT(std::string(gmInstrumentNames()[0]) == "Acoustic Grand Piano", "GM Program 0 is Acoustic Grand Piano");
        EXPECT(std::string(gmInstrumentNames()[127]) == "Gunshot", "GM Program 127 is Gunshot");
        EXPECT(!bank.getGmOplPatch(107).name.empty(), "GM OPL patch 107 (Koto) initialized");
    }

    // 3. MIDI Validator catches broken notes
    {
        MidiSong bad;
        MidiTrack t{"Broken", 0, 0};
        t.notes.push_back({1, 0, 0, 0, 60, 100});   // zero duration
        t.notes.push_back({2, 480, 240, 0, 140, 0}); // invalid pitch & velocity
        bad.tracks.push_back(t);
        auto rep = MidiFileIO::validate(bad);
        EXPECT(!rep.valid && rep.issues.size() >= 3, "MIDI Validator flags zero-duration, invalid pitch, and zero velocity");
    }

    // 4. Smart Chord Recognition (Triads, 7ths, Inversions)
    {
        auto cMaj = MusicTheory::identifyChord({60, 64, 67});
        EXPECT(cMaj.has_value() && cMaj->name == "C", "Chord recognizer identifies C Major");
        auto inv1 = MusicTheory::identifyChord({64, 67, 72});
        EXPECT(inv1.has_value() && inv1->name == "C/E" && inv1->inversion == "1st Inversion", "Chord recognizer identifies C/E 1st Inversion");
        auto am7 = MusicTheory::identifyChord({57, 60, 64, 67});
        EXPECT(am7.has_value() && am7->name == "Am7", "Chord recognizer identifies Am7");
    }

    // 5. CORE: Strict Note-by-Note Performance Training (Single Note + Chord Mode)
    {
        MidiSong s;
        s.ppq = 480;
        MidiTrack t{"Melody+Chord", 0, 0};
        t.notes.push_back({1, 0, 480, 0, 60, 100});   // Step 0: C4
        t.notes.push_back({2, 480, 480, 0, 64, 100}); // Step 1: E4 + G4 simultaneous chord
        t.notes.push_back({3, 480, 480, 0, 67, 100});
        s.tracks.push_back(t);

        NoteByNoteTrainer tr;
        EXPECT(tr.prepareFromSong(s) && tr.totalSteps() == 2, "Trainer groups chord into 2 steps");
        tr.start();
        // Wrong key MUST NOT advance!
        auto rWrong = tr.onUserKeyPressed(61, 1.0);
        EXPECT(rWrong == KeyAttemptResult::WrongNote && tr.currentStepIndex() == 0 && tr.mistakes() == 1,
               "STRICT RULE: Wrong key never advances and records mistake");
        // Correct single note advances to step 1 (chord)
        auto rOk = tr.onUserKeyPressed(60, 1.5);
        EXPECT(rOk == KeyAttemptResult::StepCompleted && tr.currentStepIndex() == 1,
               "Correct key advances to Step 1");
        // Partial chord hit MUST NOT advance yet!
        auto rPart = tr.onUserKeyPressed(64, 2.0);
        EXPECT(rPart == KeyAttemptResult::PartialChordHit && tr.currentStepIndex() == 1,
               "CHORD RULE: Partial chord waits for remaining pitches");
        // Wrong key during chord MUST NOT advance!
        auto rChordWrong = tr.onUserKeyPressed(65, 2.2);
        EXPECT(rChordWrong == KeyAttemptResult::WrongNote && tr.currentStepIndex() == 1 && tr.mistakes() == 2,
               "CHORD RULE: Wrong key during chord does not advance");
        // Completing chord finishes session!
        auto rDone = tr.onUserKeyPressed(67, 2.5);
        EXPECT(rDone == KeyAttemptResult::SessionCompleted && tr.isFinished(),
               "CHORD RULE: All required pitches complete step & session");
    }

    // 6. OPL3 FM Synth, Custom Synth & Audio Effects Stability (No NaN/Inf/Clipping)
    {
        InstrumentBank bank;
        OplSynth opl; opl.setSampleRate(48000); opl.loadBank(bank); opl.noteOn(0, 60, 110);
        CustomSynth cs; cs.setSampleRate(48000); cs.loadBank(bank); cs.noteOn(0, 64, 110);
        AudioEffectsChain fx; fx.prepare(48000);

        std::vector<float> L(512, 0.0f), R(512, 0.0f);
        opl.renderAdditive(L.data(), R.data(), 512);
        cs.renderAdditive(L.data(), R.data(), 512);
        fx.processStereo(L.data(), R.data(), 512);

        bool finite = true; float maxAbs = 0.0f;
        for (int i = 0; i < 512; ++i) {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i])) finite = false;
            maxAbs = std::max(maxAbs, std::max(std::abs(L[i]), std::abs(R[i])));
        }
        EXPECT(finite && maxAbs > 0.001f && maxAbs <= 1.0f, "OPL3 + CustomSynth + DSP Effects render finite non-clipping stereo audio");
    }

    // 7. GGUF v3 Binary Parser & 6 GB RTX 2060 VRAM Calculation (F16 vs Q8_0 KV Cache)
    {
        std::string gpath = "test_tmp/mock_llama3_8b.gguf";
        writeSyntheticGgufV3(gpath);
        auto meta = GgufInspector::inspectFile(gpath);
        EXPECT(meta.validGguf && meta.architecture == "llama" && meta.quantization == "Q4_K_M" && meta.nLayers == 32,
               "GGUF v3 binary parser extracts architecture, quant, and layer metadata");

        // Simulate 4.92 GiB llama-3-8b.Q4_K_M.gguf on a 6 GiB GPU vs 0 GiB CPU-only machine
        meta.fileSizeBytes = 5282809774ULL; // ~4.92 GiB
        HardwareInfo rtx2060;
        rtx2060.gpuVendor = "NVIDIA"; rtx2060.gpuModel = "RTX 2060"; rtx2060.hasCuda = true;
        rtx2060.dedicatedVramBytes = 6ULL * 1024 * 1024 * 1024;
        rtx2060.availableRamBytes = 16ULL * 1024 * 1024 * 1024;

        auto estQ8 = GgufInspector::estimateMemory(meta, rtx2060, 4096, KvCacheQuant::Q8_0);
        auto estF16 = GgufInspector::estimateMemory(meta, rtx2060, 4096, KvCacheQuant::F16);
        EXPECT(estQ8.kvCacheBytes < estF16.kvCacheBytes, "Q8_0 KV cache reduces VRAM consumption vs F16");
        EXPECT(estQ8.totalVramBytes <= rtx2060.dedicatedVramBytes, "Auto VRAM planner keeps RTX 2060 within 6 GiB VRAM safety budget");

        HardwareInfo cpuOnly;
        cpuOnly.dedicatedVramBytes = 0; cpuOnly.availableRamBytes = 16ULL * 1024 * 1024 * 1024;
        auto estCpu = GgufInspector::estimateMemory(meta, cpuOnly, 4096, KvCacheQuant::Q8_0);
        EXPECT(estCpu.recommendedGpuLayers == 0 && estCpu.safeToRun, "CPU fallback planner selects 0 GPU layers when VRAM == 0");
    }

    // 8. Structured AI JSON Composition Parser + Repair + Compare + Project Autosave
    {
        CompositionRequest req; req.keyRootPc = 0; req.scale = "major"; req.bpm = 120;
        std::string sampleJson = R"({"title":"AI Test","bpm":120,"tracks":[{"name":"Piano","channel":0,"program":0,"notes":[
            {"pitch":60,"start_beat":0.0,"dur_beats":1.0,"vel":95},
            {"pitch":64,"start_beat":1.0,"dur_beats":1.0,"vel":92},
            {"pitch":67,"start_beat":2.0,"dur_beats":2.0,"vel":98}]}]})";
        MidiSong aiSong; std::string err;
        EXPECT(AiComposer::parseStructuredSongJson(sampleJson, req, aiSong, err), "Structured AI JSON converts to validated MIDI");

        StudioProject p{"test_tmp/proj.aimidi.json", aiSong, AudioEffectsParams{}};
        EXPECT(ProjectManager::saveAutosave(p, "test_tmp"), "Project autosave writes cleanly");
        StudioProject rec;
        EXPECT(ProjectManager::loadAutosave("test_tmp", rec, err) && rec.song.title == "AI Test", "Autosave recovery restores project");
    }

    // 9. Custom SoundFont 2.01 (custom.sf2) + Unique Auto-Numbering + AI Instrument Design + 2-Inst Live Jam
    {
        InstrumentBank bank;
        CustomSynthPreset p1 = bank.getGmCustomPreset(0);
        p1.name = bank.makeUniqueCustomName("Dream Piano");
        bank.addOrUpdateCustomPreset(p1);
        std::string dupName = bank.makeUniqueCustomName("Dream Piano");
        EXPECT(dupName == "Dream Piano 2", "Duplicate custom instrument name auto-numbers to 'Dream Piano 2'");

        std::string sfErr;
        EXPECT(bank.exportCustomSoundFont("test_tmp/custom.sf2", sfErr), "Sf2Writer exports valid custom.sf2");
        {
            std::ifstream sfIn("test_tmp/custom.sf2", std::ios::binary);
            char hdr[12]{};
            sfIn.read(hdr, 12);
            EXPECT(std::string(hdr, 4) == "RIFF" && std::string(hdr + 8, 4) == "sfbk",
                   "custom.sf2 has valid RIFF/sfbk SoundFont 2.01 header");
        }

        LibInferEngine dummyAi;
        OplPatch outOpl; CustomSynthPreset outSynth; std::string dMsg; bool usedLlm = false;
        EXPECT(AiComposer::designInstrument(dummyAi, "Create a warm vintage electric piano with dreamy bell shimmer",
                                            outOpl, outSynth, dMsg, usedLlm),
               "AI Instrument Designer produces playable patch cleanly");
        EXPECT(!outSynth.name.empty() && outSynth.name.size() < 40, "AI Instrument Designer yields concise instrument name");

        auto plan = AiComposer::planLiveJamFromPrompt(dummyAi, "Mozart style piano solo + Beethoven on drums", false);
        EXPECT(plan.instruments.size() >= 2 && plan.instruments[0].program == 0 && !plan.instruments[0].isDrums && plan.hasDrums(),
               "Live Jam Director autonomously picks Piano + Drums from Mozart/Beethoven prompt");
        MidiSong jamPhrase; std::string jamSt;
        EXPECT(AiComposer::composeLiveJamDuoPhrase(dummyAi, plan, "Mozart style piano solo + Beethoven on drums",
                                                   0.85f, 0, false, jamPhrase, jamSt, 8),
               "Live Jam Ensemble generates 8-bar multi-instrument phrase");
        bool hasDrumsTrack = false;
        for (const auto& trk : jamPhrase.tracks) {
            if (trk.channel == 9 && trk.notes.size() > 15) hasDrumsTrack = true;
        }
        EXPECT(jamPhrase.tracks.size() >= 2 && jamPhrase.tracks[0].channel == 0 &&
               jamPhrase.tracks[0].notes.size() > 20 && hasDrumsTrack,
               "Live Jam Ensemble outputs expressive tracks (Piano Ch 0 + Beethoven Drums Ch 9)");

        // 8. LiveHelper Autonomous Live Jam Engine (Tests A-H)
        {
            LiveHelper liveHelper;
            std::string liveReport;
            bool liveOk = liveHelper.RunSelfValidationTests(liveReport);
            std::cout << liveReport << "\n";
            EXPECT(liveOk, "LiveHelper::RunSelfValidationTests (Tests A-H) all pass");
        }
    }

    fs::remove_all("test_tmp");
    std::cout << "\n=== TEST SUMMARY: " << (gFailures == 0 ? "ALL PASSED" : std::to_string(gFailures) + " FAILED") << " ===\n";
    return gFailures == 0 ? 0 : 1;
}
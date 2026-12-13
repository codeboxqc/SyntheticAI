#pragma once
#include "audio/lockfree_ring.hpp"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace studio {

struct MidiPortInfo {
    int id = -1;
    int client = -1;
    int port = -1;
    std::string name;
};

struct MidiWireMessage {
    uint8_t status = 0;
    uint8_t d1 = 0;
    uint8_t d2 = 0;
};

class MidiHardwareIO {
public:
    MidiHardwareIO() = default;
    ~MidiHardwareIO();

    void initialize();
    void shutdown();
    void refreshDevices();

    const std::vector<MidiPortInfo>& inputPorts() const { return inPorts_; }
    const std::vector<MidiPortInfo>& outputPorts() const { return outPorts_; }

    bool openInput(int index, std::string& errorMsg);
    void closeInput();
    bool isInputOpen() const { return inOpen_.load(std::memory_order_acquire); }
    int activeInputIndex() const { return activeInIdx_; }
    std::string activeInputName() const { return activeInName_; }

    bool openOutput(int index, std::string& errorMsg);
    void closeOutput();
    bool isOutputOpen() const { return outOpen_.load(std::memory_order_acquire); }
    int activeOutputIndex() const { return activeOutIdx_; }
    std::string activeOutputName() const { return activeOutName_; }

    std::string backendName() const;

    // Outgoing MIDI messages to external hardware synth / digital piano
    void sendShortMessage(uint8_t status, uint8_t d1, uint8_t d2);
    void sendNoteOn(uint8_t ch, uint8_t pitch, uint8_t velocity);
    void sendNoteOff(uint8_t ch, uint8_t pitch);
    void sendControlChange(uint8_t ch, uint8_t cc, uint8_t val);
    void sendProgramChange(uint8_t ch, uint8_t program);
    void sendPitchBend(uint8_t ch, int16_t bend);
    void sendAllNotesOff();

    // Drain incoming messages from external MIDI keyboard (call from main loop)
    bool popIncoming(MidiWireMessage& out);

    // Live hardware routing preferences
    bool routeInputToSynth = true;
    bool routeInputToTrainer = true;
    bool routePlaybackToMidiOut = true;
    bool routePianoToMidiOut = true;
    bool midiThru = false;

    uint64_t messagesInCount() const { return msgInCount_.load(std::memory_order_relaxed); }
    uint64_t messagesOutCount() const { return msgOutCount_.load(std::memory_order_relaxed); }
    std::vector<std::string> recentMonitorLog() const;
    void clearMonitorLog();

    // Internal helper invoked by OS callbacks
    void pushIncomingFromDriver(uint8_t status, uint8_t d1, uint8_t d2);

private:
    void logEvent(bool outgoing, uint8_t status, uint8_t d1, uint8_t d2);

    std::vector<MidiPortInfo> inPorts_;
    std::vector<MidiPortInfo> outPorts_;

    int activeInIdx_ = -1;
    int activeOutIdx_ = -1;
    std::string activeInName_ = "None";
    std::string activeOutName_ = "None";

    std::atomic<bool> inOpen_{false};
    std::atomic<bool> outOpen_{false};
    std::atomic<bool> stopInThread_{false};
    std::thread inThread_;

    SpscQueue<MidiWireMessage, 512> inQueue_;
    std::atomic<uint64_t> msgInCount_{0};
    std::atomic<uint64_t> msgOutCount_{0};
    mutable std::mutex logMtx_;
    std::vector<std::string> monitorLog_;
    std::mutex outMtx_;

    // Opaque native handles
#ifdef _WIN32
    void* nativeInHandle_ = nullptr;  // WinMM HMIDIIN
    void* nativeOutHandle_ = nullptr; // WinMM HMIDIOUT
#elif defined(__APPLE__)
    void* nativeSeq_ = nullptr;       // CoreMIDI client
    void* nativeInHandle_ = nullptr;  // CoreMIDI input port
    void* nativeOutHandle_ = nullptr; // CoreMIDI output port
    uint64_t nativeDestRef_ = 0;      // CoreMIDI destination endpoint
#elif defined(STUDIO_HAS_ALSA)
    void* nativeSeq_ = nullptr;       // ALSA snd_seq_t*
    int nativeInPort_ = -1;           // ALSA local input port id
    int nativeOutPort_ = -1;          // ALSA local output port id
    int subInClient_ = -1;
    int subInPort_ = -1;
    int subOutClient_ = -1;
    int subOutPort_ = -1;
#endif
};

} // namespace studio

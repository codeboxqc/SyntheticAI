#include "midi/midi_hardware.hpp"
#include "midi/midi_types.hpp"
#include <algorithm>
#include <cstdio>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#elif defined(__APPLE__)
#include <CoreMIDI/CoreMIDI.h>
#include <CoreFoundation/CoreFoundation.h>
#elif defined(STUDIO_HAS_ALSA)
#include <alsa/asoundlib.h>
#include <poll.h>
#endif

namespace studio {

namespace {

std::string formatMidiEvent(bool outgoing, uint8_t status, uint8_t d1, uint8_t d2) {
    uint8_t cmd = status & 0xF0;
    int ch = (status & 0x0F) + 1;
    char buf[128];
    const char* dir = outgoing ? "OUT" : "IN ";
    if (cmd == 0x90 && d2 > 0) {
        std::snprintf(buf, sizeof(buf), "[%s] Ch%02d NoteOn  %-4s (MIDI %3u) vel=%u",
                      dir, ch, MusicTheory::noteNameWithOctave(d1 & 0x7F).c_str(), d1 & 0x7F, d2 & 0x7F);
    } else if (cmd == 0x80 || (cmd == 0x90 && d2 == 0)) {
        std::snprintf(buf, sizeof(buf), "[%s] Ch%02d NoteOff %-4s (MIDI %3u)",
                      dir, ch, MusicTheory::noteNameWithOctave(d1 & 0x7F).c_str(), d1 & 0x7F);
    } else if (cmd == 0xB0) {
        std::snprintf(buf, sizeof(buf), "[%s] Ch%02d CC #%u = %u", dir, ch, d1 & 0x7F, d2 & 0x7F);
    } else if (cmd == 0xC0) {
        std::snprintf(buf, sizeof(buf), "[%s] Ch%02d Program %u (%s)",
                      dir, ch, d1 & 0x7F, gmInstrumentNames()[d1 & 0x7F]);
    } else if (cmd == 0xE0) {
        int bend = (((d2 & 0x7F) << 7) | (d1 & 0x7F)) - 8192;
        std::snprintf(buf, sizeof(buf), "[%s] Ch%02d PitchBend %d", dir, ch, bend);
    } else {
        std::snprintf(buf, sizeof(buf), "[%s] Raw 0x%02X %u %u", dir, status, d1, d2);
    }
    return buf;
}

#ifdef _WIN32
void CALLBACK winMidiInCallback(HMIDIIN /*hMidiIn*/, UINT wMsg, DWORD_PTR dwInstance,
                                DWORD_PTR dwParam1, DWORD_PTR /*dwParam2*/) {
    if (wMsg == MIM_DATA && dwInstance) {
        auto* self = reinterpret_cast<MidiHardwareIO*>(dwInstance);
        uint8_t st = static_cast<uint8_t>(dwParam1 & 0xFF);
        uint8_t d1 = static_cast<uint8_t>((dwParam1 >> 8) & 0x7F);
        uint8_t d2 = static_cast<uint8_t>((dwParam1 >> 16) & 0x7F);
        self->pushIncomingFromDriver(st, d1, d2);
    }
}
#endif

#ifdef __APPLE__
void macMidiReadProc(const MIDIPacketList* pktlist, void* readProcRefCon, void* /*srcConnRefCon*/) {
    auto* self = static_cast<MidiHardwareIO*>(readProcRefCon);
    if (!self || !pktlist) return;
    const MIDIPacket* pkt = &pktlist->packet[0];
    for (UInt32 i = 0; i < pktlist->numPackets; ++i) {
        if (pkt->length >= 2) {
            uint8_t st = pkt->data[0];
            uint8_t d1 = pkt->data[1];
            uint8_t d2 = (pkt->length >= 3) ? pkt->data[2] : 0;
            self->pushIncomingFromDriver(st, d1, d2);
        }
        pkt = MIDIPacketNext(pkt);
    }
}
std::string cfStringToStd(CFStringRef s) {
    if (!s) return {};
    char buf[256]{};
    if (CFStringGetCString(s, buf, sizeof(buf), kCFStringEncodingUTF8)) return buf;
    return {};
}
#endif

} // namespace

MidiHardwareIO::~MidiHardwareIO() { shutdown(); }

std::string MidiHardwareIO::backendName() const {
#ifdef _WIN32
    return "Windows WinMM MIDI";
#elif defined(__APPLE__)
    return "macOS CoreMIDI";
#elif defined(STUDIO_HAS_ALSA)
    return "Linux ALSA Sequencer";
#else
    return "Unavailable (No OS MIDI backend compiled)";
#endif
}

void MidiHardwareIO::initialize() {
#if defined(STUDIO_HAS_ALSA) && !defined(_WIN32) && !defined(__APPLE__)
    if (!nativeSeq_) {
        snd_seq_t* seq = nullptr;
        if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) == 0 && seq) {
            snd_seq_set_client_name(seq, "SDL3 AI MIDI Studio");
            nativeInPort_ = snd_seq_create_simple_port(
                seq, "Studio MIDI IN",
                SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
                SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
            nativeOutPort_ = snd_seq_create_simple_port(
                seq, "Studio MIDI OUT",
                SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
                SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
            nativeSeq_ = seq;
        }
    }
#elif defined(__APPLE__)
    if (!nativeSeq_) {
        MIDIClientRef client = 0;
        if (MIDIClientCreate(CFSTR("SDL3 AI MIDI Studio"), nullptr, nullptr, &client) == noErr) {
            nativeSeq_ = reinterpret_cast<void*>(static_cast<uintptr_t>(client));
            MIDIPortRef inP = 0, outP = 0;
            if (MIDIInputPortCreate(client, CFSTR("Studio MIDI IN"), macMidiReadProc, this, &inP) == noErr)
                nativeInHandle_ = reinterpret_cast<void*>(static_cast<uintptr_t>(inP));
            if (MIDIOutputPortCreate(client, CFSTR("Studio MIDI OUT"), &outP) == noErr)
                nativeOutHandle_ = reinterpret_cast<void*>(static_cast<uintptr_t>(outP));
        }
    }
#endif
    refreshDevices();
}

void MidiHardwareIO::shutdown() {
    closeInput();
    closeOutput();
#if defined(STUDIO_HAS_ALSA) && !defined(_WIN32) && !defined(__APPLE__)
    if (nativeSeq_) {
        snd_seq_close(static_cast<snd_seq_t*>(nativeSeq_));
        nativeSeq_ = nullptr;
        nativeInPort_ = nativeOutPort_ = -1;
    }
#elif defined(__APPLE__)
    if (nativeInHandle_) {
        MIDIPortDispose(static_cast<MIDIPortRef>(reinterpret_cast<uintptr_t>(nativeInHandle_)));
        nativeInHandle_ = nullptr;
    }
    if (nativeOutHandle_) {
        MIDIPortDispose(static_cast<MIDIPortRef>(reinterpret_cast<uintptr_t>(nativeOutHandle_)));
        nativeOutHandle_ = nullptr;
    }
    if (nativeSeq_) {
        MIDIClientDispose(static_cast<MIDIClientRef>(reinterpret_cast<uintptr_t>(nativeSeq_)));
        nativeSeq_ = nullptr;
    }
#endif
}

void MidiHardwareIO::refreshDevices() {
    inPorts_.clear();
    outPorts_.clear();

#ifdef _WIN32
    UINT nIn = midiInGetNumDevs();
    for (UINT i = 0; i < nIn; ++i) {
        MIDIINCAPSA caps{};
        if (midiInGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            inPorts_.push_back({static_cast<int>(i), 0, static_cast<int>(i), caps.szPname});
        }
    }
    UINT nOut = midiOutGetNumDevs();
    for (UINT i = 0; i < nOut; ++i) {
        MIDIOUTCAPSA caps{};
        if (midiOutGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            outPorts_.push_back({static_cast<int>(i), 0, static_cast<int>(i), caps.szPname});
        }
    }
#elif defined(__APPLE__)
    ItemCount nSrc = MIDIGetNumberOfSources();
    for (ItemCount i = 0; i < nSrc; ++i) {
        MIDIEndpointRef ep = MIDIGetSource(i);
        CFStringRef name = nullptr;
        MIDIObjectGetStringProperty(ep, kMIDIPropertyDisplayName, &name);
        std::string s = cfStringToStd(name);
        if (name) CFRelease(name);
        if (s.empty()) s = "MIDI Source " + std::to_string(i + 1);
        inPorts_.push_back({static_cast<int>(i), 0, static_cast<int>(i), s});
    }
    ItemCount nDst = MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < nDst; ++i) {
        MIDIEndpointRef ep = MIDIGetDestination(i);
        CFStringRef name = nullptr;
        MIDIObjectGetStringProperty(ep, kMIDIPropertyDisplayName, &name);
        std::string s = cfStringToStd(name);
        if (name) CFRelease(name);
        if (s.empty()) s = "MIDI Destination " + std::to_string(i + 1);
        outPorts_.push_back({static_cast<int>(i), 0, static_cast<int>(i), s});
    }
#elif defined(STUDIO_HAS_ALSA)
    if (!nativeSeq_) return;
    auto* seq = static_cast<snd_seq_t*>(nativeSeq_);
    int selfClient = snd_seq_client_id(seq);

    snd_seq_client_info_t* cinfo = nullptr;
    snd_seq_port_info_t* pinfo = nullptr;
    snd_seq_client_info_alloca(&cinfo);
    snd_seq_port_info_alloca(&pinfo);

    snd_seq_client_info_set_client(cinfo, -1);
    while (snd_seq_query_next_client(seq, cinfo) >= 0) {
        int client = snd_seq_client_info_get_client(cinfo);
        if (client == selfClient || client == 0) continue; // skip self & System Timer/Announce
        const char* cname = snd_seq_client_info_get_name(cinfo);

        snd_seq_port_info_set_client(pinfo, client);
        snd_seq_port_info_set_port(pinfo, -1);
        while (snd_seq_query_next_port(seq, pinfo) >= 0) {
            unsigned int caps = snd_seq_port_info_get_capability(pinfo);
            if (caps & SND_SEQ_PORT_CAP_NO_EXPORT) continue;
            int port = snd_seq_port_info_get_port(pinfo);
            const char* pname = snd_seq_port_info_get_name(pinfo);
            std::string fullName = std::string(cname ? cname : "MIDI") + " : " +
                                   std::string(pname ? pname : "Port") +
                                   " (" + std::to_string(client) + ":" + std::to_string(port) + ")";

            if ((caps & (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)) ==
                (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)) {
                inPorts_.push_back({static_cast<int>(inPorts_.size()), client, port, fullName});
            }
            if ((caps & (SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE)) ==
                (SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE)) {
                outPorts_.push_back({static_cast<int>(outPorts_.size()), client, port, fullName});
            }
        }
    }
#endif
}

bool MidiHardwareIO::openInput(int index, std::string& errorMsg) {
    closeInput();
    if (index < 0 || index >= static_cast<int>(inPorts_.size())) {
        errorMsg = "Invalid MIDI input port index.";
        return false;
    }
    const auto& p = inPorts_[index];

#ifdef _WIN32
    HMIDIIN hIn = nullptr;
    MMRESULT r = midiInOpen(&hIn, static_cast<UINT>(p.id),
                            reinterpret_cast<DWORD_PTR>(&winMidiInCallback),
                            reinterpret_cast<DWORD_PTR>(this), CALLBACK_FUNCTION);
    if (r != MMSYSERR_NOERROR) {
        errorMsg = "WinMM midiInOpen failed (code " + std::to_string(r) + ").";
        return false;
    }
    midiInStart(hIn);
    nativeInHandle_ = hIn;
#elif defined(__APPLE__)
    if (!nativeInHandle_) { errorMsg = "CoreMIDI input port not initialized."; return false; }
    MIDIEndpointRef src = MIDIGetSource(static_cast<ItemCount>(p.id));
    OSStatus st = MIDIPortConnectSource(static_cast<MIDIPortRef>(reinterpret_cast<uintptr_t>(nativeInHandle_)), src, nullptr);
    if (st != noErr) { errorMsg = "CoreMIDI MIDIPortConnectSource failed."; return false; }
#elif defined(STUDIO_HAS_ALSA)
    if (!nativeSeq_ || nativeInPort_ < 0) {
        errorMsg = "ALSA sequencer unavailable.";
        return false;
    }
    auto* seq = static_cast<snd_seq_t*>(nativeSeq_);
    if (snd_seq_connect_from(seq, nativeInPort_, p.client, p.port) < 0) {
        errorMsg = "Failed to connect ALSA MIDI IN from " + p.name;
        return false;
    }
    subInClient_ = p.client;
    subInPort_ = p.port;
    stopInThread_.store(false, std::memory_order_release);
    inThread_ = std::thread([this]() {
        auto* s = static_cast<snd_seq_t*>(nativeSeq_);
        int npfd = snd_seq_poll_descriptors_count(s, POLLIN);
        std::vector<struct pollfd> pfds(static_cast<size_t>(std::max(1, npfd)));
        while (!stopInThread_.load(std::memory_order_acquire)) {
            snd_seq_poll_descriptors(s, pfds.data(), static_cast<unsigned int>(pfds.size()), POLLIN);
            if (::poll(pfds.data(), pfds.size(), 40) > 0) {
                snd_seq_event_t* ev = nullptr;
                while (snd_seq_event_input(s, &ev) >= 0 && ev) {
                    if (ev->type == SND_SEQ_EVENT_NOTEON) {
                        uint8_t ch = ev->data.note.channel & 0x0F;
                        pushIncomingFromDriver(static_cast<uint8_t>(0x90 | ch),
                                               ev->data.note.note & 0x7F,
                                               ev->data.note.velocity & 0x7F);
                    } else if (ev->type == SND_SEQ_EVENT_NOTEOFF) {
                        uint8_t ch = ev->data.note.channel & 0x0F;
                        pushIncomingFromDriver(static_cast<uint8_t>(0x80 | ch),
                                               ev->data.note.note & 0x7F, 0);
                    } else if (ev->type == SND_SEQ_EVENT_CONTROLLER) {
                        uint8_t ch = ev->data.control.channel & 0x0F;
                        pushIncomingFromDriver(static_cast<uint8_t>(0xB0 | ch),
                                               static_cast<uint8_t>(ev->data.control.param & 0x7F),
                                               static_cast<uint8_t>(ev->data.control.value & 0x7F));
                    } else if (ev->type == SND_SEQ_EVENT_PGMCHANGE) {
                        uint8_t ch = ev->data.control.channel & 0x0F;
                        pushIncomingFromDriver(static_cast<uint8_t>(0xC0 | ch),
                                               static_cast<uint8_t>(ev->data.control.value & 0x7F), 0);
                    } else if (ev->type == SND_SEQ_EVENT_PITCHBEND) {
                        uint8_t ch = ev->data.control.channel & 0x0F;
                        int v = std::clamp(ev->data.control.value + 8192, 0, 16383);
                        pushIncomingFromDriver(static_cast<uint8_t>(0xE0 | ch),
                                               static_cast<uint8_t>(v & 0x7F),
                                               static_cast<uint8_t>((v >> 7) & 0x7F));
                    }
                    snd_seq_free_event(ev);
                }
            }
        }
    });
#else
    errorMsg = "No OS MIDI input driver compiled.";
    return false;
#endif

    activeInIdx_ = index;
    activeInName_ = p.name;
    inOpen_.store(true, std::memory_order_release);
    return true;
}

void MidiHardwareIO::closeInput() {
    inOpen_.store(false, std::memory_order_release);
    stopInThread_.store(true, std::memory_order_release);
    if (inThread_.joinable()) inThread_.join();

#ifdef _WIN32
    if (nativeInHandle_) {
        HMIDIIN hIn = static_cast<HMIDIIN>(nativeInHandle_);
        midiInStop(hIn);
        midiInReset(hIn);
        midiInClose(hIn);
        nativeInHandle_ = nullptr;
    }
#elif defined(__APPLE__)
    if (nativeInHandle_ && activeInIdx_ >= 0 && activeInIdx_ < static_cast<int>(inPorts_.size())) {
        MIDIEndpointRef src = MIDIGetSource(static_cast<ItemCount>(inPorts_[activeInIdx_].id));
        MIDIPortDisconnectSource(static_cast<MIDIPortRef>(reinterpret_cast<uintptr_t>(nativeInHandle_)), src);
    }
#elif defined(STUDIO_HAS_ALSA)
    if (nativeSeq_ && nativeInPort_ >= 0 && subInClient_ >= 0) {
        snd_seq_disconnect_from(static_cast<snd_seq_t*>(nativeSeq_), nativeInPort_, subInClient_, subInPort_);
    }
    subInClient_ = subInPort_ = -1;
#endif
    activeInIdx_ = -1;
    activeInName_ = "None";
}

bool MidiHardwareIO::openOutput(int index, std::string& errorMsg) {
    closeOutput();
    if (index < 0 || index >= static_cast<int>(outPorts_.size())) {
        errorMsg = "Invalid MIDI output port index.";
        return false;
    }
    const auto& p = outPorts_[index];

#ifdef _WIN32
    HMIDIOUT hOut = nullptr;
    MMRESULT r = midiOutOpen(&hOut, static_cast<UINT>(p.id), 0, 0, CALLBACK_NULL);
    if (r != MMSYSERR_NOERROR) {
        errorMsg = "WinMM midiOutOpen failed (code " + std::to_string(r) + ").";
        return false;
    }
    nativeOutHandle_ = hOut;
#elif defined(__APPLE__)
    if (!nativeOutHandle_) { errorMsg = "CoreMIDI output port not initialized."; return false; }
    nativeDestRef_ = static_cast<uint64_t>(MIDIGetDestination(static_cast<ItemCount>(p.id)));
#elif defined(STUDIO_HAS_ALSA)
    if (!nativeSeq_ || nativeOutPort_ < 0) {
        errorMsg = "ALSA sequencer unavailable.";
        return false;
    }
    auto* seq = static_cast<snd_seq_t*>(nativeSeq_);
    if (snd_seq_connect_to(seq, nativeOutPort_, p.client, p.port) < 0) {
        errorMsg = "Failed to connect ALSA MIDI OUT to " + p.name;
        return false;
    }
    subOutClient_ = p.client;
    subOutPort_ = p.port;
#else
    errorMsg = "No OS MIDI output driver compiled.";
    return false;
#endif

    activeOutIdx_ = index;
    activeOutName_ = p.name;
    outOpen_.store(true, std::memory_order_release);
    return true;
}

void MidiHardwareIO::closeOutput() {
    if (outOpen_.load(std::memory_order_acquire)) {
        sendAllNotesOff();
    }
    outOpen_.store(false, std::memory_order_release);

    std::lock_guard<std::mutex> lk(outMtx_);
#ifdef _WIN32
    if (nativeOutHandle_) {
        HMIDIOUT hOut = static_cast<HMIDIOUT>(nativeOutHandle_);
        midiOutReset(hOut);
        midiOutClose(hOut);
        nativeOutHandle_ = nullptr;
    }
#elif defined(__APPLE__)
    nativeDestRef_ = 0;
#elif defined(STUDIO_HAS_ALSA)
    if (nativeSeq_ && nativeOutPort_ >= 0 && subOutClient_ >= 0) {
        snd_seq_disconnect_to(static_cast<snd_seq_t*>(nativeSeq_), nativeOutPort_, subOutClient_, subOutPort_);
    }
    subOutClient_ = subOutPort_ = -1;
#endif
    activeOutIdx_ = -1;
    activeOutName_ = "None";
}

void MidiHardwareIO::sendShortMessage(uint8_t status, uint8_t d1, uint8_t d2) {
    if (!outOpen_.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lk(outMtx_);

#ifdef _WIN32
    if (nativeOutHandle_) {
        DWORD msg = static_cast<DWORD>(status) | (static_cast<DWORD>(d1) << 8) | (static_cast<DWORD>(d2) << 16);
        midiOutShortMsg(static_cast<HMIDIOUT>(nativeOutHandle_), msg);
    }
#elif defined(__APPLE__)
    if (nativeOutHandle_ && nativeDestRef_) {
        Byte data[3] = {status, d1, d2};
        UInt16 len = ((status & 0xF0) == 0xC0 || (status & 0xF0) == 0xD0) ? 2 : 3;
        MIDIPacketList pktList;
        MIDIPacket* pkt = MIDIPacketListInit(&pktList);
        MIDIPacketListAdd(&pktList, sizeof(pktList), pkt, 0, len, data);
        MIDISend(static_cast<MIDIPortRef>(reinterpret_cast<uintptr_t>(nativeOutHandle_)),
                 static_cast<MIDIEndpointRef>(nativeDestRef_), &pktList);
    }
#elif defined(STUDIO_HAS_ALSA)
    if (nativeSeq_ && nativeOutPort_ >= 0) {
        auto* seq = static_cast<snd_seq_t*>(nativeSeq_);
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        snd_seq_ev_set_source(&ev, nativeOutPort_);
        snd_seq_ev_set_subs(&ev);
        snd_seq_ev_set_direct(&ev);
        uint8_t cmd = status & 0xF0;
        uint8_t ch = status & 0x0F;
        if (cmd == 0x90) snd_seq_ev_set_noteon(&ev, ch, d1 & 0x7F, d2 & 0x7F);
        else if (cmd == 0x80) snd_seq_ev_set_noteoff(&ev, ch, d1 & 0x7F, d2 & 0x7F);
        else if (cmd == 0xB0) snd_seq_ev_set_controller(&ev, ch, d1 & 0x7F, d2 & 0x7F);
        else if (cmd == 0xC0) snd_seq_ev_set_pgmchange(&ev, ch, d1 & 0x7F);
        else if (cmd == 0xE0) {
            int val = (((d2 & 0x7F) << 7) | (d1 & 0x7F)) - 8192;
            snd_seq_ev_set_pitchbend(&ev, ch, val);
        } else return;
        snd_seq_event_output_direct(seq, &ev);
    }
#endif

    msgOutCount_.fetch_add(1, std::memory_order_relaxed);
    logEvent(true, status, d1, d2);
}

void MidiHardwareIO::sendNoteOn(uint8_t ch, uint8_t pitch, uint8_t velocity) {
    sendShortMessage(static_cast<uint8_t>(0x90 | (ch & 0x0F)), pitch & 0x7F, velocity & 0x7F);
}
void MidiHardwareIO::sendNoteOff(uint8_t ch, uint8_t pitch) {
    sendShortMessage(static_cast<uint8_t>(0x80 | (ch & 0x0F)), pitch & 0x7F, 0);
}
void MidiHardwareIO::sendControlChange(uint8_t ch, uint8_t cc, uint8_t val) {
    sendShortMessage(static_cast<uint8_t>(0xB0 | (ch & 0x0F)), cc & 0x7F, val & 0x7F);
}
void MidiHardwareIO::sendProgramChange(uint8_t ch, uint8_t program) {
    sendShortMessage(static_cast<uint8_t>(0xC0 | (ch & 0x0F)), program & 0x7F, 0);
}
void MidiHardwareIO::sendPitchBend(uint8_t ch, int16_t bend) {
    int v = std::clamp<int>(bend + 8192, 0, 16383);
    sendShortMessage(static_cast<uint8_t>(0xE0 | (ch & 0x0F)), static_cast<uint8_t>(v & 0x7F), static_cast<uint8_t>((v >> 7) & 0x7F));
}
void MidiHardwareIO::sendAllNotesOff() {
    for (uint8_t ch = 0; ch < 16; ++ch) {
        sendControlChange(ch, 123, 0); // All Notes Off
        sendControlChange(ch, 64, 0);  // Sustain Off
    }
}

void MidiHardwareIO::pushIncomingFromDriver(uint8_t status, uint8_t d1, uint8_t d2) {
    inQueue_.push({status, d1, d2});
    msgInCount_.fetch_add(1, std::memory_order_relaxed);
    logEvent(false, status, d1, d2);
}

bool MidiHardwareIO::popIncoming(MidiWireMessage& out) {
    return inQueue_.pop(out);
}

void MidiHardwareIO::logEvent(bool outgoing, uint8_t status, uint8_t d1, uint8_t d2) {
    std::lock_guard<std::mutex> lk(logMtx_);
    monitorLog_.push_back(formatMidiEvent(outgoing, status, d1, d2));
    if (monitorLog_.size() > 80) {
        monitorLog_.erase(monitorLog_.begin(), monitorLog_.begin() + static_cast<std::ptrdiff_t>(monitorLog_.size() - 80));
    }
}

std::vector<std::string> MidiHardwareIO::recentMonitorLog() const {
    std::lock_guard<std::mutex> lk(logMtx_);
    return monitorLog_;
}

void MidiHardwareIO::clearMonitorLog() {
    std::lock_guard<std::mutex> lk(logMtx_);
    monitorLog_.clear();
}

} // namespace studio

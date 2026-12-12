#include "midi/midi_file.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <map>

namespace studio {

namespace {

uint16_t readBE16(const uint8_t* p) {
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}
uint32_t readBE32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8)  | static_cast<uint32_t>(p[3]);
}
void writeBE16(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}
void writeBE32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}
void writeVLQ(std::vector<uint8_t>& buf, uint32_t v) {
    uint8_t bytes[5];
    int count = 0;
    bytes[count++] = static_cast<uint8_t>(v & 0x7F);
    while ((v >>= 7) > 0) {
        bytes[count++] = static_cast<uint8_t>((v & 0x7F) | 0x80);
    }
    for (int i = count - 1; i >= 0; --i) buf.push_back(bytes[i]);
}
bool readVLQ(const uint8_t* data, size_t end, size_t& pos, uint32_t& out) {
    out = 0;
    for (int i = 0; i < 4; ++i) {
        if (pos >= end) return false;
        uint8_t b = data[pos++];
        out = (out << 7) | (b & 0x7F);
        if ((b & 0x80) == 0) return true;
    }
    return false;
}

struct RawEvent {
    uint64_t tick = 0;
    int priority = 0; // order meta/program before note-off before note-on
    std::vector<uint8_t> bytes;
};

} // namespace

bool MidiFileIO::load(const std::string& path, MidiSong& outSong, std::string& errorMsg) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) { errorMsg = "Cannot open MIDI file: " + path; return false; }
    auto sz = ifs.tellg();
    if (sz < 14) { errorMsg = "File too small to be a valid Standard MIDI File."; return false; }
    std::vector<uint8_t> data(static_cast<size_t>(sz));
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(data.data()), sz);

    if (std::memcmp(data.data(), "MThd", 4) != 0) {
        errorMsg = "Missing MThd header.";
        return false;
    }
    uint32_t headerLen = readBE32(data.data() + 4);
    if (headerLen < 6 || 8 + headerLen > data.size()) {
        errorMsg = "Invalid MThd chunk length.";
        return false;
    }
    uint16_t format = readBE16(data.data() + 8);
    uint16_t numTracks = readBE16(data.data() + 10);
    uint16_t division = readBE16(data.data() + 12);
    if (division & 0x8000) {
        errorMsg = "SMPTE timecode division is not supported; PPQ required.";
        return false;
    }

    MidiSong song;
    song.sourceFilePath = path;
    auto slash = path.find_last_of("/\\");
    song.title = (slash == std::string::npos) ? path : path.substr(slash + 1);
    song.ppq = division == 0 ? 480 : division;
    song.tempoMap.clear();
    song.timeSigs.clear();
    song.keySigs.clear();

    size_t pos = 8 + headerLen;
    for (uint16_t t = 0; t < numTracks && pos + 8 <= data.size(); ++t) {
        if (std::memcmp(data.data() + pos, "MTrk", 4) != 0) {
            errorMsg = "Expected MTrk chunk at offset " + std::to_string(pos);
            return false;
        }
        uint32_t trkLen = readBE32(data.data() + pos + 4);
        pos += 8;
        size_t trkEnd = std::min(pos + trkLen, data.size());

        MidiTrack track;
        track.name = "Track " + std::to_string(t + 1);
        uint64_t tick = 0;
        uint8_t runningStatus = 0;
        bool channelAssigned = false;

        // Track active notes per [channel][pitch] -> stack of (startTick, velocity)
        std::array<std::array<std::vector<std::pair<uint64_t, uint8_t>>, 128>, 16> openNotes;

        while (pos < trkEnd) {
            uint32_t delta = 0;
            if (!readVLQ(data.data(), trkEnd, pos, delta)) break;
            tick += delta;
            if (pos >= trkEnd) break;

            uint8_t status = data[pos];
            if (status < 0x80) {
                if (runningStatus == 0) break;
                status = runningStatus;
            } else {
                pos++;
                if (status < 0xF0) runningStatus = status;
            }

            if (status == 0xFF) { // Meta event
                if (pos >= trkEnd) break;
                uint8_t metaType = data[pos++];
                uint32_t len = 0;
                if (!readVLQ(data.data(), trkEnd, pos, len)) break;
                if (pos + len > trkEnd) { pos = trkEnd; break; }

                if (metaType == 0x03 && len > 0) {
                    track.name.assign(reinterpret_cast<const char*>(data.data() + pos), len);
                } else if (metaType == 0x51 && len == 3) {
                    uint32_t uspq = (static_cast<uint32_t>(data[pos]) << 16) |
                                    (static_cast<uint32_t>(data[pos + 1]) << 8) |
                                    static_cast<uint32_t>(data[pos + 2]);
                    if (uspq > 0) song.tempoMap.push_back({tick, uspq});
                } else if (metaType == 0x58 && len >= 2) {
                    uint8_t num = data[pos];
                    uint8_t den = static_cast<uint8_t>(1u << std::min<uint8_t>(data[pos + 1], 5));
                    song.timeSigs.push_back({tick, num, den});
                } else if (metaType == 0x59 && len == 2) {
                    song.keySigs.push_back({tick, static_cast<int8_t>(data[pos]), data[pos + 1] != 0});
                } else if (metaType == 0x2F) {
                    pos += len;
                    break;
                }
                pos += len;
            } else if (status == 0xF0 || status == 0xF7) { // SysEx
                uint32_t len = 0;
                if (!readVLQ(data.data(), trkEnd, pos, len)) break;
                pos = std::min(pos + len, trkEnd);
            } else {
                uint8_t cmd = status & 0xF0;
                uint8_t ch = status & 0x0F;
                if (!channelAssigned) { track.channel = ch; channelAssigned = true; }

                auto finishNote = [&](uint8_t c, uint8_t p) {
                    auto& stk = openNotes[c][p];
                    if (!stk.empty()) {
                        auto [st, vel] = stk.back();
                        stk.pop_back();
                        MidiNote n;
                        n.id = song.allocateNoteId();
                        n.startTick = st;
                        n.durationTicks = (tick > st) ? (tick - st) : 1;
                        n.channel = c;
                        n.pitch = p;
                        n.velocity = vel;
                        track.notes.push_back(n);
                    }
                };

                if (cmd == 0x80 || cmd == 0x90) {
                    if (pos + 2 > trkEnd) break;
                    uint8_t pitch = data[pos++] & 0x7F;
                    uint8_t vel = data[pos++] & 0x7F;
                    if (cmd == 0x90 && vel > 0) {
                        openNotes[ch][pitch].push_back({tick, vel});
                    } else {
                        finishNote(ch, pitch);
                    }
                } else if (cmd == 0xA0) {
                    pos = std::min(pos + 2, trkEnd);
                } else if (cmd == 0xB0) {
                    if (pos + 2 > trkEnd) break;
                    uint8_t cc = data[pos++] & 0x7F;
                    uint8_t val = data[pos++] & 0x7F;
                    track.controls.push_back({tick, ch, cc, val});
                    // Only capture initial non-zero CC 7 as track volume so end-of-song fade-outs (val=0) never mute the whole track!
                    if (cc == 7 && tick == 0 && val > 0) track.volume = std::clamp(val / 127.0f, 0.25f, 1.0f);
                    if (cc == 10 && tick == 0) track.pan = (val - 64.0f) / 64.0f;
                } else if (cmd == 0xC0) {
                    if (pos + 1 > trkEnd) break;
                    uint8_t prog = data[pos++] & 0x7F;
                    track.programs.push_back({tick, ch, prog});
                    if (track.programs.size() == 1) track.program = prog;
                } else if (cmd == 0xD0) {
                    pos = std::min(pos + 1, trkEnd);
                } else if (cmd == 0xE0) {
                    if (pos + 2 > trkEnd) break;
                    uint8_t lsb = data[pos++] & 0x7F;
                    uint8_t msb = data[pos++] & 0x7F;
                    int16_t bend = static_cast<int16_t>(((msb << 7) | lsb) - 8192);
                    track.pitchBends.push_back({tick, ch, bend});
                } else {
                    break;
                }
            }
        }

        // Close any dangling notes cleanly at end of track
        for (uint8_t c = 0; c < 16; ++c) {
            for (uint8_t p = 0; p < 128; ++p) {
                for (auto [st, vel] : openNotes[c][p]) {
                    MidiNote n;
                    n.id = song.allocateNoteId();
                    n.startTick = st;
                    n.durationTicks = std::max<uint64_t>(1, tick > st ? tick - st : song.ppq / 4);
                    n.channel = c;
                    n.pitch = p;
                    n.velocity = vel;
                    track.notes.push_back(n);
                }
            }
        }

        std::sort(track.notes.begin(), track.notes.end(),
                  [](const MidiNote& a, const MidiNote& b) {
                      return a.startTick != b.startTick ? a.startTick < b.startTick : a.pitch < b.pitch;
                  });

        // For Type 0 single-track files with multiple channels, split channels into logical tracks
        if (format == 0 && !track.notes.empty()) {
            std::map<uint8_t, MidiTrack> byCh;
            for (const auto& n : track.notes) {
                auto& dst = byCh[n.channel];
                if (dst.notes.empty()) {
                    dst.channel = n.channel;
                    dst.engine = (n.channel == 9) ? SynthEngineType::AdLibOPL : SynthEngineType::FluidSynth;
                    dst.name = (n.channel == 9) ? "Percussion (Ch 10)" : ("Channel " + std::to_string(n.channel + 1));
                }
                dst.notes.push_back(n);
            }
            for (const auto& pr : track.programs) {
                auto it = byCh.find(pr.channel);
                if (it != byCh.end()) {
                    it->second.programs.push_back(pr);
                    if (it->second.programs.size() == 1) {
                        it->second.program = pr.program;
                        if (it->second.channel != 9 && it->second.name.rfind("Channel ", 0) == 0) {
                            it->second.name = gmInstrumentNames()[pr.program & 0x7F];
                        }
                    }
                }
            }
            for (const auto& cc : track.controls) {
                auto it = byCh.find(cc.channel);
                if (it != byCh.end()) it->second.controls.push_back(cc);
            }
            for (auto& [ch, tr] : byCh) song.tracks.push_back(std::move(tr));
        } else if (!track.notes.empty() || !track.controls.empty() || !track.programs.empty()) {
            if (track.channel == 9) track.engine = SynthEngineType::AdLibOPL;
            if (track.channel != 9 && !track.programs.empty() &&
                (track.name.empty() || track.name.rfind("Track ", 0) == 0)) {
                track.name = gmInstrumentNames()[track.program & 0x7F];
            }
            song.tracks.push_back(std::move(track));
        }
        pos = trkEnd;
    }

    // Propagate any channel Program Change events from meta/conductor tracks into matching note tracks
    std::array<int, 16> chFirstProgram;
    chFirstProgram.fill(-1);
    for (const auto& tr : song.tracks) {
        for (const auto& pr : tr.programs) {
            if (pr.channel < 16 && chFirstProgram[pr.channel] < 0) chFirstProgram[pr.channel] = pr.program;
        }
    }
    for (auto& tr : song.tracks) {
        if (tr.programs.empty() && tr.channel < 16 && chFirstProgram[tr.channel] >= 0) {
            tr.program = static_cast<uint8_t>(chFirstProgram[tr.channel]);
            if (tr.channel != 9 && (tr.name.empty() || tr.name.rfind("Track ", 0) == 0)) {
                tr.name = gmInstrumentNames()[tr.program & 0x7F];
            }
        }
        if (tr.channel == 9) tr.engine = SynthEngineType::AdLibOPL;
    }

    if (song.tempoMap.empty()) song.tempoMap.push_back({0, 500000});
    else std::sort(song.tempoMap.begin(), song.tempoMap.end(),
                   [](const TempoEvent& a, const TempoEvent& b) { return a.tick < b.tick; });
    if (song.timeSigs.empty()) song.timeSigs.push_back({0, 4, 4});
    if (song.keySigs.empty()) song.keySigs.push_back({0, 0, false});

    outSong = std::move(song);
    return true;
}

bool MidiFileIO::save(const MidiSong& song, const std::string& path, std::string& errorMsg) {
    std::vector<uint8_t> out;
    uint16_t numTracks = static_cast<uint16_t>(song.tracks.size() + 1); // Track 0 = conductor meta track

    // Header MThd
    out.insert(out.end(), {'M', 'T', 'h', 'd'});
    writeBE32(out, 6);
    writeBE16(out, 1); // SMF Type 1
    writeBE16(out, numTracks);
    writeBE16(out, song.ppq == 0 ? 480 : song.ppq);

    auto appendTrack = [&](std::vector<RawEvent>& evs) {
        std::sort(evs.begin(), evs.end(), [](const RawEvent& a, const RawEvent& b) {
            return a.tick != b.tick ? a.tick < b.tick : a.priority < b.priority;
        });
        std::vector<uint8_t> trk;
        uint64_t lastTick = 0;
        for (const auto& e : evs) {
            uint64_t delta = (e.tick >= lastTick) ? (e.tick - lastTick) : 0;
            writeVLQ(trk, static_cast<uint32_t>(delta));
            trk.insert(trk.end(), e.bytes.begin(), e.bytes.end());
            lastTick = std::max(lastTick, e.tick);
        }
        // End of Track
        writeVLQ(trk, 0);
        trk.insert(trk.end(), {0xFF, 0x2F, 0x00});
        out.insert(out.end(), {'M', 'T', 'r', 'k'});
        writeBE32(out, static_cast<uint32_t>(trk.size()));
        out.insert(out.end(), trk.begin(), trk.end());
    };

    // Conductor Track
    std::vector<RawEvent> metaEvs;
    for (const auto& te : song.tempoMap) {
        uint32_t u = te.microsecondsPerQuarter;
        metaEvs.push_back({te.tick, 0, {0xFF, 0x51, 0x03,
            static_cast<uint8_t>((u >> 16) & 0xFF),
            static_cast<uint8_t>((u >> 8) & 0xFF),
            static_cast<uint8_t>(u & 0xFF)}});
    }
    for (const auto& ts : song.timeSigs) {
        uint8_t denPow = 2;
        uint8_t d = ts.denominator;
        for (uint8_t p = 0; p < 6; ++p) if ((1u << p) == d) { denPow = p; break; }
        metaEvs.push_back({ts.tick, 1, {0xFF, 0x58, 0x04, ts.numerator, denPow, 24, 8}});
    }
    for (const auto& ks : song.keySigs) {
        metaEvs.push_back({ks.tick, 2, {0xFF, 0x59, 0x02,
            static_cast<uint8_t>(ks.sharpsFlats), static_cast<uint8_t>(ks.isMinor ? 1 : 0)}});
    }
    appendTrack(metaEvs);

    // Musical Tracks
    for (const auto& trk : song.tracks) {
        std::vector<RawEvent> evs;
        if (!trk.name.empty()) {
            std::vector<uint8_t> nm = {0xFF, 0x03};
            writeVLQ(nm, static_cast<uint32_t>(trk.name.size()));
            nm.insert(nm.end(), trk.name.begin(), trk.name.end());
            evs.push_back({0, 0, std::move(nm)});
        }
        uint8_t ch = trk.channel & 0x0F;
        evs.push_back({0, 1, {static_cast<uint8_t>(0xC0 | ch), static_cast<uint8_t>(trk.program & 0x7F)}});
        uint8_t volByte = static_cast<uint8_t>(std::clamp(trk.volume, 0.0f, 1.0f) * 127.0f);
        evs.push_back({0, 2, {static_cast<uint8_t>(0xB0 | ch), 7, volByte}});

        for (const auto& pr : trk.programs) {
            evs.push_back({pr.tick, 1, {static_cast<uint8_t>(0xC0 | (pr.channel & 0x0F)),
                                        static_cast<uint8_t>(pr.program & 0x7F)}});
        }
        for (const auto& cc : trk.controls) {
            evs.push_back({cc.tick, 2, {static_cast<uint8_t>(0xB0 | (cc.channel & 0x0F)),
                                        static_cast<uint8_t>(cc.controller & 0x7F),
                                        static_cast<uint8_t>(cc.value & 0x7F)}});
        }
        for (const auto& pb : trk.pitchBends) {
            int raw = std::clamp<int>(pb.value + 8192, 0, 16383);
            evs.push_back({pb.tick, 2, {static_cast<uint8_t>(0xE0 | (pb.channel & 0x0F)),
                                        static_cast<uint8_t>(raw & 0x7F),
                                        static_cast<uint8_t>((raw >> 7) & 0x7F)}});
        }
        for (const auto& n : trk.notes) {
            uint8_t nc = n.channel & 0x0F;
            uint8_t p = std::min<uint8_t>(n.pitch, 127);
            uint8_t v = std::clamp<uint8_t>(n.velocity, 1, 127);
            evs.push_back({n.startTick, 4, {static_cast<uint8_t>(0x90 | nc), p, v}});
            evs.push_back({n.endTick(), 3, {static_cast<uint8_t>(0x80 | nc), p, 0}});
        }
        appendTrack(evs);
    }

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) { errorMsg = "Cannot write MIDI file: " + path; return false; }
    ofs.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return ofs.good();
}

bool MidiFileIO::saveAs(MidiSong& song, const std::string& newPath, std::string& errorMsg) {
    if (!save(song, newPath, errorMsg)) return false;
    song.sourceFilePath = newPath;
    return true;
}

MidiValidationReport MidiFileIO::validate(const MidiSong& song) {
    MidiValidationReport rep;
    if (song.ppq == 0 || song.ppq > 15360) {
        rep.valid = false;
        rep.issues.push_back({true, -1, 0, "Invalid PPQ value: " + std::to_string(song.ppq)});
    }
    if (song.tempoMap.empty()) {
        rep.issues.push_back({false, -1, 0, "Empty tempo map; defaulting to 120 BPM."});
    }
    for (const auto& te : song.tempoMap) {
        if (te.microsecondsPerQuarter < 150000 || te.microsecondsPerQuarter > 3000000) {
            rep.valid = false;
            rep.issues.push_back({true, -1, te.tick, "Out-of-range tempo value."});
        }
    }
    if (song.tracks.empty()) {
        rep.valid = false;
        rep.issues.push_back({true, -1, 0, "Song contains zero MIDI tracks."});
    }
    for (int ti = 0; ti < static_cast<int>(song.tracks.size()); ++ti) {
        const auto& trk = song.tracks[ti];
        if (trk.channel > 15) {
            rep.valid = false;
            rep.issues.push_back({true, ti, 0, "Track channel > 15."});
        }
        if (trk.program > 127) {
            rep.valid = false;
            rep.issues.push_back({true, ti, 0, "Track GM program > 127."});
        }
        for (const auto& n : trk.notes) {
            if (n.pitch > 127) {
                rep.valid = false;
                rep.issues.push_back({true, ti, n.startTick, "Note pitch > 127."});
            }
            if (n.velocity == 0 || n.velocity > 127) {
                rep.valid = false;
                rep.issues.push_back({true, ti, n.startTick, "Invalid note velocity (must be 1..127)."});
            }
            if (n.durationTicks == 0) {
                rep.valid = false;
                rep.issues.push_back({true, ti, n.startTick, "Zero-duration note (missing Note-Off)."});
            }
            if (n.channel > 15) {
                rep.valid = false;
                rep.issues.push_back({true, ti, n.startTick, "Note channel > 15."});
            }
        }
    }
    return rep;
}

bool MidiFileIO::writeWavFile(const std::string& path, const std::vector<float>& interleavedStereo,
                              int sampleRate, std::string& errorMsg) {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) { errorMsg = "Failed to open WAV output: " + path; return false; }

    const uint16_t channels = 2;
    const uint16_t bitsPerSample = 16;
    const uint32_t numSamples = static_cast<uint32_t>(interleavedStereo.size());
    const uint32_t dataBytes = numSamples * sizeof(int16_t);
    const uint32_t riffSize = 36 + dataBytes;
    const uint32_t byteRate = static_cast<uint32_t>(sampleRate) * channels * (bitsPerSample / 8);
    const uint16_t blockAlign = channels * (bitsPerSample / 8);

    auto w32 = [&](uint32_t v) { ofs.write(reinterpret_cast<const char*>(&v), 4); };
    auto w16 = [&](uint16_t v) { ofs.write(reinterpret_cast<const char*>(&v), 2); };

    ofs.write("RIFF", 4); w32(riffSize); ofs.write("WAVE", 4);
    ofs.write("fmt ", 4); w32(16); w16(1); w16(channels);
    w32(static_cast<uint32_t>(sampleRate)); w32(byteRate); w16(blockAlign); w16(bitsPerSample);
    ofs.write("data", 4); w32(dataBytes);

    std::vector<int16_t> pcm(numSamples);
    for (size_t i = 0; i < numSamples; ++i) {
        float s = std::clamp(interleavedStereo[i], -1.0f, 1.0f);
        pcm[i] = static_cast<int16_t>(std::lrint(s * 32767.0f));
    }
    ofs.write(reinterpret_cast<const char*>(pcm.data()), dataBytes);
    return ofs.good();
}

} // namespace studio
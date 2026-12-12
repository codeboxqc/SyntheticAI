#pragma once
#include "midi/midi_types.hpp"
#include <string>
#include <vector>

namespace studio {

struct MidiValidationIssue {
    bool isError = false; // false = warning
    int trackIndex = -1;
    uint64_t tick = 0;
    std::string message;
};

struct MidiValidationReport {
    bool valid = true;
    std::vector<MidiValidationIssue> issues;
};

class MidiFileIO {
public:
    static bool load(const std::string& path, MidiSong& outSong, std::string& errorMsg);
    static bool save(const MidiSong& song, const std::string& path, std::string& errorMsg);
    static bool saveAs(MidiSong& song, const std::string& newPath, std::string& errorMsg);
    static MidiValidationReport validate(const MidiSong& song);
    static bool writeWavFile(const std::string& path, const std::vector<float>& interleavedStereo,
                             int sampleRate, std::string& errorMsg);
};

} // namespace studio
#pragma once
#include "instruments/instrument_bank.hpp"
#include <string>

namespace studio {

class Sf2Writer {
public:
    // Renders all user CustomSynth presets & OPL3 patches in the bank into a standards-compliant
    // SoundFont 2.01 (.sf2) file so FluidSynth and external DAWs can load every custom instrument.
    static bool writeCustomBankSf2(const InstrumentBank& bank, const std::string& outPath, std::string& errorMsg);
};

} // namespace studio

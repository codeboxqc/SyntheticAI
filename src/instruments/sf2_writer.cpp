#include "instruments/sf2_writer.hpp"
#include "audio/custom_synth.hpp"
#include "audio/opl_synth.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <utility>
#include <vector>

namespace studio {

namespace {

void pushU16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void pushI16(std::vector<uint8_t>& b, int16_t v) { pushU16(b, static_cast<uint16_t>(v)); }
void pushU32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}
void pushFourCC(std::vector<uint8_t>& b, const char cc[4]) {
    b.insert(b.end(), cc, cc + 4);
}
void pushFixedStr20(std::vector<uint8_t>& b, const std::string& s) {
    char buf[20]{};
    std::size_t n = std::min<std::size_t>(s.size(), 19);
    std::memcpy(buf, s.data(), n);
    b.insert(b.end(), reinterpret_cast<uint8_t*>(buf), reinterpret_cast<uint8_t*>(buf) + 20);
}
void pushInfoSubChunk(std::vector<uint8_t>& out, const char id[4], const std::string& text) {
    std::string z = text;
    z.push_back('\0');
    if (z.size() % 2 != 0) z.push_back('\0');
    pushFourCC(out, id);
    pushU32(out, static_cast<uint32_t>(z.size()));
    out.insert(out.end(), z.begin(), z.end());
}
void pushChunk(std::vector<uint8_t>& out, const char id[4], const std::vector<uint8_t>& payload) {
    pushFourCC(out, id);
    pushU32(out, static_cast<uint32_t>(payload.size()));
    out.insert(out.end(), payload.begin(), payload.end());
    if (payload.size() % 2 != 0) out.push_back(0);
}
void pushList(std::vector<uint8_t>& out, const char listType[4], const std::vector<uint8_t>& body) {
    pushFourCC(out, "LIST");
    pushU32(out, static_cast<uint32_t>(4 + body.size()));
    pushFourCC(out, listType);
    out.insert(out.end(), body.begin(), body.end());
    if ((4 + body.size()) % 2 != 0) out.push_back(0);
}

int16_t secondsToTimecents(float sec) {
    double s = std::max(0.005, static_cast<double>(sec));
    double tc = 1200.0 * std::log2(s);
    return static_cast<int16_t>(std::clamp(std::llround(tc), -12000LL, 8000LL));
}

struct RenderedZone {
    std::string sampleName;
    uint8_t loKey = 0;
    uint8_t hiKey = 127;
    uint8_t rootKey = 60;
    uint32_t start = 0;
    uint32_t end = 0;
    uint32_t startLoop = 0;
    uint32_t endLoop = 0;
    bool looping = false;
    int16_t releaseTc = -1200;
};

struct PresetSpec {
    std::string name;
    uint16_t bank = 0;
    uint16_t program = 0;
    std::vector<RenderedZone> zones;
};

// Finds a clean positive-going zero-crossing near targetIdx to make seamless sustain loops
uint32_t findZeroCross(const std::vector<int16_t>& pcm, uint32_t base, uint32_t target, uint32_t lo, uint32_t hi) {
    uint32_t best = std::clamp(target, lo, hi);
    int bestAbs = 32767;
    uint32_t searchLo = (best > lo + 1200) ? (best - 1200) : lo;
    uint32_t searchHi = std::min(hi, best + 1200);
    for (uint32_t i = searchLo; i + 1 < searchHi; ++i) {
        int16_t a = pcm[base + i];
        int16_t b = pcm[base + i + 1];
        if (a <= 0 && b >= 0) {
            int score = std::abs(static_cast<int>(a)) + std::abs(static_cast<int>(b));
            if (score < bestAbs) {
                bestAbs = score;
                best = i;
            }
        }
    }
    return best;
}

void appendNormalizedPcmZone(std::vector<int16_t>& smplData, const std::vector<float>& mono,
                             int sampleRate, bool wantsLoop, float releaseSec,
                             uint8_t loKey, uint8_t hiKey, uint8_t rootKey,
                             const std::string& sampleName, std::vector<RenderedZone>& outZones) {
    float peak = 1e-5f;
    for (float s : mono) peak = std::max(peak, std::abs(s));
    float scale = (peak > 1e-4f) ? (0.78f / peak) : 1.0f;

    uint32_t startIdx = static_cast<uint32_t>(smplData.size());
    const uint32_t count = static_cast<uint32_t>(mono.size());
    smplData.reserve(smplData.size() + count + 48);
    for (float s : mono) {
        float clamped = std::clamp(s * scale, -0.99f, 0.99f);
        smplData.push_back(static_cast<int16_t>(std::llround(clamped * 32767.0f)));
    }
    // SF2 spec §6.1: 46 zero-valued samples mandatory after each sample
    for (int z = 0; z < 46; ++z) smplData.push_back(0);

    RenderedZone rz;
    rz.sampleName = sampleName;
    rz.loKey = loKey;
    rz.hiKey = hiKey;
    rz.rootKey = rootKey;
    rz.start = startIdx;
    rz.end = startIdx + count;
    rz.releaseTc = secondsToTimecents(releaseSec);

    if (wantsLoop && count > static_cast<uint32_t>(sampleRate)) {
        uint32_t relStart = findZeroCross(smplData, startIdx, static_cast<uint32_t>(sampleRate * 0.55),
                                          static_cast<uint32_t>(sampleRate * 0.30),
                                          static_cast<uint32_t>(sampleRate * 0.80));
        uint32_t relEnd = findZeroCross(smplData, startIdx, static_cast<uint32_t>(sampleRate * 1.25),
                                        relStart + 2048,
                                        count - 256);
        if (relEnd > relStart + 512) {
            rz.startLoop = startIdx + relStart;
            rz.endLoop = startIdx + relEnd;
            rz.looping = true;
        }
    }
    if (!rz.looping) {
        rz.startLoop = startIdx + std::min<uint32_t>(count / 4, count > 16 ? count - 16 : 0);
        rz.endLoop = startIdx + (count > 8 ? count - 8 : count);
    }
    outZones.push_back(std::move(rz));
}

} // namespace

bool Sf2Writer::writeCustomBankSf2(const InstrumentBank& bank, const std::string& outPath, std::string& errorMsg) {
    constexpr int kSampleRate = 44100;
    const auto& customs = bank.userCustomPresets();
    const auto& opls = bank.userOplPatches();
    if (customs.empty() && opls.empty()) {
        errorMsg = "No custom instruments to export into custom.sf2.";
        return false;
    }

    static constexpr uint8_t kZoneLo[3]   = {0,  55, 67};
    static constexpr uint8_t kZoneHi[3]   = {54, 66, 127};
    static constexpr uint8_t kZoneRoot[3] = {48, 60, 72}; // C3, C4, C5
    static constexpr const char* kZoneTag[3] = {"_C3", "_C4", "_C5"};

    std::vector<int16_t> smplData;
    std::vector<PresetSpec> presets;

    uint16_t curBank = 0;
    uint16_t curProg = 0;
    auto allocProg = [&]() -> std::pair<uint16_t, uint16_t> {
        auto r = std::make_pair(curBank, curProg);
        curProg++;
        if (curProg >= 128) { curProg = 0; curBank++; }
        return r;
    };

    // 1. Bake all user CustomSynth presets one by one
    for (const auto& cs : customs) {
        auto [b, p] = allocProg();
        PresetSpec ps;
        ps.name = cs.name.empty() ? ("Custom " + std::to_string(p + 1)) : cs.name;
        ps.bank = b;
        ps.program = p;

        bool wantsLoop = (cs.sustainLevel >= 0.18f);
        int holdFrames = wantsLoop ? static_cast<int>(kSampleRate * 1.45) : static_cast<int>(kSampleRate * 1.15);
        int tailFrames = wantsLoop ? static_cast<int>(kSampleRate * 0.10) : static_cast<int>(kSampleRate * 0.65);

        for (int zi = 0; zi < 3; ++zi) {
            CustomSynth synth;
            synth.setSampleRate(kSampleRate);
            synth.loadBank(bank);
            synth.setChannelPresetOverride(0, cs);
            synth.noteOn(0, kZoneRoot[zi], 112);

            std::vector<float> L(holdFrames + tailFrames, 0.0f);
            std::vector<float> R(holdFrames + tailFrames, 0.0f);
            synth.renderAdditive(L.data(), R.data(), holdFrames);
            synth.noteOff(0, kZoneRoot[zi]);
            synth.renderAdditive(L.data() + holdFrames, R.data() + holdFrames, tailFrames);

            std::vector<float> mono(L.size());
            for (size_t i = 0; i < L.size(); ++i) mono[i] = 0.5f * (L[i] + R[i]);

            std::string sname = ps.name.substr(0, 15) + kZoneTag[zi];
            appendNormalizedPcmZone(smplData, mono, kSampleRate, wantsLoop, cs.releaseSec,
                                    kZoneLo[zi], kZoneHi[zi], kZoneRoot[zi], sname, ps.zones);
        }
        presets.push_back(std::move(ps));
    }

    // 2. Bake all user AdLib OPL3 patches one by one as well
    for (const auto& op : opls) {
        auto [b, p] = allocProg();
        PresetSpec ps;
        ps.name = op.name.empty() ? ("OPL " + std::to_string(p + 1)) : op.name;
        ps.bank = b;
        ps.program = p;

        bool wantsLoop = op.car.egt && (op.car.sl <= 10);
        int holdFrames = wantsLoop ? static_cast<int>(kSampleRate * 1.45) : static_cast<int>(kSampleRate * 1.15);
        int tailFrames = wantsLoop ? static_cast<int>(kSampleRate * 0.10) : static_cast<int>(kSampleRate * 0.65);

        for (int zi = 0; zi < 3; ++zi) {
            OplSynth synth;
            synth.setSampleRate(kSampleRate);
            synth.loadBank(bank);
            synth.setChannelPatchOverride(0, op);
            synth.noteOn(0, kZoneRoot[zi], 112);

            std::vector<float> L(holdFrames + tailFrames, 0.0f);
            std::vector<float> R(holdFrames + tailFrames, 0.0f);
            synth.renderAdditive(L.data(), R.data(), holdFrames);
            synth.noteOff(0, kZoneRoot[zi]);
            synth.renderAdditive(L.data() + holdFrames, R.data() + holdFrames, tailFrames);

            std::vector<float> mono(L.size());
            for (size_t i = 0; i < L.size(); ++i) mono[i] = 0.5f * (L[i] + R[i]);

            std::string sname = ps.name.substr(0, 15) + kZoneTag[zi];
            float estRel = std::clamp(0.15f + (15 - op.car.rr) * 0.08f, 0.08f, 1.8f);
            appendNormalizedPcmZone(smplData, mono, kSampleRate, wantsLoop, estRel,
                                    kZoneLo[zi], kZoneHi[zi], kZoneRoot[zi], sname, ps.zones);
        }
        presets.push_back(std::move(ps));
    }

    // Build INFO list
    std::vector<uint8_t> infoBody;
    {
        std::vector<uint8_t> ifil;
        pushU16(ifil, 2); // Major version 2
        pushU16(ifil, 1); // Minor version 1 (SoundFont 2.01)
        pushChunk(infoBody, "ifil", ifil);
        pushInfoSubChunk(infoBody, "isng", "EMU8000");
        pushInfoSubChunk(infoBody, "INAM", "SyntheticAI Custom Bank");
        pushInfoSubChunk(infoBody, "ISFT", "SDL3 AI MIDI Studio");
    }

    // Build sdta list
    std::vector<uint8_t> sdtaBody;
    {
        pushFourCC(sdtaBody, "smpl");
        uint32_t smplBytes = static_cast<uint32_t>(smplData.size() * sizeof(int16_t));
        pushU32(sdtaBody, smplBytes);
        sdtaBody.reserve(sdtaBody.size() + smplBytes);
        for (int16_t s : smplData) pushI16(sdtaBody, s);
    }

    // Build pdta subchunks
    std::vector<uint8_t> phdr, pbag, pmod, pgen, inst, ibag, imod, igen, shdr;

    uint16_t pbagIdx = 0;
    uint16_t pgenIdx = 0;
    uint16_t ibagIdx = 0;
    uint16_t igenIdx = 0;
    uint16_t sampleIdx = 0;

    for (size_t pi = 0; pi < presets.size(); ++pi) {
        const auto& ps = presets[pi];

        // phdr (38 bytes)
        pushFixedStr20(phdr, ps.name);
        pushU16(phdr, ps.program);
        pushU16(phdr, ps.bank);
        pushU16(phdr, pbagIdx);
        pushU32(phdr, 0); // library
        pushU32(phdr, 0); // genre
        pushU32(phdr, 0); // morphology

        // pbag (4 bytes): points to single instrument generator
        pushU16(pbag, pgenIdx);
        pushU16(pbag, 0);
        pbagIdx++;

        // pgen (4 bytes): oper 41 = instrument
        pushU16(pgen, 41);
        pushU16(pgen, static_cast<uint16_t>(pi));
        pgenIdx++;

        // inst (22 bytes)
        pushFixedStr20(inst, ps.name);
        pushU16(inst, ibagIdx);

        for (const auto& z : ps.zones) {
            // ibag (4 bytes)
            pushU16(ibag, igenIdx);
            pushU16(ibag, 0);
            ibagIdx++;

            // igen 1: keyRange (oper 43) — loKey in low byte, hiKey in high byte
            pushU16(igen, 43);
            pushU16(igen, static_cast<uint16_t>(z.loKey | (static_cast<uint16_t>(z.hiKey) << 8)));
            igenIdx++;

            // igen 2: releaseVolEnv (oper 38)
            pushU16(igen, 38);
            pushI16(igen, z.releaseTc);
            igenIdx++;

            // igen 3: sampleModes (oper 54) — 1 = continuous loop while held, 0 = one-shot
            pushU16(igen, 54);
            pushU16(igen, z.looping ? 1 : 0);
            igenIdx++;

            // igen 4: overridingRootKey (oper 58)
            pushU16(igen, 58);
            pushU16(igen, z.rootKey);
            igenIdx++;

            // igen 5: sampleID (oper 53) — MUST be last generator in zone!
            pushU16(igen, 53);
            pushU16(igen, sampleIdx);
            igenIdx++;

            // shdr (46 bytes)
            pushFixedStr20(shdr, z.sampleName);
            pushU32(shdr, z.start);
            pushU32(shdr, z.end);
            pushU32(shdr, z.startLoop);
            pushU32(shdr, z.endLoop);
            pushU32(shdr, kSampleRate);
            shdr.push_back(z.rootKey);  // originalPitch
            shdr.push_back(0);          // pitchCorrection (int8)
            pushU16(shdr, 0);           // sampleLink
            pushU16(shdr, 1);           // monoSample = 1

            sampleIdx++;
        }
    }

    // Mandatory SF2 terminal sentinel records
    // EOP (phdr)
    pushFixedStr20(phdr, "EOP");
    pushU16(phdr, 0); pushU16(phdr, 0); pushU16(phdr, pbagIdx);
    pushU32(phdr, 0); pushU32(phdr, 0); pushU32(phdr, 0);
    // terminal pbag
    pushU16(pbag, pgenIdx); pushU16(pbag, 0);
    // terminal pmod (10 zero bytes)
    pmod.resize(10, 0);
    // terminal pgen (4 zero bytes)
    pushU16(pgen, 0); pushU16(pgen, 0);
    // EOI (inst)
    pushFixedStr20(inst, "EOI");
    pushU16(inst, ibagIdx);
    // terminal ibag
    pushU16(ibag, igenIdx); pushU16(ibag, 0);
    // terminal imod (10 zero bytes)
    imod.resize(10, 0);
    // terminal igen (4 zero bytes)
    pushU16(igen, 0); pushU16(igen, 0);
    // EOS (shdr - 46 bytes)
    pushFixedStr20(shdr, "EOS");
    for (int i = 0; i < 26; ++i) shdr.push_back(0);

    std::vector<uint8_t> pdtaBody;
    pushChunk(pdtaBody, "phdr", phdr);
    pushChunk(pdtaBody, "pbag", pbag);
    pushChunk(pdtaBody, "pmod", pmod);
    pushChunk(pdtaBody, "pgen", pgen);
    pushChunk(pdtaBody, "inst", inst);
    pushChunk(pdtaBody, "ibag", ibag);
    pushChunk(pdtaBody, "imod", imod);
    pushChunk(pdtaBody, "igen", igen);
    pushChunk(pdtaBody, "shdr", shdr);

    // Assemble top-level RIFF sfbk
    std::vector<uint8_t> riffBody;
    pushList(riffBody, "INFO", infoBody);
    pushList(riffBody, "sdta", sdtaBody);
    pushList(riffBody, "pdta", pdtaBody);

    std::vector<uint8_t> fileBytes;
    fileBytes.reserve(12 + riffBody.size());
    pushFourCC(fileBytes, "RIFF");
    pushU32(fileBytes, static_cast<uint32_t>(4 + riffBody.size()));
    pushFourCC(fileBytes, "sfbk");
    fileBytes.insert(fileBytes.end(), riffBody.begin(), riffBody.end());

    std::error_code ec;
    auto parent = std::filesystem::path(outPath).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);

    std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        errorMsg = "Could not open output file for writing: " + outPath;
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(fileBytes.data()), static_cast<std::streamsize>(fileBytes.size()));
    if (!ofs.good()) {
        errorMsg = "Failed while writing SoundFont file: " + outPath;
        return false;
    }
    return true;
}

} // namespace studio

#pragma once

namespace SimpleDSPParameters
{
    constexpr int Bands = 16;
    constexpr float EqGainRange = 18.f;
    enum Param
    {
        EqOn, E1F, E1G, E1Q, E2F, E2G, E2Q, E3F, E3G, E3Q, E4F, E4G, E4Q,
        RevOn, Room, Decay, Damp, Mix, LoudOn, Target, Lra, TruePeak,
        LimOn, LimInput, Limit, Release, Ceiling, Lookahead, Adaptive,
        LoudBoostOnly, LoudLookahead, LoudUpdateMs,
        ExciterOn, ExciterFrequency, ExciterDrive, ExciterAmount, ExciterTone, ExciterEven, ExciterOutput,
        ExtraBands,
        BandTypes = ExtraBands + (Bands - 4) * 3,
        BandEnabled = BandTypes + Bands,
        BandPresent = BandEnabled + Bands,
        ParamCount = BandPresent + Bands
    };
    inline int bandFrequency(int band) { return band < 4 ? E1F + band * 3 : ExtraBands + (band - 4) * 3; }
    inline int bandGain(int band) { return bandFrequency(band) + 1; }
    inline int bandQuality(int band) { return bandFrequency(band) + 2; }
    inline bool isBandValue(int index, int offset)
    {
        return (index >= E1F && index <= E4Q && (index - E1F) % 3 == offset) ||
               (index >= ExtraBands && index < BandTypes && (index - ExtraBands) % 3 == offset);
    }
    inline bool isBandType(int index) { return index >= BandTypes && index < BandEnabled; }
    inline bool toggle(int index)
    {
        return index == EqOn || index == RevOn || index == LoudOn || index == LimOn ||
               index == Adaptive || index == LoudBoostOnly || index == ExciterOn ||
               (index >= BandEnabled && index < ParamCount);
    }
    inline const char* filterName(int type)
    {
        static const char* labels[] = {"Bell", "High pass", "Low pass", "Notch", "Band pass", "Low shelf", "High shelf"};
        return type >= 0 && type < 7 ? labels[type] : labels[0];
    }
    inline const char* parameterName(int index)
    {
        static const char* labels[] = {
            "EQ On", "EQ1 Freq", "EQ1 Gain", "EQ1 Q", "EQ2 Freq", "EQ2 Gain", "EQ2 Q",
            "EQ3 Freq", "EQ3 Gain", "EQ3 Q", "EQ4 Freq", "EQ4 Gain", "EQ4 Q", "Rev On",
            "Room", "Decay", "Damping", "Mix", "Loud On", "Target", "LRA", "TruePk", "Lim On",
            "Input", "Limit", "Release", "Ceiling", "Lookahead", "Adaptive", "Boost Only", "Loud Look", "Update",
            "Exc On", "Frequency", "Drive", "Amount", "Tone", "Even", "Output"};
        if (index >= 0 && index < ExtraBands) return labels[index];
        if (isBandValue(index, 0)) return "EQ Freq";
        if (isBandValue(index, 1)) return "EQ Gain";
        if (isBandValue(index, 2)) return "EQ Q";
        if (isBandType(index)) return "EQ Type";
        if (index >= BandEnabled && index < BandPresent) return "EQ Active";
        if (index >= BandPresent && index < ParamCount) return "EQ Node";
        return "";
    }
}

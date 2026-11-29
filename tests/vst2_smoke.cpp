#include "aeffectx.h"
#include "../simpledsp_parameters.h"
#include <windows.h>
#include <imm.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

static VstInt32 requestedEditorWidth = 0;
static VstInt32 requestedEditorHeight = 0;

static VstIntPtr VSTCALLBACK host(AEffect*, VstInt32 opcode, VstInt32 index, VstIntPtr value, void*, float) {
    if (opcode == audioMasterVersion) return 2400;
    if (opcode == audioMasterSizeWindow) {
        requestedEditorWidth = index;
        requestedEditorHeight = static_cast<VstInt32>(value);
        return 1;
    }
    if (opcode == audioMasterUpdateDisplay) return 1;
    return 0;
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    // Keep third-party IMEs out of the synthetic editor lifecycle test. Some
    // IMEs are not AddressSanitizer-clean and otherwise obscure plugin errors.
    ImmDisableIME(static_cast<DWORD>(-1));
    HMODULE module = LoadLibraryA(argv[1]);
    if (!module) { std::fprintf(stderr, "LoadLibrary failed: %lu\n", GetLastError()); return 3; }
    using Main = AEffect* (*)(audioMasterCallback);
    auto mainEntry = reinterpret_cast<Main>(GetProcAddress(module, "VSTPluginMain"));
    if (!mainEntry) return 4;
    AEffect* effect = mainEntry(host);
    if (!effect || effect->magic != kEffectMagic || effect->numInputs != 2 ||
        effect->numOutputs != 2 || effect->numParams != SimpleDSPParameters::ParamCount || !(effect->flags & effFlagsHasEditor)) return 5;
    if (effect->getParameter(effect, 0) >= 0.5f || effect->getParameter(effect, 13) >= 0.5f ||
        effect->getParameter(effect, 18) >= 0.5f || effect->getParameter(effect, 22) >= 0.5f ||
        effect->getParameter(effect, SimpleDSPParameters::ExciterOn) >= 0.5f) return 15;
    effect->dispatcher(effect, effOpen, 0, 0, nullptr, 0);
    effect->dispatcher(effect, effSetSampleRate, 0, 0, nullptr, 48000.f);
    effect->dispatcher(effect, effSetBlockSize, 0, 256, nullptr, 0);
    effect->dispatcher(effect, effMainsChanged, 0, 1, nullptr, 0);
    constexpr int frames = 256;
    std::vector<float> inL(frames), inR(frames), outL(frames), outR(frames);
    float* inputs[2] = {inL.data(), inR.data()};
    float* outputs[2] = {outL.data(), outR.data()};
    bool heard = false;
    float bypassError = 0.f;
    double phase = 0;
    for (int block = 0; block < 8; ++block) {
        for (int i = 0; i < frames; ++i) {
            inL[i] = inR[i] = 0.5f * std::sin(static_cast<float>(phase));
            phase += 2.0 * 3.14159265358979323846 * 1000.0 / 48000.0;
        }
        effect->processReplacing(effect, inputs, outputs, frames);
        for (int i = 0; i < frames; ++i) {
            if (!std::isfinite(outL[i]) || !std::isfinite(outR[i]) || std::fabs(outL[i]) > 1.01f) return 6;
            heard = heard || std::fabs(outL[i]) > 0.01f;
            bypassError = std::max(bypassError, std::fabs(outL[i] - inL[i]));
        }
    }
    if (!heard) return 7;
    if (bypassError > 0.000001f) return 19;

    effect->setParameter(effect, 0, 1.f);
    effect->setParameter(effect, 1, std::log(1000.f / 20.f) / std::log(20000.f / 20.f));
    effect->setParameter(effect, 2, 1.f);
    float eqPeak = 0.f;
    for (int block = 0; block < 40; ++block) {
        for (int i = 0; i < frames; ++i) {
            inL[i] = inR[i] = 0.1f * std::sin(static_cast<float>(phase));
            phase += 2.0 * 3.14159265358979323846 * 1000.0 / 48000.0;
        }
        effect->processReplacing(effect, inputs, outputs, frames);
        if (block > 30) for (float sample : outL) eqPeak = std::max(eqPeak, std::fabs(sample));
    }
    if (eqPeak < 0.45f) return 20;
    effect->setParameter(effect, 0, 0.f);
    effect->setParameter(effect, 2, 0.5f);

    effect->setParameter(effect, 22, 1.f);
    effect->setParameter(effect, 23, 1.f);
    float limitedPeak = 0.f;
    for (int block = 0; block < 12; ++block) {
        for (int i = 0; i < frames; ++i) {
            inL[i] = inR[i] = 0.9f * std::sin(static_cast<float>(phase));
            phase += 2.0 * 3.14159265358979323846 * 1000.0 / 48000.0;
        }
        effect->processReplacing(effect, inputs, outputs, frames);
        for (float sample : outL) limitedPeak = std::max(limitedPeak, std::fabs(sample));
    }
    if (limitedPeak > 0.902f || limitedPeak < 0.1f) return 21;
    effect->setParameter(effect, 22, 0.f);

    effect->setParameter(effect, 18, 1.f);
    float normalizedPeak = 0.f;
    for (int block = 0; block < 950; ++block) {
        for (int i = 0; i < frames; ++i) {
            inL[i] = inR[i] = 0.03f * std::sin(static_cast<float>(phase));
            phase += 2.0 * 3.14159265358979323846 * 1000.0 / 48000.0;
        }
        effect->processReplacing(effect, inputs, outputs, frames);
        if (block > 900) for (float sample : outL) normalizedPeak = std::max(normalizedPeak, std::fabs(sample));
    }
    if (normalizedPeak < 0.06f || normalizedPeak > 0.91f) return 22;
    effect->setParameter(effect, 18, 0.f);
    std::fill(inL.begin(), inL.end(), 0.f);
    std::fill(inR.begin(), inR.end(), 0.f);
    effect->processReplacing(effect, inputs, outputs, frames);

    char display[32]{};
    effect->dispatcher(effect, effGetParamDisplay, 31, 0, display, 0);
    if (std::strcmp(display, "1000 ms") != 0) return 25;
    effect->setParameter(effect, 31, 0.f);
    effect->dispatcher(effect, effGetParamDisplay, 31, 0, display, 0);
    if (std::strcmp(display, "100 ms") != 0) return 26;
    effect->setParameter(effect, 31, 1.f);
    effect->dispatcher(effect, effGetParamDisplay, 31, 0, display, 0);
    if (std::strcmp(display, "3000 ms") != 0) return 27;
    effect->setParameter(effect, 31, 9.f / 29.f);

    effect->setParameter(effect, 30, 1.f);
    effect->setParameter(effect, 18, 1.f);
    if (effect->initialDelay != 2400) return 28;
    int firstLoud = -1;
    for (int block = 0; block < 11; ++block) {
        std::fill(inL.begin(), inL.end(), 0.f);
        std::fill(inR.begin(), inR.end(), 0.f);
        if (block == 0) inL[0] = inR[0] = .1f;
        effect->processReplacing(effect, inputs, outputs, frames);
        for (int i = 0; i < frames; ++i)
            if (firstLoud < 0 && std::fabs(outL[i]) > .05f) firstLoud = block * frames + i;
    }
    if (firstLoud != 2400) return 29;
    effect->setParameter(effect, 18, 0.f);
    effect->processReplacing(effect, inputs, outputs, frames);
    effect->setParameter(effect, 27, 1.f);
    effect->setParameter(effect, 22, 1.f);
    int firstLimiter = -1;
    for (int block = 0; block < 11; ++block) {
        std::fill(inL.begin(), inL.end(), 0.f);
        std::fill(inR.begin(), inR.end(), 0.f);
        if (block == 0) inL[0] = inR[0] = .1f;
        effect->processReplacing(effect, inputs, outputs, frames);
        for (int i = 0; i < frames; ++i)
            if (firstLimiter < 0 && std::fabs(outL[i]) > .05f) firstLimiter = block * frames + i;
    }
    if (firstLimiter != 2400) return 34;
    effect->setParameter(effect, 18, 1.f);
    if (effect->initialDelay != 4800) return 30;
    effect->setParameter(effect, 18, 0.f);
    if (effect->initialDelay != 2400) return 31;
    effect->setParameter(effect, 22, 0.f);
    if (effect->initialDelay != 0) return 32;

    // A loud input should be reduced toward a quiet target only when boost-only is off.
    auto runLoud = [&](bool boostOnly) {
        effect->setParameter(effect, 18, 0.f);
        effect->processReplacing(effect, inputs, outputs, frames);
        effect->setParameter(effect, 19, 40.f / 65.f); // -30 LUFS
        effect->setParameter(effect, 30, 0.f);
        effect->setParameter(effect, 31, 0.f); // 100 ms updates
        effect->setParameter(effect, 29, boostOnly ? 1.f : 0.f);
        effect->setParameter(effect, 18, 1.f);
        double sum = 0;
        for (int block = 0; block < 1000; ++block) {
            for (int i = 0; i < frames; ++i) {
                inL[i] = inR[i] = .2f * std::sin(static_cast<float>(phase));
                phase += 2.0 * 3.14159265358979323846 * 1000.0 / 48000.0;
            }
            effect->processReplacing(effect, inputs, outputs, frames);
            if (block > 900) for (float sample : outL) sum += sample * sample;
        }
        return std::sqrt(sum / (99 * frames));
    };
    const double reducedRms = runLoud(false);
    const double boostOnlyRms = runLoud(true);
    if (reducedRms >= boostOnlyRms * .8 || boostOnlyRms < .13) return 33;
    effect->setParameter(effect, 18, 0.f);

    effect->setParameter(effect, 13, 1.f);
    effect->setParameter(effect, 17, 1.f);
    Sleep(250);
    bool reverbHeard = false;
    for (int block = 0; block < 40; ++block) {
        std::fill(inL.begin(), inL.end(), 0.f);
        std::fill(inR.begin(), inR.end(), 0.f);
        if (block == 0) inL[0] = inR[0] = 1.f;
        effect->processReplacing(effect, inputs, outputs, frames);
        for (float sample : outL) reverbHeard = reverbHeard || std::fabs(sample) > 0.00001f;
    }
    if (!reverbHeard) return 23;
    effect->setParameter(effect, 13, 0.f);
    effect->setParameter(effect, 14, 0.5f);
    {
        using namespace SimpleDSPParameters;
        const int lastBand = Bands - 1;
        effect->setParameter(effect, bandFrequency(lastBand), std::log(50.f) / std::log(1000.f));
        effect->setParameter(effect, bandGain(lastBand), 1.f);
        effect->setParameter(effect, BandPresent + lastBand, 1.f);
        effect->setParameter(effect, EqOn, 1.f);
        float peak = 0.f;
        for (int block = 0; block < 40; block++) {
            for (int frame = 0; frame < frames; frame++) {
                inL[frame] = .1f * std::sin(static_cast<float>(phase));
                inR[frame] = 0.f;
                phase += 2.0 * 3.14159265358979323846 * 1000.0 / 48000.0;
            }
            effect->processReplacing(effect, inputs, outputs, frames);
            if (block > 30) for (float sample : outL) peak = std::max(peak, std::fabs(sample));
            for (float sample : outR) if (sample != 0.f) return 42;
        }
        if (peak < .45f) return 43;
        effect->setParameter(effect, BandPresent + lastBand, 0.f);
        effect->setParameter(effect, EqOn, 0.f);
        effect->setParameter(effect, ExciterFrequency, std::log(15.f) / std::log(600.f));
        effect->setParameter(effect, ExciterDrive, 1.f);
        effect->setParameter(effect, ExciterAmount, 1.f);
        effect->setParameter(effect, ExciterOn, 1.f);
        double excitation = 0;
        for (int block = 0; block < 40; block++) {
            for (int frame = 0; frame < frames; frame++) {
                inL[frame] = .3f * std::sin(static_cast<float>(phase));
                inR[frame] = 0.f;
                phase += 2.0 * 3.14159265358979323846 * 2000.0 / 48000.0;
            }
            effect->processReplacing(effect, inputs, outputs, frames);
            for (int frame = 0; frame < frames; frame++) {
                if (!std::isfinite(outL[frame]) || outR[frame] != 0.f) return 44;
                if (block > 10) excitation += std::fabs(outL[frame] - inL[frame]);
            }
        }
        if (excitation < 1.0) return 45;
        effect->setParameter(effect, ExciterOn, 0.f);
        for (int block = 0; block < 4; block++) effect->processReplacing(effect, inputs, outputs, frames);
        if (outL != inL || outR != inR) return 46;
        effect->setParameter(effect, ExciterDrive, .5f);
        effect->setParameter(effect, ExciterAmount, .15f);
        const float previous = effect->getParameter(effect, ExciterDrive);
        effect->setParameter(effect, ExciterDrive, std::numeric_limits<float>::quiet_NaN());
        effect->setParameter(effect, ExciterDrive, std::numeric_limits<float>::infinity());
        if (effect->getParameter(effect, ExciterDrive) != previous) return 47;
    }
    ERect* rect = nullptr;
    if (!effect->dispatcher(effect, effEditGetRect, 0, 0, &rect, 0) || !rect || rect->right < 920 || rect->bottom < 650 ||
        std::abs(rect->right * 650 - rect->bottom * 920) > 920) return 8;
    const int editorWidth = rect->right;
    const int editorHeight = rect->bottom;
    auto editorPoint = [editorWidth, editorHeight](int x, int y) {
        return MAKELPARAM(MulDiv(x, editorWidth, 920), MulDiv(y, editorHeight, 650));
    };
    HWND parent = CreateWindowExW(0, L"STATIC", L"host", WS_OVERLAPPEDWINDOW, 0, 0, 1000, 750, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!parent || !effect->dispatcher(effect, effEditOpen, 0, 0, parent, 0)) return 9;
    effect->dispatcher(effect, effEditIdle, 0, 0, nullptr, 0);
    HWND editor = GetWindow(parent, GW_CHILD);
    if (!editor) return 10;
    const float eqBefore = effect->getParameter(effect, 0);
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, editorPoint(120, 325));
    SendMessageW(editor, WM_LBUTTONUP, 0, editorPoint(120, 325));
    const float eqAfter = effect->getParameter(effect, 0);
    if ((eqBefore >= 0.5f) == (eqAfter >= 0.5f)) return 11;
    const float gainBefore = effect->getParameter(effect, 2);
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, editorPoint(520, 503));
    SendMessageW(editor, WM_MOUSEMOVE, MK_LBUTTON, editorPoint(620, 475));
    SendMessageW(editor, WM_LBUTTONUP, 0, editorPoint(620, 475));
    if (effect->getParameter(effect, 2) <= gainBefore) return 12;
    using namespace SimpleDSPParameters;
    auto click = [&](int positionX, int positionY) {
        SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, editorPoint(positionX, positionY));
        SendMessageW(editor, WM_LBUTTONUP, 0, editorPoint(positionX, positionY));
    };
    click(235, 412);
    if (effect->getParameter(effect, BandPresent + 4) < .5f) return 35;
    click(500, 412);
    if (std::fabs(effect->getParameter(effect, BandTypes + 4) - 1.f / 6.f) > .001f) return 36;
    click(690, 412);
    if (effect->getParameter(effect, BandEnabled + 4) >= .5f) return 37;
    click(300, 412);
    if (effect->getParameter(effect, BandPresent + 4) >= .5f) return 38;
    click(380, 412);
    UpdateWindow(editor);
    for (int band = 0; band < Bands; band++)
        if (effect->getParameter(effect, BandPresent + band) >= .5f) return 48;
    for (int band = 0; band < Bands + 1; band++) click(235, 412);
    for (int band = 0; band < Bands; band++)
        if (effect->getParameter(effect, BandPresent + band) < .5f) return 49;
    UpdateWindow(editor);
    const int orderedModules[] = {EqOn, ExciterOn, RevOn, LoudOn, LimOn};
    for (int module = 0; module < 5; module++) {
        float previous[5];
        for (int position = 0; position < 5; position++)
            previous[position] = effect->getParameter(effect, orderedModules[position]);
        click(150 + module * 158, 325);
        for (int position = 0; position < 5; position++) {
            float expected = position == module ? (previous[position] >= .5f ? 0.f : 1.f) : previous[position];
            if (effect->getParameter(effect, orderedModules[position]) != expected) return 53;
        }
        click(150 + module * 158, 325);
    }
    click(250, 365);
    click(380, 410);
    HWND exciterEdit = GetWindow(editor, GW_CHILD);
    if (!exciterEdit) return 39;
    SetWindowTextA(exciterEdit, "4000");
    SendMessageW(exciterEdit, WM_KEYDOWN, VK_RETURN, 0);
    SendMessageW(editor, WM_APP + 37, 1, 0);
    float expectedFrequency = std::log(4000.f / 20.f) / std::log(12000.f / 20.f);
    if (std::fabs(effect->getParameter(effect, ExciterFrequency) - expectedFrequency) > .001f) return 40;
    click(330, 325);
    if (effect->getParameter(effect, ExciterOn) < .5f) return 41;
    click(330, 325);
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, editorPoint(440, 365));
    SendMessageW(editor, WM_LBUTTONUP, 0, editorPoint(440, 365));
    const float roomBefore = effect->getParameter(effect, 14);
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, editorPoint(180, 425));
    SendMessageW(editor, WM_MOUSEMOVE, MK_LBUTTON, editorPoint(350, 425));
    SendMessageW(editor, WM_LBUTTONUP, 0, editorPoint(350, 425));
    if (effect->getParameter(effect, 14) <= roomBefore) return 16;
    HWND valueEdit = nullptr;
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, editorPoint(360, 410));
    SendMessageW(editor, WM_LBUTTONUP, 0, editorPoint(360, 410));
    valueEdit = GetWindow(editor, GW_CHILD);
    if (!valueEdit) return 17;
    SetWindowTextA(valueEdit, "75");
    SendMessageW(valueEdit, WM_KEYDOWN, VK_RETURN, 0);
    SendMessageW(editor, WM_APP + 37, 1, 0);
    if (effect->getParameter(effect, 14) < 0.74f || effect->getParameter(effect, 14) > 0.76f) return 18;
    // Exercise the live gain readouts on the loudness and limiter tabs.
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, editorPoint(620, 365));
    SendMessageW(editor, WM_LBUTTONUP, 0, editorPoint(620, 365));
    UpdateWindow(editor);
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, editorPoint(800, 365));
    SendMessageW(editor, WM_LBUTTONUP, 0, editorPoint(800, 365));
    UpdateWindow(editor);
    SendMessageW(editor, WM_DPICHANGED, MAKELPARAM(144, 144), 0);
    RECT scaledClient{};
    GetClientRect(editor, &scaledClient);
    InvalidateRect(editor, nullptr, FALSE);
    UpdateWindow(editor);
    if (scaledClient.right != 1380 || scaledClient.bottom != 975 ||
        requestedEditorWidth != 1380 || requestedEditorHeight != 975) return 24;
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(100, 550));
    SendMessageW(editor, WM_LBUTTONUP, 0, MAKELPARAM(100, 550));
    InvalidateRect(editor, nullptr, FALSE);
    UpdateWindow(editor);
    effect->dispatcher(effect, effEditClose, 0, 0, nullptr, 0);
    DestroyWindow(parent);
    parent = CreateWindowExW(0, L"STATIC", L"host", WS_OVERLAPPEDWINDOW, 0, 0, 1000, 750, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!parent || !effect->dispatcher(effect, effEditOpen, 0, 0, parent, 0)) return 13;
    DestroyWindow(parent);
    parent = CreateWindowExW(0, L"STATIC", L"host", WS_OVERLAPPEDWINDOW, 0, 0, 1000, 750, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!parent || !effect->dispatcher(effect, effEditOpen, 0, 0, parent, 0)) return 14;
    effect->dispatcher(effect, effEditClose, 0, 0, nullptr, 0);
    DestroyWindow(parent);
    effect->dispatcher(effect, effMainsChanged, 0, 0, nullptr, 0);
    std::vector<float> savedParameters(ParamCount);
    for (int parameter = 0; parameter < ParamCount; parameter++)
        savedParameters[parameter] = effect->getParameter(effect, parameter);
    effect->dispatcher(effect, effClose, 0, 0, nullptr, 0);
    effect = mainEntry(host);
    if (!effect) return 50;
    effect->dispatcher(effect, effOpen, 0, 0, nullptr, 0);
    for (int parameter = 0; parameter < ParamCount; parameter++) {
        effect->setParameter(effect, parameter, savedParameters[parameter]);
        if (effect->getParameter(effect, parameter) != savedParameters[parameter]) return 51;
    }
    effect->setParameter(effect, EqOn, 1.f);
    effect->setParameter(effect, ExciterOn, 1.f);
    for (int rate : {8000, 44100, 96000, 192000}) {
        effect->dispatcher(effect, effSetSampleRate, 0, 0, nullptr, static_cast<float>(rate));
        effect->dispatcher(effect, effMainsChanged, 0, 1, nullptr, 0);
        for (int block = 0; block < 20; block++) {
            effect->setParameter(effect, BandTypes + block % Bands, (block % 7) / 6.f);
            effect->setParameter(effect, bandFrequency(block % Bands), block % 2 ? 1.f : 0.f);
            effect->setParameter(effect, bandQuality(block % Bands), block % 2 ? 1.f : 0.f);
            effect->processReplacing(effect, inputs, outputs, frames);
            for (int frame = 0; frame < frames; frame++)
                if (!std::isfinite(outL[frame]) || !std::isfinite(outR[frame])) return 52;
        }
        effect->dispatcher(effect, effMainsChanged, 0, 0, nullptr, 0);
    }
    effect->dispatcher(effect, effClose, 0, 0, nullptr, 0);
    FreeLibrary(module);
    return 0;
}

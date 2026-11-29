#include "simpledsp_editor.h"
#include "simpledsp_parameters.h"
#include "parametric_eq.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#include <windowsx.h>

namespace
{
    using namespace SimpleDSPParameters;
    constexpr int Width = 920, Height = 650, WaveMax = 16384, ModuleCount = 5;
    constexpr UINT CommitEditMessage = WM_APP + 37;
    constexpr int SwitchTop = 314, TabTop = 350, ContentTop = 398;
    constexpr int GraphLeft = 50, GraphRight = 880, GraphTop = 448, GraphBottom = 558;
    constexpr int moduleParams[ModuleCount] = {EqOn, ExciterOn, RevOn, LoudOn, LimOn};
    constexpr int tabCounts[ModuleCount] = {3, 6, 4, 6, 6};
    constexpr int tabParams[ModuleCount][6] = {
        {-1, -1, -1, -1, -1, -1},
        {ExciterFrequency, ExciterDrive, ExciterAmount, ExciterTone, ExciterEven, ExciterOutput},
        {Room, Decay, Damp, Mix, -1, -1},
        {Target, Lra, TruePeak, LoudBoostOnly, LoudLookahead, LoudUpdateMs},
        {LimInput, Limit, Release, Ceiling, Lookahead, Adaptive}};
    const char *moduleNames[ModuleCount] = {"GRAPHIC EQ", "EXCITER", "REVERB", "LOUDNESS", "LIMITER"};
    bool isToggle(int parameter) { return toggle(parameter); }
    float clampf(float x, float a, float b) { return std::max(a, std::min(b, x)); }
    UINT windowDpi(HWND window)
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        using GetDpiForWindowFn = UINT(WINAPI *)(HWND);
        using GetDpiForSystemFn = UINT(WINAPI *)();
        if (window)
            if (auto getDpiForWindow = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow")))
                return std::clamp(getDpiForWindow(window), 96u, 384u);
        if (auto getDpiForSystem = reinterpret_cast<GetDpiForSystemFn>(GetProcAddress(user32, "GetDpiForSystem")))
            return std::clamp(getDpiForSystem(), 96u, 384u);
        HDC screen = GetDC(nullptr);
        UINT dpi = screen ? static_cast<UINT>(GetDeviceCaps(screen, LOGPIXELSX)) : 96u;
        if (screen)
            ReleaseDC(nullptr, screen);
        return std::clamp(dpi, 96u, 384u);
    }
    int dpiScale(int value, UINT dpi) { return MulDiv(value, static_cast<int>(dpi), 96); }
    void fill(HDC dc, int l, int t, int r, int b, COLORREF c)
    {
        RECT x{l, t, r, b};
        HBRUSH h = CreateSolidBrush(c);
        FillRect(dc, &x, h);
        DeleteObject(h);
    }
    void line(HDC dc, int x1, int y1, int x2, int y2, COLORREF c, int width = 1)
    {
        HPEN p = CreatePen(PS_SOLID, width, c);
        HGDIOBJ old = SelectObject(dc, p);
        MoveToEx(dc, x1, y1, nullptr);
        LineTo(dc, x2, y2);
        SelectObject(dc, old);
        DeleteObject(p);
    }
    void text(HDC dc, int x, int y, COLORREF c, const char *s)
    {
        SetTextColor(dc, c);
        TextOutA(dc, x, y, s, (int)std::strlen(s));
    }

    class Editor final : public AEffEditor
    {
    public:
        Editor(AudioEffect *effect, SimpleDSPUiSource *ui) : AEffEditor(effect), source(ui), dpi(windowDpi(nullptr)) { updateRect(); }
        ~Editor() override { close(); }
        bool getRect(ERect **result) override
        {
            if (!window)
            {
                dpi = windowDpi(nullptr);
                updateRect();
            }
            *result = &editorRect;
            return true;
        }
        bool isOpen() override { return window && IsWindow(window); }
        bool open(void *parent) override
        {
            if (window)
                return true;
            const VstInt16 previousWidth = editorRect.right;
            const VstInt16 previousHeight = editorRect.bottom;
            dpi = windowDpi(static_cast<HWND>(parent));
            updateRect();
            window = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | SS_NOTIFY,
                                     0, 0, editorRect.right, editorRect.bottom, (HWND)parent, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (!window)
                return false;
            EnableWindow(window, TRUE);
            SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)this);
            original = (WNDPROC)SetWindowLongPtrW(window, GWLP_WNDPROC, (LONG_PTR)windowProc);
            systemWindow = window;
            if (editorRect.right != previousWidth || editorRect.bottom != previousHeight)
                static_cast<AudioEffectX *>(effect)->sizeWindow(editorRect.right, editorRect.bottom);
            SetTimer(window, 1, 33, nullptr);
            return true;
        }
        void close() override
        {
            mouseUp();
            if (window)
            {
                KillTimer(window, 1);
                DestroyWindow(window);
                window = nullptr;
            }
            systemWindow = nullptr;
        }
        void idle() override
        {
            if (window)
                InvalidateRect(window, nullptr, FALSE);
        }

    private:
        static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
        {
            Editor *self = (Editor *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
            if (!self)
                return DefWindowProcW(hwnd, message, wParam, lParam);
            switch (message)
            {
            case WM_TIMER:
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                self->paint();
                return 0;
            case WM_LBUTTONDOWN:
            {
                POINT point = self->logicalPoint(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                self->mouseDown(point.x, point.y);
                return 0;
            }
            case WM_MOUSEMOVE:
                if (wParam & MK_LBUTTON)
                {
                    POINT point = self->logicalPoint(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                    self->mouseMove(point.x, point.y);
                }
                return 0;
            case WM_LBUTTONDBLCLK:
            {
                POINT point = self->logicalPoint(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                if (self->selectedTab == 0 && inside(self->graphRect(), point.x, point.y))
                    self->addBand(point.x, point.y);
                return 0;
            }
            case WM_MOUSEWHEEL:
                if (self->selectedTab == 0 && self->bandExists(self->selectedBand))
                {
                    int parameter = bandQuality(self->selectedBand);
                    self->setValue(parameter, self->source->uiParameter(parameter) + GET_WHEEL_DELTA_WPARAM(wParam) / 120.f * .025f);
                }
                return 0;
            case WM_CAPTURECHANGED:
            case WM_CANCELMODE:
                self->mouseUp();
                return 0;
            case WM_LBUTTONUP:
                self->mouseUp();
                return 0;
            case CommitEditMessage:
                self->finishEdit(wParam != 0);
                return 0;
            case WM_DPICHANGED:
                self->changeDpi(HIWORD(wParam));
                return 0;
            case WM_NCDESTROY:
            {
                WNDPROC proc = self->original;
                KillTimer(hwnd, 1);
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                self->finishEdit(false);
                self->dragging = -1;
                self->window = nullptr;
                self->systemWindow = nullptr;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                return CallWindowProcW(proc, hwnd, message, wParam, lParam);
            }
            default:
                return CallWindowProcW(self->original, hwnd, message, wParam, lParam);
            }
        }

        void drawWave(HDC dc, int top, const char *label, const float *values, COLORREF color)
        {
            const int left = 20, right = 670, bottom = top + 105, width = right - left - 2;
            fill(dc, left, top, right, bottom, RGB(11, 14, 19));
            line(dc, left, (top + bottom) / 2, right, (top + bottom) / 2, RGB(55, 60, 68));
            text(dc, left + 7, top + 5, RGB(180, 188, 200), label);
            for (int x = 0; x < width; x++)
            {
                int first = x * density / width, last = std::max(first + 1, (x + 1) * density / width);
                float lo = values[first], hi = values[first];
                for (int i = first + 1; i < last; i++)
                {
                    lo = std::min(lo, values[i]);
                    hi = std::max(hi, values[i]);
                }
                int mid = (top + bottom) / 2;
                int y1 = mid - (int)(clampf(hi, -1.f, 1.f) * 43.f), y2 = mid - (int)(clampf(lo, -1.f, 1.f) * 43.f);
                line(dc, left + 1 + x, y1, left + 1 + x, y2, color);
            }
        }

        void drawMeter(HDC dc, int x, const char *label, float now, float peak, COLORREF color)
        {
            text(dc, x, 39, RGB(210, 216, 224), label);
            const int top = 65, bottom = 244, width = 58;
            fill(dc, x, top, x + width, bottom, RGB(9, 12, 16));
            float level = clampf((now + 60.f) / 60.f, 0.f, 1.f);
            fill(dc, x + 5, bottom - (int)((bottom - top) * level), x + width - 5, bottom - 4, color);
            float held = clampf((peak + 60.f) / 60.f, 0.f, 1.f);
            int peakY = bottom - (int)((bottom - top) * held);
            line(dc, x + 2, peakY, x + width - 2, peakY, RGB(255, 218, 92), 2);
            for (int db = -60; db <= 0; db += 12)
            {
                int y = bottom - (int)((bottom - top) * (db + 60.f) / 60.f);
                line(dc, x + width + 2, y, x + width + 7, y, RGB(105, 111, 121));
            }
            char current[32], heldText[32];
            std::snprintf(current, sizeof(current), "Now %6.1f dB", now);
            std::snprintf(heldText, sizeof(heldText), "1.5s %5.1f dB", peak);
            text(dc, x - 5, 251, RGB(220, 225, 232), current);
            text(dc, x - 5, 269, RGB(255, 218, 92), heldText);
        }

        RECT moduleRect(int module) const
        {
            int x = 104 + module * 158;
            return RECT{x, SwitchTop, x + 150, SwitchTop + 27};
        }
        RECT tabRect(int tab) const
        {
            int x = 20 + tab * 176;
            return RECT{x, TabTop, x + 166, TabTop + 34};
        }
        RECT controlRect(int slot) const
        {
            if (selectedTab == 0)
            {
                int x = 20 + slot * 293, y = 588;
                return RECT{x, y, x + 280, y + 54};
            }
            int column = slot % 2, row = slot / 2;
            int x = 60 + column * 420, y = ContentTop + row * 70;
            return RECT{x, y, x + 360, y + 58};
        }
        RECT inputRect(int slot) const
        {
            RECT r = controlRect(slot);
            return RECT{r.right - 82, r.top + 5, r.right - 7, r.top + 27};
        }
        int sliderStart(const RECT &r) const { return r.left + 10; }
        int sliderY(const RECT &r) const { return r.top + 39; }

        void drawModules(HDC dc)
        {
            text(dc, 20, 321, RGB(176, 184, 195), "DSP:");
            for (int i = 0; i < ModuleCount; i++)
            {
                RECT r = moduleRect(i);
                bool on = source->uiParameter(moduleParams[i]) >= .5f;
                fill(dc, r.left, r.top, r.right, r.bottom, on ? RGB(39, 145, 94) : RGB(52, 58, 68));
                text(dc, r.left + 12, r.top + 6, on ? RGB(247, 250, 252) : RGB(170, 178, 189), moduleNames[i]);
                text(dc, r.right - 32, r.top + 6, on ? RGB(212, 255, 231) : RGB(145, 152, 163), on ? "ON" : "OFF");
            }
        }

        void drawTabs(HDC dc)
        {
            for (int i = 0; i < ModuleCount; i++)
            {
                RECT r = tabRect(i);
                bool selected = i == selectedTab;
                fill(dc, r.left, r.top, r.right, r.bottom, selected ? RGB(42, 105, 163) : RGB(39, 44, 52));
                if (selected)
                    fill(dc, r.left, r.bottom - 3, r.right, r.bottom, RGB(77, 180, 245));
                text(dc, r.left + 14, r.top + 9, selected ? RGB(248, 250, 253) : RGB(159, 168, 180), moduleNames[i]);
            }
        }

        void drawControls(HDC dc)
        {
            if (selectedTab == 0)
            {
                drawEqualizer(dc);
                if (!bandExists(selectedBand))
                    return;
            }
            for (int slot = 0; slot < tabCounts[selectedTab]; slot++)
            {
                int parameter = controlParameter(slot);
                RECT r = controlRect(slot);
                fill(dc, r.left, r.top, r.right, r.bottom, RGB(28, 32, 40));
                text(dc, r.left + 10, r.top + 8, RGB(198, 205, 215), parameterName(parameter));
                float value = source->uiParameter(parameter);
                if (isToggle(parameter))
                {
                    fill(dc, r.left + 92, r.top + 5, r.left + 150, r.top + 29, value >= .5f ? RGB(43, 142, 95) : RGB(58, 63, 72));
                    text(dc, r.left + 109, r.top + 9, RGB(245, 247, 250), value >= .5f ? "ON" : "OFF");
                }
                else
                {
                    RECT input = inputRect(slot);
                    int start = sliderStart(r), end = input.left - 9, y = sliderY(r), knob = start + (int)((end - start) * value);
                    line(dc, start, y, end, y, RGB(64, 70, 80), 5);
                    line(dc, start, y, knob, y, RGB(64, 160, 225), 5);
                    fill(dc, knob - 4, y - 7, knob + 5, y + 8, RGB(225, 232, 240));
                    char display[48];
                    source->uiParameterText(parameter, display, sizeof(display));
                    fill(dc, input.left, input.top, input.right, input.bottom, RGB(12, 15, 20));
                    line(dc, input.left, input.top, input.right, input.top, RGB(76, 84, 96));
                    line(dc, input.left, input.bottom, input.right, input.bottom, RGB(76, 84, 96));
                    text(dc, input.left + 4, input.top + 4, RGB(218, 225, 234), display);
                }
            }
        }

        int controlParameter(int slot) const
        {
            return selectedTab == 0 ? bandFrequency(selectedBand) + slot : tabParams[selectedTab][slot];
        }
        bool bandExists(int band) const
        {
            return band >= 0 && band < Bands && source->uiParameter(BandPresent + band) >= .5f;
        }
        int bandType(int band) const { return (int)std::round(source->uiParameter(BandTypes + band) * 6.f); }
        bool hasGain(int band) const
        {
            int type = bandType(band);
            return type == EQ_BELL || type == EQ_LOW_SHELF || type == EQ_HIGH_SHELF;
        }
        float maximumFrequency() const { return std::min(20000.f, source->uiSampleRate() * .49f); }
        RECT graphRect() const { return RECT{GraphLeft, GraphTop, GraphRight, GraphBottom}; }
        float frequencyAt(int position) const
        {
            RECT bounds = graphRect();
            return 20.f * std::pow(maximumFrequency() / 20.f, clampf((float)(position - bounds.left) / (bounds.right - bounds.left), 0.f, 1.f));
        }
        float gainAt(int position) const
        {
            RECT bounds = graphRect();
            return EqGainRange * (1.f - 2.f * clampf((float)(position - bounds.top) / (bounds.bottom - bounds.top), 0.f, 1.f));
        }
        POINT nodePoint(int band) const
        {
            RECT bounds = graphRect();
            float frequency = std::min(maximumFrequency(), 20.f * std::pow(1000.f, source->uiParameter(bandFrequency(band))));
            float gain = hasGain(band) ? (2.f * source->uiParameter(bandGain(band)) - 1.f) * EqGainRange : 0.f;
            return POINT{bounds.left + (int)((bounds.right - bounds.left) * std::log(frequency / 20.f) / std::log(maximumFrequency() / 20.f)),
                         bounds.top + (int)((bounds.bottom - bounds.top) * (EqGainRange - gain) / (2.f * EqGainRange))};
        }
        COLORREF bandColor(int band) const
        {
            const COLORREF colors[] = {RGB(255, 190, 102), RGB(101, 217, 165), RGB(98, 185, 255), RGB(215, 150, 255)};
            return colors[band % 4];
        }
        void setValue(int parameter, float value)
        {
            source->uiBeginEdit(parameter);
            source->uiSetParameter(parameter, clampf(value, 0.f, 1.f));
            source->uiEndEdit(parameter);
            InvalidateRect(window, nullptr, FALSE);
        }
        void addBand(int positionX = -1, int positionY = -1)
        {
            for (int band = 0; band < Bands; band++)
                if (!bandExists(band))
                {
                    selectedBand = band;
                    float frequency = positionX < 0 ? 1000.f : frequencyAt(positionX);
                    float gain = positionY < 0 ? 0.f : gainAt(positionY);
                    setValue(bandFrequency(band), std::log(frequency / 20.f) / std::log(1000.f));
                    setValue(bandGain(band), (gain + EqGainRange) / (2.f * EqGainRange));
                    setValue(bandQuality(band), std::log(10.f) / std::log(200.f));
                    setValue(BandTypes + band, 0.f);
                    setValue(BandEnabled + band, 1.f);
                    setValue(BandPresent + band, 1.f);
                    return;
                }
        }
        void selectBand(int direction)
        {
            for (int offset = 1; offset <= Bands; offset++)
            {
                int candidate = (selectedBand + direction * offset + Bands * 2) % Bands;
                if (bandExists(candidate))
                {
                    selectedBand = candidate;
                    break;
                }
            }
            InvalidateRect(window, nullptr, FALSE);
        }
        void drawEqualizer(HDC dc)
        {
            if (!bandExists(selectedBand) && graphDragging < 0)
                for (int band = 0; band < Bands; band++)
                    if (bandExists(band))
                    {
                        selectedBand = band;
                        break;
                    }
            auto button = [&](int left, int right, const char *label) {
                fill(dc, left, 400, right, 426, RGB(42, 49, 61));
                text(dc, left + 7, 406, RGB(214, 225, 236), label);
            };
            button(20, 50, "<");
            button(55, 85, ">");
            char label[64];
            int count = 0;
            for (int band = 0; band < Bands; band++)
                if (bandExists(band)) count++;
            std::snprintf(label, sizeof(label), "Node %d (%d/%d)", bandExists(selectedBand) ? selectedBand + 1 : 0, count, Bands);
            text(dc, 96, 407, RGB(190, 205, 220), label);
            button(210, 265, "Add");
            button(275, 345, "Remove");
            button(355, 415, "Clear");
            if (bandExists(selectedBand))
            {
                std::snprintf(label, sizeof(label), "Type: %s >", filterName(bandType(selectedBand)));
                button(430, 625, label);
                button(640, 745, source->uiParameter(BandEnabled + selectedBand) >= .5f ? "Node: ON" : "Node: OFF");
                button(760, 880, "Reset node");
            }
            text(dc, 50, 430, RGB(144, 157, 174), "Drag nodes: frequency / gain    Wheel: Q    Double-click: add node    Type: click to cycle");
            RECT bounds = graphRect();
            fill(dc, bounds.left, bounds.top, bounds.right + 1, bounds.bottom + 1, RGB(12, 17, 24));
            for (int gain = -(int)EqGainRange; gain <= (int)EqGainRange; gain += 9)
            {
                int position = bounds.top + (int)((EqGainRange - gain) / (2.f * EqGainRange) * (bounds.bottom - bounds.top));
                line(dc, bounds.left, position, bounds.right, position, gain == 0 ? RGB(74, 86, 105) : RGB(35, 43, 56));
                std::snprintf(label, sizeof(label), "%+d", gain);
                text(dc, 23, position - 6, RGB(133, 147, 168), label);
            }
            const int frequencies[] = {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
            for (int frequency : frequencies)
                if (frequency <= maximumFrequency())
                {
                    int position = bounds.left + (int)(std::log(frequency / 20.f) / std::log(maximumFrequency() / 20.f) * (bounds.right - bounds.left));
                    line(dc, position, bounds.top, position, bounds.bottom, RGB(35, 43, 56));
                    std::snprintf(label, sizeof(label), frequency >= 1000 ? "%dk" : "%d", frequency >= 1000 ? frequency / 1000 : frequency);
                    text(dc, position - 7, 564, RGB(133, 147, 168), label);
                }
            double coefficients[Bands][5]{};
            for (int band = 0; band < Bands; band++)
                if (bandExists(band) && source->uiParameter(BandEnabled + band) >= .5f)
                    parametric_eq_design(bandType(band), source->uiSampleRate(),
                        20.f * std::pow(1000.f, source->uiParameter(bandFrequency(band))),
                        (2.f * source->uiParameter(bandGain(band)) - 1.f) * EqGainRange,
                        .1f * std::pow(200.f, source->uiParameter(bandQuality(band))), coefficients[band]);
            constexpr int CurvePoints = (GraphRight - GraphLeft) / 2 + 1;
            POINT bandCurves[Bands][CurvePoints]{}, totalCurve[CurvePoints]{};
            for (int position = bounds.left; position <= bounds.right; position += 2)
            {
                double omega = 6.283185307179586 * frequencyAt(position) / source->uiSampleRate();
                std::complex<double> delay(std::cos(omega), -std::sin(omega));
                double totalDb = 0;
                for (int band = 0; band < Bands; band++)
                {
                    if (!bandExists(band) || source->uiParameter(BandEnabled + band) < .5f) continue;
                    const double *values = coefficients[band];
                    double magnitude = std::abs((values[0] + values[1] * delay + values[2] * delay * delay) /
                                                (1.0 + values[3] * delay + values[4] * delay * delay));
                    double decibels = 20.0 * std::log10(std::max(1e-12, magnitude));
                    totalDb += decibels;
                    int height = bounds.top + (int)((EqGainRange - clampf((float)decibels, -EqGainRange, EqGainRange)) /
                                                   (2.f * EqGainRange) * (bounds.bottom - bounds.top));
                    bandCurves[band][(position - bounds.left) / 2] = POINT{position, height};
                }
                int height = bounds.top + (int)((EqGainRange - clampf((float)totalDb, -EqGainRange, EqGainRange)) /
                                               (2.f * EqGainRange) * (bounds.bottom - bounds.top));
                totalCurve[(position - bounds.left) / 2] = POINT{position, height};
            }
            auto curve = [&](const POINT *points, COLORREF color, int width) {
                HPEN pen = CreatePen(PS_SOLID, width, color);
                HGDIOBJ previous = SelectObject(dc, pen);
                Polyline(dc, points, CurvePoints);
                SelectObject(dc, previous);
                DeleteObject(pen);
            };
            for (int band = 0; band < Bands; band++)
                if (bandExists(band) && source->uiParameter(BandEnabled + band) >= .5f)
                    curve(bandCurves[band], bandColor(band), 1);
            curve(totalCurve, source->uiParameter(EqOn) >= .5f ? RGB(107, 234, 244) : RGB(129, 142, 159), 2);
            for (int band = 0; band < Bands; band++)
                if (bandExists(band))
                {
                    POINT point = nodePoint(band);
                    int radius = band == selectedBand ? 8 : 6;
                    fill(dc, point.x - radius, point.y - radius, point.x + radius + 1, point.y + radius + 1,
                         source->uiParameter(BandEnabled + band) >= .5f ? bandColor(band) : RGB(83, 91, 104));
                    std::snprintf(label, sizeof(label), "%d", band + 1);
                    text(dc, point.x - 3, point.y - 6, RGB(12, 17, 24), label);
                }
        }

        void drawGainStatus(HDC dc)
        {
            constexpr int top = 606, bottom = 638;
            char value[24];
            if (moduleParams[selectedTab] == LoudOn)
            {
                fill(dc, 60, top, 430, bottom, RGB(24, 28, 35));
                text(dc, 74, top + 10, RGB(170, 179, 191), "Loudness Gain");
                std::snprintf(value, sizeof(value), "%+.1f dB", source->uiLoudnessGainDb());
                text(dc, 320, top + 10, RGB(83, 190, 242), value);

                fill(dc, 470, top, 840, bottom, RGB(24, 28, 35));
                text(dc, 484, top + 10, RGB(170, 179, 191), "Peak Gain");
                float gain = source->uiLoudnessPeakGainDb();
                std::snprintf(value, sizeof(value), "%+.1f dB", gain);
                text(dc, 730, top + 10, gain < -.05f ? RGB(255, 177, 84) : RGB(120, 205, 153), value);
            }
            else if (moduleParams[selectedTab] == LimOn)
            {
                fill(dc, 60, top, 840, bottom, RGB(24, 28, 35));
                text(dc, 74, top + 10, RGB(170, 179, 191), "Limiter Gain");
                float gain = source->uiLimiterGainDb();
                std::snprintf(value, sizeof(value), "%+.1f dB", gain);
                text(dc, 730, top + 10, gain < -.05f ? RGB(255, 177, 84) : RGB(120, 205, 153), value);
            }
        }

        void paint()
        {
            PAINTSTRUCT ps{};
            HDC target = BeginPaint(window, &ps), dc = CreateCompatibleDC(target);
            RECT client{};
            GetClientRect(window, &client);
            int pixelWidth = std::max(1L, client.right), pixelHeight = std::max(1L, client.bottom);
            HBITMAP bitmap = CreateCompatibleBitmap(target, pixelWidth, pixelHeight);
            HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
            SetMapMode(dc, MM_ANISOTROPIC);
            SetWindowExtEx(dc, Width, Height, nullptr);
            SetViewportExtEx(dc, pixelWidth, pixelHeight, nullptr);
            HFONT font = CreateFontA(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
            HGDIOBJ oldFont = SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
            SetBkMode(dc, TRANSPARENT);
            fill(dc, 0, 0, Width, Height, RGB(20, 23, 29));
            text(dc, 20, 12, RGB(238, 242, 248), "llawsxxDSP   Graphic EQ > Exciter > Reverb > Loudness > Limiter");
            std::array<float, WaveMax> input{}, output{};
            source->uiCopyWave(density, input.data(), output.data());
            drawWave(dc, 38, "INPUT WAVEFORM", input.data(), RGB(67, 220, 143));
            drawWave(dc, 154, "OUTPUT WAVEFORM", output.data(), RGB(69, 170, 245));
            text(dc, 20, 279, RGB(175, 182, 194), "Wave samples:");
            int values[5] = {1024, 2048, 4096, 8192, 16384};
            for (int i = 0; i < 5; i++)
            {
                int x = 112 + i * 76;
                fill(dc, x, 274, x + 68, 298, density == values[i] ? RGB(44, 116, 183) : RGB(47, 52, 61));
                char s[16];
                std::snprintf(s, sizeof(s), "%d", values[i]);
                text(dc, x + (values[i] >= 10000 ? 9 : 15), 279, RGB(240, 244, 249), s);
            }
            drawMeter(dc, 700, "INPUT", source->uiInputDb(), source->uiInputPeakDb(), RGB(59, 201, 124));
            drawMeter(dc, 810, "OUTPUT", source->uiOutputDb(), source->uiOutputPeakDb(), RGB(51, 150, 236));
            line(dc, 20, 307, 900, 307, RGB(58, 63, 72));
            drawModules(dc);
            drawTabs(dc);
            drawControls(dc);
            drawGainStatus(dc);
            SetMapMode(dc, MM_TEXT);
            BitBlt(target, 0, 0, pixelWidth, pixelHeight, dc, 0, 0, SRCCOPY);
            SelectObject(dc, oldFont);
            SelectObject(dc, oldBitmap);
            if (font)
                DeleteObject(font);
            DeleteObject(bitmap);
            DeleteDC(dc);
            EndPaint(window, &ps);
        }

        static bool inside(const RECT &r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
        POINT logicalPoint(int x, int y) const
        {
            RECT client{};
            GetClientRect(window, &client);
            return POINT{MulDiv(x, Width, std::max(1L, client.right)), MulDiv(y, Height, std::max(1L, client.bottom))};
        }
        RECT physicalRect(const RECT &logical) const
        {
            RECT client{};
            GetClientRect(window, &client);
            int width = std::max(1L, client.right), height = std::max(1L, client.bottom);
            return RECT{MulDiv(logical.left, width, Width), MulDiv(logical.top, height, Height),
                        MulDiv(logical.right, width, Width), MulDiv(logical.bottom, height, Height)};
        }
        void updateRect()
        {
            editorRect = ERect{0, 0, static_cast<VstInt16>(dpiScale(Height, dpi)), static_cast<VstInt16>(dpiScale(Width, dpi))};
        }
        void changeDpi(UINT newDpi)
        {
            newDpi = std::clamp(newDpi, 96u, 384u);
            if (newDpi == dpi)
                return;
            finishEdit(true);
            dpi = newDpi;
            updateRect();
            static_cast<AudioEffectX *>(effect)->sizeWindow(editorRect.right, editorRect.bottom);
            if (window)
                SetWindowPos(window, nullptr, 0, 0, editorRect.right, editorRect.bottom, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        int controlAt(int x, int y) const
        {
            if (selectedTab == 0 && !bandExists(selectedBand))
                return -1;
            for (int slot = 0; slot < tabCounts[selectedTab]; slot++)
                if (inside(controlRect(slot), x, y))
                    return slot;
            return -1;
        }
        void setFromX(int slot, int x)
        {
            int parameter = controlParameter(slot);
            RECT r = controlRect(slot), input = inputRect(slot);
            int start = sliderStart(r), end = input.left - 9;
            source->uiSetParameter(parameter, clampf((float)(x - start) / (end - start), 0.f, 1.f));
            InvalidateRect(window, nullptr, FALSE);
        }
        static LRESULT CALLBACK editProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
        {
            Editor *self = (Editor *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
            if (!self)
                return DefWindowProcW(hwnd, message, wParam, lParam);
            if (message == WM_KEYDOWN && wParam == VK_RETURN)
            {
                PostMessageW(self->window, CommitEditMessage, 1, 0);
                return 0;
            }
            if (message == WM_KEYDOWN && wParam == VK_ESCAPE)
            {
                PostMessageW(self->window, CommitEditMessage, 0, 0);
                return 0;
            }
            if (message == WM_KILLFOCUS)
                PostMessageW(self->window, CommitEditMessage, 1, 0);
            if (message == WM_NCDESTROY)
            {
                WNDPROC proc = self->originalEdit;
                self->edit = nullptr;
                self->originalEdit = nullptr;
                self->editingParameter = -1;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                return CallWindowProcW(proc, hwnd, message, wParam, lParam);
            }
            return CallWindowProcW(self->originalEdit, hwnd, message, wParam, lParam);
        }
        void beginTextEdit(int slot)
        {
            finishEdit(true);
            editingParameter = controlParameter(slot);
            RECT r = physicalRect(inputRect(slot));
            char value[48];
            source->uiParameterText(editingParameter, value, sizeof(value));
            edit = CreateWindowExA(0, "EDIT", value, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                   r.left, r.top, r.right - r.left, r.bottom - r.top, window, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (!edit)
            {
                editingParameter = -1;
                return;
            }
            SetWindowLongPtrW(edit, GWLP_USERDATA, (LONG_PTR)this);
            originalEdit = (WNDPROC)SetWindowLongPtrW(edit, GWLP_WNDPROC, (LONG_PTR)editProc);
            editFont = CreateFontA(-std::max(11, dpiScale(12, dpi)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");
            SendMessageW(edit, WM_SETFONT, (WPARAM)(editFont ? editFont : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
            SendMessageW(edit, EM_SETSEL, 0, -1);
            SetFocus(edit);
        }
        void finishEdit(bool commit)
        {
            if (!edit)
                return;
            if (commit && editingParameter >= 0)
            {
                char value[64]{};
                GetWindowTextA(edit, value, sizeof(value));
                source->uiBeginEdit(editingParameter);
                source->uiSetParameterText(editingParameter, value);
                source->uiEndEdit(editingParameter);
            }
            SetWindowLongPtrW(edit, GWLP_WNDPROC, (LONG_PTR)originalEdit);
            SetWindowLongPtrW(edit, GWLP_USERDATA, 0);
            DestroyWindow(edit);
            if (editFont)
                DeleteObject(editFont);
            editFont = nullptr;
            edit = nullptr;
            originalEdit = nullptr;
            editingParameter = -1;
            if (window)
                InvalidateRect(window, nullptr, FALSE);
        }
        void mouseDown(int x, int y)
        {
            if (y >= 274 && y <= 298)
            {
                int values[5] = {1024, 2048, 4096, 8192, 16384};
                for (int i = 0; i < 5; i++)
                    if (x >= 112 + i * 76 && x <= 180 + i * 76)
                    {
                        density = values[i];
                        InvalidateRect(window, nullptr, FALSE);
                        return;
                    }
            }
            for (int i = 0; i < ModuleCount; i++)
                if (inside(moduleRect(i), x, y))
                {
                    int p = moduleParams[i];
                    source->uiBeginEdit(p);
                    source->uiSetParameter(p, source->uiParameter(p) >= .5f ? 0.f : 1.f);
                    source->uiEndEdit(p);
                    InvalidateRect(window, nullptr, FALSE);
                    return;
                }
            for (int i = 0; i < ModuleCount; i++)
                if (inside(tabRect(i), x, y))
                {
                    mouseUp();
                    selectedTab = i;
                    dragging = -1;
                    InvalidateRect(window, nullptr, FALSE);
                    return;
                }
            if (selectedTab == 0)
            {
                if (y >= 400 && y <= 426)
                {
                    if (x >= 20 && x <= 50) selectBand(-1);
                    else if (x >= 55 && x <= 85) selectBand(1);
                    else if (x >= 210 && x <= 265) addBand();
                    else if (x >= 275 && x <= 345 && bandExists(selectedBand))
                    {
                        setValue(BandPresent + selectedBand, 0.f);
                        selectBand(1);
                    }
                    else if (x >= 355 && x <= 415)
                    {
                        for (int band = 0; band < Bands; band++) setValue(BandPresent + band, 0.f);
                    }
                    else if (bandExists(selectedBand))
                    {
                        if (x >= 430 && x <= 625)
                            setValue(BandTypes + selectedBand, ((bandType(selectedBand) + 1) % 7) / 6.f);
                        else if (x >= 640 && x <= 745)
                            setValue(BandEnabled + selectedBand, source->uiParameter(BandEnabled + selectedBand) >= .5f ? 0.f : 1.f);
                        else if (x >= 760 && x <= 880)
                        {
                            setValue(bandGain(selectedBand), .5f);
                            setValue(bandQuality(selectedBand), std::log(10.f) / std::log(200.f));
                            setValue(BandTypes + selectedBand, 0.f);
                            setValue(BandEnabled + selectedBand, 1.f);
                        }
                    }
                    return;
                }
                int closestBand = -1, closestDistance = 225;
                for (int band = 0; band < Bands; band++)
                    if (bandExists(band))
                    {
                        POINT point = nodePoint(band);
                        int distance = (point.x - x) * (point.x - x) + (point.y - y) * (point.y - y);
                        if (distance < closestDistance)
                        {
                            closestBand = band;
                            closestDistance = distance;
                        }
                    }
                if (closestBand >= 0)
                {
                    selectedBand = graphDragging = closestBand;
                    source->uiBeginEdit(bandFrequency(selectedBand));
                    graphGainDrag = hasGain(selectedBand);
                    if (graphGainDrag) source->uiBeginEdit(bandGain(selectedBand));
                    SetCapture(window);
                    mouseMove(x, y);
                    return;
                }
            }
            int slot = controlAt(x, y);
            if (slot < 0)
                return;
            int parameter = controlParameter(slot);
            if (!isToggle(parameter) && inside(inputRect(slot), x, y))
            {
                beginTextEdit(slot);
                return;
            }
            source->uiBeginEdit(parameter);
            if (isToggle(parameter))
            {
                source->uiSetParameter(parameter, source->uiParameter(parameter) >= .5f ? 0.f : 1.f);
                source->uiEndEdit(parameter);
                InvalidateRect(window, nullptr, FALSE);
            }
            else
            {
                dragging = slot;
                draggingParameter = parameter;
                SetCapture(window);
                setFromX(slot, x);
            }
        }
        void mouseMove(int x, int y)
        {
            if (graphDragging >= 0)
            {
                source->uiSetParameter(bandFrequency(graphDragging), std::log(frequencyAt(x) / 20.f) / std::log(1000.f));
                if (graphGainDrag)
                    source->uiSetParameter(bandGain(graphDragging), (gainAt(y) + EqGainRange) / (2.f * EqGainRange));
                InvalidateRect(window, nullptr, FALSE);
            }
            if (dragging >= 0)
                setFromX(dragging, x);
        }
        void mouseUp()
        {
            if (graphDragging >= 0)
            {
                int band = graphDragging;
                graphDragging = -1;
                source->uiEndEdit(bandFrequency(band));
                if (graphGainDrag) source->uiEndEdit(bandGain(band));
                if (GetCapture() == window) ReleaseCapture();
            }
            if (dragging >= 0)
            {
                source->uiEndEdit(draggingParameter);
                dragging = -1;
                if (GetCapture() == window) ReleaseCapture();
            }
        }

        SimpleDSPUiSource *source;
        HWND window = nullptr, edit = nullptr;
        HFONT editFont = nullptr;
        WNDPROC original = nullptr, originalEdit = nullptr;
        ERect editorRect{};
        UINT dpi = 96;
        int density = 4096, selectedTab = 0, dragging = -1, editingParameter = -1;
        int selectedBand = 0, graphDragging = -1, draggingParameter = -1;
        bool graphGainDrag = false;
    };
}

AEffEditor *createSimpleDSPEditor(AudioEffect *effect, SimpleDSPUiSource *source) { return new Editor(effect, source); }
#else
AEffEditor *createSimpleDSPEditor(AudioEffect *, SimpleDSPUiSource *) { return nullptr; }
#endif

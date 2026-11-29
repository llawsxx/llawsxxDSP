#include "audioeffectx.h"
#include "convolution_reverb.h"
#include "simpledsp_editor.h"
#include "simpledsp_parameters.h"
#include "harmonic_exciter.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace
{
    constexpr int WaveSize = 16384, SubN = 30, GateN = 300, LraN = 30;
    constexpr double Pi = 3.14159265358979323846;
    using namespace SimpleDSPParameters;
    float cl(float x, float a, float b) { return std::max(a, std::min(b, x)); }
    double cld(double x, double a, double b) { return std::max(a, std::min(b, x)); }
    float lin(float n, float a, float b) { return a + cl(n, 0.f, 1.f) * (b - a); }
    float logmap(float n, float a, float b) { return a * std::pow(b / a, cl(n, 0.f, 1.f)); }
    float invlog(float x, float a, float b) { return std::log(cl(x, a, b) / a) / std::log(b / a); }
    float db2lin(float x) { return std::pow(10.f, x / 20.f); }
    float amp2db(float x) { return 20.f * std::log10(std::max(x, 1e-6f)); }
    bool finiteFloat(float value)
    {
        uint32_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        return (bits & 0x7f800000u) != 0x7f800000u;
    }

    struct PeakWindow
    {
        std::vector<float> values;
        std::vector<uint64_t> indices;
        size_t head = 0, tail = 0;
        uint64_t frame = 0;
        void init(int maxDelay)
        {
            values.assign(maxDelay + 2, 0.f);
            indices.assign(maxDelay + 2, 0);
            reset();
        }
        void reset() { head = tail = 0; frame = 0; }
        float push(float value, int span)
        {
            const size_t cap = values.size();
            while (head != tail)
            {
                size_t previous = (tail + cap - 1) % cap;
                if (values[previous] > value)
                    break;
                tail = previous;
            }
            values[tail] = value;
            indices[tail] = frame;
            tail = (tail + 1) % cap;
            while (indices[head] + (uint64_t)span <= frame)
                head = (head + 1) % cap;
            frame++;
            return values[head];
        }
    };
    struct Loudness
    {
        int rate = 48000, subFrames = 4800, subCount = 0, subPos = 0, subValid = 0, gatePos = 0, gateValid = 0, lraPos = 0, lraValid = 0, lraHop = 0, updateBlocks = 0;
        int maxDelay = 240, write = 0, filled = 0, lastDelay = 0;
        std::vector<float> delayL, delayR;
        PeakWindow peaks;
        double b[5]{}, a[5]{}, v[2][5]{}, subs[SubN]{}, gates[GateN]{}, lras[LraN]{}, subSum = 0, measuredLra = 0;
        double gain = 1, wanted = 1, gainCoef = 0, peakGain = 1, peakRelease = 0, tpLimit = 1, tpDb = 999;
        static double energy(double l) { return std::pow(10., (l + .691) / 10.); }
        static double loud(double e) { return 10. * std::log10(std::max(e, 1e-12)) - .691; }
        static double recent(const double *x, int n, int next, int count)
        {
            double s = 0;
            count = std::min(n, count);
            for (int i = 1; i <= count; i++)
            {
                int p = next - i;
                if (p < 0)
                    p += n;
                s += x[p];
            }
            return count ? s / count : 0;
        }
        void init(int sr)
        {
            rate = std::max(sr, 8000);
            double f = 1681.974450955533, g = 3.999843853973347, q = .7071752369554196, k = std::tan(Pi * f / rate), vh = std::pow(10., g / 20.), vb = std::pow(vh, .4996667741545416);
            double pb[3], pa[3] = {1, 0, 0}, rb[3] = {1, -2, 1}, ra[3] = {1, 0, 0}, d = 1 + k / q + k * k;
            pb[0] = (vh + vb * k / q + k * k) / d;
            pb[1] = 2 * (k * k - vh) / d;
            pb[2] = (vh - vb * k / q + k * k) / d;
            pa[1] = 2 * (k * k - 1) / d;
            pa[2] = (1 - k / q + k * k) / d;
            f = 38.13547087602444;
            q = .5003270373238773;
            k = std::tan(Pi * f / rate);
            d = 1 + k / q + k * k;
            ra[1] = 2 * (k * k - 1) / d;
            ra[2] = (1 - k / q + k * k) / d;
            b[0] = pb[0] * rb[0];
            b[1] = pb[0] * rb[1] + pb[1] * rb[0];
            b[2] = pb[0] * rb[2] + pb[1] * rb[1] + pb[2] * rb[0];
            b[3] = pb[1] * rb[2] + pb[2] * rb[1];
            b[4] = pb[2] * rb[2];
            a[0] = 1;
            a[1] = ra[1] + pa[1];
            a[2] = ra[2] + pa[1] * ra[1] + pa[2];
            a[3] = pa[1] * ra[2] + pa[2] * ra[1];
            a[4] = pa[2] * ra[2];
            subFrames = std::max(1, (rate + 5) / 10);
            maxDelay = std::max(1, (int)(rate * .05f));
            delayL.assign(maxDelay + 1, 0.f);
            delayR.assign(maxDelay + 1, 0.f);
            peaks.init(maxDelay);
            peakRelease = 1 - std::exp(-1. / (rate * .1));
            reset();
        }
        void reset()
        {
            std::memset(v, 0, sizeof(v));
            std::memset(subs, 0, sizeof(subs));
            std::memset(gates, 0, sizeof(gates));
            std::memset(lras, 0, sizeof(lras));
            subCount = subPos = subValid = gatePos = gateValid = lraPos = lraValid = lraHop = updateBlocks = 0;
            subSum = measuredLra = 0;
            gain = wanted = peakGain = tpLimit = 1;
            gainCoef = 0;
            tpDb = 999;
            resetDelay();
        }
        void resetDelay()
        {
            std::fill(delayL.begin(), delayL.end(), 0.f);
            std::fill(delayR.begin(), delayR.end(), 0.f);
            peaks.reset();
            write = filled = lastDelay = 0;
            peakGain = 1;
        }
        double filter(int c, double x)
        {
            double *s = v[c];
            s[0] = x - a[1] * s[1] - a[2] * s[2] - a[3] * s[3] - a[4] * s[4];
            double y = b[0] * s[0] + b[1] * s[1] + b[2] * s[2] + b[3] * s[3] + b[4] * s[4];
            s[4] = s[3];
            s[3] = s[2];
            s[2] = s[1];
            s[1] = s[0];
            return y;
        }
        void updateLra(double e)
        {
            if (++lraHop < 10)
                return;
            lraHop = 0;
            lras[lraPos] = e;
            lraPos = (lraPos + 1) % LraN;
            lraValid = std::min(lraValid + 1, LraN);
            double ag = energy(-70), sum = 0;
            int n = 0;
            for (int i = 0; i < lraValid; i++)
                if (lras[i] >= ag)
                {
                    sum += lras[i];
                    n++;
                }
            if (n < 4)
                return;
            double gate = std::max(ag, sum / n * .01), sorted[LraN];
            int sn = 0;
            for (int i = 0; i < lraValid; i++)
            {
                if (lras[i] < gate)
                    continue;
                double x = loud(lras[i]);
                int at = sn;
                while (at && sorted[at - 1] > x)
                {
                    sorted[at] = sorted[at - 1];
                    at--;
                }
                sorted[at] = x;
                sn++;
            }
            if (sn >= 4)
                measuredLra = sorted[(int)std::ceil(.95 * (sn - 1))] - sorted[(int)std::floor(.10 * (sn - 1))];
        }
        void target(float target, float targetLra, bool boostOnly, int intervalMs)
        {
            if (subValid < 4)
                return;
            gates[gatePos] = recent(subs, SubN, subPos, 4);
            gatePos = (gatePos + 1) % GateN;
            gateValid = std::min(gateValid + 1, GateN);
            double ag = energy(-70), sum = 0;
            int n = 0;
            for (int i = 0; i < gateValid; i++)
                if (gates[i] >= ag)
                {
                    sum += gates[i];
                    n++;
                }
            if (!n)
                return;
            double gate = std::max(ag, sum / n * .1), gs = 0;
            int gn = 0;
            for (int i = 0; i < gateValid; i++)
                if (gates[i] >= gate)
                {
                    gs += gates[i];
                    gn++;
                }
            if (!gn)
                return;
            double integrated = loud(gs / gn);
            int count = std::min(subValid, SubN);
            double se = recent(subs, SubN, subPos, count), st = loud(se);
            if (st < -60)
                return;
            if (count == SubN)
                updateLra(se);
            int intervalBlocks = std::max(1, std::min(30, (intervalMs + 50) / 100));
            if (++updateBlocks < intervalBlocks)
                return;
            updateBlocks = 0;
            double corr = measuredLra > targetLra ? (st - integrated) * (targetLra / measuredLra - 1) : 0;
            double gd = cld(target - integrated + cld(corr, -6, 6), -12, 18);
            if (boostOnly)
                gd = std::max(0., gd);
            wanted = std::pow(10., gd / 20.);
            double tau = wanted < gain ? .08 : std::min(1.5, .25 + .035 * targetLra);
            gainCoef = 1 - std::exp(-1. / (rate * tau));
        }
        void run(float &l, float &r, float targetDb, float targetLra, float trueDb, bool boostOnly, float lookMs, int intervalMs)
        {
            int delay = std::max(1, std::min(maxDelay, (int)(cl(lookMs, 5.f, 50.f) * rate / 1000)));
            if (lastDelay && lastDelay != delay)
                resetDelay();
            lastDelay = delay;
            if (trueDb != tpDb)
            {
                tpDb = trueDb;
                tpLimit = std::pow(10., tpDb / 20.);
            }
            double wl = filter(0, l), wr = filter(1, r);
            subSum += wl * wl + wr * wr;
            if (++subCount >= subFrames)
            {
                subs[subPos] = subSum / subCount;
                subPos = (subPos + 1) % SubN;
                subValid = std::min(subValid + 1, SubN);
                subSum = 0;
                subCount = 0;
                target(targetDb, targetLra, boostOnly, intervalMs);
            }
            gain += (wanted - gain) * gainCoef;
            gain = cld(gain, .0630957, 7.94328);
            int cap = (int)delayL.size();
            delayL[write] = l;
            delayR[write] = r;
            float future = peaks.push(std::max(std::fabs(l), std::fabs(r)), delay + 1);
            write = (write + 1) % cap;
            filled = std::min(filled + 1, cap);
            double applied = gain * peakGain;
            double peak = future;
            if (peak > 1e-9 && peak * applied > tpLimit)
                peakGain = std::min(peakGain, tpLimit / (peak * gain));
            else
                peakGain += (1 - peakGain) * peakRelease;
            peakGain = cld(peakGain, 0, 1);
            applied = gain * peakGain;
            if (filled <= delay)
            {
                l = r = 0;
                return;
            }
            int out = (write + cap - delay - 1) % cap;
            l = (float)cld(delayL[out] * applied, -tpLimit, tpLimit);
            r = (float)cld(delayR[out] * applied, -tpLimit, tpLimit);
        }
    };

    struct Limiter
    {
        int rate = 48000, maxDelay = 240, write = 0, filled = 0, lastDelay = 0;
        float envelope = 1, activity = 0;
        std::vector<float> l, r;
        PeakWindow peaks;
        void init(int sr)
        {
            rate = std::max(sr, 8000);
            maxDelay = std::max(1, (int)std::ceil(rate * .05));
            l.assign(maxDelay + 1, 0);
            r.assign(maxDelay + 1, 0);
            peaks.init(maxDelay);
            reset();
        }
        void reset()
        {
            std::fill(l.begin(), l.end(), 0.f);
            std::fill(r.begin(), r.end(), 0.f);
            peaks.reset();
            write = filled = lastDelay = 0;
            envelope = 1;
            activity = 0;
        }
        void run(float &x, float &y, float inputDb, float limitDb, float releaseMs, float ceilingDb, float lookMs, bool adaptive)
        {
            int cap = (int)l.size(), delay = std::max(1, std::min(maxDelay, (int)(lookMs * rate / 1000)));
            if (lastDelay && lastDelay != delay)
                reset();
            lastDelay = delay;
            float ig = db2lin(inputDb), limit = std::min(db2lin(limitDb), db2lin(ceilingDb)), ceiling = db2lin(ceilingDb);
            l[write] = x * ig;
            r[write] = y * ig;
            float future = peaks.push(std::max(std::fabs(l[write]), std::fabs(r[write])), delay + 1);
            write = (write + 1) % cap;
            filled = std::min(filled + 1, cap);
            float wanted = future > limit ? limit / future : 1;
            if (adaptive)
            {
                if (future > limit)
                    activity += (1 - activity) / (rate * .15f);
                else
                    activity -= activity / (rate * .4f);
                activity = cl(activity, 0, 1);
            }
            else
                activity = 0;
            float rel = cl(releaseMs * (adaptive ? .5f + 1.5f * activity : 1) / 1000, .01f, 10.f);
            if (wanted < envelope)
                envelope = wanted;
            else
                envelope += (1 - envelope) * (1 - std::exp(-1.f / (rate * rel)));
            int out = write - delay - 1;
            while (out < 0)
                out += cap;
            if (filled <= delay)
            {
                x = y = 0;
                return;
            }
            x = cl(l[out] * envelope, -ceiling, ceiling);
            y = cl(r[out] * envelope, -ceiling, ceiling);
        }
    };
}

class SimpleDSP final : public AudioEffectX, public SimpleDSPUiSource
{
public:
    explicit SimpleDSP(audioMasterCallback cb) : AudioEffectX(cb, 1, ParamCount)
    {
        setNumInputs(2);
        setNumOutputs(2);
        canProcessReplacing();
        setUniqueID(CCONST('l', 'D', 'S', 'P'));
        vst_strncpy(program, "Default", kVstMaxProgNameLen);
        for (auto &x : param)
            x.store(0);
        defaults();
        for (auto &x : waveIn)
            x.store(0);
        for (auto &x : waveOut)
            x.store(0);
        loud.init(rate);
        limiter.init(rate);
        harmonic_exciter_init(&exciter, rate);
        setEditor(createSimpleDSPEditor(this, this));
        worker = std::thread(&SimpleDSP::reverbWorker, this);
    }
    ~SimpleDSP() override
    {
        {
            std::lock_guard<std::mutex> g(workMutex);
            stopping = true;
            requested = true;
        }
        condition.notify_one();
        if (worker.joinable())
            worker.join();
        std::lock_guard<std::mutex> g(reverbMutex);
        convolution_reverb_destroy(reverb);
    }
    void defaults()
    {
        param[EqOn] = 0;
        const float frequencies[4] = {100, 500, 2000, 8000};
        for (int band = 0; band < Bands; band++)
        {
            param[bandFrequency(band)] = invlog(band < 4 ? frequencies[band] : 1000.f, 20, 20000);
            param[bandGain(band)] = .5f;
            param[bandQuality(band)] = invlog(1, .1f, 20);
            param[BandTypes + band] = 0;
            param[BandEnabled + band] = 1;
            param[BandPresent + band] = band < 4 ? 1.f : 0.f;
        }
        param[ExciterOn] = 0;
        param[ExciterFrequency] = invlog(3000, 20, 12000);
        param[ExciterDrive] = .5f;
        param[ExciterAmount] = .15f;
        param[ExciterTone] = invlog(16000, 500, 22000);
        param[ExciterEven] = .25f;
        param[ExciterOutput] = 12.f / 18.f;
        param[RevOn] = 0;
        param[Room] = .5f;
        param[Decay] = (1.5f - .2f) / 5.8f;
        param[Damp] = .5f;
        param[Mix] = .25f;
        param[LoudOn] = 0;
        param[Target] = 56.f / 65.f;
        param[Lra] = 10.f / 49.f;
        param[TruePeak] = 8.f / 9.f;
        param[LimOn] = 0;
        param[LimInput] = 1.f / 3.f;
        param[Limit] = .95f;
        param[Release] = invlog(100, 10, 1000);
        param[Ceiling] = 11.f / 12.f;
        param[Lookahead] = (5.f - .1f) / (50.f - .1f);
        param[Adaptive] = 1;
        param[LoudBoostOnly] = 0;
        param[LoudLookahead] = 0;
        param[LoudUpdateMs] = 9.f / 29.f;
    }
    void resume() override
    {
        rate = std::max(8000, (int)getSampleRate());
        std::memset(eq, 0, sizeof(eq));
        harmonic_exciter_init(&exciter, rate);
        uiRate.store(rate);
        loud.init(rate);
        limiter.init(rate);
        resetMeters();
        latency();
        requestReverb();
        AudioEffectX::resume();
    }
    void suspend() override
    {
        AudioEffectX::suspend();
        loud.reset();
        limiter.reset();
        resetMeters();
    }
    void setParameter(VstInt32 i, float x) override
    {
        if (i < 0 || i >= ParamCount)
            return;
        if (!finiteFloat(x))
            return;
        param[i].store(cl(x, 0, 1));
        if (i == RevOn || i == Room || i == Decay || i == Damp)
            requestReverb();
        if (i == Lookahead || i == LimOn || i == LoudLookahead || i == LoudOn)
            latency();
    }
    float getParameter(VstInt32 i) override { return i >= 0 && i < ParamCount ? param[i].load() : 0; }
    float actual(int i) const
    {
        float x = i >= 0 && i < ParamCount ? param[i].load() : 0;
        if (toggle(i))
            return x >= .5f;
        if (isBandValue(i, 0))
            return logmap(x, 20, 20000);
        if (isBandValue(i, 1))
            return lin(x, -EqGainRange, EqGainRange);
        if (isBandValue(i, 2))
            return logmap(x, .1f, 20);
        if (isBandType(i))
            return std::round(x * 6.f);
        if (i == ExciterFrequency)
            return logmap(x, 20, 12000);
        if (i == ExciterTone)
            return logmap(x, 500, 22000);
        if (i == ExciterDrive)
            return lin(x, 0, 24);
        if (i == ExciterAmount || i == ExciterEven)
            return lin(x, 0, 100);
        if (i == ExciterOutput)
            return lin(x, -12, 6);
        if (i == Room || i == Damp || i == Mix)
            return lin(x, 0, 100);
        if (i == Decay)
            return lin(x, .2f, 6);
        if (i == Target)
            return lin(x, -70, -5);
        if (i == Lra)
            return lin(x, 1, 50);
        if (i == TruePeak)
            return lin(x, -9, 0);
        if (i == LimInput)
            return lin(x, -12, 24);
        if (i == Limit)
            return lin(x, -20, 0);
        if (i == Release)
            return logmap(x, 10, 1000);
        if (i == Ceiling)
            return lin(x, -12, 0);
        if (i == Lookahead)
            return lin(x, .1f, 50);
        if (i == LoudLookahead)
            return lin(x, 5, 50);
        if (i == LoudUpdateMs)
            return 100.f + 100.f * std::round(x * 29.f);
        return x;
    }
    void getParameterName(VstInt32 i, char *s) override
    {
        if (i >= E1F && i < ParamCount && (isBandValue(i, 0) || isBandValue(i, 1) || isBandValue(i, 2) || i >= BandTypes))
        {
            int band = i < RevOn ? (i - E1F) / 3 : i < BandTypes ? 4 + (i - ExtraBands) / 3 : (i - BandTypes) % Bands;
            const char *kind = isBandValue(i, 0) ? "F" : isBandValue(i, 1) ? "G" : isBandValue(i, 2) ? "Q" :
                               isBandType(i) ? "Type" : i < BandPresent ? "On" : "Node";
            std::snprintf(s, kVstMaxParamStrLen, "E%d %s", band + 1, kind);
        }
        else
            vst_strncpy(s, parameterName(i), kVstMaxParamStrLen);
    }
    void getParameterDisplay(VstInt32 i, char *s) override { format(i, s, kVstMaxParamStrLen); }
    void getParameterLabel(VstInt32 i, char *s) override
    {
        const char *u = "";
        if (isBandValue(i, 0) || i == ExciterFrequency || i == ExciterTone)
            u = "Hz";
        else if (isBandValue(i, 1) || i == ExciterDrive || i == ExciterOutput || i == Target || i == TruePeak || i == LimInput || i == Limit || i == Ceiling)
            u = "dB";
        else if (i == Room || i == Damp || i == Mix || i == ExciterAmount || i == ExciterEven)
            u = "%";
        else if (i == Decay)
            u = "s";
        else if (i == Release || i == Lookahead || i == LoudLookahead || i == LoudUpdateMs)
            u = "ms";
        else if (i == Lra)
            u = "LU";
        vst_strncpy(s, u, kVstMaxParamStrLen);
    }
    void setProgramName(char *n) override { vst_strncpy(program, n, kVstMaxProgNameLen); }
    void getProgramName(char *n) override { vst_strncpy(n, program, kVstMaxProgNameLen); }
    bool getEffectName(char *n) override
    {
        vst_strncpy(n, "llawsxxDSP", kVstMaxEffectNameLen);
        return true;
    }
    bool getProductString(char *n) override
    {
        vst_strncpy(n, "llawsxxDSP", kVstMaxProductStrLen);
        return true;
    }
    bool getVendorString(char *n) override
    {
        vst_strncpy(n, "llawsxx", kVstMaxVendorStrLen);
        return true;
    }
    VstInt32 getVendorVersion() override { return 1000; }
    VstPlugCategory getPlugCategory() override { return kPlugCategEffect; }
    VstInt32 canDo(char *s) override { return !std::strcmp(s, "plugAsChannelInsert") || !std::strcmp(s, "plugAsSend") || !std::strcmp(s, "x2in2out") ? 1 : -1; }
    float getVu() { return meterOutPub.load(); }
    void processReplacing(float **in, float **out, VstInt32 n) override
    {
        if (!in || !out || !in[0] || !in[1] || !out[0] || !out[1])
            return;
        float p[ParamCount];
        for (int i = 0; i < ParamCount; i++)
            p[i] = param[i].load();
        bool eqOn = p[EqOn] >= .5f, revOn = p[RevOn] >= .5f, loudOn = p[LoudOn] >= .5f, limOn = p[LimOn] >= .5f;
        if (!loudOn && wasLoud)
            loud.reset();
        if (!limOn && wasLim)
            limiter.reset();
        for (int band = 0; band < Bands; band++)
            parametric_eq_prepare(&eq[band], (int)std::round(p[BandTypes + band] * 6.f),
                eqOn && p[BandPresent + band] >= .5f && p[BandEnabled + band] >= .5f, rate,
                logmap(p[bandFrequency(band)], 20, 20000), lin(p[bandGain(band)], -EqGainRange, EqGainRange),
                logmap(p[bandQuality(band)], .1f, 20));
        const float exciterParameters[EXCITER_PARAMETER_COUNT] = {
            logmap(p[ExciterFrequency], 20, 12000), lin(p[ExciterDrive], 0, 24), p[ExciterAmount] * 100.f,
            logmap(p[ExciterTone], 500, 22000), p[ExciterEven] * 100.f, lin(p[ExciterOutput], -12, 6)};
        harmonic_exciter_prepare(&exciter, rate, p[ExciterOn] >= .5f, exciterParameters);
        std::unique_lock<std::mutex> rvlock(reverbMutex, std::defer_lock);
        if (revOn)
            rvlock.lock();
        float mr = std::exp(-1.f / (rate * .3f)), hr = std::exp(-1.f / (rate * .5f));
        for (int i = 0; i < n; i++)
        {
            float l = in[0][i], r = in[1][i];
            meter(std::max(std::fabs(l), std::fabs(r)), meterIn, heldIn, holdIn, mr, hr);
            unsigned w = waveWrite.load();
            waveIn[w] = .5f * (l + r);
            for (auto &band : eq)
                parametric_eq_process(&band, &l, &r);
            harmonic_exciter_process(&exciter, &l, &r);
            if (revOn && reverb)
            {
                float wl = 0, wr = 0;
                convolution_reverb_process(reverb, l, r, &wl, &wr);
                l = l * (1 - p[Mix]) + wl * p[Mix];
                r = r * (1 - p[Mix]) + wr * p[Mix];
            }
            if (loudOn)
                loud.run(l, r, lin(p[Target], -70, -5), lin(p[Lra], 1, 50), lin(p[TruePeak], -9, 0),
                         p[LoudBoostOnly] >= .5f, lin(p[LoudLookahead], 5, 50), (int)(100.f + 100.f * std::round(p[LoudUpdateMs] * 29.f)));
            if (limOn)
                limiter.run(l, r, lin(p[LimInput], -12, 24), lin(p[Limit], -20, 0), logmap(p[Release], 10, 1000), lin(p[Ceiling], -12, 0), lin(p[Lookahead], .1f, 50), p[Adaptive] >= .5f);
            out[0][i] = l;
            out[1][i] = r;
            meter(std::max(std::fabs(l), std::fabs(r)), meterOut, heldOut, holdOut, mr, hr);
            waveOut[w] = .5f * (l + r);
            waveWrite.store((w + 1) & (WaveSize - 1), std::memory_order_release);
        }
        wasLoud = loudOn;
        wasLim = limOn;
        meterInPub = meterIn;
        meterOutPub = meterOut;
        heldInPub = heldIn;
        heldOutPub = heldOut;
        loudGainDbPub = loudOn ? amp2db((float)loud.gain) : 0.f;
        loudPeakGainDbPub = loudOn ? amp2db((float)loud.peakGain) : 0.f;
        limiterGainDbPub = limOn ? amp2db(limiter.envelope) : 0.f;
    }
    float uiParameter(int i) const override { return i >= 0 && i < ParamCount ? param[i].load() : 0; }
    int uiSampleRate() const override { return uiRate.load(); }
    void uiSetParameter(int i, float x) override { setParameterAutomated(i, x); }
    void uiBeginEdit(int i) override { beginEdit(i); }
    void uiEndEdit(int i) override { endEdit(i); }
    void uiParameterText(int i, char *s, int z) const override { format(i, s, z); }
    void uiSetParameterText(int i, const char *s) override
    {
        if (i < 0 || i >= ParamCount || !s)
            return;
        char *end = nullptr;
        float v = (float)std::strtod(s, &end);
        if (end == s || !finiteFloat(v))
            return;
        float n = v;
        if (toggle(i))
            n = (v != 0.f || s[0] == 'o' || s[0] == 'O') ? 1.f : 0.f;
        else if (isBandValue(i, 0))
            n = invlog(v, 20, 20000);
        else if (isBandValue(i, 1))
            n = (v + EqGainRange) / (2.f * EqGainRange);
        else if (isBandValue(i, 2))
            n = invlog(v, .1f, 20);
        else if (isBandType(i))
            n = std::round(v) / 6.f;
        else if (i == ExciterFrequency)
            n = invlog(v, 20, 12000);
        else if (i == ExciterTone)
            n = invlog(v, 500, 22000);
        else if (i == ExciterDrive)
            n = v / 24.f;
        else if (i == ExciterAmount || i == ExciterEven)
            n = v / 100.f;
        else if (i == ExciterOutput)
            n = (v + 12.f) / 18.f;
        else if (i == Room || i == Damp || i == Mix)
            n = v / 100;
        else if (i == Decay)
            n = (v - .2f) / 5.8f;
        else if (i == Target)
            n = (v + 70) / 65;
        else if (i == Lra)
            n = (v - 1) / 49;
        else if (i == TruePeak)
            n = (v + 9) / 9;
        else if (i == LimInput)
            n = (v + 12) / 36;
        else if (i == Limit)
            n = (v + 20) / 20;
        else if (i == Release)
            n = invlog(v, 10, 1000);
        else if (i == Ceiling)
            n = (v + 12) / 12;
        else if (i == Lookahead)
            n = (v - .1f) / 49.9f;
        else if (i == LoudLookahead)
            n = (v - 5.f) / 45.f;
        else if (i == LoudUpdateMs)
            n = (std::round(v / 100.f) * 100.f - 100.f) / 2900.f;
        setParameterAutomated(i, cl(n, 0, 1));
    }
    void uiCopyWave(int count, float *in, float *out) const override
    {
        count = std::max(1, std::min(count, WaveSize));
        unsigned end = waveWrite.load(std::memory_order_acquire), start = (end + WaveSize - count) & (WaveSize - 1);
        for (int i = 0; i < count; i++)
        {
            unsigned at = (start + i) & (WaveSize - 1);
            in[i] = waveIn[at].load();
            out[i] = waveOut[at].load();
        }
    }
    float uiInputDb() const override { return amp2db(meterInPub.load()); }
    float uiOutputDb() const override { return amp2db(meterOutPub.load()); }
    float uiInputPeakDb() const override { return amp2db(heldInPub.load()); }
    float uiOutputPeakDb() const override { return amp2db(heldOutPub.load()); }
    float uiLoudnessGainDb() const override { return loudGainDbPub.load(); }
    float uiLoudnessPeakGainDb() const override { return loudPeakGainDbPub.load(); }
    float uiLimiterGainDb() const override { return limiterGainDbPub.load(); }

private:
    void format(int i, char *s, int z) const
    {
        if (i < 0 || i >= ParamCount)
        {
            *s = 0;
            return;
        }
        float x = actual(i);
        if (toggle(i))
            std::snprintf(s, z, "%s", x >= .5f ? "On" : "Off");
        else if (isBandValue(i, 0) || i == ExciterFrequency || i == ExciterTone)
            std::snprintf(s, z, "%.0f Hz", x);
        else if (isBandType(i))
            std::snprintf(s, z, "%s", filterName((int)x));
        else if (isBandValue(i, 2))
            std::snprintf(s, z, "%.2f", x);
        else if (i == Room || i == Damp || i == Mix || i == ExciterAmount || i == ExciterEven)
            std::snprintf(s, z, "%.0f%%", x);
        else if (i == Decay)
            std::snprintf(s, z, "%.2f s", x);
        else if (i == Release || i == LoudUpdateMs)
            std::snprintf(s, z, "%.0f ms", x);
        else if (i == Lookahead)
            std::snprintf(s, z, "%.2f ms", x);
        else if (i == LoudLookahead)
            std::snprintf(s, z, "%.0f ms", x);
        else if (i == Lra)
            std::snprintf(s, z, "%.1f LU", x);
        else
            std::snprintf(s, z, "%.1f dB", x);
    }
    void requestReverb()
    {
        {
            std::lock_guard<std::mutex> g(workMutex);
            requested = true;
        }
        condition.notify_one();
    }
    void reverbWorker()
    {
        for (;;)
        {
            {
                std::unique_lock<std::mutex> g(workMutex);
                condition.wait(g, [this]
                               { return requested; });
                if (stopping)
                    return;
                requested = false;
            }
            ConvolutionReverb *x = convolution_reverb_create(rate, actual(Room), actual(Decay), actual(Damp));
            if (!x)
                continue;
            ConvolutionReverb *old = nullptr;
            {
                {
                    std::lock_guard<std::mutex> g(reverbMutex);
                    old = reverb;
                    reverb = x;
                }
            }
            convolution_reverb_destroy(old);
        }
    }
    void latency()
    {
        int delay = 0;
        if (param[LoudOn].load() >= .5f)
            delay += std::max(1, (int)(actual(LoudLookahead) * rate / 1000));
        if (param[LimOn].load() >= .5f)
            delay += std::max(1, (int)(actual(Lookahead) * rate / 1000));
        setInitialDelay(delay);
        updateDisplay();
    }
    void meter(float p, float &now, float &held, int &frames, float mr, float hr)
    {
        now = std::max(p, now * mr);
        if (p >= held)
        {
            held = p;
            frames = (int)(rate * 1.5f);
        }
        else if (frames > 0)
            frames--;
        else
            held = std::max(p, held * hr);
    }
    void resetMeters()
    {
        meterIn = meterOut = heldIn = heldOut = 0;
        holdIn = holdOut = 0;
        meterInPub = meterOutPub = heldInPub = heldOutPub = 0;
        loudGainDbPub = loudPeakGainDbPub = limiterGainDbPub = 0;
    }
    std::array<std::atomic<float>, ParamCount> param;
    ParametricEq eq[Bands]{};
    HarmonicExciter exciter{};
    std::atomic<int> uiRate{48000};
    Loudness loud;
    Limiter limiter;
    bool wasLoud = false, wasLim = false;
    int rate = 48000;
    char program[kVstMaxProgNameLen + 1]{};
    ConvolutionReverb *reverb = nullptr;
    std::mutex reverbMutex, workMutex;
    std::condition_variable condition;
    std::thread worker;
    bool requested = false, stopping = false;
    std::array<std::atomic<float>, WaveSize> waveIn, waveOut;
    std::atomic<unsigned> waveWrite{0};
    float meterIn = 0, meterOut = 0, heldIn = 0, heldOut = 0;
    int holdIn = 0, holdOut = 0;
    std::atomic<float> meterInPub{0}, meterOutPub{0}, heldInPub{0}, heldOutPub{0};
    std::atomic<float> loudGainDbPub{0}, loudPeakGainDbPub{0}, limiterGainDbPub{0};
};

AudioEffect *createEffectInstance(audioMasterCallback cb) { return new SimpleDSP(cb); }
extern "C"
{
#ifdef _WIN32
    __declspec(dllexport)
#endif
    AEffect *VSTPluginMain(audioMasterCallback cb)
    {
        if (!cb)
            return nullptr;
        AudioEffect *e = createEffectInstance(cb);
        return e ? e->getAeffect() : nullptr;
    }
}

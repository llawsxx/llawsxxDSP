#include "parametric_eq.h"
#include "harmonic_exciter.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

constexpr double Pi = 3.14159265358979323846;

int main()
{
    for (int rate : {8000, 44100, 48000, 96000, 192000})
        for (int type = EQ_BELL; type <= EQ_HIGH_SHELF; type++)
        {
            ParametricEq filter{};
            parametric_eq_prepare(&filter, type, 1, rate, 1000.f, 18.f, .70710677f);
            double inputEnergy = 0, outputEnergy = 0;
            for (int frame = 0; frame < rate / 2; frame++)
            {
                float left = .05f * (float)std::sin(2.0 * Pi * 1000.0 * frame / rate), right = 0;
                float input = left;
                parametric_eq_process(&filter, &left, &right);
                if (!std::isfinite(left) || right != 0.f || std::fabs(left) > 1.f) return 1;
                if (frame > rate / 4)
                {
                    inputEnergy += input * input;
                    outputEnergy += left * left;
                }
            }
            if (type == EQ_BELL && std::fabs(10.0 * std::log10(outputEnergy / inputEnergy) - 18.0) > .05) return 2;
            parametric_eq_prepare(&filter, type, 0, rate, 1000.f, 18.f, .70710677f);
            for (int frame = 0; frame < rate / 100; frame++)
            {
                float left = .123f, right = -.25f;
                parametric_eq_process(&filter, &left, &right);
                if (!std::isfinite(left) || !std::isfinite(right)) return 3;
                if (frame > rate / 200 && (left != .123f || right != -.25f)) return 4;
            }
            for (float frequency : {20.f, rate * .49f})
                for (float quality : {.1f, 20.f})
                {
                    filter = {};
                    parametric_eq_prepare(&filter, type, 1, rate, frequency, 18.f, quality);
                    for (int frame = 0; frame < rate / 10; frame++)
                    {
                        float left = frame == 0 ? .1f : 0.f, right = 0.f;
                        parametric_eq_process(&filter, &left, &right);
                        if (!std::isfinite(left) || std::fabs(left) > 2.f || right != 0.f) return 5;
                    }
                }
        }

    for (float even : {0.f, 100.f})
    {
        HarmonicExciter exciter{};
        harmonic_exciter_init(&exciter, 48000);
        float parameters[EXCITER_PARAMETER_COUNT] = {300.f, 24.f, 100.f, 20000.f, even, 0.f};
        harmonic_exciter_prepare(&exciter, 48000, 1, parameters);
        double real = 0, imaginary = 0;
        const int harmonic = even == 0.f ? 3 : 2;
        for (int frame = 0; frame < 48000; frame++)
        {
            float left = .3f * (float)std::sin(2.0 * Pi * 2000.0 * frame / 48000.0), right = 0;
            harmonic_exciter_process(&exciter, &left, &right);
            if (!std::isfinite(left) || std::fabs(left) > 1.f || right != 0.f) return 6;
            if (frame >= 24000)
            {
                double phase = 2.0 * Pi * 2000.0 * harmonic * frame / 48000.0;
                real += left * std::cos(phase);
                imaginary -= left * std::sin(phase);
            }
        }
        double amplitude = 2.0 * std::sqrt(real * real + imaginary * imaginary) / 24000.0;
        std::printf("%s harmonic amplitude: %.6f\n", harmonic == 2 ? "Even" : "Odd", amplitude);
        if (amplitude < .001) return 7;
        harmonic_exciter_prepare(&exciter, 48000, 0, parameters);
        for (int frame = 0; frame < 1000; frame++)
        {
            float left = .123f, right = -.25f;
            harmonic_exciter_process(&exciter, &left, &right);
            if (frame > 240 && (left != .123f || right != -.25f)) return 8;
        }
        for (int rate : {8000, 44100, 96000, 192000})
        {
            harmonic_exciter_prepare(&exciter, rate, 1, parameters);
            for (int frame = 0; frame < 1000; frame++)
            {
                float left = frame == 0 ? .1f : 0.f, right = 0;
                harmonic_exciter_process(&exciter, &left, &right);
                if (!std::isfinite(left) || std::fabs(left) > 1.f || right != 0.f) return 9;
            }
        }
    }
    return 0;
}

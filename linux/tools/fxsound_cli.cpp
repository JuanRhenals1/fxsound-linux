/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

fxsound-cli: run the FxSound DSP engine over a WAV file.

    fxsound-cli input.wav output.wav --preset "bin/BonusPresets/Jazz.fac"
    fxsound-cli input.wav output.wav --bass 8 --clarity 4 --eq 1=+6 --eq 10=-3
    fxsound-cli --info "bin/BonusPresets/Jazz.fac"

Processing uses the same path as the Windows app: 32-bit float buffers,
processed in place by DfxDsp::processAudio().
*/
#include "DfxDsp.h"
#include "wav.h"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::wstring widen(const std::string &s)
{
    std::wstring w;
    size_t n = mbstowcs(nullptr, s.c_str(), 0);
    if (n == (size_t)-1) { for (unsigned char c : s) w += (wchar_t)c; return w; }
    w.resize(n);
    mbstowcs(&w[0], s.c_str(), n);
    return w;
}

std::string narrow(const std::wstring &w)
{
    size_t n = wcstombs(nullptr, w.c_str(), 0);
    if (n == (size_t)-1) return "?";
    std::string s(n, '\0');
    wcstombs(&s[0], w.c_str(), n);
    return s;
}

/* FxController::DEFAULT_NUM_EQ_BANDS; the app sets this before loading presets. */
const int kDefaultBands = 10;

const char *kEffectNames[DfxDsp::NumEffects] = {"clarity", "ambience", "surround", "dynamic-boost", "bass"};

void usage()
{
    fprintf(stderr,
        "Usage:\n"
        "  fxsound-cli INPUT.wav OUTPUT.wav [options]\n"
        "  fxsound-cli --info PRESET.fac\n\n"
        "Options:\n"
        "  --preset FILE        load an FxSound preset (.fac)\n"
        "  --clarity N          effect levels 0..10 (override the preset)\n"
        "  --ambience N\n"
        "  --surround N\n"
        "  --dynamic-boost N\n"
        "  --bass N\n"
        "  --bands N            EQ bands: 5, 10, 15, 20 or 31 (default 10, as the app)\n"
        "  --eq BAND=DB         set an EQ band (1-based) boost/cut in dB, repeatable\n"
        "  --bypass             run the engine with processing off\n"
        "  --bits 16|24|32      output format (default: same as input; 32 = float)\n"
        "  --block N            frames per processing call (default 512)\n");
}

void printSettings(DfxDsp &dsp)
{
    printf("Effects (0-10):\n");
    for (int e = 0; e < DfxDsp::NumEffects; e++)
        printf("  %-14s %.1f\n", kEffectNames[e], dsp.getEffectValue((DfxDsp::Effect)e) * 10.0f);
    int bands = dsp.getNumEqBands();
    printf("EQ (%d bands):\n", bands);
    for (int b = 0; b < bands; b++)
        printf("  band %-2d %8.1f Hz  %+6.2f dB\n", b + 1, dsp.getEqBandFrequency(b), dsp.getEqBandBoostCut(b));
}

/* Same sequence FxController::selectPreset() uses on Windows. */
bool loadPreset(DfxDsp &dsp, const std::string &path)
{
    if (dsp.loadPreset(widen(path)) != 0) return false;
    for (int e = 0; e < DfxDsp::NumEffects; e++) {
        float v = dsp.getEffectValue((DfxDsp::Effect)e);
        dsp.setEffectValue((DfxDsp::Effect)e, v * 10);
    }
    int bands = dsp.getNumEqBands();
    for (int b = 0; b < bands; b++) {
        dsp.setEqBandFrequency(b, dsp.getEqBandFrequency(b));
        dsp.setEqBandBoostCut(b, dsp.getEqBandBoostCut(b));
    }
    return true;
}

float peak(const std::vector<float> &s)
{
    float p = 0;
    for (float x : s) p = std::fmax(p, std::fabs(x));
    return p;
}

float rms(const std::vector<float> &s)
{
    double acc = 0;
    for (float x : s) acc += (double)x * x;
    return s.empty() ? 0.f : (float)std::sqrt(acc / s.size());
}

double toDb(double x) { return x > 0 ? 20.0 * std::log10(x) : -INFINITY; }

} // namespace

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "");  /* file names and wide-char preset I/O */

    if (argc >= 3 && !strcmp(argv[1], "--info")) {
        DfxDsp dsp;
        dsp.setNumBands(kDefaultBands);
        DfxPreset info = dsp.getPresetInfo(widen(argv[2]));
        if (!loadPreset(dsp, argv[2])) { fprintf(stderr, "error: cannot load preset %s\n", argv[2]); return 1; }
        printf("Preset: %s\n", narrow(info.name).c_str());
        printSettings(dsp);
        return 0;
    }

    if (argc < 3 || argv[1][0] == '-') { usage(); return 2; }
    std::string inPath = argv[1], outPath = argv[2];

    std::string preset;
    float effects[DfxDsp::NumEffects];
    for (float &e : effects) e = -1;
    std::vector<std::pair<int, float>> eq;
    bool bypass = false;
    int bits = 0, block = 512, bands = kDefaultBands;

    for (int i = 3; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> const char * {
            if (i + 1 >= argc) { fprintf(stderr, "error: %s needs a value\n", a.c_str()); exit(2); }
            return argv[++i];
        };
        bool matched = false;
        for (int e = 0; e < DfxDsp::NumEffects; e++)
            if (a == std::string("--") + kEffectNames[e]) { effects[e] = (float)atof(next()); matched = true; }
        if (matched) continue;
        if (a == "--preset") preset = next();
        else if (a == "--eq") {
            std::string v = next();
            size_t eqpos = v.find('=');
            if (eqpos == std::string::npos) { fprintf(stderr, "error: --eq expects BAND=DB\n"); return 2; }
            eq.push_back({atoi(v.substr(0, eqpos).c_str()) - 1, (float)atof(v.substr(eqpos + 1).c_str())});
        }
        else if (a == "--bands") bands = atoi(next());
        else if (a == "--bypass") bypass = true;
        else if (a == "--bits") bits = atoi(next());
        else if (a == "--block") block = atoi(next());
        else { fprintf(stderr, "error: unknown option %s\n", a.c_str()); usage(); return 2; }
    }
    if (block < 16) block = 16;
    if (bands != 5 && bands != 10 && bands != 15 && bands != 20 && bands != 31) {
        fprintf(stderr, "error: --bands must be 5, 10, 15, 20 or 31\n");
        return 2;
    }

    WavData wav;
    std::string err;
    if (!readWav(inPath, wav, err)) { fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
    if (!bits) bits = wav.isFloat ? 32 : (wav.bitsPerSample == 24 ? 24 : (wav.bitsPerSample == 32 ? 32 : 16));

    DfxDsp dsp;
    dsp.setNumBands(bands);
    if (!preset.empty() && !loadPreset(dsp, preset)) {
        fprintf(stderr, "error: cannot load preset %s\n", preset.c_str());
        return 1;
    }
    for (int e = 0; e < DfxDsp::NumEffects; e++)
        if (effects[e] >= 0) dsp.setEffectValue((DfxDsp::Effect)e, effects[e]);
    for (auto &b : eq) {
        if (b.first < 0 || b.first >= dsp.getNumEqBands()) { fprintf(stderr, "error: EQ band %d out of range\n", b.first + 1); return 2; }
        dsp.setEqBandBoostCut(b.first, b.second);
    }
    dsp.powerOn(!bypass);

    if (dsp.setSignalFormat(32, wav.channels, wav.sampleRate, 32) != 0)
        fprintf(stderr, "warning: setSignalFormat reported an error (the Windows app ignores this too)\n");

    std::vector<float> before = wav.samples;
    std::vector<float> buffer;
    size_t frames = wav.frames();
    for (size_t pos = 0; pos < frames; pos += block) {
        int n = (int)std::min<size_t>(block, frames - pos);
        float *p = wav.samples.data() + pos * wav.channels;
        dsp.processAudio((short int *)p, (short int *)p, n, 0);
    }

    if (!writeWav(outPath, wav, bits, err)) { fprintf(stderr, "error: %s\n", err.c_str()); return 1; }

    printf("%s -> %s\n", inPath.c_str(), outPath.c_str());
    printf("  %d Hz, %d ch, %.2f s, output %d-bit%s\n", wav.sampleRate, wav.channels,
           (double)frames / wav.sampleRate, bits, bits == 32 ? " float" : "");
    printf("  peak %+.2f dBFS -> %+.2f dBFS   rms %+.2f dBFS -> %+.2f dBFS\n",
           toDb(peak(before)), toDb(peak(wav.samples)), toDb(rms(before)), toDb(rms(wav.samples)));
    return 0;
}

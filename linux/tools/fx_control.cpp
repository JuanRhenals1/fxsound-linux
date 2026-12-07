/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors
Licensed under the GNU Affero General Public License v3 or later.
*/
#include "fx_control.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <vector>

namespace fx {

const char *const kEffectNames[DfxDsp::NumEffects] = {"clarity", "ambience", "surround", "dynamic-boost", "bass"};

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

int effectIndex(const std::string &name)
{
    for (int e = 0; e < DfxDsp::NumEffects; e++)
        if (name == kEffectNames[e]) return e;
    return -1;
}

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

std::string describe(DfxDsp &dsp, bool powered)
{
    char line[160];
    std::string out = std::string("Processing: ") + (powered ? "on" : "off (bypass)") + "\nEffects (0-10):\n";
    for (int e = 0; e < DfxDsp::NumEffects; e++) {
        snprintf(line, sizeof line, "  %-14s %.1f\n", kEffectNames[e], dsp.getEffectValue((DfxDsp::Effect)e) * 10.0f);
        out += line;
    }
    int bands = dsp.getNumEqBands();
    snprintf(line, sizeof line, "EQ (%d bands):\n", bands);
    out += line;
    for (int b = 0; b < bands; b++) {
        snprintf(line, sizeof line, "  band %-2d %8.1f Hz  %+6.2f dB\n", b + 1, dsp.getEqBandFrequency(b), dsp.getEqBandBoostCut(b));
        out += line;
    }
    return out;
}

const char *commandHelp()
{
    return "  preset <file.fac>        load a preset\n"
           "  clarity|ambience|surround|dynamic-boost|bass <0-10>\n"
           "  eq <band> <dB>           set an EQ band (1-based)\n"
           "  bands <5|10|15|20|31>    number of EQ bands\n"
           "  power <on|off>           processing on/off\n"
           "  status                   show the current settings\n";
}

static bool parseNumber(const std::string &s, double &v)
{
    char *end = nullptr;
    v = strtod(s.c_str(), &end);
    return !s.empty() && end && *end == '\0';
}

bool runCommand(DfxDsp &dsp, const std::string &line, bool &powered, std::string &reply)
{
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    std::string rest;
    std::getline(in, rest);
    size_t first = rest.find_first_not_of(" \t");
    rest = first == std::string::npos ? "" : rest.substr(first);
    while (!rest.empty() && (rest.back() == ' ' || rest.back() == '\t' || rest.back() == '\r')) rest.pop_back();

    std::vector<std::string> args;
    { std::istringstream a(rest); std::string t; while (a >> t) args.push_back(t); }
    double v = 0, v2 = 0;

    if (cmd.empty()) { reply.clear(); return true; }

    if (cmd == "status") { reply = describe(dsp, powered); return true; }

    if (cmd == "preset") {
        std::string path = rest;
        if (path.size() >= 2 && path.front() == '"' && path.back() == '"') path = path.substr(1, path.size() - 2);
        if (path.empty()) { reply = "usage: preset <file.fac>"; return false; }
        if (!loadPreset(dsp, path)) { reply = "cannot load preset: " + path; return false; }
        reply = "preset " + narrow(dsp.getPresetInfo(widen(path)).name) + " loaded";
        return true;
    }

    int e = effectIndex(cmd);
    if (e >= 0) {
        if (args.size() != 1 || !parseNumber(args[0], v) || v < 0 || v > 10) { reply = "usage: " + cmd + " <0-10>"; return false; }
        dsp.setEffectValue((DfxDsp::Effect)e, (float)v);
        reply = cmd + " = " + args[0];
        return true;
    }

    if (cmd == "eq") {
        if (args.size() != 2 || !parseNumber(args[0], v) || !parseNumber(args[1], v2)) { reply = "usage: eq <band> <dB>"; return false; }
        int band = (int)v - 1;
        if (band < 0 || band >= dsp.getNumEqBands()) { reply = "EQ band out of range"; return false; }
        dsp.setEqBandBoostCut(band, (float)v2);
        reply = "eq band " + args[0] + " = " + args[1] + " dB";
        return true;
    }

    if (cmd == "bands") {
        if (args.size() != 1 || !parseNumber(args[0], v)) { reply = "usage: bands <5|10|15|20|31>"; return false; }
        int n = (int)v;
        if (n != 5 && n != 10 && n != 15 && n != 20 && n != 31) { reply = "bands must be 5, 10, 15, 20 or 31"; return false; }
        dsp.setNumBands(n);
        reply = "EQ bands = " + args[0];
        return true;
    }

    if (cmd == "power") {
        if (args.size() != 1 || (args[0] != "on" && args[0] != "off")) { reply = "usage: power <on|off>"; return false; }
        powered = args[0] == "on";
        dsp.powerOn(powered);
        reply = std::string("processing ") + (powered ? "on" : "off");
        return true;
    }

    reply = "unknown command: " + cmd;
    return false;
}

} // namespace fx

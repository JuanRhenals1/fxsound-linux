/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

fxsound-pw: system-wide FxSound on PipeWire. Linux replacement for
audiopassthru/ (the Windows virtual audio driver + WASAPI loop).

    apps --> [FxSound] virtual sink --> DfxDsp --> playback stream --> speakers

It creates an "FxSound" audio sink. Everything played into it runs through
DfxDsp::processAudio() (32-bit float, in place, as on Windows) and is played
on the real output device. With --make-default it becomes the default sink
while it runs, and the previous default is restored on exit, so all apps go
through FxSound, like the Windows app does.

Settings are changed with text commands on stdin (see --help); the GUI
(step 3) will drive the same commands.
*/
#include "DfxDsp.h"
#include "fx_control.h"
#include "fx_pw_engine.h"

#include <atomic>
#include <cerrno>
#include <clocale>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <poll.h>
#include <string>
#include <unistd.h>

namespace {

struct Options {
    std::string preset;
    std::string target;        /* output device node.name; empty = current default */
    bool makeDefault = false;
    bool startBypassed = false;
    int rate = 48000;
    int latency = 512;         /* frames, requested quantum */
    int bands = fx::kDefaultBands;
    float effects[DfxDsp::NumEffects] = {-1, -1, -1, -1, -1};
};

volatile sig_atomic_t gQuit = 0;
void onSignal(int) { gQuit = 1; }

struct State {
    DfxDsp dsp;
    std::mutex dspMutex;               /* control thread vs. audio thread */
    bool powered = true;
    std::atomic<uint64_t> skipped{0};  /* blocks passed through during a change */
    fx::PwEngine engine;
};

void usage()
{
    printf("Usage: fxsound-pw [options]\n\n"
           "Creates an \"FxSound\" audio output. Audio played into it is processed\n"
           "by the FxSound engine and sent to your speakers.\n\n"
           "Options:\n"
           "  --make-default       make FxSound the default output while running\n"
           "  --target NAME        output device (node.name, see: pactl list short sinks);\n"
           "                       default: the current default output\n"
           "  --preset FILE        load an FxSound preset (.fac)\n"
           "  --clarity|--ambience|--surround|--dynamic-boost|--bass N   effects 0..10\n"
           "  --bands N            EQ bands: 5, 10, 15, 20 or 31 (default 10)\n"
           "  --bypass             start with processing off\n"
           "  --rate HZ            processing rate (default 48000)\n"
           "  --latency FRAMES     requested buffer size (default 512)\n\n"
           "While running, type commands on stdin:\n%s"
           "  outputs                  list output devices\n"
           "  output <name>            play to another device\n"
           "  stats                    audio statistics\n"
           "  quit                     stop FxSound\n", fx::commandHelp());
}

bool parseArgs(int argc, char **argv, Options &o)
{
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> const char * {
            if (i + 1 >= argc) { fprintf(stderr, "error: %s needs a value\n", a.c_str()); exit(2); }
            return argv[++i];
        };
        int e = a.size() > 2 ? fx::effectIndex(a.substr(2)) : -1;
        if (e >= 0) o.effects[e] = (float)atof(next());
        else if (a == "--make-default") o.makeDefault = true;
        else if (a == "--target") o.target = next();
        else if (a == "--preset") o.preset = next();
        else if (a == "--bands") o.bands = atoi(next());
        else if (a == "--bypass") o.startBypassed = true;
        else if (a == "--rate") o.rate = atoi(next());
        else if (a == "--latency") o.latency = atoi(next());
        else if (a == "--help" || a == "-h") { usage(); exit(0); }
        else { fprintf(stderr, "error: unknown option %s\n", a.c_str()); return false; }
    }
    if (o.rate < 8000 || o.rate > 192000) { fprintf(stderr, "error: --rate out of range\n"); return false; }
    if (o.latency < 32 || o.latency > 8192) { fprintf(stderr, "error: --latency must be 32..8192\n"); return false; }
    return true;
}

/* Returns false when the program should stop. */
bool handleLine(State &st, const std::string &line)
{
    std::string reply;
    bool ok = true;
    if (line == "quit" || line == "exit") return false;
    if (line == "stats") {
        char s[200];
        int rate = st.engine.rate();
        snprintf(s, sizeof s, "processed %.1f s, underruns %llu, blocks passed through during changes %llu",
                 rate ? (double)st.engine.processedFrames() / rate : 0.0,
                 (unsigned long long)st.engine.underruns(), (unsigned long long)st.skipped.load());
        reply = s;
    } else if (line == "help") {
        usage();
    } else if (line == "outputs") {
        std::string target = st.engine.target();
        for (auto &d : st.engine.devices())
            reply += std::string(d.name == target ? "* " : "  ") + d.name + "  (" + d.description + ", " + d.formFactor + ")\n";
        if (!reply.empty()) reply.pop_back();
    } else if (line.rfind("output ", 0) == 0) {
        std::string name = line.substr(7);
        bool found = false;
        for (auto &d : st.engine.devices()) found |= d.name == name;
        if (!found) { ok = false; reply = "no such output: " + name; }
        else { st.engine.setTarget(name); reply = "output = " + name; }
    } else {
        std::lock_guard<std::mutex> lock(st.dspMutex);
        ok = fx::runCommand(st.dsp, line, st.powered, reply);
    }
    if (!reply.empty()) {
        fprintf(ok ? stdout : stderr, "%s%s\n", ok ? "" : "error: ", reply.c_str());
        fflush(stdout);
    }
    return true;
}

} // namespace

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "");
    Options opt;
    if (!parseArgs(argc, argv, opt)) { usage(); return 2; }

    State *st = new State();

    /* Engine setup, in the same order as the Windows app. */
    st->dsp.setNumBands(opt.bands);
    if (!opt.preset.empty() && !fx::loadPreset(st->dsp, opt.preset)) {
        fprintf(stderr, "error: cannot load preset %s\n", opt.preset.c_str());
        return 1;
    }
    for (int e = 0; e < DfxDsp::NumEffects; e++)
        if (opt.effects[e] >= 0) st->dsp.setEffectValue((DfxDsp::Effect)e, opt.effects[e]);
    st->powered = !opt.startBypassed;
    st->dsp.powerOn(st->powered);
    st->dsp.setSignalFormat(32, fx::PwEngine::kChannels, opt.rate, 32);

    st->engine.setProcessor([st](float *frames, int count) {
        /* Never wait in the audio thread: if a setting is being changed
           right now, pass this block through unprocessed. */
        if (st->dspMutex.try_lock()) {
            st->dsp.processAudio((short int *)frames, (short int *)frames, count, 0);
            st->dspMutex.unlock();
        } else {
            st->skipped++;
        }
    });
    st->engine.setFormatCallback([st](int rate) {
        std::lock_guard<std::mutex> lock(st->dspMutex);
        st->dsp.setSignalFormat(32, fx::PwEngine::kChannels, rate, 32);
        fprintf(stderr, "fxsound-pw: audio format %d Hz, 2 ch, 32-bit float\n", rate);
    });

    fx::PwEngine::Config cfg;
    cfg.rate = opt.rate;
    cfg.latency = opt.latency;
    cfg.target = opt.target;
    std::string error;
    if (!st->engine.start(cfg, error)) { fprintf(stderr, "error: %s\n", error.c_str()); return 1; }
    if (st->engine.target().empty() && opt.makeDefault) {
        fprintf(stderr, "error: cannot find the current output device; pass --target NAME\n");
        st->engine.stop();
        return 1;
    }
    if (opt.makeDefault) st->engine.makeFxDefault();

    struct sigaction sa{};
    sa.sa_handler = onSignal;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    fprintf(stderr, "fxsound-pw: running. Output \"FxSound\" (%s) -> %s%s. Type 'help' for commands.\n",
            fx::PwEngine::kSinkName, st->engine.target().empty() ? "default device" : st->engine.target().c_str(),
            opt.makeDefault ? ", set as default" : "");

    std::string buffer;
    bool stdinOpen = true;
    while (!gQuit) {
        pollfd p{STDIN_FILENO, POLLIN, 0};
        int r = poll(&p, stdinOpen ? 1 : 0, 500);
        if (r < 0 && errno != EINTR) break;
        if (r <= 0 || !(p.revents & (POLLIN | POLLHUP))) continue;
        char chunk[1024];
        ssize_t n = read(STDIN_FILENO, chunk, sizeof chunk);
        if (n <= 0) { stdinOpen = false; continue; }   /* EOF (e.g. a service): keep running */
        buffer.append(chunk, (size_t)n);
        size_t nl;
        bool keep = true;
        while (keep && (nl = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, nl);
            buffer.erase(0, nl + 1);
            keep = handleLine(*st, line);
        }
        if (!keep) break;
    }

    fprintf(stderr, "fxsound-pw: stopping\n");
    st->engine.stop();   /* restores the default output */
    delete st;
    return 0;
}

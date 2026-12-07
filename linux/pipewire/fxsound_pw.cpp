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

#include <pipewire/pipewire.h>
#include <pipewire/extensions/metadata.h>
#include <spa/param/audio/format-utils.h>
#include <spa/utils/json.h>
#include <spa/utils/result.h>

#include <atomic>
#include <clocale>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

constexpr int kChannels = 2;
constexpr const char *kSinkName = "fxsound_sink";
constexpr const char *kDefaultSinkKey = "default.configured.audio.sink";

/* ------------------------------------------------------------------ */
/* Single-producer/single-consumer ring of interleaved float frames.   */
/* ------------------------------------------------------------------ */
class FrameRing {
public:
    explicit FrameRing(size_t frames) : buf_(frames * kChannels), cap_(frames) {}

    size_t available() const { return w_.load(std::memory_order_acquire) - r_.load(std::memory_order_acquire); }

    void write(const float *src, size_t frames)
    {
        size_t w = w_.load(std::memory_order_relaxed);
        for (size_t i = 0; i < frames; i++, w++)
            memcpy(&buf_[(w % cap_) * kChannels], src + i * kChannels, sizeof(float) * kChannels);
        w_.store(w, std::memory_order_release);
        /* Writer outran the reader by a full ring: drop the oldest audio. */
        size_t r = r_.load(std::memory_order_acquire);
        if (w - r > cap_) r_.compare_exchange_strong(r, w - cap_);
    }

    size_t read(float *dst, size_t frames)
    {
        size_t r = r_.load(std::memory_order_relaxed);
        size_t n = std::min(frames, w_.load(std::memory_order_acquire) - r);
        for (size_t i = 0; i < n; i++, r++)
            memcpy(dst + i * kChannels, &buf_[(r % cap_) * kChannels], sizeof(float) * kChannels);
        r_.store(r, std::memory_order_release);
        return n;
    }

    /* Keep at most 'frames' queued (bounds latency). Reader side only. */
    void trimTo(size_t frames)
    {
        size_t w = w_.load(std::memory_order_acquire);
        size_t r = r_.load(std::memory_order_relaxed);
        if (w - r > frames) r_.store(w - frames, std::memory_order_release);
    }

private:
    std::vector<float> buf_;
    size_t cap_;
    std::atomic<size_t> w_{0}, r_{0};
};

struct Options {
    std::string preset;
    std::string target;        /* output device node.name; empty = previous default */
    bool makeDefault = false;
    bool startBypassed = false;
    int rate = 48000;
    int latency = 512;         /* frames, requested quantum */
    int bands = fx::kDefaultBands;
    float effects[DfxDsp::NumEffects] = {-1, -1, -1, -1, -1};
};

struct App {
    Options opt;
    pw_main_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    pw_registry *registry = nullptr;
    spa_hook registryListener{};
    spa_hook coreListener{};

    pw_metadata *metadata = nullptr;
    spa_hook metadataListener{};
    std::string defaultSinkJson;      /* value of default.configured.audio.sink */
    std::string defaultSinkEffective; /* node.name from default.audio.sink */
    bool changedDefault = false;
    int syncSeq = 0;
    bool syncDone = false;

    pw_stream *sink = nullptr;        /* the FxSound virtual sink (captures apps) */
    pw_stream *out = nullptr;         /* plays the processed audio */
    spa_hook sinkListener{}, outListener{};

    DfxDsp dsp;
    std::mutex dspMutex;              /* control thread vs. audio thread */
    bool powered = true;
    int dspRate = 0;

    FrameRing ring{16384};
    std::vector<float> scratch;
    std::atomic<uint64_t> processed{0}, underruns{0}, skippedDsp{0};

    std::string stdinBuffer;
    spa_source *stdinSource = nullptr;
};

App *gApp = nullptr;

void onSignal(int)
{
    if (gApp && gApp->loop) pw_main_loop_quit(gApp->loop);
}

/* ------------------------------------------------------------------ */
/* Audio                                                               */
/* ------------------------------------------------------------------ */

/* Apps -> FxSound sink. Runs in the PipeWire data (real-time) thread. */
void onSinkProcess(void *data)
{
    App *app = (App *)data;
    pw_buffer *b = pw_stream_dequeue_buffer(app->sink);
    if (!b) return;
    spa_data &d = b->buffer->datas[0];
    if (d.data && d.chunk) {
        uint32_t offset = std::min(d.chunk->offset, d.maxsize);
        uint32_t size = std::min(d.chunk->size, d.maxsize - offset);
        size_t frames = size / (sizeof(float) * kChannels);
        const float *src = (const float *)SPA_PTROFF(d.data, offset, void);

        while (frames > 0) {
            size_t n = std::min(frames, app->scratch.size() / kChannels);
            memcpy(app->scratch.data(), src, n * kChannels * sizeof(float));
            /* Never wait in the audio thread: if a setting is being changed
               right now, pass this block through unprocessed. */
            if (app->dspMutex.try_lock()) {
                app->dsp.processAudio((short int *)app->scratch.data(), (short int *)app->scratch.data(), (int)n, 0);
                app->dspMutex.unlock();
            } else {
                app->skippedDsp++;
            }
            app->ring.write(app->scratch.data(), n);
            app->processed += n;
            src += n * kChannels;
            frames -= n;
        }
    }
    pw_stream_queue_buffer(app->sink, b);
}

/* FxSound -> speakers. Same real-time thread as onSinkProcess. */
void onOutProcess(void *data)
{
    App *app = (App *)data;
    pw_buffer *b = pw_stream_dequeue_buffer(app->out);
    if (!b) return;
    spa_data &d = b->buffer->datas[0];
    if (!d.data) { pw_stream_queue_buffer(app->out, b); return; }

    const uint32_t stride = sizeof(float) * kChannels;
    uint32_t frames = d.maxsize / stride;
    if (b->requested) frames = std::min<uint32_t>(frames, (uint32_t)b->requested);

    /* Keep latency bounded: never more than two quanta waiting. */
    app->ring.trimTo((size_t)frames * 2);

    float *dst = (float *)d.data;
    size_t got = app->ring.read(dst, frames);
    if (got < frames) {
        memset(dst + got * kChannels, 0, (frames - got) * stride);
        if (got > 0) app->underruns++;
    }
    d.chunk->offset = 0;
    d.chunk->stride = stride;
    d.chunk->size = frames * stride;
    pw_stream_queue_buffer(app->out, b);
}

void onSinkParamChanged(void *data, uint32_t id, const spa_pod *param)
{
    App *app = (App *)data;
    if (!param || id != SPA_PARAM_Format) return;
    spa_audio_info_raw info{};
    if (spa_format_audio_raw_parse(param, &info) < 0) return;
    std::lock_guard<std::mutex> lock(app->dspMutex);
    if ((int)info.rate != app->dspRate) {
        app->dsp.setSignalFormat(32, kChannels, (int)info.rate, 32);
        app->dspRate = (int)info.rate;
        fprintf(stderr, "fxsound-pw: audio format %u Hz, %u ch, 32-bit float\n", info.rate, info.channels);
    }
}

void onStreamState(void *data, pw_stream_state old, pw_stream_state state, const char *error)
{
    (void)data; (void)old;
    if (state == PW_STREAM_STATE_ERROR)
        fprintf(stderr, "fxsound-pw: stream error: %s\n", error ? error : "unknown");
}

const pw_stream_events kSinkEvents = [] {
    pw_stream_events e{};
    e.version = PW_VERSION_STREAM_EVENTS;
    e.process = onSinkProcess;
    e.param_changed = onSinkParamChanged;
    e.state_changed = onStreamState;
    return e;
}();

const pw_stream_events kOutEvents = [] {
    pw_stream_events e{};
    e.version = PW_VERSION_STREAM_EVENTS;
    e.process = onOutProcess;
    e.state_changed = onStreamState;
    return e;
}();

const spa_pod *buildFormat(spa_pod_builder *b, int rate)
{
    spa_audio_info_raw info{};
    info.format = SPA_AUDIO_FORMAT_F32;
    info.channels = kChannels;
    info.rate = (uint32_t)rate;
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    return spa_format_audio_raw_build(b, SPA_PARAM_EnumFormat, &info);
}

bool createStreams(App *app, const std::string &target)
{
    char latency[64];
    snprintf(latency, sizeof latency, "%d/%d", app->opt.latency, app->opt.rate);
    char rate[32];
    snprintf(rate, sizeof rate, "%d", app->opt.rate);
    /* Both nodes in one link group: the session manager then treats the pair
       as a filter. It will never link our output back into our own sink, and
       the output does not "follow" the default device (which is FxSound). */
    char group[64];
    snprintf(group, sizeof group, "fxsound-%d", (int)getpid());

    /* The virtual sink apps play into. */
    pw_properties *sp = pw_properties_new(
        PW_KEY_MEDIA_CLASS, "Audio/Sink",
        PW_KEY_NODE_NAME, kSinkName,
        PW_KEY_NODE_DESCRIPTION, "FxSound",
        PW_KEY_MEDIA_ROLE, "DSP",
        PW_KEY_NODE_LATENCY, latency,
        PW_KEY_NODE_VIRTUAL, "true",
        PW_KEY_NODE_LINK_GROUP, group,
        "audio.position", "FL,FR",
        "audio.rate", rate,
        "device.icon-name", "audio-speakers",
        nullptr);
    app->sink = pw_stream_new(app->core, "FxSound", sp);

    /* The stream that plays the processed audio. */
    pw_properties *op = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio",
        PW_KEY_MEDIA_CATEGORY, "Playback",
        PW_KEY_MEDIA_ROLE, "DSP",
        PW_KEY_NODE_NAME, "fxsound_output",
        PW_KEY_NODE_DESCRIPTION, "FxSound output",
        PW_KEY_APP_NAME, "FxSound",
        PW_KEY_NODE_LATENCY, latency,
        PW_KEY_NODE_LINK_GROUP, group,
        nullptr);
    if (!target.empty()) pw_properties_set(op, PW_KEY_TARGET_OBJECT, target.c_str());
    app->out = pw_stream_new(app->core, "FxSound output", op);

    if (!app->sink || !app->out) return false;
    pw_stream_add_listener(app->sink, &app->sinkListener, &kSinkEvents, app);
    pw_stream_add_listener(app->out, &app->outListener, &kOutEvents, app);

    uint8_t buffer[1024];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof buffer);
    const spa_pod *params[1] = {buildFormat(&b, app->opt.rate)};
    int r1 = pw_stream_connect(app->sink, PW_DIRECTION_INPUT, PW_ID_ANY,
                               (pw_stream_flags)(PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS), params, 1);

    spa_pod_builder b2 = SPA_POD_BUILDER_INIT(buffer, sizeof buffer);
    params[0] = buildFormat(&b2, app->opt.rate);
    int r2 = pw_stream_connect(app->out, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                               (pw_stream_flags)(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS), params, 1);
    if (r1 < 0 || r2 < 0) {
        fprintf(stderr, "fxsound-pw: cannot connect streams (%s)\n", spa_strerror(r1 < 0 ? r1 : r2));
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Default-device handling (WirePlumber "default" metadata)            */
/* ------------------------------------------------------------------ */

std::string nameFromJson(const char *json)
{
    if (!json) return "";
    spa_json it[2];
    spa_json_init(&it[0], json, strlen(json));
    if (spa_json_enter_object(&it[0], &it[1]) <= 0) return "";
    char key[64];
    while (spa_json_get_string(&it[1], key, sizeof key) > 0) {
        char value[512];
        if (strcmp(key, "name") == 0) {
            if (spa_json_get_string(&it[1], value, sizeof value) > 0) return value;
            return "";
        }
        const char *v;
        if (spa_json_next(&it[1], &v) <= 0) break;
    }
    return "";
}

int onMetadataProperty(void *data, uint32_t subject, const char *key, const char *type, const char *value)
{
    (void)type;
    App *app = (App *)data;
    if (subject != PW_ID_CORE || !key) return 0;
    if (strcmp(key, kDefaultSinkKey) == 0) app->defaultSinkJson = value ? value : "";
    else if (strcmp(key, "default.audio.sink") == 0) app->defaultSinkEffective = nameFromJson(value);
    return 0;
}

const pw_metadata_events kMetadataEvents = [] {
    pw_metadata_events e{};
    e.version = PW_VERSION_METADATA_EVENTS;
    e.property = onMetadataProperty;
    return e;
}();

void onRegistryGlobal(void *data, uint32_t id, uint32_t permissions, const char *type, uint32_t version, const spa_dict *props)
{
    (void)permissions; (void)version;
    App *app = (App *)data;
    if (app->metadata || strcmp(type, PW_TYPE_INTERFACE_Metadata) != 0 || !props) return;
    const char *name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
    if (!name || strcmp(name, "default") != 0) return;
    app->metadata = (pw_metadata *)pw_registry_bind(app->registry, id, PW_TYPE_INTERFACE_Metadata, PW_VERSION_METADATA, 0);
    if (app->metadata) pw_metadata_add_listener(app->metadata, &app->metadataListener, &kMetadataEvents, app);
}

const pw_registry_events kRegistryEvents = [] {
    pw_registry_events e{};
    e.version = PW_VERSION_REGISTRY_EVENTS;
    e.global = onRegistryGlobal;
    return e;
}();

void onCoreDone(void *data, uint32_t id, int seq)
{
    App *app = (App *)data;
    if (id == PW_ID_CORE && seq == app->syncSeq) {
        app->syncDone = true;
        pw_main_loop_quit(app->loop);
    }
}

void onCoreError(void *data, uint32_t id, int seq, int res, const char *message)
{
    (void)seq;
    App *app = (App *)data;
    fprintf(stderr, "fxsound-pw: PipeWire error on %u: %s (%s)\n", id, message ? message : "", spa_strerror(res));
    if (id == PW_ID_CORE && res == -EPIPE) pw_main_loop_quit(app->loop);
}

const pw_core_events kCoreEvents = [] {
    pw_core_events e{};
    e.version = PW_VERSION_CORE_EVENTS;
    e.done = onCoreDone;
    e.error = onCoreError;
    return e;
}();

/* Process pending server events until everything sent so far is answered. */
void roundtrip(App *app)
{
    app->syncDone = false;
    app->syncSeq = pw_core_sync(app->core, PW_ID_CORE, app->syncSeq);
    while (!app->syncDone) pw_main_loop_run(app->loop);
}

void setDefaultSink(App *app, const std::string &json)
{
    if (!app->metadata) return;
    pw_metadata_set_property(app->metadata, PW_ID_CORE, kDefaultSinkKey,
                             json.empty() ? nullptr : "Spa:String:JSON", json.empty() ? nullptr : json.c_str());
}

/* ------------------------------------------------------------------ */
/* Control (stdin)                                                     */
/* ------------------------------------------------------------------ */

void handleLine(App *app, const std::string &line)
{
    std::string reply;
    bool ok;
    if (line == "stats") {
        char s[200];
        snprintf(s, sizeof s, "processed %.1f s, underruns %llu, blocks passed through during changes %llu",
                 app->dspRate ? (double)app->processed.load() / app->dspRate : 0.0,
                 (unsigned long long)app->underruns.load(), (unsigned long long)app->skippedDsp.load());
        reply = s;
        ok = true;
    } else if (line == "quit" || line == "exit") {
        pw_main_loop_quit(app->loop);
        return;
    } else if (line == "help") {
        reply = std::string("Commands:\n") + fx::commandHelp() + "  stats                    audio statistics\n  quit                     stop FxSound";
        ok = true;
    } else {
        std::lock_guard<std::mutex> lock(app->dspMutex);
        ok = fx::runCommand(app->dsp, line, app->powered, reply);
    }
    if (!reply.empty()) {
        fprintf(ok ? stdout : stderr, "%s%s\n", ok ? "" : "error: ", reply.c_str());
        fflush(stdout);
    }
}

void onStdin(void *data, int fd, uint32_t mask)
{
    App *app = (App *)data;
    if (mask & SPA_IO_IN) {
        char buf[1024];
        ssize_t n = read(fd, buf, sizeof buf);
        if (n > 0) {
            app->stdinBuffer.append(buf, (size_t)n);
            size_t nl;
            while ((nl = app->stdinBuffer.find('\n')) != std::string::npos) {
                std::string line = app->stdinBuffer.substr(0, nl);
                app->stdinBuffer.erase(0, nl + 1);
                handleLine(app, line);
            }
            return;
        }
    }
    /* EOF or hang-up (e.g. started from a service): keep running without control input. */
    pw_loop_destroy_source(pw_main_loop_get_loop(app->loop), app->stdinSource);
    app->stdinSource = nullptr;
}

/* ------------------------------------------------------------------ */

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

} // namespace

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "");
    App *app = new App();
    gApp = app;
    if (!parseArgs(argc, argv, app->opt)) { usage(); return 2; }

    /* Engine setup, in the same order as the Windows app. */
    app->dsp.setNumBands(app->opt.bands);
    if (!app->opt.preset.empty() && !fx::loadPreset(app->dsp, app->opt.preset)) {
        fprintf(stderr, "error: cannot load preset %s\n", app->opt.preset.c_str());
        return 1;
    }
    for (int e = 0; e < DfxDsp::NumEffects; e++)
        if (app->opt.effects[e] >= 0) app->dsp.setEffectValue((DfxDsp::Effect)e, app->opt.effects[e]);
    app->powered = !app->opt.startBypassed;
    app->dsp.powerOn(app->powered);
    app->dsp.setSignalFormat(32, kChannels, app->opt.rate, 32);
    app->dspRate = app->opt.rate;
    app->scratch.assign(8192 * kChannels, 0.0f);

    pw_init(&argc, &argv);
    app->loop = pw_main_loop_new(nullptr);
    app->context = pw_context_new(pw_main_loop_get_loop(app->loop), nullptr, 0);
    app->core = app->context ? pw_context_connect(app->context, nullptr, 0) : nullptr;
    if (!app->core) {
        fprintf(stderr, "error: cannot connect to PipeWire. Is it running?\n");
        return 1;
    }
    pw_core_add_listener(app->core, &app->coreListener, &kCoreEvents, app);
    app->registry = pw_core_get_registry(app->core, PW_VERSION_REGISTRY, 0);
    pw_registry_add_listener(app->registry, &app->registryListener, &kRegistryEvents, app);
    roundtrip(app);   /* registry globals -> bind "default" metadata */
    roundtrip(app);   /* metadata properties */

    /* Where processed audio goes: --target, else the current default output. */
    std::string target = app->opt.target;
    if (target.empty()) {
        target = app->defaultSinkEffective;
        if (target == kSinkName) target = nameFromJson(app->defaultSinkJson.c_str());
        if (target == kSinkName) target.clear();   /* left over from a crash */
    }
    if (target.empty() && app->opt.makeDefault) {
        fprintf(stderr, "error: cannot find the current output device; pass --target NAME\n");
        return 1;
    }

    if (!createStreams(app, target)) return 1;

    std::string previousDefault = app->defaultSinkJson;
    if (app->opt.makeDefault) {
        if (!app->metadata) {
            fprintf(stderr, "warning: no session manager metadata; cannot change the default output\n");
        } else {
            roundtrip(app);   /* make sure the sink node exists first */
            setDefaultSink(app, std::string("{ \"name\": \"") + kSinkName + "\" }");
            app->changedDefault = true;
        }
    }

    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);
    app->stdinSource = pw_loop_add_io(pw_main_loop_get_loop(app->loop), STDIN_FILENO, SPA_IO_IN | SPA_IO_HUP, false, onStdin, app);

    fprintf(stderr, "fxsound-pw: running. Output \"FxSound\" (%s) -> %s%s. Type 'help' for commands.\n",
            kSinkName, target.empty() ? "default device" : target.c_str(),
            app->changedDefault ? ", set as default" : "");

    pw_main_loop_run(app->loop);

    fprintf(stderr, "fxsound-pw: stopping\n");
    if (app->changedDefault) {
        /* Restore the user's choice (empty = let the session manager pick). */
        setDefaultSink(app, previousDefault.find(kSinkName) == std::string::npos ? previousDefault : std::string());
        roundtrip(app);
    }
    if (app->stdinSource) pw_loop_destroy_source(pw_main_loop_get_loop(app->loop), app->stdinSource);
    pw_stream_destroy(app->sink);
    pw_stream_destroy(app->out);
    if (app->metadata) pw_proxy_destroy((pw_proxy *)app->metadata);
    pw_proxy_destroy((pw_proxy *)app->registry);
    pw_core_disconnect(app->core);
    pw_context_destroy(app->context);
    pw_main_loop_destroy(app->loop);
    pw_deinit();
    delete app;
    return 0;
}

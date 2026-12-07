/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.
*/
#include "fx_pw_engine.h"

#include <pipewire/pipewire.h>
#include <pipewire/extensions/metadata.h>
#include <spa/param/audio/format-utils.h>
#include <spa/utils/json.h>
#include <spa/utils/result.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <unistd.h>

namespace fx {

namespace {

constexpr int kCh = PwEngine::kChannels;
constexpr const char *kDefaultSinkKey = "default.configured.audio.sink";

/* Single-producer/single-consumer ring of interleaved float frames. */
class FrameRing {
public:
    explicit FrameRing(size_t frames) : buf_(frames * kCh), cap_(frames) {}

    void write(const float *src, size_t frames)
    {
        size_t w = w_.load(std::memory_order_relaxed);
        for (size_t i = 0; i < frames; i++, w++)
            memcpy(&buf_[(w % cap_) * kCh], src + i * kCh, sizeof(float) * kCh);
        w_.store(w, std::memory_order_release);
        size_t r = r_.load(std::memory_order_acquire);
        if (w - r > cap_) r_.compare_exchange_strong(r, w - cap_); /* overrun: drop oldest */
    }

    size_t read(float *dst, size_t frames)
    {
        size_t r = r_.load(std::memory_order_relaxed);
        size_t n = std::min(frames, w_.load(std::memory_order_acquire) - r);
        for (size_t i = 0; i < n; i++, r++)
            memcpy(dst + i * kCh, &buf_[(r % cap_) * kCh], sizeof(float) * kCh);
        r_.store(r, std::memory_order_release);
        return n;
    }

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

std::string nameFromJson(const char *json)
{
    if (!json) return "";
    spa_json it[2];
    spa_json_init(&it[0], json, strlen(json));
    if (spa_json_enter_object(&it[0], &it[1]) <= 0) return "";
    char key[64];
    while (spa_json_get_string(&it[1], key, sizeof key) > 0) {
        char value[512];
        if (strcmp(key, "name") == 0)
            return spa_json_get_string(&it[1], value, sizeof value) > 0 ? value : "";
        const char *v;
        if (spa_json_next(&it[1], &v) <= 0) break;
    }
    return "";
}

std::string jsonForName(const std::string &name)
{
    std::string escaped;
    for (char c : name) {
        if (c == '"' || c == '\\') escaped += '\\';
        escaped += c;
    }
    return "{ \"name\": \"" + escaped + "\" }";
}

std::string guessFormFactor(const std::string &name, const char *formFactor, const char *description)
{
    std::string lower = name + " " + (description ? description : "");
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    if (lower.find("hdmi") != std::string::npos || lower.find("displayport") != std::string::npos) return "HDMI";
    if (formFactor && *formFactor) {
        std::string f = formFactor;
        if (f == "headphone" || f == "headset") return "Headphones";
        if (f == "speaker") return "Speakers";
        return f;
    }
    if (lower.find("bluez") != std::string::npos) return "Bluetooth";
    if (lower.find("headphone") != std::string::npos) return "Headphones";
    return "Speakers";
}

} // namespace

struct PwEngine::Impl {
    PwEngine::Config config;
    pw_thread_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    pw_registry *registry = nullptr;
    spa_hook coreListener{}, registryListener{};

    pw_metadata *metadata = nullptr;
    spa_hook metadataListener{};
    std::string defaultSinkJson;   /* default.configured.audio.sink */
    std::string defaultSink;       /* default.audio.sink (effective) */
    std::string previousDefaultJson;
    bool fxIsDefaultByUs = false;

    struct NodeEntry {
        PwDevice dev;
        pw_proxy *proxy = nullptr;
        spa_hook listener{};
        Impl *impl = nullptr;
    };
    std::map<uint32_t, std::unique_ptr<NodeEntry>> nodes;   /* real Audio/Sink nodes */
    std::mutex nodesMutex;

    pw_stream *sink = nullptr, *out = nullptr;
    spa_hook sinkListener{}, outListener{};
    std::string group;
    std::string target;

    FrameRing ring{16384};
    std::vector<float> scratch;
    std::atomic<bool> mute{false};
    std::atomic<uint64_t> processed{0}, underruns{0};
    std::atomic<int> rate{0};

    std::mutex cbMutex;
    PwEngine::ProcessFn processFn;
    PwEngine::FormatFn formatFn;
    PwEngine::ChangeFn changeFn;

    int syncSeq = 0;
    bool syncDone = false;

    /* ---- helpers (called with the loop locked) ---- */

    void notifyChange()
    {
        PwEngine::ChangeFn fn;
        { std::lock_guard<std::mutex> l(cbMutex); fn = changeFn; }
        if (fn) fn();
    }

    void roundtrip()
    {
        syncDone = false;
        syncSeq = pw_core_sync(core, PW_ID_CORE, syncSeq);
        while (!syncDone) {
            if (pw_thread_loop_timed_wait(loop, 3) != 0) break;   /* 3 s safety timeout */
        }
    }

    void setDefaultJson(const std::string &json)
    {
        if (!metadata) return;
        pw_metadata_set_property(metadata, PW_ID_CORE, kDefaultSinkKey,
                                 json.empty() ? nullptr : "Spa:String:JSON", json.empty() ? nullptr : json.c_str());
    }

    /* ---- audio ---- */

    static void onSinkProcess(void *data)
    {
        Impl *d = (Impl *)data;
        pw_buffer *b = pw_stream_dequeue_buffer(d->sink);
        if (!b) return;
        spa_data &sd = b->buffer->datas[0];
        if (sd.data && sd.chunk) {
            uint32_t offset = std::min(sd.chunk->offset, sd.maxsize);
            uint32_t size = std::min(sd.chunk->size, sd.maxsize - offset);
            size_t frames = size / (sizeof(float) * kCh);
            const float *src = (const float *)SPA_PTROFF(sd.data, offset, void);
            while (frames > 0) {
                size_t n = std::min(frames, d->scratch.size() / kCh);
                memcpy(d->scratch.data(), src, n * kCh * sizeof(float));
                if (d->processFn) d->processFn(d->scratch.data(), (int)n);  /* set before start, not changed while running */
                d->ring.write(d->scratch.data(), n);
                d->processed += n;
                src += n * kCh;
                frames -= n;
            }
        }
        pw_stream_queue_buffer(d->sink, b);
    }

    static void onOutProcess(void *data)
    {
        Impl *d = (Impl *)data;
        pw_buffer *b = pw_stream_dequeue_buffer(d->out);
        if (!b) return;
        spa_data &sd = b->buffer->datas[0];
        if (!sd.data) { pw_stream_queue_buffer(d->out, b); return; }
        const uint32_t stride = sizeof(float) * kCh;
        uint32_t frames = sd.maxsize / stride;
        if (b->requested) frames = std::min<uint32_t>(frames, (uint32_t)b->requested);
        d->ring.trimTo((size_t)frames * 2);  /* bound latency to two quanta */
        float *dst = (float *)sd.data;
        size_t got = d->ring.read(dst, frames);
        if (got < frames) {
            memset(dst + got * kCh, 0, (frames - got) * stride);
            if (got > 0) d->underruns++;
        }
        if (d->mute) memset(dst, 0, frames * stride);
        sd.chunk->offset = 0;
        sd.chunk->stride = stride;
        sd.chunk->size = frames * stride;
        pw_stream_queue_buffer(d->out, b);
    }

    static void onSinkParamChanged(void *data, uint32_t id, const spa_pod *param)
    {
        Impl *d = (Impl *)data;
        if (!param || id != SPA_PARAM_Format) return;
        spa_audio_info_raw info{};
        if (spa_format_audio_raw_parse(param, &info) < 0) return;
        if ((int)info.rate == d->rate.load()) return;
        d->rate = (int)info.rate;
        PwEngine::FormatFn fn;
        { std::lock_guard<std::mutex> l(d->cbMutex); fn = d->formatFn; }
        if (fn) fn((int)info.rate);
    }

    static void onStreamState(void *, pw_stream_state, pw_stream_state state, const char *error)
    {
        if (state == PW_STREAM_STATE_ERROR) fprintf(stderr, "fxsound: stream error: %s\n", error ? error : "unknown");
    }

    static const spa_pod *buildFormat(spa_pod_builder *b, int rate)
    {
        spa_audio_info_raw info{};
        info.format = SPA_AUDIO_FORMAT_F32;
        info.channels = kCh;
        info.rate = (uint32_t)rate;
        info.position[0] = SPA_AUDIO_CHANNEL_FL;
        info.position[1] = SPA_AUDIO_CHANNEL_FR;
        return spa_format_audio_raw_build(b, SPA_PARAM_EnumFormat, &info);
    }

    pw_stream_events sinkEvents{}, outEvents{};

    bool createSink()
    {
        char latency[64], rateStr[32];
        snprintf(latency, sizeof latency, "%d/%d", config.latency, config.rate);
        snprintf(rateStr, sizeof rateStr, "%d", config.rate);
        /* Both nodes share a link group: the session manager then treats the
           pair as a filter, never links our output back into our sink, and
           does not make the output follow the default device (FxSound). */
        pw_properties *p = pw_properties_new(
            PW_KEY_MEDIA_CLASS, "Audio/Sink",
            PW_KEY_NODE_NAME, PwEngine::kSinkName,
            PW_KEY_NODE_DESCRIPTION, "FxSound",
            PW_KEY_MEDIA_ROLE, "DSP",
            PW_KEY_NODE_LATENCY, latency,
            PW_KEY_NODE_VIRTUAL, "true",
            PW_KEY_NODE_LINK_GROUP, group.c_str(),
            "audio.position", "FL,FR",
            "audio.rate", rateStr,
            "device.icon-name", "audio-speakers",
            nullptr);
        sink = pw_stream_new(core, "FxSound", p);
        if (!sink) return false;
        sinkEvents.version = PW_VERSION_STREAM_EVENTS;
        sinkEvents.process = onSinkProcess;
        sinkEvents.param_changed = onSinkParamChanged;
        sinkEvents.state_changed = onStreamState;
        pw_stream_add_listener(sink, &sinkListener, &sinkEvents, this);
        uint8_t buffer[1024];
        spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof buffer);
        const spa_pod *params[1] = {buildFormat(&b, config.rate)};
        return pw_stream_connect(sink, PW_DIRECTION_INPUT, PW_ID_ANY,
                                 (pw_stream_flags)(PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS), params, 1) >= 0;
    }

    bool createOutput()
    {
        char latency[64];
        snprintf(latency, sizeof latency, "%d/%d", config.latency, config.rate);
        pw_properties *p = pw_properties_new(
            PW_KEY_MEDIA_TYPE, "Audio",
            PW_KEY_MEDIA_CATEGORY, "Playback",
            PW_KEY_MEDIA_ROLE, "DSP",
            PW_KEY_NODE_NAME, "fxsound_output",
            PW_KEY_NODE_DESCRIPTION, "FxSound output",
            PW_KEY_APP_NAME, "FxSound",
            PW_KEY_NODE_LATENCY, latency,
            PW_KEY_NODE_LINK_GROUP, group.c_str(),
            nullptr);
        if (!target.empty()) pw_properties_set(p, PW_KEY_TARGET_OBJECT, target.c_str());
        out = pw_stream_new(core, "FxSound output", p);
        if (!out) return false;
        outEvents.version = PW_VERSION_STREAM_EVENTS;
        outEvents.process = onOutProcess;
        outEvents.state_changed = onStreamState;
        pw_stream_add_listener(out, &outListener, &outEvents, this);
        uint8_t buffer[1024];
        spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof buffer);
        const spa_pod *params[1] = {buildFormat(&b, config.rate)};
        return pw_stream_connect(out, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                                 (pw_stream_flags)(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS), params, 1) >= 0;
    }

    void destroyOutput()
    {
        if (!out) return;
        spa_hook_remove(&outListener);
        pw_stream_destroy(out);
        out = nullptr;
    }

    /* ---- registry: real output devices + "default" metadata ---- */

    static void onNodeInfo(void *data, const pw_node_info *info)
    {
        NodeEntry *e = (NodeEntry *)data;
        if (!info || !info->props) return;
        const char *ch = spa_dict_lookup(info->props, "audio.channels");
        const char *desc = spa_dict_lookup(info->props, PW_KEY_NODE_DESCRIPTION);
        const char *ff = spa_dict_lookup(info->props, "device.form-factor");
        {
            std::lock_guard<std::mutex> l(e->impl->nodesMutex);
            if (ch) e->dev.channels = atoi(ch);
            if (desc && *desc) e->dev.description = desc;
            e->dev.formFactor = guessFormFactor(e->dev.name, ff, desc);
        }
        e->impl->notifyChange();
    }

    pw_node_events nodeEvents{};

    static void onGlobal(void *data, uint32_t id, uint32_t, const char *type, uint32_t, const spa_dict *props)
    {
        Impl *d = (Impl *)data;
        if (!props) return;
        if (strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0) {
            const char *name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
            if (d->metadata || !name || strcmp(name, "default") != 0) return;
            d->metadata = (pw_metadata *)pw_registry_bind(d->registry, id, PW_TYPE_INTERFACE_Metadata, PW_VERSION_METADATA, 0);
            static const pw_metadata_events events = [] {
                pw_metadata_events e{};
                e.version = PW_VERSION_METADATA_EVENTS;
                e.property = onMetadataProperty;
                return e;
            }();
            if (d->metadata) pw_metadata_add_listener(d->metadata, &d->metadataListener, &events, d);
            return;
        }
        if (strcmp(type, PW_TYPE_INTERFACE_Node) != 0) return;
        const char *cls = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
        const char *name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
        if (!cls || strcmp(cls, "Audio/Sink") != 0 || !name) return;
        if (strcmp(name, PwEngine::kSinkName) == 0) return;      /* ourselves */
        const char *grp = spa_dict_lookup(props, PW_KEY_NODE_LINK_GROUP);
        if (grp && d->group == grp) return;

        auto e = std::make_unique<NodeEntry>();
        e->impl = d;
        e->dev.id = id;
        e->dev.name = name;
        const char *desc = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);
        e->dev.description = desc && *desc ? desc : name;
        e->dev.formFactor = guessFormFactor(name, nullptr, desc);
        e->proxy = (pw_proxy *)pw_registry_bind(d->registry, id, PW_TYPE_INTERFACE_Node, PW_VERSION_NODE, 0);
        if (e->proxy) {
            d->nodeEvents.version = PW_VERSION_NODE_EVENTS;
            d->nodeEvents.info = onNodeInfo;
            pw_proxy_add_object_listener(e->proxy, &e->listener, &d->nodeEvents, e.get());
        }
        {
            std::lock_guard<std::mutex> l(d->nodesMutex);
            d->nodes[id] = std::move(e);
        }
        d->notifyChange();
    }

    static void onGlobalRemove(void *data, uint32_t id)
    {
        Impl *d = (Impl *)data;
        std::unique_ptr<NodeEntry> e;
        {
            std::lock_guard<std::mutex> l(d->nodesMutex);
            auto it = d->nodes.find(id);
            if (it == d->nodes.end()) return;
            e = std::move(it->second);
            d->nodes.erase(it);
        }
        if (e->proxy) { spa_hook_remove(&e->listener); pw_proxy_destroy(e->proxy); }
        d->notifyChange();
    }

    static int onMetadataProperty(void *data, uint32_t subject, const char *key, const char *, const char *value)
    {
        Impl *d = (Impl *)data;
        if (subject != PW_ID_CORE || !key) return 0;
        if (strcmp(key, kDefaultSinkKey) == 0) d->defaultSinkJson = value ? value : "";
        else if (strcmp(key, "default.audio.sink") == 0) d->defaultSink = nameFromJson(value);
        else return 0;
        d->notifyChange();
        return 0;
    }

    static void onCoreDone(void *data, uint32_t id, int seq)
    {
        Impl *d = (Impl *)data;
        if (id == PW_ID_CORE && seq == d->syncSeq) {
            d->syncDone = true;
            pw_thread_loop_signal(d->loop, false);
        }
    }

    static void onCoreError(void *data, uint32_t id, int, int res, const char *message)
    {
        Impl *d = (Impl *)data;
        fprintf(stderr, "fxsound: PipeWire error on %u: %s (%s)\n", id, message ? message : "", spa_strerror(res));
        if (id == PW_ID_CORE && res == -EPIPE) {
            d->syncDone = true;
            pw_thread_loop_signal(d->loop, false);
        }
    }
};

PwEngine::PwEngine() : d_(new Impl())
{
    static std::once_flag once;
    std::call_once(once, [] { pw_init(nullptr, nullptr); });
}

PwEngine::~PwEngine() { stop(); }

void PwEngine::setProcessor(ProcessFn fn) { std::lock_guard<std::mutex> l(d_->cbMutex); d_->processFn = std::move(fn); }
void PwEngine::setFormatCallback(FormatFn fn) { std::lock_guard<std::mutex> l(d_->cbMutex); d_->formatFn = std::move(fn); }
void PwEngine::setChangeCallback(ChangeFn fn) { std::lock_guard<std::mutex> l(d_->cbMutex); d_->changeFn = std::move(fn); }

bool PwEngine::start(const Config &config, std::string &error)
{
    if (d_->loop) return true;
    Impl *d = d_.get();
    d->config = config;
    d->group = "fxsound-" + std::to_string((int)getpid());
    d->scratch.assign(8192 * kCh, 0.0f);
    d->rate = config.rate;

    d->loop = pw_thread_loop_new("fxsound-pw", nullptr);
    if (!d->loop) { error = "cannot create PipeWire loop"; return false; }
    d->context = pw_context_new(pw_thread_loop_get_loop(d->loop), nullptr, 0);
    if (!d->context || pw_thread_loop_start(d->loop) < 0) { error = "cannot start PipeWire loop"; stop(); return false; }

    pw_thread_loop_lock(d->loop);
    d->core = pw_context_connect(d->context, nullptr, 0);
    if (!d->core) {
        pw_thread_loop_unlock(d->loop);
        error = "cannot connect to PipeWire. Is it running?";
        stop();
        return false;
    }
    static const pw_core_events coreEvents = [] {
        pw_core_events e{};
        e.version = PW_VERSION_CORE_EVENTS;
        e.done = Impl::onCoreDone;
        e.error = Impl::onCoreError;
        return e;
    }();
    static const pw_registry_events registryEvents = [] {
        pw_registry_events e{};
        e.version = PW_VERSION_REGISTRY_EVENTS;
        e.global = Impl::onGlobal;
        e.global_remove = Impl::onGlobalRemove;
        return e;
    }();
    pw_core_add_listener(d->core, &d->coreListener, &coreEvents, d);
    d->registry = pw_core_get_registry(d->core, PW_VERSION_REGISTRY, 0);
    pw_registry_add_listener(d->registry, &d->registryListener, &registryEvents, d);
    d->roundtrip();   /* globals: devices + "default" metadata */
    d->roundtrip();   /* metadata values, node info */

    d->target = config.target;
    if (d->target.empty()) {
        d->target = d->defaultSink;
        if (d->target == kSinkName) d->target = nameFromJson(d->defaultSinkJson.c_str());
        if (d->target == kSinkName) d->target.clear();   /* left over from a crash */
    }
    bool ok = d->createSink() && d->createOutput();
    if (ok) d->roundtrip();
    pw_thread_loop_unlock(d->loop);
    if (!ok) { error = "cannot create the FxSound audio streams"; stop(); return false; }
    return true;
}

void PwEngine::stop()
{
    Impl *d = d_.get();
    if (!d->loop) return;
    pw_thread_loop_lock(d->loop);
    if (d->fxIsDefaultByUs && d->core) {
        std::string json = d->previousDefaultJson.find(kSinkName) == std::string::npos ? d->previousDefaultJson : std::string();
        d->setDefaultJson(json);
        d->fxIsDefaultByUs = false;
        d->roundtrip();
    }
    if (d->sink) { spa_hook_remove(&d->sinkListener); pw_stream_destroy(d->sink); d->sink = nullptr; }
    d->destroyOutput();
    {
        std::lock_guard<std::mutex> l(d->nodesMutex);
        for (auto &n : d->nodes) if (n.second->proxy) { spa_hook_remove(&n.second->listener); pw_proxy_destroy(n.second->proxy); }
        d->nodes.clear();
    }
    if (d->metadata) { spa_hook_remove(&d->metadataListener); pw_proxy_destroy((pw_proxy *)d->metadata); d->metadata = nullptr; }
    if (d->registry) { spa_hook_remove(&d->registryListener); pw_proxy_destroy((pw_proxy *)d->registry); d->registry = nullptr; }
    if (d->core) { spa_hook_remove(&d->coreListener); pw_core_disconnect(d->core); d->core = nullptr; }
    pw_thread_loop_unlock(d->loop);
    pw_thread_loop_stop(d->loop);
    if (d->context) { pw_context_destroy(d->context); d->context = nullptr; }
    pw_thread_loop_destroy(d->loop);
    d->loop = nullptr;
}

bool PwEngine::running() const { return d_->loop != nullptr && d_->core != nullptr; }

std::vector<PwDevice> PwEngine::devices()
{
    std::lock_guard<std::mutex> l(d_->nodesMutex);
    std::vector<PwDevice> v;
    for (auto &n : d_->nodes) v.push_back(n.second->dev);
    std::sort(v.begin(), v.end(), [](const PwDevice &a, const PwDevice &b) { return a.id < b.id; });
    return v;
}

std::string PwEngine::defaultOutput()
{
    if (!d_->loop) return "";
    pw_thread_loop_lock(d_->loop);
    std::string s = d_->defaultSink;
    pw_thread_loop_unlock(d_->loop);
    return s;
}

std::string PwEngine::target()
{
    if (!d_->loop) return d_->target;
    pw_thread_loop_lock(d_->loop);
    std::string s = d_->target;
    pw_thread_loop_unlock(d_->loop);
    return s;
}

void PwEngine::setTarget(const std::string &name)
{
    Impl *d = d_.get();
    if (!d->loop || name == kSinkName) return;
    pw_thread_loop_lock(d->loop);
    if (name != d->target) {
        d->target = name;
        d->destroyOutput();          /* reconnect with the new target.object */
        d->createOutput();
    }
    pw_thread_loop_unlock(d->loop);
}

void PwEngine::makeFxDefault()
{
    Impl *d = d_.get();
    if (!d->loop) return;
    pw_thread_loop_lock(d->loop);
    if (d->metadata && d->defaultSink != kSinkName) {
        if (!d->fxIsDefaultByUs) d->previousDefaultJson = d->defaultSinkJson;
        d->setDefaultJson(jsonForName(kSinkName));
        d->fxIsDefaultByUs = true;
        d->roundtrip();
    }
    pw_thread_loop_unlock(d->loop);
}

void PwEngine::restoreDefault(const std::string &name)
{
    Impl *d = d_.get();
    if (!d->loop) return;
    pw_thread_loop_lock(d->loop);
    if (d->metadata) {
        std::string json = !name.empty() ? jsonForName(name)
                         : (d->previousDefaultJson.find(kSinkName) == std::string::npos ? d->previousDefaultJson : std::string());
        if (json.empty() && !d->target.empty()) json = jsonForName(d->target);
        if (d->defaultSink == kSinkName || !name.empty()) {
            d->setDefaultJson(json);
            d->roundtrip();
        }
    }
    d->fxIsDefaultByUs = false;
    pw_thread_loop_unlock(d->loop);
}

bool PwEngine::isFxDefault()
{
    return defaultOutput() == kSinkName;
}

void PwEngine::setMute(bool mute) { d_->mute = mute; }
uint64_t PwEngine::processedFrames() const { return d_->processed.load(); }
uint64_t PwEngine::underruns() const { return d_->underruns.load(); }
int PwEngine::rate() const { return d_->rate.load(); }

} // namespace fx

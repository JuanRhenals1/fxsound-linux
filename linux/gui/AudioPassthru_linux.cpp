/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

AudioPassthru on PipeWire. See include/AudioPassthru.h for the mapping of
the Windows concepts. Like the Windows version, the DSP is called directly
from the audio thread and the GUI changes its settings from the message
thread.
*/
#include "AudioPassthru.h"
#include "fx_pw_engine.h"

#include <atomic>
#include <chrono>
#include <clocale>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

namespace {

std::wstring toWide(const std::string &s)
{
    std::wstring w;
    size_t i = 0;
    while (i < s.size()) {   /* UTF-8 decode, independent of the C locale */
        unsigned char c = (unsigned char)s[i++];
        uint32_t cp = c;
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (extra) cp = c & (0x3F >> extra);
        while (extra-- > 0 && i < s.size()) cp = (cp << 6) | ((unsigned char)s[i++] & 0x3F);
        w += (wchar_t)cp;
    }
    return w;
}

std::string toUtf8(const std::wstring &w)
{
    std::string s;
    for (wchar_t wc : w) {
        uint32_t c = (uint32_t)wc;
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) { s += (char)(0xC0 | (c >> 6)); s += (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { s += (char)(0xE0 | (c >> 12)); s += (char)(0x80 | ((c >> 6) & 0x3F)); s += (char)(0x80 | (c & 0x3F)); }
        else { s += (char)(0xF0 | (c >> 18)); s += (char)(0x80 | ((c >> 12) & 0x3F)); s += (char)(0x80 | ((c >> 6) & 0x3F)); s += (char)(0x80 | (c & 0x3F)); }
    }
    return s;
}

} // namespace

/* The name the GUI looks for to recognise its own device (FxController). */
static const wchar_t *kFxDeviceName = L"FxSound Audio Enhancer";

class AudioPassthruPrivate
{
public:
    fx::PwEngine engine;
    std::atomic<DfxDsp *> dsp{nullptr};
    std::atomic<bool> changed{false};
    AudioPassthruCallback *callback = nullptr;
    std::mutex callbackMutex;

    /* Device-change notifications are delivered from this thread, never from
       the PipeWire thread, and grouped (PipeWire reports a burst of events
       for one change). */
    std::thread notifier;
    std::mutex notifyMutex;
    std::condition_variable notifyCv;
    bool notifyPending = false;
    bool quitting = false;

    /* Output devices + target seen by the last processTimer() call. */
    std::string lastSignature;

    AudioPassthruPrivate()
    {
        notifier = std::thread([this] { notifyLoop(); });
    }

    ~AudioPassthruPrivate()
    {
        {
            std::lock_guard<std::mutex> l(notifyMutex);
            quitting = true;
        }
        notifyCv.notify_all();
        notifier.join();
        engine.stop();   /* also gives the default output back */
    }

    void onEngineChange()
    {
        changed = true;
        {
            std::lock_guard<std::mutex> l(notifyMutex);
            notifyPending = true;
        }
        notifyCv.notify_all();
    }

    void notifyLoop()
    {
        std::unique_lock<std::mutex> l(notifyMutex);
        for (;;) {
            notifyCv.wait(l, [this] { return notifyPending || quitting; });
            if (quitting) return;
            /* Let the burst settle. */
            notifyCv.wait_for(l, std::chrono::milliseconds(250), [this] { return quitting; });
            if (quitting) return;
            notifyPending = false;
            l.unlock();
            AudioPassthruCallback *cb;
            {
                std::lock_guard<std::mutex> cl(callbackMutex);
                cb = callback;
            }
            if (cb) cb->onSoundDeviceChange(false);
            l.lock();
        }
    }
};

AudioPassthru::AudioPassthru() : data_(new AudioPassthruPrivate()) {}

AudioPassthru::~AudioPassthru() { delete data_; }

int AudioPassthru::init()
{
    AudioPassthruPrivate *d = data_;
    d->engine.setProcessor([d](float *frames, int count) {
        DfxDsp *dsp = d->dsp.load();
        if (dsp) dsp->processAudio((short int *)frames, (short int *)frames, count, 0);
    });
    d->engine.setFormatCallback([d](int rate) {
        DfxDsp *dsp = d->dsp.load();
        if (dsp) dsp->setSignalFormat(32, fx::PwEngine::kChannels, rate, 32);
    });
    d->engine.setChangeCallback([d] { d->onEngineChange(); });

    fx::PwEngine::Config config;
    if (const char *latency = getenv("FXSOUND_LATENCY")) config.latency = atoi(latency) > 0 ? atoi(latency) : config.latency;
    std::string error;
    if (!d->engine.start(config, error)) {
        fprintf(stderr, "FxSound: %s\n", error.c_str());
        return 1;
    }
    return 0;
}

void AudioPassthru::mute(bool mute) { data_->engine.setMute(mute); }

std::vector<SoundDevice> AudioPassthru::getSoundDevices(bool active_devices)
{
    (void)active_devices;   /* PipeWire only lists devices that can play */
    std::vector<SoundDevice> list;
    if (!data_->engine.running()) return list;

    std::string def = data_->engine.defaultOutput();
    std::string target = data_->engine.target();

    SoundDevice fx;
    fx.isPlaybackDevice = true;
    fx.isDFXDevice = true;
    fx.isActive = true;
    fx.isDefaultDevice = (def == fx::PwEngine::kSinkName);
    fx.pwszID = toWide(fx::PwEngine::kSinkName);
    fx.deviceFriendlyName = kFxDeviceName;
    fx.deviceDescription = L"FxSound";
    fx.deviceFormFactor = L"Speakers";
    fx.deviceNumChannel = fx::PwEngine::kChannels;
    list.push_back(fx);

    for (const auto &dev : data_->engine.devices()) {
        SoundDevice s;
        s.isPlaybackDevice = true;
        s.isRealDevice = true;
        s.isActive = true;
        s.isDefaultDevice = (dev.name == def);
        s.isTargetedRealPlaybackDevice = (dev.name == target);
        s.isUserSelectedPlaybackDevice = s.isTargetedRealPlaybackDevice;
        s.pwszID = toWide(dev.name);
        s.pwszIDRealDevices = s.pwszID;
        s.deviceFriendlyName = toWide(dev.description);
        s.deviceFriendlyNameRealDevices = s.deviceFriendlyName;
        s.deviceDescription = toWide(dev.formFactor);
        s.deviceDescriptionRealDevices = s.deviceDescription;
        s.deviceFormFactor = toWide(dev.formFactor);
        s.deviceNumChannel = dev.channels;
        list.push_back(s);
    }
    return list;
}

int AudioPassthru::setBufferLength(int i_buffer_length_msecs)
{
    (void)i_buffer_length_msecs;   /* the PipeWire graph decides the buffer size */
    return 0;
}

static int keepFxDefault(fx::PwEngine &engine);
static void reportProcessingChanges(AudioPassthruPrivate *d);

int AudioPassthru::processTimer()
{
    if (!data_->engine.running()) return init();
    int r = keepFxDefault(data_->engine);
    reportProcessingChanges(data_);
    return r;
}

static int keepFxDefault(fx::PwEngine &engine)
{
    /* Called every 100 ms while FxSound is on. On Windows this keeps the
       processing thread running with the FxSound device as the system default,
       playing to the "targeted" real device; when the user picks another
       default device in the system settings, that device becomes the target
       and FxSound takes the default back. Same here. */
    std::string def = engine.defaultOutput();
    if (def.empty() || def == fx::PwEngine::kSinkName) return 0;

    bool real = false;
    for (const auto &dev : engine.devices()) real |= (dev.name == def);
    if (real && def != engine.target()) engine.setTarget(def);
    engine.makeFxDefault();
    return 0;
}

/* Called at the end of processTimer(): like the Windows processing thread
   restarting after a device change, report changes of the output devices
   (or of the device FxSound plays to) with processing = true, from the
   message thread. */
static void reportProcessingChanges(AudioPassthruPrivate *d)
{
    std::string signature = d->engine.target();
    for (const auto &dev : d->engine.devices()) signature += "|" + dev.name + "=" + dev.description;
    if (signature == d->lastSignature) return;
    bool first = d->lastSignature.empty();
    d->lastSignature = signature;
    if (first) return;
    AudioPassthruCallback *cb;
    {
        std::lock_guard<std::mutex> l(d->callbackMutex);
        cb = d->callback;
    }
    if (cb) cb->onSoundDeviceChange(true);
}

void AudioPassthru::setDspProcessingModule(DfxDsp *pDspProcessingModule)
{
    data_->dsp = pDspProcessingModule;
    if (pDspProcessingModule) {
        int rate = data_->engine.rate();
        pDspProcessingModule->setSignalFormat(32, fx::PwEngine::kChannels, rate > 0 ? rate : 48000, 32);
    }
}

void AudioPassthru::setAsPlaybackDevice(const SoundDevice sound_device)
{
    /* As on Windows: FxSound becomes the system default output and plays to
       the device the user picked. */
    if (sound_device.isDFXDevice) return;
    data_->engine.setTarget(toUtf8(sound_device.pwszID));
    data_->engine.makeFxDefault();
}

void AudioPassthru::registerCallback(AudioPassthruCallback *callback)
{
    std::lock_guard<std::mutex> l(data_->callbackMutex);
    data_->callback = callback;
}

bool AudioPassthru::isPlaybackDeviceAvailable()
{
    return data_->engine.running() && !data_->engine.devices().empty();
}

bool AudioPassthru::checkDeviceChanges()
{
    return data_->changed.exchange(false);
}

void AudioPassthru::restoreDefaultPlaybackDevice()
{
    data_->engine.restoreDefault(data_->engine.target());
}

/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors
Licensed under the GNU Affero General Public License v3 or later.

PipeWire audio path shared by fxsound-pw and the FxSound GUI on Linux:

    apps --> [FxSound] virtual sink --> process callback --> output stream --> real device

It also tracks the real output devices and the system default output, so the
GUI can offer the same output selection as on Windows.

Threads: the process callback runs in the PipeWire real-time thread. The
change callback runs in the PipeWire main thread. All public methods may be
called from any other thread.
*/
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fx {

struct PwDevice {
    uint32_t id = 0;
    std::string name;          /* node.name, stable identifier */
    std::string description;   /* node.description, shown to the user */
    std::string formFactor;    /* "HDMI", "Headphones", "Speakers", ... (best effort) */
    int channels = 2;
};

class PwEngine {
public:
    static constexpr const char *kSinkName = "fxsound_sink";
    static constexpr int kChannels = 2;

    struct Config {
        int rate = 48000;
        int latency = 512;     /* frames */
        std::string target;    /* output node.name; empty = current default output */
    };

    /* Process interleaved stereo float frames in place. Real-time thread. */
    using ProcessFn = std::function<void(float *frames, int count)>;
    /* The stream rate changed (before the next process call). */
    using FormatFn = std::function<void(int rate)>;
    /* Devices or the default output changed. */
    using ChangeFn = std::function<void()>;

    PwEngine();
    ~PwEngine();

    void setProcessor(ProcessFn fn);
    void setFormatCallback(FormatFn fn);
    void setChangeCallback(ChangeFn fn);

    bool start(const Config &config, std::string &error);
    void stop();
    bool running() const;

    /* Real output devices (FxSound itself excluded). */
    std::vector<PwDevice> devices();
    /* node.name of the current default output (may be kSinkName). */
    std::string defaultOutput();
    /* The real device FxSound plays to. */
    std::string target();
    void setTarget(const std::string &name);

    /* Make FxSound the system default output; remembers the previous one. */
    void makeFxDefault();
    /* Give the default back (to the previous device, or to 'name' if given). */
    void restoreDefault(const std::string &name = "");
    bool isFxDefault();

    void setMute(bool mute);

    uint64_t processedFrames() const;
    uint64_t underruns() const;
    int rate() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace fx

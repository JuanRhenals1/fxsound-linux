/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Linux version of audiopassthru/include/AudioPassthru.h: the same interface
the FxSound GUI (FxController) uses on Windows, implemented on PipeWire in
AudioPassthru_linux.cpp.

Mapping of the Windows concepts:
- the "FxSound Audio Enhancer" virtual device  -> the FxSound PipeWire sink
- real playback devices (WASAPI endpoints)      -> PipeWire Audio/Sink nodes
- device GUID (pwszID)                          -> node.name
- "targeted real playback device"               -> where FxSound plays to
*/
#ifndef _AUDIOPASSTHRU_H_
#define _AUDIOPASSTHRU_H_

#include <string>
#include <vector>
#include <wchar.h>

#include "DfxDsp.h"

struct SoundDevice {
	void *pAllDevices = nullptr; // Unused on Linux (IMMDevice* on Windows).
	bool isCaptureDevice = false;
	bool isPlaybackDevice = false;
	bool isTargetedRealPlaybackDevice = false;
	bool isRealDevice = false;
	bool isDFXDevice = false;
	bool isUserSelectedPlaybackDevice = false;
	bool isDefaultDevice = false;
	bool isActive = false;
	std::wstring pwszID;                  // PipeWire node.name
	std::wstring pwszIDRealDevices;
	wchar_t pwszIDPreviousRealDevices[512] = {0};
	std::wstring deviceFriendlyName;      // node.description, e.g. "Built-in Audio Analog Stereo"
	std::wstring deviceDescription;
	std::wstring deviceFriendlyNameRealDevices;
	std::wstring deviceDescriptionRealDevices;
	std::wstring deviceFormFactor;        // "HDMI", "Speakers", "Headphones", ...
	int deviceNumChannel = 2;
};

class AudioPassthruCallback
{
public:
	virtual void onSoundDeviceChange(bool processing) = 0;
};

class AudioPassthruPrivate;

class AudioPassthru
{
public:
	AudioPassthru();
	~AudioPassthru();

	int init();
	void mute(bool mute);
	std::vector<SoundDevice> getSoundDevices(bool active_devices = true);
	int setBufferLength(int i_buffer_length_msecs);
	int processTimer();
	void setDspProcessingModule(DfxDsp* pDspProcessingModule);
	void setAsPlaybackDevice(const SoundDevice sound_device);
	void registerCallback(AudioPassthruCallback *callback);
	bool isPlaybackDeviceAvailable();
	bool checkDeviceChanges();
	void restoreDefaultPlaybackDevice();

private:
	AudioPassthruPrivate *data_;
};

#endif

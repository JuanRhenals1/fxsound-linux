/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Linux replacements for the few Windows services the FxSound GUI uses:
start with the session, the DSP settings store, where the factory presets
live, and the hotkey modifier constants. Included by the GUI only on Linux.
*/
#pragma once

#include <JuceHeader.h>

namespace FxLinux {

/* Hotkey modifiers, same values as the Win32 MOD_* constants the settings store. */
constexpr int kModAlt = 0x0001;
constexpr int kModControl = 0x0002;
constexpr int kModShift = 0x0004;

inline File configDir()
{
    auto xdg = SystemStats::getEnvironmentVariable("XDG_CONFIG_HOME", {});
    return xdg.isNotEmpty() ? File(xdg) : File::getSpecialLocation(File::userHomeDirectory).getChildFile(".config");
}

/* ~/.config/autostart/fxsound.desktop: the freedesktop way to start with the session
   (replaces HKCU\...\CurrentVersion\Run). */
inline File autostartFile()
{
    return configDir().getChildFile("autostart").getChildFile("fxsound.desktop");
}

inline bool isLaunchOnStartup()
{
    return autostartFile().existsAsFile();
}

inline void setLaunchOnStartup(bool enable)
{
    auto file = autostartFile();
    if (!enable)
    {
        file.deleteFile();
        return;
    }
    file.getParentDirectory().createDirectory();
    auto exe = File::getSpecialLocation(File::currentExecutableFile).getFullPathName();
    file.replaceWithText("[Desktop Entry]\n"
                         "Type=Application\n"
                         "Name=FxSound\n"
                         "Comment=Audio enhancer\n"
                         "Exec=\"" + exe + "\" -minimize\n"
                         "Icon=fxsound\n"
                         "Terminal=false\n"
                         "X-GNOME-Autostart-enabled=true\n");
}

/* The DSP keeps its state in an emulated registry file (linux/compat/fx_win32.cpp).
   Equivalent of deleting HKCU\Software\DFX on Windows. */
inline void resetDspRegistry()
{
    auto custom = SystemStats::getEnvironmentVariable("FXSOUND_REGISTRY_FILE", {});
    File file = custom.isNotEmpty() ? File(custom) : configDir().getChildFile("fxsound").getChildFile("registry.ini");
    file.deleteFile();
}

/* Factory presets ("Factsoft"). On Windows they sit next to the exe, which is
   the working directory. On Linux look next to the exe, then in the install
   prefix, then in the working directory. FXSOUND_PRESETS_DIR overrides it. */
inline File factoryPresetDir()
{
    auto custom = SystemStats::getEnvironmentVariable("FXSOUND_PRESETS_DIR", {});
    if (custom.isNotEmpty())
        return File(custom);

    auto exe_dir = File::getSpecialLocation(File::currentExecutableFile).getParentDirectory();
    Array<File> candidates = {
        exe_dir.getChildFile("Factsoft"),
        exe_dir.getChildFile("../share/fxsound/Factsoft"),
        File("/usr/local/share/fxsound/Factsoft"),
        File("/usr/share/fxsound/Factsoft"),
        File::getCurrentWorkingDirectory().getChildFile("Factsoft"),
    };
    for (auto& dir : candidates)
        if (dir.isDirectory())
            return dir;
    return File::getCurrentWorkingDirectory().getChildFile("Factsoft");
}

/* Window/tray icon for a power/processing state. On Windows these are the
   IDI_LOGO_RED/BLUE/WHITE/GRAY icon resources; here the same logos are drawn
   from the SVGs already in BinaryData. */
inline Image logoIcon(bool power, bool processing, bool dark_theme, int size = 64)
{
    const char* data = BinaryData::logowhite_svg;
    int bytes = BinaryData::logowhite_svgSize;
    if (power && processing)
    {
        data = dark_theme ? BinaryData::logored_svg : BinaryData::logoblue_svg;
        bytes = dark_theme ? BinaryData::logored_svgSize : BinaryData::logoblue_svgSize;
    }
    Image image(Image::ARGB, size, size, true);
    if (auto drawable = Drawable::createFromImageData(data, (size_t)bytes))
    {
        Graphics g(image);
        drawable->drawWithin(g, Rectangle<float>(0.0f, 0.0f, (float)size, (float)size), RectanglePlacement::centred, 1.0f);
    }
    if (!power)
        image.multiplyAllAlphas(0.45f);   // the gray "off" icon
    return image;
}

} // namespace FxLinux

/* Names the shared GUI code uses for the hotkey modifiers and characters. */
#ifndef MOD_ALT
#define MOD_ALT FxLinux::kModAlt
#define MOD_CONTROL FxLinux::kModControl
#define MOD_SHIFT FxLinux::kModShift
#endif
typedef wchar_t WCHAR;

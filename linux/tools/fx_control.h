/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors
Licensed under the GNU Affero General Public License v3 or later.

Helpers shared by fxsound-cli and fxsound-pw: preset loading the way the
Windows app does it, and a small text command language to change settings.
*/
#pragma once

#include "DfxDsp.h"

#include <string>

namespace fx {

/* FxController::DEFAULT_NUM_EQ_BANDS; the app sets it before loading presets. */
constexpr int kDefaultBands = 10;

/* Command/option names of the effects, in DfxDsp::Effect order. */
extern const char *const kEffectNames[DfxDsp::NumEffects];

std::wstring widen(const std::string &s);
std::string narrow(const std::wstring &w);

/* -1 if the name is not an effect. */
int effectIndex(const std::string &name);

/* Load a .fac preset with the same steps as FxController::selectPreset(). */
bool loadPreset(DfxDsp &dsp, const std::string &path);

/* Human-readable dump of the current effects and EQ. */
std::string describe(DfxDsp &dsp, bool powered);

/*
Run one text command against the engine. Commands:
    preset <file.fac>         load a preset
    <effect> <0-10>           clarity, ambience, surround, dynamic-boost, bass
    eq <band> <dB>            1-based band, boost/cut in dB
    bands <5|10|15|20|31>     number of EQ bands
    power <on|off>            processing on/off (off = bypass)
    status                    print the current settings
Returns false and fills 'reply' with an error when the command is invalid.
'powered' is read and updated by the power command.
*/
bool runCommand(DfxDsp &dsp, const std::string &line, bool &powered, std::string &reply);

/* The list above, for help output. */
const char *commandHelp();

} // namespace fx

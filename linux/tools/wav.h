/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors
Licensed under the GNU Affero General Public License v3 or later.

Minimal WAV reader/writer for the command-line tool.
Reads PCM 16/24/32-bit and IEEE float 32-bit; samples are held as float.
*/
#pragma once

#include <string>
#include <vector>

struct WavData {
    int channels = 0;
    int sampleRate = 0;
    int bitsPerSample = 0;   /* of the source file */
    bool isFloat = false;    /* of the source file */
    std::vector<float> samples; /* interleaved, -1..1 */

    size_t frames() const { return channels ? samples.size() / channels : 0; }
};

bool readWav(const std::string &path, WavData &out, std::string &error);

/* bits: 16, 24 or 32 (32 = IEEE float). */
bool writeWav(const std::string &path, const WavData &data, int bits, std::string &error);

/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors
Licensed under the GNU Affero General Public License v3 or later.
*/
#include "wav.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

uint32_t le32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
uint16_t le16(const unsigned char *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

void put32(std::vector<unsigned char> &v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back((x >> (8 * i)) & 0xFF); }
void put16(std::vector<unsigned char> &v, uint16_t x) { v.push_back(x & 0xFF); v.push_back(x >> 8); }

} // namespace

bool readWav(const std::string &path, WavData &out, std::string &error)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) { error = "cannot open " + path; return false; }
    std::vector<unsigned char> buf;
    unsigned char tmp[65536];
    size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0) buf.insert(buf.end(), tmp, tmp + n);
    fclose(f);

    if (buf.size() < 12 || memcmp(buf.data(), "RIFF", 4) || memcmp(buf.data() + 8, "WAVE", 4)) {
        error = "not a RIFF/WAVE file"; return false;
    }
    int format = 0;
    const unsigned char *data = nullptr;
    size_t dataLen = 0;
    for (size_t pos = 12; pos + 8 <= buf.size();) {
        const unsigned char *ck = buf.data() + pos;
        uint32_t len = le32(ck + 4);
        size_t avail = std::min<size_t>(len, buf.size() - pos - 8);
        if (!memcmp(ck, "fmt ", 4) && avail >= 16) {
            format = le16(ck + 8);
            out.channels = le16(ck + 10);
            out.sampleRate = (int)le32(ck + 12);
            out.bitsPerSample = le16(ck + 22);
            if (format == 0xFFFE && avail >= 26) format = le16(ck + 32); /* WAVE_FORMAT_EXTENSIBLE sub-format */
        } else if (!memcmp(ck, "data", 4)) {
            data = ck + 8;
            dataLen = avail;
        }
        pos += 8 + len + (len & 1);
    }
    if (!out.channels || !data) { error = "missing fmt or data chunk"; return false; }
    out.isFloat = (format == 3);
    if (!(format == 1 || format == 3)) { error = "only PCM and IEEE float WAV are supported"; return false; }
    int bytes = out.bitsPerSample / 8;
    if (!(bytes == 2 || bytes == 3 || bytes == 4) || (out.isFloat && bytes != 4)) {
        error = "unsupported bit depth " + std::to_string(out.bitsPerSample); return false;
    }

    size_t count = dataLen / bytes;
    count -= count % out.channels;
    out.samples.resize(count);
    for (size_t i = 0; i < count; i++) {
        const unsigned char *p = data + i * bytes;
        float s;
        if (out.isFloat) { uint32_t u = le32(p); memcpy(&s, &u, 4); }
        else if (bytes == 2) s = (int16_t)le16(p) / 32768.0f;
        else if (bytes == 3) { int32_t v = (int32_t)((p[0] << 8) | (p[1] << 16) | ((uint32_t)p[2] << 24)) >> 8; s = v / 8388608.0f; }
        else s = (int32_t)le32(p) / 2147483648.0f;
        out.samples[i] = s;
    }
    return true;
}

bool writeWav(const std::string &path, const WavData &d, int bits, std::string &error)
{
    if (!(bits == 16 || bits == 24 || bits == 32)) { error = "bits must be 16, 24 or 32"; return false; }
    int bytes = bits / 8;
    bool isFloat = bits == 32;
    std::vector<unsigned char> v;
    uint32_t dataLen = (uint32_t)(d.samples.size() * bytes);
    v.insert(v.end(), {'R', 'I', 'F', 'F'}); put32(v, 36 + dataLen);
    v.insert(v.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '}); put32(v, 16);
    put16(v, isFloat ? 3 : 1); put16(v, (uint16_t)d.channels); put32(v, (uint32_t)d.sampleRate);
    put32(v, (uint32_t)(d.sampleRate * d.channels * bytes)); put16(v, (uint16_t)(d.channels * bytes)); put16(v, (uint16_t)bits);
    v.insert(v.end(), {'d', 'a', 't', 'a'}); put32(v, dataLen);
    v.reserve(v.size() + dataLen);
    for (float s : d.samples) {
        if (isFloat) { uint32_t u; memcpy(&u, &s, 4); put32(v, u); continue; }
        float c = std::max(-1.0f, std::min(1.0f, s));
        if (bits == 16) put16(v, (uint16_t)(int16_t)lrintf(c * 32767.0f));
        else { int32_t x = (int32_t)lrintf(c * 8388607.0f); v.push_back(x & 0xFF); v.push_back((x >> 8) & 0xFF); v.push_back((x >> 16) & 0xFF); }
    }
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) { error = "cannot write " + path; return false; }
    bool ok = fwrite(v.data(), 1, v.size(), f) == v.size();
    ok = (fclose(f) == 0) && ok;
    if (!ok) error = "write failed: " + path;
    return ok;
}

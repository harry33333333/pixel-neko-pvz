/*
 * Pixel Neko OS MO3 (v0..v5) -> Impulse Tracker (.it 2.14) Unpacker
 *
 * Implements the documented Un4seen MO3 bitstream/LZSS/delta decompression and
 * decodes Ogg Vorbis (including shared-header Ogg) via stb_vorbis and MP3 via
 * minimp3, producing a standard IT 2.14 binary buffer for libxmp.
 */

#include "mo3_unpack.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#define STB_VORBIS_HEADER_ONLY
#include "../../third_party/stb_vorbis/stb_vorbis.c"

#ifndef MINIMP3_NO_SIMD
#define MINIMP3_NO_SIMD
#endif
#include "../../../../drivers/audio/minimp3.h"
#undef memcpy
#undef memset
#undef memmove

namespace PvzNeko {
namespace {

struct ByteReader {
    const uint8_t* ptr = nullptr;
    size_t len = 0;
    size_t pos = 0;

    ByteReader() = default;
    ByteReader(const uint8_t* p, size_t l) : ptr(p), len(l), pos(0) {}

    bool can_read(size_t n) const { return n <= len && pos <= len - n; }
    size_t left() const { return pos < len ? (len - pos) : 0; }

    uint8_t u8() {
        if (!can_read(1)) return 0;
        return ptr[pos++];
    }
    int8_t i8() { return static_cast<int8_t>(u8()); }
    uint16_t u16() {
        if (!can_read(2)) { pos = len; return 0; }
        uint16_t v = static_cast<uint16_t>(ptr[pos]) |
                     (static_cast<uint16_t>(ptr[pos + 1]) << 8);
        pos += 2;
        return v;
    }
    int16_t i16() { return static_cast<int16_t>(u16()); }
    uint32_t u32() {
        if (!can_read(4)) { pos = len; return 0; }
        uint32_t v = static_cast<uint32_t>(ptr[pos]) |
                     (static_cast<uint32_t>(ptr[pos + 1]) << 8) |
                     (static_cast<uint32_t>(ptr[pos + 2]) << 16) |
                     (static_cast<uint32_t>(ptr[pos + 3]) << 24);
        pos += 4;
        return v;
    }
    int32_t i32() { return static_cast<int32_t>(u32()); }

    bool skip(size_t n) {
        if (!can_read(n)) { pos = len; return false; }
        pos += n;
        return true;
    }
    bool read_bytes(void* dst, size_t n) {
        if (!can_read(n)) { pos = len; return false; }
        std::memcpy(dst, ptr + pos, n);
        pos += n;
        return true;
    }
    std::string read_cstr() {
        std::string s;
        while (pos < len) {
            uint8_t c = ptr[pos++];
            if (c == 0) break;
            s.push_back(static_cast<char>(c));
        }
        return s;
    }
};

struct ByteWriter {
    std::vector<uint8_t>& buf;
    explicit ByteWriter(std::vector<uint8_t>& b) : buf(b) {}

    size_t size() const { return buf.size(); }
    void u8(uint8_t v) { buf.push_back(v); }
    void i8(int8_t v) { buf.push_back(static_cast<uint8_t>(v)); }
    void u16(uint16_t v) {
        buf.push_back(static_cast<uint8_t>(v & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    }
    void u32(uint32_t v) {
        buf.push_back(static_cast<uint8_t>(v & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    }
    void patch_u32(size_t off, uint32_t v) {
        buf[off + 0] = static_cast<uint8_t>(v & 0xFF);
        buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
        buf[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
        buf[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
    }
    void patch_u16(size_t off, uint16_t v) {
        buf[off + 0] = static_cast<uint8_t>(v & 0xFF);
        buf[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    }
    void bytes(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), b, b + n);
    }
    void zeros(size_t n) {
        buf.insert(buf.end(), n, 0);
    }
    void fixed_str(const std::string& s, size_t n) {
        size_t cp = std::min(s.size(), n);
        if (cp > 0) bytes(s.data(), cp);
        if (cp < n) zeros(n - cp);
    }
};

/* MO3 LZSS decompressor */
static bool UnpackMO3LZSS(ByteReader& src, uint32_t targetSize, std::vector<uint8_t>& out) {
    if (targetSize == 0 || targetSize >= 0x10000000u || !src.can_read(1)) return false;
    out.clear();
    out.reserve(targetSize);
    out.push_back(src.u8());

    uint16_t data = 0;
    int8_t carry = 0;
    int32_t strOffset = 0;

    auto read_ctrl_bit = [&]() -> bool {
        data <<= 1;
        carry = (data > 0xFF) ? 1 : 0;
        data &= 0xFF;
        if (data == 0) {
            if (!src.can_read(1)) return false;
            data = src.u8();
            data = static_cast<uint16_t>((data << 1) + 1);
            carry = (data > 0xFF) ? 1 : 0;
            data &= 0xFF;
        }
        return true;
    };

    auto decode_ctrl_bits = [&](int32_t& strLen) -> bool {
        strLen++;
        do {
            if (!read_ctrl_bit()) return false;
            strLen = (strLen << 1) + carry;
            if (!read_ctrl_bit()) return false;
        } while (carry);
        return true;
    };

    while (out.size() < targetSize) {
        if (!read_ctrl_bit()) return false;
        if (!carry) {
            if (!src.can_read(1)) return false;
            out.push_back(src.u8());
        } else {
            uint8_t lengthAdjust = 0;
            int32_t strLen = 0;
            if (!decode_ctrl_bits(strLen)) return false;
            strLen -= 3;
            if (strLen < 0) {
                strLen++;
            } else {
                if (!src.can_read(1)) return false;
                uint8_t b = src.u8();
                strOffset = (strLen << 8) | b;
                strLen = 0;
                strOffset = ~strOffset;
                if (strOffset < -1280) lengthAdjust++;
                lengthAdjust++;
                if (strOffset < -32000) lengthAdjust++;
            }
            if (strOffset >= 0 || static_cast<size_t>(-strOffset) > out.size()) return false;

            if (!read_ctrl_bit()) return false;
            strLen = (strLen << 1) + carry;
            if (!read_ctrl_bit()) return false;
            strLen = (strLen << 1) + carry;
            if (strLen == 0) {
                if (!decode_ctrl_bits(strLen)) return false;
                strLen += 2;
            }
            strLen += lengthAdjust;
            if (strLen <= 0 || out.size() + static_cast<size_t>(strLen) > targetSize) return false;

            size_t srcIdx = static_cast<size_t>(static_cast<ptrdiff_t>(out.size()) + strOffset);
            for (int32_t i = 0; i < strLen; ++i) {
                out.push_back(out[srcIdx + static_cast<size_t>(i)]);
            }
        }
    }
    return out.size() == targetSize;
}

/* MO3 Delta & Delta-Prediction sample decoders */
struct DeltaBitStream {
    ByteReader& src;
    uint16_t data = 0;
    int8_t carry = 0;

    explicit DeltaBitStream(ByteReader& s) : src(s) {}

    bool read_bit() {
        data <<= 1;
        carry = (data > 0xFF) ? 1 : 0;
        data &= 0xFF;
        if (data == 0) {
            if (!src.can_read(1)) { carry = 0; return false; }
            data = src.u8();
            data = static_cast<uint16_t>((data << 1) + 1);
            carry = (data > 0xFF) ? 1 : 0;
            data &= 0xFF;
        }
        return true;
    }
};

template <typename SampleT, typename UnsignedT, int Shift, uint8_t DhInit, bool Is16Bit, bool Prediction>
static void UnpackDeltaPCM(ByteReader& src, SampleT* dst, uint32_t length, uint8_t numChannels) {
    DeltaBitStream bs(src);
    uint8_t dh = DhInit;
    SampleT previous = 0;
    int32_t next = 0;
    const int32_t minVal = Is16Bit ? -32768 : -128;
    const int32_t maxVal = Is16Bit ? 32767 : 127;

    for (uint8_t chn = 0; chn < numChannels; ++chn) {
        SampleT* p = dst + chn;
        SampleT* pEnd = p + static_cast<size_t>(length) * numChannels;
        while (p < pEnd) {
            UnsignedT val = 0;
            if constexpr (Is16Bit) {
                if (dh < 5) {
                    do {
                        bs.read_bit(); val = static_cast<UnsignedT>((val << 1) + bs.carry);
                        bs.read_bit(); val = static_cast<UnsignedT>((val << 1) + bs.carry);
                        bs.read_bit();
                    } while (bs.carry);
                } else {
                    do {
                        bs.read_bit(); val = static_cast<UnsignedT>((val << 1) + bs.carry);
                        bs.read_bit();
                    } while (bs.carry);
                }
            } else {
                do {
                    bs.read_bit(); val = static_cast<UnsignedT>((val << 1) + bs.carry);
                    bs.read_bit();
                } while (bs.carry);
            }
            for (uint8_t cl = dh; cl > 0; --cl) {
                bs.read_bit();
                val = static_cast<UnsignedT>((val << 1) + bs.carry);
            }
            uint8_t cl = 1;
            if (val >= 4) {
                cl = Shift;
                while (((1u << cl) & val) == 0 && cl > 1) cl--;
            }
            dh = static_cast<uint8_t>((dh + cl) >> 1);
            int8_t sign = static_cast<int8_t>(val & 1);
            val >>= 1;
            if (sign == 0) val = static_cast<UnsignedT>(~val);

            if constexpr (!Prediction) {
                val = static_cast<UnsignedT>(val + static_cast<UnsignedT>(previous));
                *p = static_cast<SampleT>(val);
                previous = *p;
            } else {
                SampleT delta = static_cast<SampleT>(val);
                SampleT sval = static_cast<SampleT>(static_cast<UnsignedT>(delta) + static_cast<UnsignedT>(next));
                *p = sval;
                next = (static_cast<int32_t>(sval) * 2) + (static_cast<int32_t>(delta) >> 1) - static_cast<int32_t>(previous);
                if (next < minVal) next = minVal;
                if (next > maxVal) next = maxVal;
                previous = sval;
            }
            p += numChannels;
        }
    }
}

struct MO3Env {
    uint8_t flags = 0;
    uint8_t numNodes = 0;
    uint8_t sustainStart = 0;
    uint8_t sustainEnd = 0;
    uint8_t loopStart = 0;
    uint8_t loopEnd = 0;
    int16_t points[25][2]{};

    bool read(ByteReader& r) {
        if (!r.can_read(106)) return false;
        flags = r.u8();
        numNodes = r.u8();
        sustainStart = r.u8();
        sustainEnd = r.u8();
        loopStart = r.u8();
        loopEnd = r.u8();
        for (int i = 0; i < 25; ++i) {
            points[i][0] = r.i16();
            points[i][1] = r.i16();
        }
        return true;
    }
};

struct MO3Inst {
    std::string name;
    std::string filename;
    uint32_t flags = 0;
    uint16_t sampleMap[120][2]{};
    MO3Env volEnv, panEnv, pitchEnv;
    uint8_t vibType = 0, vibSweep = 0, vibDepth = 0, vibRate = 0;
    uint16_t fadeOut = 0;
    uint8_t midiChannel = 0, midiBank = 0, midiPatch = 0, midiBend = 0;
    uint8_t globalVol = 128;
    uint16_t panning = 0xFFFF;
    uint8_t nna = 0, pps = 0, ppc = 0, dct = 0, dca = 0;
    uint16_t volSwing = 0, panSwing = 0;
    uint8_t cutoff = 0, resonance = 0;

    bool read(ByteReader& r) {
        if (!r.can_read(826)) return false;
        flags = r.u32();
        for (int i = 0; i < 120; ++i) {
            sampleMap[i][0] = r.u16();
            sampleMap[i][1] = r.u16();
        }
        if (!volEnv.read(r) || !panEnv.read(r) || !pitchEnv.read(r)) return false;
        vibType = r.u8(); vibSweep = r.u8(); vibDepth = r.u8(); vibRate = r.u8();
        fadeOut = r.u16();
        midiChannel = r.u8(); midiBank = r.u8(); midiPatch = r.u8(); midiBend = r.u8();
        globalVol = r.u8();
        panning = r.u16();
        nna = r.u8(); pps = r.u8(); ppc = r.u8(); dct = r.u8(); dca = r.u8();
        volSwing = r.u16(); panSwing = r.u16();
        cutoff = r.u8(); resonance = r.u8();
        return true;
    }
};

struct MO3Smp {
    std::string name;
    std::string filename;
    uint32_t freqFinetune = 8363;
    int8_t transpose = 0;
    uint8_t defaultVolume = 64;
    uint16_t panning = 0xFFFF;
    uint32_t length = 0;
    uint32_t loopStart = 0;
    uint32_t loopEnd = 0;
    uint16_t flags = 0;
    uint8_t vibType = 0, vibSweep = 0, vibDepth = 0, vibRate = 0;
    uint8_t globalVol = 64;
    uint32_t sustainStart = 0;
    uint32_t sustainEnd = 0;
    int32_t compressedSize = 0;
    uint16_t encoderDelay = 0;
    int16_t sharedOggHeader = 0;

    const uint8_t* compData = nullptr;
    size_t compLen = 0;

    /* Decoded PCM: IT stores non-interleaved stereo (L channel then R channel) */
    std::vector<uint8_t> pcm;
    bool is16 = false;
    bool isStereo = false;

    bool read(ByteReader& r) {
        if (!r.can_read(41)) return false;
        freqFinetune = r.u32();
        transpose = r.i8();
        defaultVolume = r.u8();
        panning = r.u16();
        length = r.u32();
        loopStart = r.u32();
        loopEnd = r.u32();
        flags = r.u16();
        vibType = r.u8(); vibSweep = r.u8(); vibDepth = r.u8(); vibRate = r.u8();
        globalVol = r.u8();
        sustainStart = r.u32();
        sustainEnd = r.u32();
        compressedSize = r.i32();
        encoderDelay = r.u16();
        return true;
    }
};

struct ITCell {
    uint8_t note = 0xFF;  /* 0..119 note, 254=cut, 255=off, 253=fade, 0xFE=none? use has_* flags */
    uint8_t instr = 0;
    uint8_t vol = 0;
    uint8_t cmd = 0;      /* IT 1..26 (A..Z) */
    uint8_t param = 0;
    bool hasNote = false;
    bool hasInstr = false;
    bool hasVol = false;
    bool hasCmd = false;
};

static uint8_t ClampU8(int v, int lo, int hi) {
    if (v < lo) return static_cast<uint8_t>(lo);
    if (v > hi) return static_cast<uint8_t>(hi);
    return static_cast<uint8_t>(v);
}

static void WriteITEnvelope(ByteWriter& w, const MO3Env& env, int valShift, bool signedVal, bool isXM) {
    uint8_t itFlags = 0;
    if (env.flags & 0x01) itFlags |= 0x01; /* on */
    if (env.flags & 0x04) itFlags |= 0x02; /* loop */
    if (env.flags & 0x02) itFlags |= 0x04; /* sustain */
    if (env.flags & 0x20) itFlags |= 0x08; /* carry */
    if (env.flags & 0x10) itFlags |= 0x80; /* filter (pitch env) */
    w.u8(itFlags);
    uint8_t num = std::min<uint8_t>(env.numNodes, 25);
    w.u8(num);
    w.u8(env.loopStart);
    w.u8(env.loopEnd);
    w.u8(env.sustainStart);
    w.u8(isXM ? env.sustainStart : env.sustainEnd);

    uint16_t prevTick = 0;
    for (int i = 0; i < 25; ++i) {
        int val = env.points[i][1] >> valShift;
        if (signedVal) {
            /* IT pan/pitch envelope node value is signed int8 (-32..+32) */
            int sv = val - 32;
            if (sv < -32) sv = -32;
            if (sv > 32) sv = 32;
            w.i8(static_cast<int8_t>(sv));
        } else {
            w.u8(ClampU8(val, 0, 64));
        }
        uint16_t tick = static_cast<uint16_t>(env.points[i][0] < 0 ? 0 : env.points[i][0]);
        if (i > 0 && i < num && tick < prevTick) tick = static_cast<uint16_t>(prevTick + 1);
        prevTick = tick;
        w.u16(tick);
    }
    w.u8(0); /* unused padding byte -> total 82 bytes */
}

/* Convert interleaved PCM buffer to IT planar stereo (all L then all R) */
static void ConvertInterleavedToITPlanar(std::vector<uint8_t>& dst, const uint8_t* src,
                                         uint32_t frames, bool is16, bool isStereo) {
    if (!isStereo) {
        size_t bytes = static_cast<size_t>(frames) * (is16 ? 2 : 1);
        dst.assign(src, src + bytes);
        return;
    }
    if (is16) {
        dst.resize(static_cast<size_t>(frames) * 4);
        const auto* s16 = reinterpret_cast<const int16_t*>(src);
        auto* dL = reinterpret_cast<int16_t*>(dst.data());
        auto* dR = dL + frames;
        for (uint32_t i = 0; i < frames; ++i) {
            dL[i] = s16[i * 2];
            dR[i] = s16[i * 2 + 1];
        }
    } else {
        dst.resize(static_cast<size_t>(frames) * 2);
        uint8_t* dL = dst.data();
        uint8_t* dR = dL + frames;
        for (uint32_t i = 0; i < frames; ++i) {
            dL[i] = src[i * 2];
            dR[i] = src[i * 2 + 1];
        }
    }
}

static bool DecodeOggSample(MO3Smp& smp, const MO3Smp* sharedSmp, uint16_t sharedHdrSize) {
    int consumed = 0, error = 0;
    stb_vorbis* vorb = nullptr;
    const uint8_t* data = smp.compData;
    size_t dataLeft = smp.compLen;

    if (sharedSmp && sharedHdrSize > 0 && sharedSmp->compData && sharedSmp->compLen >= sharedHdrSize) {
        vorb = stb_vorbis_open_pushdata(sharedSmp->compData, static_cast<int>(sharedHdrSize),
                                        &consumed, &error, nullptr);
    } else {
        vorb = stb_vorbis_open_pushdata(data, static_cast<int>(dataLeft),
                                        &consumed, &error, nullptr);
        if (consumed > 0 && static_cast<size_t>(consumed) <= dataLeft) {
            data += consumed;
            dataLeft -= static_cast<size_t>(consumed);
        }
    }
    if (!vorb) return false;

    const int nCh = smp.isStereo ? 2 : 1;
    const size_t bps = smp.is16 ? 2 : 1;
    smp.pcm.assign(static_cast<size_t>(smp.length) * static_cast<size_t>(nCh) * bps, 0);

    uint32_t offset = 0;
    int noProgress = 0;
    while ((error == VORBIS__no_error || (error == VORBIS_need_more_data && dataLeft > 0)) &&
           offset < smp.length) {
        int channels = 0, decoded = 0;
        float** output = nullptr;
        consumed = stb_vorbis_decode_frame_pushdata(
            vorb, data, static_cast<int>(dataLeft), &channels, &output, &decoded);
        if (consumed > 0 && static_cast<size_t>(consumed) <= dataLeft) {
            data += consumed;
            dataLeft -= static_cast<size_t>(consumed);
        }
        if (decoded > 0 && output && channels > 0) {
            uint32_t take = std::min<uint32_t>(static_cast<uint32_t>(decoded), smp.length - offset);
            for (int c = 0; c < nCh; ++c) {
                const float* chSrc = output[std::min(c, channels - 1)];
                if (smp.is16) {
                    auto* dst16 = reinterpret_cast<int16_t*>(smp.pcm.data()) +
                                  static_cast<size_t>(c) * smp.length + offset;
                    for (uint32_t i = 0; i < take; ++i) {
                        float v = chSrc[i] * 32767.0f;
                        if (v > 32767.0f) v = 32767.0f;
                        if (v < -32768.0f) v = -32768.0f;
                        dst16[i] = static_cast<int16_t>(v);
                    }
                } else {
                    auto* dst8 = reinterpret_cast<int8_t*>(smp.pcm.data()) +
                                 static_cast<size_t>(c) * smp.length + offset;
                    for (uint32_t i = 0; i < take; ++i) {
                        float v = chSrc[i] * 127.0f;
                        if (v > 127.0f) v = 127.0f;
                        if (v < -128.0f) v = -128.0f;
                        dst8[i] = static_cast<int8_t>(v);
                    }
                }
            }
            offset += take;
        }
        error = stb_vorbis_get_error(vorb);
        if (error == VORBIS_need_more_data && consumed == 0 && decoded == 0) break;
        if (consumed == 0 && decoded == 0) {
            if (++noProgress > 255) break;
        } else {
            noProgress = 0;
        }
    }
    stb_vorbis_close(vorb);
    return true;
}

static bool DecodeMP3Sample(MO3Smp& smp) {
    mp3dec_t dec;
    mp3dec_init(&dec);
    mp3dec_frame_info_t info{};
    std::vector<int16_t> decodedInterleaved;
    int16_t framePcm[MINIMP3_MAX_SAMPLES_PER_FRAME];

    const uint8_t* ptr = smp.compData;
    int left = static_cast<int>(smp.compLen);
    int outChannels = smp.isStereo ? 2 : 1;

    while (left > 0) {
        int samples = mp3dec_decode_frame(&dec, ptr, left, framePcm, &info);
        if (info.frame_bytes <= 0) break;
        ptr += info.frame_bytes;
        left -= info.frame_bytes;
        if (samples > 0) {
            int ch = info.channels > 0 ? info.channels : 1;
            outChannels = ch;
            decodedInterleaved.insert(decodedInterleaved.end(), framePcm,
                                      framePcm + static_cast<size_t>(samples) * static_cast<size_t>(ch));
        }
    }
    if (decodedInterleaved.empty()) return false;

    const int nCh = smp.isStereo ? 2 : 1;
    const size_t delaySamples = smp.encoderDelay / (smp.is16 ? 2 : 1);
    size_t startIdx = std::min(delaySamples, decodedInterleaved.size());
    size_t availFrames = (decodedInterleaved.size() - startIdx) / static_cast<size_t>(outChannels);
    uint32_t frames = std::min<uint32_t>(smp.length, static_cast<uint32_t>(availFrames));

    const size_t bps = smp.is16 ? 2 : 1;
    smp.pcm.assign(static_cast<size_t>(smp.length) * static_cast<size_t>(nCh) * bps, 0);
    for (uint32_t i = 0; i < frames; ++i) {
        for (int c = 0; c < nCh; ++c) {
            int sc = std::min(c, outChannels - 1);
            int16_t v = decodedInterleaved[startIdx + static_cast<size_t>(i) * static_cast<size_t>(outChannels) + static_cast<size_t>(sc)];
            if (smp.is16) {
                reinterpret_cast<int16_t*>(smp.pcm.data())[static_cast<size_t>(c) * smp.length + i] = v;
            } else {
                reinterpret_cast<int8_t*>(smp.pcm.data())[static_cast<size_t>(c) * smp.length + i] = static_cast<int8_t>(v >> 8);
            }
        }
    }
    return true;
}

} /* namespace */

bool UnpackMO3ToIT(const uint8_t* data, size_t size, std::vector<uint8_t>& out_it) {
    if (!data || size < 12) return false;
    if (std::memcmp(data, "MO3", 3) != 0) return false;

    ByteReader file(data, size);
    file.skip(3);
    const uint8_t version = file.u8();
    const uint32_t musicSize = file.u32();
    if (version > 5 || musicSize <= 422 || musicSize >= 0x10000000u) return false;

    uint32_t compressedMusicSize = 0;
    if (version >= 5) {
        if (!file.can_read(4)) return false;
        compressedMusicSize = file.u32();
        if (!file.can_read(compressedMusicSize)) return false;
    }

    std::vector<uint8_t> musicBuf;
    if (!UnpackMO3LZSS(file, musicSize, musicBuf)) return false;
    const size_t sampleStreamOffset = (version >= 5) ? (12u + compressedMusicSize) : file.pos;

    ByteReader mc(musicBuf.data(), musicBuf.size());
    std::string songName = mc.read_cstr();
    std::string songMessage = mc.read_cstr();

    if (!mc.can_read(422)) return false;
    const uint8_t  numChannels    = mc.u8();
    const uint16_t numOrders      = mc.u16();
    const uint16_t restartPos     = mc.u16();
    (void)restartPos;
    const uint16_t numPatterns    = mc.u16();
    const uint16_t numTracks      = mc.u16();
    const uint16_t numInstruments = mc.u16();
    const uint16_t numSamples     = mc.u16();
    const uint8_t  defaultSpeed   = mc.u8();
    const uint8_t  defaultTempo   = mc.u8();
    const uint32_t hdrFlags       = mc.u32();
    const uint8_t  globalVol      = mc.u8();
    const uint8_t  panSeparation  = mc.u8();
    const int8_t   sampleVolume   = mc.i8();
    uint8_t chnVol[64]{}, chnPan[64]{};
    mc.read_bytes(chnVol, 64);
    mc.read_bytes(chnPan, 64);
    mc.skip(16 + 128 * 2); /* sfxMacros + fixedMacros */

    if (numChannels == 0 || numChannels > 64 || numPatterns > 256 || numSamples > 255 || numInstruments > 255) {
        return false;
    }

    const bool isIT  = (hdrFlags & 0x0100u) != 0;
    const bool isS3M = !isIT && (hdrFlags & 0x0002u) != 0;
    const bool isMOD = !isIT && !isS3M && (hdrFlags & 0x0080u) != 0;
    const bool isMTM = !isIT && !isS3M && !isMOD && (hdrFlags & 0x0008u) != 0;
    const bool isXM  = !isIT && !isS3M && !isMOD && !isMTM;
    const bool linearSlides = (hdrFlags & 0x0001u) != 0;
    const bool instrMode = isXM || ((hdrFlags & 0x0200u) != 0);

    if (!mc.can_read(numOrders)) return false;
    std::vector<uint8_t> orders(numOrders);
    mc.read_bytes(orders.data(), numOrders);

    const size_t trackAssignBytes = static_cast<size_t>(numPatterns) * numChannels * 2;
    const size_t patLenBytes = static_cast<size_t>(numPatterns) * 2;
    if (!mc.can_read(trackAssignBytes + patLenBytes)) return false;

    std::vector<uint16_t> trackAssign(static_cast<size_t>(numPatterns) * numChannels);
    for (auto& t : trackAssign) t = mc.u16();
    std::vector<uint16_t> patRows(numPatterns);
    for (auto& r : patRows) r = mc.u16();

    std::vector<ByteReader> tracks(numTracks);
    for (uint16_t t = 0; t < numTracks; ++t) {
        if (!mc.can_read(4)) return false;
        uint32_t tlen = mc.u32();
        if (tlen >= 0x200000u || !mc.can_read(tlen)) return false;
        tracks[t] = ByteReader(musicBuf.data() + mc.pos, tlen);
        mc.skip(tlen);
    }

    /* Decode patterns into IT cells */
    const uint8_t noteOffset = isIT ? 0 : (isMTM ? 13 : 12);
    static const uint8_t kITPortaVol[10] = { 0, 1, 4, 8, 16, 32, 64, 96, 128, 255 };

    std::vector<std::vector<ITCell>> patterns(numPatterns);
    for (uint16_t p = 0; p < numPatterns; ++p) {
        /* XM modules (such as PvZ mainmusic.mo3) use up to 256 rows per pattern;
         * libxmp's IT loader supports up to 1024 rows, so never truncate at 200! */
        uint16_t rows = std::clamp<uint16_t>(patRows[p], 1, 256);
        patRows[p] = rows;
        patterns[p].resize(static_cast<size_t>(rows) * numChannels);

        for (uint8_t ch = 0; ch < numChannels; ++ch) {
            uint16_t tidx = trackAssign[static_cast<size_t>(p) * numChannels + ch];
            if (tidx >= numTracks) continue;
            ByteReader tr = tracks[tidx];
            uint16_t row = 0;
            while (row < rows && tr.can_read(1)) {
                uint8_t b = tr.u8();
                if (!b) break;
                uint8_t numCmd = b & 0x0F;
                uint8_t rep = b >> 4;
                ITCell cell;
                for (uint8_t c = 0; c < numCmd; ++c) {
                    if (!tr.can_read(2)) break;
                    uint8_t op = tr.u8();
                    uint8_t val = tr.u8();
                    switch (op) {
                    case 0x01: /* Note */
                        cell.hasNote = true;
                        if (val < 120) cell.note = static_cast<uint8_t>(std::min<int>(119, val + noteOffset));
                        else if (val == 0xFF) cell.note = 255; /* key off */
                        else if (val == 0xFE) cell.note = 254; /* note cut */
                        else cell.note = 253;                  /* note fade */
                        break;
                    case 0x02: /* Instrument */
                        cell.hasInstr = true;
                        cell.instr = static_cast<uint8_t>(val + 1);
                        break;
                    case 0x03: cell.hasCmd = true; cell.cmd = 10; cell.param = val; break; /* J Arpeggio */
                    case 0x04: cell.hasCmd = true; cell.cmd = 6;  cell.param = val; break; /* F PortaUp */
                    case 0x05: cell.hasCmd = true; cell.cmd = 5;  cell.param = val; break; /* E PortaDown */
                    case 0x06: /* Tone Porta */
                        if (!cell.hasVol && isIT) {
                            for (uint8_t i = 0; i < 10; ++i) {
                                if (kITPortaVol[i] == val) {
                                    cell.hasVol = true; cell.vol = static_cast<uint8_t>(193 + i);
                                    break;
                                }
                            }
                            if (cell.hasVol) break;
                        }
                        cell.hasCmd = true; cell.cmd = 7; cell.param = val; /* G */
                        break;
                    case 0x07: /* Vibrato */
                        if (!cell.hasVol && isIT && val < 10) {
                            cell.hasVol = true; cell.vol = static_cast<uint8_t>(203 + val);
                        } else {
                            cell.hasCmd = true; cell.cmd = 8; cell.param = val; /* H */
                        }
                        break;
                    case 0x08: cell.hasCmd = true; cell.cmd = 12; cell.param = val; break; /* L TonePorta+Vol */
                    case 0x09: cell.hasCmd = true; cell.cmd = 11; cell.param = val; break; /* K Vib+Vol */
                    case 0x0A: cell.hasCmd = true; cell.cmd = 18; cell.param = val; break; /* R Tremolo */
                    case 0x0B: /* Panning */
                        if (!cell.hasVol && isIT && (val == 0xFF || (val & 3) == 0)) {
                            cell.hasVol = true;
                            cell.vol = static_cast<uint8_t>(128 + (val == 0xFF ? 64 : (val / 4)));
                        } else {
                            cell.hasCmd = true; cell.cmd = 24; cell.param = val; /* X */
                        }
                        break;
                    case 0x0C: cell.hasCmd = true; cell.cmd = 15; cell.param = val; break; /* O Sample Offset */
                    case 0x0D: cell.hasCmd = true; cell.cmd = 4;  cell.param = val; break; /* D VolSlide */
                    case 0x0E: cell.hasCmd = true; cell.cmd = 2;  cell.param = val; break; /* B PosJump */
                    case 0x0F: /* Volume */
                        if (!cell.hasVol && val <= 64) {
                            cell.hasVol = true; cell.vol = val;
                        }
                        break;
                    case 0x10: /* Pattern Break */
                        cell.hasCmd = true; cell.cmd = 3; /* C */
                        cell.param = isIT ? val : static_cast<uint8_t>(((val >> 4) * 10) + (val & 0x0F));
                        break;
                    case 0x11: /* MOD/XM Exy Extended Effects -> IT equivalents */
                        switch (val >> 4) {
                        case 0x1: /* E1x Fine Porta Up -> IT F Fx */
                            if (val & 0x0F) { cell.hasCmd = true; cell.cmd = 6; cell.param = static_cast<uint8_t>(0xF0 | (val & 0x0F)); }
                            break;
                        case 0x2: /* E2x Fine Porta Down -> IT E Fx */
                            if (val & 0x0F) { cell.hasCmd = true; cell.cmd = 5; cell.param = static_cast<uint8_t>(0xF0 | (val & 0x0F)); }
                            break;
                        case 0x3: /* E3x Glissando -> IT S1x */
                            cell.hasCmd = true; cell.cmd = 19; cell.param = static_cast<uint8_t>(0x10 | (val & 0x0F));
                            break;
                        case 0x4: /* E4x Vibrato Waveform -> IT S3x */
                            cell.hasCmd = true; cell.cmd = 19; cell.param = static_cast<uint8_t>(0x30 | (val & 0x0F));
                            break;
                        case 0x6: /* E6x Pattern Loop -> IT SBx */
                            cell.hasCmd = true; cell.cmd = 19; cell.param = static_cast<uint8_t>(0xB0 | (val & 0x0F));
                            break;
                        case 0x7: /* E7x Tremolo Waveform -> IT S4x */
                            cell.hasCmd = true; cell.cmd = 19; cell.param = static_cast<uint8_t>(0x40 | (val & 0x0F));
                            break;
                        case 0x8: /* E8x Coarse Panning -> IT S8x */
                            cell.hasCmd = true; cell.cmd = 19; cell.param = static_cast<uint8_t>(0x80 | (val & 0x0F));
                            break;
                        case 0x9: /* E9x Retrigger Note -> IT Q0x */
                            cell.hasCmd = true; cell.cmd = 17; cell.param = static_cast<uint8_t>(val & 0x0F);
                            break;
                        case 0xA: /* EAx Fine Vol Slide Up -> IT DxF */
                            if (val & 0x0F) { cell.hasCmd = true; cell.cmd = 4; cell.param = static_cast<uint8_t>(((val & 0x0F) << 4) | 0x0F); }
                            break;
                        case 0xB: /* EBx Fine Vol Slide Down -> IT DFx */
                            if (val & 0x0F) { cell.hasCmd = true; cell.cmd = 4; cell.param = static_cast<uint8_t>(0xF0 | (val & 0x0F)); }
                            break;
                        case 0xC: /* ECx Note Cut -> IT SCx */
                            cell.hasCmd = true; cell.cmd = 19; cell.param = static_cast<uint8_t>(0xC0 | (val & 0x0F));
                            break;
                        case 0xD: /* EDx Note Delay -> IT SDx */
                            cell.hasCmd = true; cell.cmd = 19; cell.param = static_cast<uint8_t>(0xD0 | (val & 0x0F));
                            break;
                        case 0xE: /* EEx Pattern Delay -> IT SEx */
                            cell.hasCmd = true; cell.cmd = 19; cell.param = static_cast<uint8_t>(0xE0 | (val & 0x0F));
                            break;
                        default: break;
                        }
                        break;
                    case 0x12: /* Speed / Tempo */
                        cell.hasCmd = true;
                        cell.cmd = (val < 0x20) ? 1 : 20; /* A or T */
                        cell.param = val;
                        break;
                    case 0x13: cell.hasCmd = true; cell.cmd = 9;  cell.param = val; break; /* I Tremor */
                    case 0x14: /* XM VolSlide */
                        cell.hasVol = true;
                        cell.vol = (val & 0xF0) ? static_cast<uint8_t>(85 + (val >> 4))
                                                : static_cast<uint8_t>(95 + (val & 0x0F));
                        break;
                    case 0x15: /* XM FineVol */
                        cell.hasVol = true;
                        cell.vol = (val & 0xF0) ? static_cast<uint8_t>(65 + (val >> 4))
                                                : static_cast<uint8_t>(75 + (val & 0x0F));
                        break;
                    case 0x16: cell.hasCmd = true; cell.cmd = 22; cell.param = val; break; /* V GlobalVol */
                    case 0x17: cell.hasCmd = true; cell.cmd = 23; cell.param = val; break; /* W GlobalVolSlide */
                    case 0x1A: cell.hasCmd = true; cell.cmd = 16; cell.param = val; break; /* P PanSlide */
                    case 0x1C: cell.hasCmd = true; cell.cmd = 17; cell.param = val; break; /* Q Retrig */
                    case 0x21: cell.hasCmd = true; cell.cmd = 1;  cell.param = val; break; /* A Speed */
                    case 0x22: /* IT VolSlide / combined K, L */
                        if (cell.hasCmd && cell.cmd == 7) cell.cmd = 12;      /* G + D -> L */
                        else if (cell.hasCmd && cell.cmd == 8) cell.cmd = 11; /* H + D -> K */
                        else cell.cmd = 4;                                    /* D */
                        cell.hasCmd = true; cell.param = val;
                        break;
                    case 0x23: cell.hasCmd = true; cell.cmd = 5;  cell.param = val; break; /* E PortaDown */
                    case 0x24: cell.hasCmd = true; cell.cmd = 6;  cell.param = val; break; /* F PortaUp */
                    case 0x25: cell.hasCmd = true; cell.cmd = 9;  cell.param = val; break; /* I Tremor */
                    case 0x26: cell.hasCmd = true; cell.cmd = 17; cell.param = val; break; /* Q Retrig */
                    case 0x27: cell.hasCmd = true; cell.cmd = 21; cell.param = val; break; /* U FineVib */
                    case 0x28: cell.hasCmd = true; cell.cmd = 13; cell.param = val; break; /* M ChnVol */
                    case 0x29: cell.hasCmd = true; cell.cmd = 14; cell.param = val; break; /* N ChnVolSlide */
                    case 0x2A: cell.hasCmd = true; cell.cmd = 16; cell.param = val; break; /* P PanSlide */
                    case 0x2B: cell.hasCmd = true; cell.cmd = 19; cell.param = val; break; /* S Special */
                    case 0x2C: cell.hasCmd = true; cell.cmd = 20; cell.param = val; break; /* T Tempo */
                    case 0x2D: cell.hasCmd = true; cell.cmd = 23; cell.param = val; break; /* W GlobalVolSlide */
                    case 0x2E: cell.hasCmd = true; cell.cmd = 25; cell.param = val; break; /* Y Panbrello */
                    case 0x2F: cell.hasCmd = true; cell.cmd = 26; cell.param = val; break; /* Z MIDI */
                    case 0x30: /* IT VolCol slides */
                        cell.hasVol = true;
                        if (val < 10) cell.vol = static_cast<uint8_t>(65 + val);
                        else if (val < 20) cell.vol = static_cast<uint8_t>(75 + (val - 10));
                        else if (val < 30) cell.vol = static_cast<uint8_t>(85 + (val - 20));
                        else if (val < 40) cell.vol = static_cast<uint8_t>(95 + (val - 30));
                        break;
                    case 0x31: cell.hasVol = true; cell.vol = static_cast<uint8_t>(105 + std::min<uint8_t>(val, 9)); break;
                    case 0x32: cell.hasVol = true; cell.vol = static_cast<uint8_t>(115 + std::min<uint8_t>(val, 9)); break;
                    default: break;
                    }
                }
                uint16_t endRow = static_cast<uint16_t>(std::min<int>(rows, row + rep));
                while (row < endRow) {
                    patterns[p][static_cast<size_t>(row) * numChannels + ch] = cell;
                    row++;
                }
            }
        }
    }

    /* Instruments */
    std::vector<MO3Inst> instruments(numInstruments);
    for (uint16_t i = 0; i < numInstruments; ++i) {
        instruments[i].name = mc.read_cstr();
        if (version >= 5) instruments[i].filename = mc.read_cstr();
        if (!instruments[i].read(mc)) return false;
    }

    /* Samples */
    std::vector<MO3Smp> samples(numSamples);
    for (uint16_t s = 0; s < numSamples; ++s) {
        samples[s].name = mc.read_cstr();
        if (version >= 5) samples[s].filename = mc.read_cstr();
        if (!samples[s].read(mc)) return false;
        if (version >= 5 && (samples[s].flags & 0xF000u) == 0x7000u) {
            samples[s].sharedOggHeader = mc.i16();
        }
        samples[s].is16 = (samples[s].flags & 0x0001u) != 0;
        samples[s].isStereo = (samples[s].flags & 0x0400u) != 0;
    }

    /* Locate sample data slices in original file */
    if (sampleStreamOffset > size) return false;
    ByteReader sf(data + sampleStreamOffset, size - sampleStreamOffset);
    for (uint16_t s = 0; s < numSamples; ++s) {
        auto& smp = samples[s];
        uint16_t comp = smp.flags & 0xF000u;
        if (comp == 0 && smp.compressedSize == 0) {
            size_t rawBytes = static_cast<size_t>(smp.length) * (smp.is16 ? 2 : 1) * (smp.isStereo ? 2 : 1);
            if (rawBytes > 0 && sf.can_read(rawBytes)) {
                smp.compData = sf.ptr + sf.pos;
                smp.compLen = rawBytes;
                sf.skip(rawBytes);
            }
        } else if (smp.compressedSize > 0) {
            size_t cl = static_cast<size_t>(smp.compressedSize);
            if (sf.can_read(cl)) {
                smp.compData = sf.ptr + sf.pos;
                smp.compLen = cl;
                sf.skip(cl);
            }
        }
    }

    /* Decode all samples */
    for (uint16_t s = 0; s < numSamples; ++s) {
        auto& smp = samples[s];
        if (smp.compressedSize < 0) {
            int ref = static_cast<int>(s) + smp.compressedSize;
            if (ref >= 0 && ref < numSamples) {
                smp.pcm = samples[static_cast<size_t>(ref)].pcm;
                smp.length = samples[static_cast<size_t>(ref)].length;
                smp.is16 = samples[static_cast<size_t>(ref)].is16;
                smp.isStereo = samples[static_cast<size_t>(ref)].isStereo;
            }
            continue;
        }
        if (smp.length == 0 || !smp.compData || smp.compLen == 0) continue;

        uint16_t comp = smp.flags & 0xF000u;
        uint8_t nCh = smp.isStereo ? 2 : 1;
        if (comp == 0) {
            /* Raw signed PCM (already split stereo in MO3/IT) */
            smp.pcm.assign(smp.compData, smp.compData + smp.compLen);
        } else if (comp == 0x2000u || comp == 0x4000u) {
            ByteReader sr(smp.compData, smp.compLen);
            size_t bytes = static_cast<size_t>(smp.length) * nCh * (smp.is16 ? 2 : 1);
            std::vector<uint8_t> tmp(bytes, 0);
            if (comp == 0x2000u) {
                if (smp.is16)
                    UnpackDeltaPCM<int16_t, uint16_t, 15, 8, true, false>(sr, reinterpret_cast<int16_t*>(tmp.data()), smp.length, nCh);
                else
                    UnpackDeltaPCM<int8_t, uint8_t, 7, 4, false, false>(sr, reinterpret_cast<int8_t*>(tmp.data()), smp.length, nCh);
            } else {
                if (smp.is16)
                    UnpackDeltaPCM<int16_t, uint16_t, 15, 8, true, true>(sr, reinterpret_cast<int16_t*>(tmp.data()), smp.length, nCh);
                else
                    UnpackDeltaPCM<int8_t, uint8_t, 7, 4, false, true>(sr, reinterpret_cast<int8_t*>(tmp.data()), smp.length, nCh);
            }
            ConvertInterleavedToITPlanar(smp.pcm, tmp.data(), smp.length, smp.is16, smp.isStereo);
        } else if (comp == 0x3000u || comp == 0x7000u) {
            const MO3Smp* sharedSmp = nullptr;
            if (comp == 0x7000u && smp.sharedOggHeader != 0) {
                int ref = static_cast<int>(s) + smp.sharedOggHeader;
                if (ref >= 0 && ref < numSamples && ref != static_cast<int>(s)) {
                    sharedSmp = &samples[static_cast<size_t>(ref)];
                }
            }
            DecodeOggSample(smp, sharedSmp, smp.encoderDelay);
        } else if (comp == 0x1000u) {
            DecodeMP3Sample(smp);
        }
    }

    /* Emit standard IT 2.14 binary file */
    out_it.clear();
    out_it.reserve(musicSize + 1024 * 1024);
    ByteWriter w(out_it);

    const uint16_t emitInstrCount = instrMode ? numInstruments : 0;
    const uint16_t ordNum = static_cast<uint16_t>(orders.size());

    w.bytes("IMPM", 4);
    w.fixed_str(songName, 26);
    w.u16(0x1004); /* PHiligt: 4 rows/beat, 16 rows/measure */
    w.u16(ordNum);
    w.u16(emitInstrCount);
    w.u16(numSamples);
    w.u16(numPatterns);
    w.u16(0x0214); /* Cwt/v: IT 2.14 */
    w.u16(0x0214); /* Cmwt */
    uint16_t itFlags = 0x0001; /* Stereo */
    if (instrMode) itFlags |= 0x0004;
    if (linearSlides) itFlags |= 0x0008;
    if (!(hdrFlags & 0x0800u) && isIT) itFlags |= 0x0010; /* Old FX */
    if (!(hdrFlags & 0x0400u) && isIT) itFlags |= 0x0020; /* Link Gxx */
    w.u16(itFlags);
    w.u16(0x0000); /* Special */
    w.u8(isIT ? ClampU8(globalVol, 0, 128) : (isS3M ? ClampU8(globalVol * 2, 0, 128) : 128));
    uint8_t mv = 48;
    if (sampleVolume < 0) mv = ClampU8(sampleVolume + 52, 1, 128);
    else if (sampleVolume > 0) mv = ClampU8(static_cast<int>(std::exp(sampleVolume * 3.1 / 20.0)) + 51, 1, 128);
    w.u8(mv);
    w.u8(defaultSpeed ? defaultSpeed : 6);
    w.u8(defaultTempo ? defaultTempo : 125);
    w.u8(panSeparation ? ClampU8(panSeparation, 0, 128) : 128);
    w.u8(0); /* PWD */
    w.u16(0); /* MsgLgth */
    w.u32(0); /* MsgOff */
    w.u32(0); /* Reserved */

    /* ChnlPan (64 bytes) */
    for (int i = 0; i < 64; ++i) {
        if (i >= numChannels) {
            w.u8(128 + 32); /* disabled */
        } else if (isXM) {
            w.u8(32);
        } else if (chnPan[i] == 127) {
            w.u8(100); /* surround */
        } else {
            w.u8(ClampU8(chnPan[i] >> 2, 0, 64));
        }
    }
    /* ChnlVol (64 bytes) */
    for (int i = 0; i < 64; ++i) {
        w.u8(isIT ? ClampU8(chnVol[i], 0, 64) : 64);
    }

    /* Orders */
    for (uint16_t i = 0; i < ordNum; ++i) w.u8(orders[i]);

    /* Offset tables (patched below) */
    const size_t instrOffTbl = w.size(); w.zeros(static_cast<size_t>(emitInstrCount) * 4);
    const size_t smpOffTbl   = w.size(); w.zeros(static_cast<size_t>(numSamples) * 4);
    const size_t patOffTbl   = w.size(); w.zeros(static_cast<size_t>(numPatterns) * 4);

    /* Write Instruments (554 bytes each) */
    for (uint16_t i = 0; i < emitInstrCount; ++i) {
        w.patch_u32(instrOffTbl + static_cast<size_t>(i) * 4, static_cast<uint32_t>(w.size()));
        const auto& ins = instruments[i];
        w.bytes("IMPI", 4);
        w.fixed_str(ins.filename, 12);
        w.u8(0);
        w.u8(ins.nna);
        w.u8(ins.dct);
        w.u8(ins.dca);
        /* XM fadeOut is 0..32768 (16-bit step from 65536); IT fadeOut is 0..1024 (step from 1024). */
        uint16_t itFade = isXM
                              ? std::min<uint16_t>(1024u, static_cast<uint16_t>((ins.fadeOut + 16u) >> 5))
                              : std::min<uint16_t>(1024u, ins.fadeOut);
        w.u16(itFade);
        w.u8(ins.pps);
        w.u8(ins.ppc);
        w.u8(isIT ? ClampU8(ins.globalVol, 0, 128) : 128);
        w.u8(ins.panning <= 256 ? ClampU8(ins.panning >> 2, 0, 64) : 0x80);
        w.u8(ClampU8(ins.volSwing, 0, 100));
        w.u8(ClampU8(ins.panSwing >> 2, 0, 64));
        w.u16(0); /* TrkVers */
        w.u8(0);  /* NoS */
        w.u8(0);  /* unused */
        w.fixed_str(ins.name, 26);
        w.u8(ins.cutoff);
        w.u8(ins.resonance);
        w.u8(0); /* MCh */
        w.u8(0); /* MPr */
        w.u16(0); /* MIDIBnk */
        for (int n = 0; n < 120; ++n) {
            if (isXM) {
                w.u8(static_cast<uint8_t>(n));
                uint16_t rawSmp = (n >= 12 && n < 108) ? ins.sampleMap[n - 12][1] : 0xFFFFu;
                uint8_t smpNum = (rawSmp < numSamples) ? static_cast<uint8_t>(rawSmp + 1) : 0;
                w.u8(smpNum);
            } else {
                w.u8(static_cast<uint8_t>(ins.sampleMap[n][0] < 120 ? ins.sampleMap[n][0] : n));
                w.u8(static_cast<uint8_t>(ins.sampleMap[n][1] + 1));
            }
        }
        WriteITEnvelope(w, ins.volEnv, 0, false, isXM);
        WriteITEnvelope(w, ins.panEnv, 0, true, isXM);
        WriteITEnvelope(w, ins.pitchEnv, 5, true, isXM);
        w.zeros(4); /* IT 2.14 instrument footer padding */
    }

    /* Write Sample Headers (80 bytes each) */
    std::vector<size_t> smpPtrPatch(numSamples, 0);
    const bool freqIsHz = (version >= 5 || !linearSlides);
    for (uint16_t s = 0; s < numSamples; ++s) {
        w.patch_u32(smpOffTbl + static_cast<size_t>(s) * 4, static_cast<uint32_t>(w.size()));
        const auto& smp = samples[s];
        w.bytes("IMPS", 4);
        w.fixed_str(smp.filename, 12);
        w.u8(0);
        w.u8(isIT ? ClampU8(smp.globalVol, 0, 64) : 64);
        uint8_t sfFlags = 0;
        if (!smp.pcm.empty() && smp.length > 0) sfFlags |= 0x01; /* has data */
        if (smp.is16) sfFlags |= 0x02;
        if (smp.isStereo) sfFlags |= 0x04;
        if (smp.flags & 0x0010u) sfFlags |= 0x10; /* loop */
        if (smp.flags & 0x0100u) sfFlags |= 0x20; /* sustain loop */
        if (smp.flags & 0x0020u) sfFlags |= 0x40; /* pingpong loop */
        if (smp.flags & 0x0200u) sfFlags |= 0x80; /* pingpong sustain */
        w.u8(sfFlags);
        w.u8(ClampU8(smp.defaultVolume, 0, 64));
        w.fixed_str(smp.name, 26);
        w.u8(0x01); /* Cvt: signed PCM */
        w.u8(smp.panning <= 256 ? (0x80u | ClampU8(smp.panning >> 2, 0, 64)) : 32);
        w.u32(smp.pcm.empty() ? 0u : smp.length);
        w.u32(smp.loopStart);
        w.u32(smp.loopEnd);
        uint32_t c5speed = 8363;
        if (isIT || isS3M) {
            if (freqIsHz) c5speed = smp.freqFinetune ? smp.freqFinetune : 8363;
            else c5speed = static_cast<uint32_t>(std::max(1000.0, 8363.0 * std::pow(2.0, (static_cast<int32_t>(smp.freqFinetune) + 1408) / 1536.0)));
        } else {
            double semi = static_cast<double>(smp.transpose) + (static_cast<int>(smp.freqFinetune) - 128) / 128.0;
            c5speed = static_cast<uint32_t>(std::max(1000.0, 8363.0 * std::pow(2.0, semi / 12.0)));
        }
        w.u32(c5speed);
        w.u32(smp.sustainStart);
        w.u32(smp.sustainEnd);
        smpPtrPatch[s] = w.size();
        w.u32(0); /* SamplePointer patched below */
        w.u8(smp.vibRate);
        w.u8(smp.vibDepth);
        w.u8(smp.vibSweep);
        w.u8(smp.vibType & 3u);
    }

    /* Write Patterns */
    for (uint16_t p = 0; p < numPatterns; ++p) {
        w.patch_u32(patOffTbl + static_cast<size_t>(p) * 4, static_cast<uint32_t>(w.size()));
        size_t lenPos = w.size();
        w.u16(0); /* packed length */
        w.u16(patRows[p]);
        w.u32(0); /* reserved */
        size_t dataStart = w.size();

        for (uint16_t r = 0; r < patRows[p]; ++r) {
            for (uint8_t ch = 0; ch < numChannels; ++ch) {
                const auto& cell = patterns[p][static_cast<size_t>(r) * numChannels + ch];
                uint8_t mask = 0;
                if (cell.hasNote)  mask |= 0x01;
                if (cell.hasInstr) mask |= 0x02;
                if (cell.hasVol)   mask |= 0x04;
                if (cell.hasCmd)   mask |= 0x08;
                if (!mask) continue;
                w.u8(static_cast<uint8_t>((ch + 1) | 0x80u));
                w.u8(mask);
                if (cell.hasNote)  w.u8(cell.note);
                if (cell.hasInstr) w.u8(cell.instr);
                if (cell.hasVol)   w.u8(cell.vol);
                if (cell.hasCmd)   { w.u8(cell.cmd); w.u8(cell.param); }
            }
            w.u8(0); /* end of row */
        }
        w.patch_u16(lenPos, static_cast<uint16_t>(w.size() - dataStart));
    }

    /* Write Sample PCM data */
    for (uint16_t s = 0; s < numSamples; ++s) {
        if (!samples[s].pcm.empty()) {
            w.patch_u32(smpPtrPatch[s], static_cast<uint32_t>(w.size()));
            w.bytes(samples[s].pcm.data(), samples[s].pcm.size());
        }
    }

    return true;
}

} /* namespace PvzNeko */

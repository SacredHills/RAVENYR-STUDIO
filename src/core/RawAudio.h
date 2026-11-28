#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <algorithm>

/** Raw audio data: a file that is nothing but samples (no header), such as .sac / .raw / .pcm / .dat. Nothing in the file says how
    to read it, so the reader is told: the sample encoding, the byte order, the channel count and the sample rate. */
namespace ff::rawaudio
{
enum class Encoding { s8, u8, s16, u16, s24, u24, s32, u32, f32, f64, ulaw, alaw };
enum class ByteOrder { little, big };

struct Format
{
    Encoding encoding = Encoding::s16;
    ByteOrder order = ByteOrder::little;
    int channels = 2;               // interleaved: L R L R ...
    double sampleRate = 44100.0;
    juce::int64 skipBytes = 0;      // a header or other junk before the samples
};

inline int bytesPerSample (Encoding e) noexcept
{
    switch (e)
    {
        case Encoding::s8: case Encoding::u8: case Encoding::ulaw: case Encoding::alaw: return 1;
        case Encoding::s16: case Encoding::u16: return 2;
        case Encoding::s24: case Encoding::u24: return 3;
        case Encoding::s32: case Encoding::u32: case Encoding::f32: return 4;
        case Encoding::f64: return 8;
    }
    return 2;
}

inline const char* encodingName (Encoding e) noexcept
{
    switch (e)
    {
        case Encoding::s8: return "Signed 8-bit PCM";
        case Encoding::u8: return "Unsigned 8-bit PCM";
        case Encoding::s16: return "Signed 16-bit PCM";
        case Encoding::u16: return "Unsigned 16-bit PCM";
        case Encoding::s24: return "Signed 24-bit PCM";
        case Encoding::u24: return "Unsigned 24-bit PCM";
        case Encoding::s32: return "Signed 32-bit PCM";
        case Encoding::u32: return "Unsigned 32-bit PCM";
        case Encoding::f32: return "32-bit float";
        case Encoding::f64: return "64-bit float";
        case Encoding::ulaw: return "u-law (8-bit)";
        case Encoding::alaw: return "A-law (8-bit)";
    }
    return "";
}

inline constexpr Encoding allEncodings[] = { Encoding::s16, Encoding::s24, Encoding::s32, Encoding::f32, Encoding::f64, Encoding::s8, Encoding::u8,
                                             Encoding::u16, Encoding::u24, Encoding::u32, Encoding::ulaw, Encoding::alaw };

namespace detail
{
    inline float ulawToFloat (uint8_t u) noexcept
    {
        u = (uint8_t) ~u;
        const int sign = u & 0x80, exponent = (u >> 4) & 7, mantissa = u & 15;
        const int s = (((mantissa << 3) + 0x84) << exponent) - 0x84;
        return (float) (sign ? -s : s) / 32768.0f;
    }
    inline float alawToFloat (uint8_t a) noexcept
    {
        a ^= 0x55;
        const int sign = a & 0x80, exponent = (a >> 4) & 7, mantissa = a & 15;
        int s = exponent == 0 ? (mantissa << 4) + 8 : ((mantissa << 4) + 0x108) << (exponent - 1);
        return (float) (sign ? s : -s) / 32768.0f;
    }
}

/** One sample from `p` (the bytes of one sample), in the byte order given. */
inline float readSample (const uint8_t* p, Encoding e, ByteOrder order) noexcept
{
    const int n = bytesPerSample (e);
    uint64_t v = 0;
    if (order == ByteOrder::little) for (int i = n - 1; i >= 0; --i) v = (v << 8) | p[i];
    else                            for (int i = 0; i < n; ++i) v = (v << 8) | p[i];
    switch (e)
    {
        case Encoding::s8:  return (float) (int8_t) v / 128.0f;
        case Encoding::u8:  return ((float) (uint8_t) v - 128.0f) / 128.0f;
        case Encoding::s16: return (float) (int16_t) v / 32768.0f;
        case Encoding::u16: return ((float) (uint16_t) v - 32768.0f) / 32768.0f;
        case Encoding::s24: { int32_t x = (int32_t) (v << 8) >> 8; return (float) x / 8388608.0f; }
        case Encoding::u24: return ((float) (uint32_t) v - 8388608.0f) / 8388608.0f;
        case Encoding::s32: return (float) ((double) (int32_t) v / 2147483648.0);
        case Encoding::u32: return (float) (((double) (uint32_t) v - 2147483648.0) / 2147483648.0);
        case Encoding::f32: { uint32_t b = (uint32_t) v; float f; std::memcpy (&f, &b, 4); return std::isfinite (f) ? f : 0.0f; }
        case Encoding::f64: { double f; std::memcpy (&f, &v, 8); return std::isfinite (f) ? (float) f : 0.0f; }
        case Encoding::ulaw: return detail::ulawToFloat ((uint8_t) v);
        case Encoding::alaw: return detail::alawToFloat ((uint8_t) v);
    }
    return 0.0f;
}

/** The whole file's samples as a float buffer (one channel per row); a trailing partial frame is dropped. */
inline juce::AudioBuffer<float> decode (const uint8_t* data, juce::int64 size, const Format& f)
{
    const int ch = juce::jlimit (1, 64, f.channels), bps = bytesPerSample (f.encoding);
    const juce::int64 usable = std::max<juce::int64> (0, size - std::max<juce::int64> (0, f.skipBytes));
    const auto frames = (int) (usable / ((juce::int64) bps * ch));
    juce::AudioBuffer<float> out (ch, juce::jmax (0, frames));
    const uint8_t* p = data + std::max<juce::int64> (0, f.skipBytes);
    for (int i = 0; i < frames; ++i)
        for (int c = 0; c < ch; ++c, p += bps)
            out.setSample (c, i, readSample (p, f.encoding, f.order));
    return out;
}
} // namespace ff::rawaudio

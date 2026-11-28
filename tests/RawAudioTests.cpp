#include <juce_core/juce_core.h>
#include "core/RawAudio.h"

using namespace ff;

struct RawAudioTests : public juce::UnitTest
{
    RawAudioTests() : juce::UnitTest ("RawAudio", "Audio") {}

    void runTest() override
    {
        beginTest ("16-bit little and big endian");
        {
            const uint8_t le[] = { 0x00, 0x40, 0x00, 0xC0 };   // +16384, -16384
            const uint8_t be[] = { 0x40, 0x00, 0xC0, 0x00 };
            rawaudio::Format f; f.channels = 1;
            auto a = rawaudio::decode (le, 4, f);
            f.order = rawaudio::ByteOrder::big;
            auto b = rawaudio::decode (be, 4, f);
            expectEquals (a.getNumSamples(), 2);
            expectWithinAbsoluteError (a.getSample (0, 0), 0.5f, 1.0e-6f);
            expectWithinAbsoluteError (a.getSample (0, 1), -0.5f, 1.0e-6f);
            expectWithinAbsoluteError (b.getSample (0, 0), 0.5f, 1.0e-6f);
            expectWithinAbsoluteError (b.getSample (0, 1), -0.5f, 1.0e-6f);
        }
        beginTest ("interleaved channels and a skipped header");
        {
            const uint8_t d[] = { 0xAA, 0xBB, 0x00, 0x40, 0x00, 0xC0, 0x00, 0x20, 0x00, 0xE0, 0x7F };   // 2 junk bytes, 2 frames, a stray byte
            rawaudio::Format f; f.channels = 2; f.skipBytes = 2;
            auto a = rawaudio::decode (d, sizeof (d), f);
            expectEquals (a.getNumChannels(), 2);
            expectEquals (a.getNumSamples(), 2);
            expectWithinAbsoluteError (a.getSample (0, 0), 0.5f, 1.0e-6f);
            expectWithinAbsoluteError (a.getSample (1, 0), -0.5f, 1.0e-6f);
            expectWithinAbsoluteError (a.getSample (0, 1), 0.25f, 1.0e-6f);
            expectWithinAbsoluteError (a.getSample (1, 1), -0.25f, 1.0e-6f);
        }
        beginTest ("24-bit, 8-bit unsigned, 32-bit float, 64-bit float");
        {
            rawaudio::Format f; f.channels = 1;
            const uint8_t s24[] = { 0x00, 0x00, 0x40, 0x00, 0x00, 0xC0 };   // +0.5, -0.5 (little endian)
            f.encoding = rawaudio::Encoding::s24;
            auto a = rawaudio::decode (s24, 6, f);
            expectWithinAbsoluteError (a.getSample (0, 0), 0.5f, 1.0e-6f);
            expectWithinAbsoluteError (a.getSample (0, 1), -0.5f, 1.0e-6f);
            const uint8_t u8[] = { 128, 255, 0 };
            f.encoding = rawaudio::Encoding::u8;
            auto b = rawaudio::decode (u8, 3, f);
            expectWithinAbsoluteError (b.getSample (0, 0), 0.0f, 1.0e-6f);
            expectWithinAbsoluteError (b.getSample (0, 2), -1.0f, 1.0e-6f);
            const float fl[] = { 0.25f, -0.75f };
            f.encoding = rawaudio::Encoding::f32;
            auto c = rawaudio::decode (reinterpret_cast<const uint8_t*> (fl), sizeof (fl), f);   // this machine's byte order is little endian
            expectWithinAbsoluteError (c.getSample (0, 0), 0.25f, 1.0e-6f);
            expectWithinAbsoluteError (c.getSample (0, 1), -0.75f, 1.0e-6f);
            const double dl[] = { 0.125 };
            f.encoding = rawaudio::Encoding::f64;
            auto d = rawaudio::decode (reinterpret_cast<const uint8_t*> (dl), sizeof (dl), f);
            expectWithinAbsoluteError (d.getSample (0, 0), 0.125f, 1.0e-6f);
        }
        beginTest ("u-law and A-law silence and full scale");
        {
            rawaudio::Format f; f.channels = 1;
            const uint8_t u[] = { 0xFF, 0x7F, 0x00, 0x80 };   // ~0, ~0, -full, +full
            f.encoding = rawaudio::Encoding::ulaw;
            auto a = rawaudio::decode (u, 4, f);
            expect (std::abs (a.getSample (0, 0)) < 0.01f);
            expect (a.getSample (0, 2) < -0.9f && a.getSample (0, 3) > 0.9f);
            const uint8_t al[] = { 0xD5, 0x55, 0xAA, 0x2A };
            f.encoding = rawaudio::Encoding::alaw;
            auto b = rawaudio::decode (al, 4, f);
            expect (std::abs (b.getSample (0, 0)) < 0.01f && std::abs (b.getSample (0, 1)) < 0.01f);
            expect (b.getSample (0, 2) > 0.9f && b.getSample (0, 3) < -0.9f);
        }
        beginTest ("nothing to read");
        {
            rawaudio::Format f;
            const uint8_t d[] = { 1, 2, 3 };
            auto a = rawaudio::decode (d, 3, f);   // less than one stereo 16-bit frame
            expectEquals (a.getNumSamples(), 0);
        }
    }
};
static RawAudioTests rawAudioTests;

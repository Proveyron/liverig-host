#pragma once
#include <juce_graphics/juce_graphics.h>

// "Configurações"_t: a juce::String from a UTF-8 literal (the sources are compiled with /utf-8)
inline juce::String operator""_t (const char* s, size_t n) { return juce::String::fromUTF8 (s, (int) n); }

namespace Palette
{
    const juce::Colour bg { 24, 25, 28 }, bar { 34, 36, 40 }, card { 50, 53, 59 }, cardDim { 40, 42, 47 },
        header { 74, 78, 86 }, border { 20, 21, 24 }, sel { 70, 200, 240 }, text { 236, 236, 236 },
        dim { 150, 154, 162 }, off { 68, 71, 78 }, amber { 240, 160, 48 }, red { 229, 54, 46 },
        mute { 232, 85, 47 }, blue { 47, 169, 224 }, meterBg { 16, 17, 19 }, meterIn { 47, 150, 230 },
        meterOut { 110, 196, 240 }, clip { 255, 59, 48 }, dark { 18, 18, 20 };

    // User palette (64 swatches). Track colours are indices into this list.
    const juce::Colour channelColours[] = {
        juce::Colour (0xff2e222f), juce::Colour (0xff3e3546), juce::Colour (0xff625565), juce::Colour (0xff966c6c), juce::Colour (0xffab947a), juce::Colour (0xff694f62), juce::Colour (0xff7f708a), juce::Colour (0xff9babb2),
        juce::Colour (0xffc7dcd0), juce::Colour (0xffffffff), juce::Colour (0xff6e2727), juce::Colour (0xffb33831), juce::Colour (0xffea4f36), juce::Colour (0xfff57d4a), juce::Colour (0xffae2334), juce::Colour (0xffe83b3b),
        juce::Colour (0xfffb6b1d), juce::Colour (0xfff79617), juce::Colour (0xfff9c22b), juce::Colour (0xff7a3045), juce::Colour (0xff9e4539), juce::Colour (0xffcd683d), juce::Colour (0xffe6904e), juce::Colour (0xfffbb954),
        juce::Colour (0xff4c3e24), juce::Colour (0xff676633), juce::Colour (0xffa2a947), juce::Colour (0xffd5e04b), juce::Colour (0xfffbff86), juce::Colour (0xff165a4c), juce::Colour (0xff239063), juce::Colour (0xff1ebc73),
        juce::Colour (0xff91db69), juce::Colour (0xffcddf6c), juce::Colour (0xff313638), juce::Colour (0xff374e4a), juce::Colour (0xff547e64), juce::Colour (0xff92a984), juce::Colour (0xffb2ba90), juce::Colour (0xff0b5e65),
        juce::Colour (0xff0b8a8f), juce::Colour (0xff0eaf9b), juce::Colour (0xff30e1b9), juce::Colour (0xff8ff8e2), juce::Colour (0xff323353), juce::Colour (0xff484a77), juce::Colour (0xff4d65b4), juce::Colour (0xff4d9be6),
        juce::Colour (0xff8fd3ff), juce::Colour (0xff45293f), juce::Colour (0xff6b3e75), juce::Colour (0xff905ea9), juce::Colour (0xffa884f3), juce::Colour (0xffeaaded), juce::Colour (0xff753c54), juce::Colour (0xffa24b6f),
        juce::Colour (0xffcf657f), juce::Colour (0xffed8099), juce::Colour (0xff831c5d), juce::Colour (0xffc32454), juce::Colour (0xfff04f78), juce::Colour (0xfff68181), juce::Colour (0xfffca790), juce::Colour (0xfffdcbb0),
    };
    constexpr int numChannelColours = (int) (sizeof (channelColours) / sizeof (channelColours[0]));
    constexpr int defaultChannelColour = 47;   // the vivid blue from the supplied palette

    // Swatches offered by the picker, in display order. The stored indices stay stable so sessions
    // keep their colours; the washed-out pastels and white the user removed are simply not offered any more.
    constexpr int channelPaletteIndices[] = {
        0, 1, 2, 3, 4, 5, 6, 7,
        10, 11, 12, 13, 14, 15,
        16, 17, 18, 19, 20, 21, 22, 23,
        24, 25, 26,
        29, 30, 31,
        32, 33, 34, 35, 36, 37, 38, 39,
        40, 41, 42,
        44, 45, 46, 47,
        49, 50, 51, 52,
        54, 55,
        56, 57, 58, 59, 60, 61,
    };
    constexpr int numChannelPaletteColours = (int) (sizeof (channelPaletteIndices) / sizeof (channelPaletteIndices[0]));
}

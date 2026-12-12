#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "subtitle_text.h"
#include "tracks.h"
#include "../core/utf8.h"

namespace {

    // The Windows code pages, generated from Python's codecs (the Microsoft "best fit" tables without best-fit
    // additions): the character of every byte 0x80..0xFF, 0 where the code page defines none.
    // Windows-1250, bytes 0x80..0xFF (0 = not defined in the code page)
    const char16_t CP1250[128] = {
        0x20AC, 0x0000, 0x201A, 0x0000, 0x201E, 0x2026, 0x2020, 0x2021,
        0x0000, 0x2030, 0x0160, 0x2039, 0x015A, 0x0164, 0x017D, 0x0179,
        0x0000, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x0000, 0x2122, 0x0161, 0x203A, 0x015B, 0x0165, 0x017E, 0x017A,
        0x00A0, 0x02C7, 0x02D8, 0x0141, 0x00A4, 0x0104, 0x00A6, 0x00A7,
        0x00A8, 0x00A9, 0x015E, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x017B,
        0x00B0, 0x00B1, 0x02DB, 0x0142, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
        0x00B8, 0x0105, 0x015F, 0x00BB, 0x013D, 0x02DD, 0x013E, 0x017C,
        0x0154, 0x00C1, 0x00C2, 0x0102, 0x00C4, 0x0139, 0x0106, 0x00C7,
        0x010C, 0x00C9, 0x0118, 0x00CB, 0x011A, 0x00CD, 0x00CE, 0x010E,
        0x0110, 0x0143, 0x0147, 0x00D3, 0x00D4, 0x0150, 0x00D6, 0x00D7,
        0x0158, 0x016E, 0x00DA, 0x0170, 0x00DC, 0x00DD, 0x0162, 0x00DF,
        0x0155, 0x00E1, 0x00E2, 0x0103, 0x00E4, 0x013A, 0x0107, 0x00E7,
        0x010D, 0x00E9, 0x0119, 0x00EB, 0x011B, 0x00ED, 0x00EE, 0x010F,
        0x0111, 0x0144, 0x0148, 0x00F3, 0x00F4, 0x0151, 0x00F6, 0x00F7,
        0x0159, 0x016F, 0x00FA, 0x0171, 0x00FC, 0x00FD, 0x0163, 0x02D9,
    };
    // Windows-1251, bytes 0x80..0xFF (0 = not defined in the code page)
    const char16_t CP1251[128] = {
        0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021,
        0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
        0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x0000, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
        0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7,
        0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
        0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
        0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
        0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417,
        0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F,
        0x0420, 0x0421, 0x0422, 0x0423, 0x0424, 0x0425, 0x0426, 0x0427,
        0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F,
        0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437,
        0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F,
        0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447,
        0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F,
    };
    // Windows-1252, bytes 0x80..0xFF (0 = not defined in the code page)
    const char16_t CP1252[128] = {
        0x20AC, 0x0000, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x0000, 0x017D, 0x0000,
        0x0000, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x0000, 0x017E, 0x0178,
        0x00A0, 0x00A1, 0x00A2, 0x00A3, 0x00A4, 0x00A5, 0x00A6, 0x00A7,
        0x00A8, 0x00A9, 0x00AA, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x00AF,
        0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
        0x00B8, 0x00B9, 0x00BA, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x00BF,
        0x00C0, 0x00C1, 0x00C2, 0x00C3, 0x00C4, 0x00C5, 0x00C6, 0x00C7,
        0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF,
        0x00D0, 0x00D1, 0x00D2, 0x00D3, 0x00D4, 0x00D5, 0x00D6, 0x00D7,
        0x00D8, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x00DD, 0x00DE, 0x00DF,
        0x00E0, 0x00E1, 0x00E2, 0x00E3, 0x00E4, 0x00E5, 0x00E6, 0x00E7,
        0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x00EC, 0x00ED, 0x00EE, 0x00EF,
        0x00F0, 0x00F1, 0x00F2, 0x00F3, 0x00F4, 0x00F5, 0x00F6, 0x00F7,
        0x00F8, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x00FD, 0x00FE, 0x00FF,
    };
    // Windows-1253, bytes 0x80..0xFF (0 = not defined in the code page)
    const char16_t CP1253[128] = {
        0x20AC, 0x0000, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x0000, 0x2030, 0x0000, 0x2039, 0x0000, 0x0000, 0x0000, 0x0000,
        0x0000, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x0000, 0x2122, 0x0000, 0x203A, 0x0000, 0x0000, 0x0000, 0x0000,
        0x00A0, 0x0385, 0x0386, 0x00A3, 0x00A4, 0x00A5, 0x00A6, 0x00A7,
        0x00A8, 0x00A9, 0x0000, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x2015,
        0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x0384, 0x00B5, 0x00B6, 0x00B7,
        0x0388, 0x0389, 0x038A, 0x00BB, 0x038C, 0x00BD, 0x038E, 0x038F,
        0x0390, 0x0391, 0x0392, 0x0393, 0x0394, 0x0395, 0x0396, 0x0397,
        0x0398, 0x0399, 0x039A, 0x039B, 0x039C, 0x039D, 0x039E, 0x039F,
        0x03A0, 0x03A1, 0x0000, 0x03A3, 0x03A4, 0x03A5, 0x03A6, 0x03A7,
        0x03A8, 0x03A9, 0x03AA, 0x03AB, 0x03AC, 0x03AD, 0x03AE, 0x03AF,
        0x03B0, 0x03B1, 0x03B2, 0x03B3, 0x03B4, 0x03B5, 0x03B6, 0x03B7,
        0x03B8, 0x03B9, 0x03BA, 0x03BB, 0x03BC, 0x03BD, 0x03BE, 0x03BF,
        0x03C0, 0x03C1, 0x03C2, 0x03C3, 0x03C4, 0x03C5, 0x03C6, 0x03C7,
        0x03C8, 0x03C9, 0x03CA, 0x03CB, 0x03CC, 0x03CD, 0x03CE, 0x0000,
    };
    // Windows-1254, bytes 0x80..0xFF (0 = not defined in the code page)
    const char16_t CP1254[128] = {
        0x20AC, 0x0000, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x0000, 0x0000, 0x0000,
        0x0000, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x0000, 0x0000, 0x0178,
        0x00A0, 0x00A1, 0x00A2, 0x00A3, 0x00A4, 0x00A5, 0x00A6, 0x00A7,
        0x00A8, 0x00A9, 0x00AA, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x00AF,
        0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
        0x00B8, 0x00B9, 0x00BA, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x00BF,
        0x00C0, 0x00C1, 0x00C2, 0x00C3, 0x00C4, 0x00C5, 0x00C6, 0x00C7,
        0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF,
        0x011E, 0x00D1, 0x00D2, 0x00D3, 0x00D4, 0x00D5, 0x00D6, 0x00D7,
        0x00D8, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x0130, 0x015E, 0x00DF,
        0x00E0, 0x00E1, 0x00E2, 0x00E3, 0x00E4, 0x00E5, 0x00E6, 0x00E7,
        0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x00EC, 0x00ED, 0x00EE, 0x00EF,
        0x011F, 0x00F1, 0x00F2, 0x00F3, 0x00F4, 0x00F5, 0x00F6, 0x00F7,
        0x00F8, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x0131, 0x015F, 0x00FF,
    };
    // Windows-1255, bytes 0x80..0xFF (0 = not defined in the code page)
    const char16_t CP1255[128] = {
        0x20AC, 0x0000, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0000, 0x2039, 0x0000, 0x0000, 0x0000, 0x0000,
        0x0000, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0000, 0x203A, 0x0000, 0x0000, 0x0000, 0x0000,
        0x00A0, 0x00A1, 0x00A2, 0x00A3, 0x20AA, 0x00A5, 0x00A6, 0x00A7,
        0x00A8, 0x00A9, 0x00D7, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x00AF,
        0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
        0x00B8, 0x00B9, 0x00F7, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x00BF,
        0x05B0, 0x05B1, 0x05B2, 0x05B3, 0x05B4, 0x05B5, 0x05B6, 0x05B7,
        0x05B8, 0x05B9, 0x0000, 0x05BB, 0x05BC, 0x05BD, 0x05BE, 0x05BF,
        0x05C0, 0x05C1, 0x05C2, 0x05C3, 0x05F0, 0x05F1, 0x05F2, 0x05F3,
        0x05F4, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
        0x05D0, 0x05D1, 0x05D2, 0x05D3, 0x05D4, 0x05D5, 0x05D6, 0x05D7,
        0x05D8, 0x05D9, 0x05DA, 0x05DB, 0x05DC, 0x05DD, 0x05DE, 0x05DF,
        0x05E0, 0x05E1, 0x05E2, 0x05E3, 0x05E4, 0x05E5, 0x05E6, 0x05E7,
        0x05E8, 0x05E9, 0x05EA, 0x0000, 0x0000, 0x200E, 0x200F, 0x0000,
    };
    // Windows-1256, bytes 0x80..0xFF (0 = not defined in the code page)
    const char16_t CP1256[128] = {
        0x20AC, 0x067E, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0679, 0x2039, 0x0152, 0x0686, 0x0698, 0x0688,
        0x06AF, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x06A9, 0x2122, 0x0691, 0x203A, 0x0153, 0x200C, 0x200D, 0x06BA,
        0x00A0, 0x060C, 0x00A2, 0x00A3, 0x00A4, 0x00A5, 0x00A6, 0x00A7,
        0x00A8, 0x00A9, 0x06BE, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x00AF,
        0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
        0x00B8, 0x00B9, 0x061B, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x061F,
        0x06C1, 0x0621, 0x0622, 0x0623, 0x0624, 0x0625, 0x0626, 0x0627,
        0x0628, 0x0629, 0x062A, 0x062B, 0x062C, 0x062D, 0x062E, 0x062F,
        0x0630, 0x0631, 0x0632, 0x0633, 0x0634, 0x0635, 0x0636, 0x00D7,
        0x0637, 0x0638, 0x0639, 0x063A, 0x0640, 0x0641, 0x0642, 0x0643,
        0x00E0, 0x0644, 0x00E2, 0x0645, 0x0646, 0x0647, 0x0648, 0x00E7,
        0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x0649, 0x064A, 0x00EE, 0x00EF,
        0x064B, 0x064C, 0x064D, 0x064E, 0x00F4, 0x064F, 0x0650, 0x00F7,
        0x0651, 0x00F9, 0x0652, 0x00FB, 0x00FC, 0x200E, 0x200F, 0x06D2,
    };

    // Windows-1257 (Baltic: Latvian, Lithuanian, Estonian), bytes 0x80..0xFF (0 = not defined in the code page)
    const char16_t CP1257[128] = {
        0x20AC, 0x0000, 0x201A, 0x0000, 0x201E, 0x2026, 0x2020, 0x2021,
        0x0000, 0x2030, 0x0000, 0x2039, 0x0000, 0x00A8, 0x02C7, 0x00B8,
        0x0000, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x0000, 0x2122, 0x0000, 0x203A, 0x0000, 0x00AF, 0x02DB, 0x0000,
        0x00A0, 0x0000, 0x00A2, 0x00A3, 0x00A4, 0x0000, 0x00A6, 0x00A7,
        0x00D8, 0x00A9, 0x0156, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x00C6,
        0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
        0x00F8, 0x00B9, 0x0157, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x00E6,
        0x0104, 0x012E, 0x0100, 0x0106, 0x00C4, 0x00C5, 0x0118, 0x0112,
        0x010C, 0x00C9, 0x0179, 0x0116, 0x0122, 0x0136, 0x012A, 0x013B,
        0x0160, 0x0143, 0x0145, 0x00D3, 0x014C, 0x00D5, 0x00D6, 0x00D7,
        0x0172, 0x0141, 0x015A, 0x016A, 0x00DC, 0x017B, 0x017D, 0x00DF,
        0x0105, 0x012F, 0x0101, 0x0107, 0x00E4, 0x00E5, 0x0119, 0x0113,
        0x010D, 0x00E9, 0x017A, 0x0117, 0x0123, 0x0137, 0x012B, 0x013C,
        0x0161, 0x0144, 0x0146, 0x00F3, 0x014D, 0x00F5, 0x00F6, 0x00F7,
        0x0173, 0x0142, 0x015B, 0x016B, 0x00FC, 0x017C, 0x017E, 0x02D9,
    };

    using subtext::Charset;

    // the legacy code pages, in the order ties are broken without a language hint (Western first: for text without
    // Turkish letters Windows-1252 and Windows-1254 give the same characters)
    const Charset LEGACY[] = {Charset::Cp1252, Charset::Cp1254, Charset::Cp1250, Charset::Cp1251, Charset::Cp1253,
                              Charset::Cp1256, Charset::Cp1255, Charset::Cp1257};
    constexpr int LEGACY_COUNT = (int) (sizeof(LEGACY) / sizeof(LEGACY[0]));

    struct Freq {
        char16_t c;
        float percent;   // share among the non-ASCII characters of typical subtitles in the code page's languages
    };

    // Approximate letter frequencies. They only have to rank the code pages' readings of the same bytes, so rough
    // values are enough: what matters is that a code page's own common letters score high and the letters another
    // code page would produce from those bytes score low.
    const Freq WESTERN[] = {   // French, German, Spanish, Portuguese, Italian, Dutch, Nordic
            {0xE9, 25}, {0xE8, 4}, {0xEA, 2}, {0xEB, 0.5f}, {0xE0, 5}, {0xE2, 1}, {0xE4, 5}, {0xE1, 4}, {0xE3, 1.5f},
            {0xE5, 1.5f}, {0xE6, 0.8f}, {0xE7, 2}, {0xED, 3}, {0xEC, 0.4f}, {0xEE, 0.4f}, {0xEF, 0.3f}, {0xF1, 2},
            {0xF3, 4}, {0xF2, 0.4f}, {0xF4, 0.6f}, {0xF6, 4}, {0xF5, 0.5f}, {0xF8, 1.2f}, {0xFA, 1.5f}, {0xF9, 0.3f},
            {0xFB, 0.2f}, {0xFC, 4}, {0xDF, 1.5f}, {0x153, 0.2f}, {0xFF, 0.05f}, {0xC9, 0.8f}, {0xC8, 0.1f},
            {0xCA, 0.05f}, {0xC0, 0.3f}, {0xC2, 0.05f}, {0xC4, 0.3f}, {0xC1, 0.2f}, {0xC3, 0.05f}, {0xC5, 0.1f},
            {0xC6, 0.05f}, {0xC7, 0.1f}, {0xCD, 0.1f}, {0xCE, 0.02f}, {0xD1, 0.1f}, {0xD3, 0.2f}, {0xD4, 0.05f},
            {0xD6, 0.3f}, {0xD8, 0.1f}, {0xDA, 0.1f}, {0xDC, 0.3f}, {0x152, 0.01f}, {0x178, 0.01f}, {0xFD, 0.05f},
            {0xF0, 0.05f}, {0xFE, 0.05f}, {0xDD, 0.01f}, {0xD0, 0.01f}, {0xDE, 0.01f}, {0x161, 0.05f}, {0x17E, 0.05f},
            {0x160, 0.02f}, {0x17D, 0.02f}, {0x192, 0.01f}, {0xAA, 0.1f}, {0xBA, 0.2f}, {0xCB, 0.01f}, {0xCF, 0.01f},
            {0xCC, 0.01f}, {0xD2, 0.01f}, {0xD9, 0.01f}, {0xDB, 0.01f}, {0xD5, 0.01f}};

    const Freq TURKISH[] = {
            {0x131, 28}, {0xFC, 12}, {0x15F, 10}, {0xE7, 8}, {0x11F, 7}, {0xF6, 6}, {0x130, 3}, {0x15E, 1.5f},
            {0xC7, 1}, {0xDC, 0.8f}, {0xD6, 0.6f}, {0x11E, 0.05f}, {0xE2, 0.8f}, {0xEE, 0.2f}, {0xFB, 0.2f},
            {0xE9, 0.1f}, {0xE4, 0.05f}, {0xE1, 0.05f}, {0xE8, 0.05f}, {0xE0, 0.05f}, {0xEA, 0.05f}, {0xF4, 0.05f},
            {0xC2, 0.02f}};

    const Freq CENTRAL[] = {   // Polish, Czech, Slovak, Hungarian, Croatian, Slovenian, Romanian
            {0xE1, 6}, {0xE9, 5}, {0xED, 5}, {0xF3, 4}, {0xFA, 1}, {0xFD, 3}, {0x10D, 4}, {0x159, 2}, {0x11B, 3},
            {0x16F, 1}, {0x161, 4}, {0x17E, 3}, {0x165, 0.5f}, {0x10F, 0.3f}, {0x148, 0.5f}, {0x105, 2}, {0x119, 2},
            {0x142, 3}, {0x15B, 1.5f}, {0x17A, 0.3f}, {0x17C, 1.5f}, {0x107, 1.5f}, {0x144, 1}, {0x151, 1.5f},
            {0x171, 0.5f}, {0xF6, 1.5f}, {0xFC, 0.8f}, {0xE4, 0.2f}, {0x103, 1.5f}, {0xE2, 0.5f}, {0xEE, 0.5f},
            {0x15F, 1}, {0x163, 1}, {0x111, 0.5f}, {0x155, 0.02f}, {0x13A, 0.02f}, {0x13E, 0.3f}, {0xF4, 0.2f},
            {0x10C, 0.3f}, {0x160, 0.4f}, {0x17D, 0.3f}, {0x141, 0.2f}, {0x15A, 0.1f}, {0x17B, 0.1f}, {0x106, 0.02f},
            {0xC1, 0.1f}, {0xC9, 0.1f}, {0xCD, 0.05f}, {0xD3, 0.05f}, {0xDA, 0.1f}, {0xDD, 0.02f}, {0x158, 0.05f},
            {0x11A, 0.01f}, {0x16E, 0.01f}, {0x150, 0.02f}, {0x170, 0.01f}, {0xD6, 0.05f}, {0xDC, 0.03f},
            {0x102, 0.02f}, {0xCE, 0.05f}, {0x15E, 0.05f}, {0x162, 0.05f}, {0x110, 0.05f}, {0x10E, 0.01f},
            {0x164, 0.01f}, {0x147, 0.01f}, {0x104, 0.01f}, {0x118, 0.01f}, {0x179, 0.01f}, {0x143, 0.01f},
            {0xE7, 0.05f}, {0xC7, 0.01f}, {0xDF, 0.01f}, {0x13D, 0.01f}};

    const Freq CYRILLIC[] = {   // Russian, Ukrainian, Bulgarian, Serbian, Macedonian, Belarusian
            {0x430, 8}, {0x431, 1.6f}, {0x432, 4.5f}, {0x433, 1.7f}, {0x434, 3}, {0x435, 8.5f}, {0x436, 0.9f},
            {0x437, 1.6f}, {0x438, 7.4f}, {0x439, 1.2f}, {0x43A, 3.5f}, {0x43B, 4.3f}, {0x43C, 3.2f}, {0x43D, 6.7f},
            {0x43E, 11}, {0x43F, 2.8f}, {0x440, 4.7f}, {0x441, 5.5f}, {0x442, 6.3f}, {0x443, 2.6f}, {0x444, 0.3f},
            {0x445, 1}, {0x446, 0.5f}, {0x447, 1.4f}, {0x448, 0.7f}, {0x449, 0.4f}, {0x44A, 0.04f}, {0x44B, 1.9f},
            {0x44C, 1.7f}, {0x44D, 0.3f}, {0x44E, 0.6f}, {0x44F, 2}, {0x451, 0.1f}, {0x456, 0.3f}, {0x457, 0.1f},
            {0x454, 0.1f}, {0x491, 0.01f}, {0x452, 0.05f}, {0x458, 0.1f}, {0x459, 0.05f}, {0x45A, 0.05f},
            {0x45B, 0.05f}, {0x45F, 0.02f}, {0x45E, 0.05f},
            {0x410, 0.4f}, {0x411, 0.2f}, {0x412, 0.3f}, {0x413, 0.1f}, {0x414, 0.3f}, {0x415, 0.1f}, {0x416, 0.05f},
            {0x417, 0.1f}, {0x418, 0.3f}, {0x419, 0.01f}, {0x41A, 0.3f}, {0x41B, 0.1f}, {0x41C, 0.3f}, {0x41D, 0.3f},
            {0x41E, 0.3f}, {0x41F, 0.4f}, {0x420, 0.1f}, {0x421, 0.3f}, {0x422, 0.3f}, {0x423, 0.1f}, {0x424, 0.05f},
            {0x425, 0.05f}, {0x426, 0.02f}, {0x427, 0.2f}, {0x428, 0.05f}, {0x429, 0.01f}, {0x42A, 0.001f},
            {0x42B, 0.001f}, {0x42C, 0.001f}, {0x42D, 0.1f}, {0x42E, 0.02f}, {0x42F, 0.3f}, {0x401, 0.01f},
            {0x406, 0.02f}, {0x407, 0.01f}, {0x404, 0.01f}};

    const Freq GREEK[] = {
            {0x3B1, 11.5f}, {0x3B2, 0.6f}, {0x3B3, 1.8f}, {0x3B4, 1.8f}, {0x3B5, 7.5f}, {0x3B6, 0.3f}, {0x3B7, 4.5f},
            {0x3B8, 1.2f}, {0x3B9, 8}, {0x3BA, 4}, {0x3BB, 2.8f}, {0x3BC, 3.3f}, {0x3BD, 7}, {0x3BE, 0.4f},
            {0x3BF, 9.5f}, {0x3C0, 4}, {0x3C1, 4.5f}, {0x3C2, 3}, {0x3C3, 4.5f}, {0x3C4, 8}, {0x3C5, 3.8f},
            {0x3C6, 0.8f}, {0x3C7, 1.1f}, {0x3C8, 0.2f}, {0x3C9, 1.8f}, {0x3AC, 2}, {0x3AD, 1.8f}, {0x3AE, 1.2f},
            {0x3AF, 2}, {0x3CC, 2}, {0x3CD, 1}, {0x3CE, 0.8f}, {0x3CA, 0.05f}, {0x3CB, 0.02f}, {0x390, 0.01f},
            {0x3B0, 0.01f}, {0x391, 0.3f}, {0x392, 0.05f}, {0x393, 0.1f}, {0x394, 0.1f}, {0x395, 0.3f}, {0x396, 0.02f},
            {0x397, 0.1f}, {0x398, 0.1f}, {0x399, 0.1f}, {0x39A, 0.3f}, {0x39B, 0.05f}, {0x39C, 0.3f}, {0x39D, 0.1f},
            {0x39E, 0.02f}, {0x39F, 0.3f}, {0x3A0, 0.3f}, {0x3A1, 0.02f}, {0x3A3, 0.3f}, {0x3A4, 0.3f}, {0x3A5, 0.05f},
            {0x3A6, 0.05f}, {0x3A7, 0.05f}, {0x3A8, 0.01f}, {0x3A9, 0.02f}, {0x386, 0.05f}, {0x388, 0.1f},
            {0x389, 0.02f}, {0x38A, 0.01f}, {0x38C, 0.05f}, {0x38E, 0.01f}, {0x38F, 0.01f}};

    const Freq BALTIC[] = {   // Latvian, Lithuanian, Estonian
            {0x101, 12}, {0x113, 6}, {0x12B, 7}, {0x16B, 4}, {0x161, 8}, {0x17E, 5}, {0x10D, 4}, {0x146, 2},
            {0x13C, 2}, {0x137, 1.5f}, {0x123, 1}, {0x105, 3}, {0x119, 1.5f}, {0x117, 4}, {0x12F, 3}, {0x173, 3},
            {0xE4, 5}, {0xF5, 3}, {0xF6, 1.5f}, {0xFC, 1.5f}, {0x100, 0.2f}, {0x160, 0.5f}, {0x17D, 0.2f},
            {0x10C, 0.2f}, {0x112, 0.05f}, {0x12A, 0.05f}, {0x16A, 0.05f}, {0x104, 0.05f}, {0x116, 0.05f},
            {0x12E, 0.05f}, {0x172, 0.02f}, {0xC4, 0.1f}, {0xD5, 0.05f}, {0xD6, 0.05f}, {0xDC, 0.05f},
            {0x145, 0.02f}, {0x13B, 0.02f}, {0x136, 0.02f}, {0x122, 0.02f}, {0x118, 0.02f}};

    const Freq HEBREW[] = {
            {0x5D0, 6}, {0x5D1, 4.5f}, {0x5D2, 1}, {0x5D3, 2.5f}, {0x5D4, 9}, {0x5D5, 10}, {0x5D6, 0.8f},
            {0x5D7, 2.2f}, {0x5D8, 0.8f}, {0x5D9, 11}, {0x5DA, 0.5f}, {0x5DB, 2.5f}, {0x5DC, 7}, {0x5DD, 2},
            {0x5DE, 5.5f}, {0x5DF, 1.5f}, {0x5E0, 3.5f}, {0x5E1, 1}, {0x5E2, 2.5f}, {0x5E3, 0.3f}, {0x5E4, 1.5f},
            {0x5E5, 0.3f}, {0x5E6, 1}, {0x5E7, 2}, {0x5E8, 5}, {0x5E9, 4}, {0x5EA, 5.5f}};

    const Freq ARABIC[] = {   // Arabic, Persian, Urdu
            {0x627, 13}, {0x644, 11}, {0x64A, 7}, {0x645, 6}, {0x648, 6}, {0x646, 5.5f}, {0x647, 5}, {0x631, 4.5f},
            {0x62A, 4.5f}, {0x628, 4}, {0x639, 3.5f}, {0x643, 3}, {0x62F, 3}, {0x641, 2.5f}, {0x642, 2}, {0x633, 2},
            {0x623, 2}, {0x629, 2}, {0x62D, 2}, {0x62C, 1.3f}, {0x649, 1.3f}, {0x630, 1}, {0x625, 1}, {0x634, 1},
            {0x62E, 1}, {0x635, 0.8f}, {0x632, 0.5f}, {0x637, 0.6f}, {0x636, 0.5f}, {0x63A, 0.4f}, {0x62B, 0.4f},
            {0x638, 0.2f}, {0x622, 0.2f}, {0x626, 0.3f}, {0x624, 0.1f}, {0x621, 0.3f}, {0x67E, 0.3f}, {0x686, 0.3f},
            {0x698, 0.05f}, {0x6A9, 0.3f}, {0x6AF, 0.3f}, {0x6CC, 0.3f}, {0x6C1, 0.05f}, {0x6D2, 0.05f},
            {0x6BA, 0.05f}, {0x679, 0.05f}, {0x688, 0.05f}, {0x691, 0.05f}, {0x6BE, 0.05f}, {0x64B, 0.2f},
            {0x64C, 0.2f}, {0x64D, 0.2f}, {0x64E, 0.2f}, {0x64F, 0.2f}, {0x650, 0.2f}, {0x651, 0.2f}, {0x652, 0.2f},
            {0x640, 0.1f}};

    struct Page {
        Charset charset;
        const char16_t *table;
        const Freq *freq;
        size_t freqCount;
    };

#define V7_PAGE(cs, tab, f) {cs, tab, f, sizeof(f) / sizeof(f[0])}
    const Page PAGES[] = {
            V7_PAGE(Charset::Cp1250, CP1250, CENTRAL), V7_PAGE(Charset::Cp1251, CP1251, CYRILLIC),
            V7_PAGE(Charset::Cp1252, CP1252, WESTERN), V7_PAGE(Charset::Cp1253, CP1253, GREEK),
            V7_PAGE(Charset::Cp1254, CP1254, TURKISH), V7_PAGE(Charset::Cp1255, CP1255, HEBREW),
            V7_PAGE(Charset::Cp1256, CP1256, ARABIC), V7_PAGE(Charset::Cp1257, CP1257, BALTIC)};
#undef V7_PAGE

    const Page *pageOf(Charset charset) {
        for (const auto &p: PAGES) {
            if (p.charset == charset) {
                return &p;
            }
        }
        return nullptr;
    }

    // letters of the scripts the code pages carry (Latin incl. Extended-A/B, Greek, Cyrillic, Hebrew incl. points,
    // Arabic incl. Persian / Urdu letters and marks); punctuation, symbols and format characters are not letters
    bool isLetter(char32_t u) {
        if (u == 0xAA || u == 0xBA) {
            return true;   // ª º (Spanish / Portuguese ordinals)
        }
        if (u >= 0xC0 && u <= 0x24F) {
            return u != 0xD7 && u != 0xF7;
        }
        if (u >= 0x370 && u <= 0x3FF) {
            return u != 0x375 && u != 0x37E && u != 0x384 && u != 0x385 && u != 0x387;
        }
        if (u >= 0x400 && u <= 0x4FF) {
            return true;
        }
        if (u >= 0x5B0 && u <= 0x5EA) {
            return u != 0x5BE && u != 0x5C0 && u != 0x5C3 && u != 0x5C6;
        }
        if (u >= 0x620 && u <= 0x6FF) {
            return !(u == 0x6D4 || (u >= 0x660 && u <= 0x66D) || (u >= 0x6F0 && u <= 0x6F9));
        }
        return false;
    }

    // lower-case letters (the scripts with case: Latin, Greek, Cyrillic)
    bool isLowerLetter(char32_t u) {
        if (u >= 0xDF && u <= 0xFF) {
            return u != 0xF7;
        }
        if ((u >= 0x100 && u <= 0x137) || (u >= 0x14A && u <= 0x177)) {
            return u % 2 == 1;
        }
        if ((u >= 0x139 && u <= 0x148) || (u >= 0x179 && u <= 0x17E)) {
            return u % 2 == 0;
        }
        return u == 0x138 || u == 0x149 || u == 0x17F || (u >= 0x3AC && u <= 0x3CE) || (u >= 0x430 && u <= 0x45F)
               || u == 0x491;
    }

    // the score of one occurrence of a byte as a code page reads it (natural log of its letter frequency); computed once
    struct Weights {
        float letter[LEGACY_COUNT][128];
        bool isLetterByte[LEGACY_COUNT][128];
        bool isLowerByte[LEGACY_COUNT][128];
        bool nonLatinByte[LEGACY_COUNT][128];   // a letter of another script (Greek, Cyrillic, Hebrew, Arabic)
        bool finalForm[LEGACY_COUNT][128];      // a Hebrew final letter (ך ם ן ף ץ): only ever at the end of a word
        bool strayAccent[LEGACY_COUNT][128];    // a spacing accent (ˇ ˘ ˙ ˛ ˝ ¸ ˆ ˜ ¨): never written beside a letter
        bool defined[LEGACY_COUNT][128];

        Weights() {
            for (int p = 0; p < LEGACY_COUNT; p++) {
                const Page *page = pageOf(LEGACY[p]);
                for (int b = 0; b < 128; b++) {
                    char16_t u = page->table[b];
                    defined[p][b] = u != 0;
                    isLetterByte[p][b] = u != 0 && isLetter(u);
                    isLowerByte[p][b] = isLetterByte[p][b] && isLowerLetter(u);
                    nonLatinByte[p][b] = isLetterByte[p][b] && u >= 0x370;
                    finalForm[p][b] = u == 0x5DA || u == 0x5DD || u == 0x5DF || u == 0x5E3 || u == 0x5E5;
                    strayAccent[p][b] = u == 0x2C7 || u == 0x2D8 || u == 0x2D9 || u == 0x2DB || u == 0x2DD || u == 0xB8
                                        || u == 0x2C6 || u == 0x2DC || u == 0xA8;   // (not ´: an apostrophe stand-in)
                    float f = 0;
                    for (size_t i = 0; i < page->freqCount; i++) {
                        if (page->freq[i].c == u) {
                            f = page->freq[i].percent;
                            break;
                        }
                    }
                    letter[p][b] = std::log(f + 0.01f);
                }
            }
        }
    };

    const Weights &weights() {
        static const Weights w;
        return w;
    }

    // how often each high byte occurs, and how often inside a word (letters or high bytes on both sides)
    struct Histogram {
        int count[128] = {};
        int inWord[128] = {};
        int beforeCapital[128] = {};   // directly followed by an ASCII capital ("¿Qué", "¡No")
        int beforeLetter[128] = {};    // directly followed by a letter or another high byte
        int besideLetter[128] = {};    // a letter or another high byte on at least one side
        int besideAscii[128] = {};     // next to an ASCII letter (inside a Latin word: "allé", "weiß")
        int total = 0;
    };

    bool letterish(unsigned char c) {
        return c >= 0x80 || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    }

    // only the bytes `mask` marks (nullptr: every high byte)
    Histogram histogram(const std::string &bytes, const std::vector<bool> *mask) {
        Histogram h;
        const size_t n = bytes.size();
        for (size_t i = 0; i < n; i++) {
            unsigned char c = (unsigned char) bytes[i];
            if (c < 0x80 || (mask != nullptr && !(*mask)[i])) {
                continue;
            }
            h.count[c - 0x80]++;
            h.total++;
            bool before = i > 0 && letterish((unsigned char) bytes[i - 1]);
            bool after = i + 1 < n && letterish((unsigned char) bytes[i + 1]);
            if (before && after) {
                h.inWord[c - 0x80]++;
            }
            if (i + 1 < n && bytes[i + 1] >= 'A' && bytes[i + 1] <= 'Z') {
                h.beforeCapital[c - 0x80]++;
            }
            if (after) {
                h.beforeLetter[c - 0x80]++;
            }
            if (before || after) {
                h.besideLetter[c - 0x80]++;
            }
            if ((before && (unsigned char) bytes[i - 1] < 0x80) || (after && (unsigned char) bytes[i + 1] < 0x80)) {
                h.besideAscii[c - 0x80]++;
            }
        }
        return h;
    }

    constexpr float UNDEFINED_PENALTY = -8.0f;   // per occurrence of a byte the code page does not define
    constexpr float SYMBOL_PENALTY = -6.0f;      // per occurrence of a symbol between two letters
    constexpr float CASE_PENALTY = -4.0f;        // per lower-case letter directly before a capital ("żDónde")
    constexpr float MIX_PENALTY = -5.0f;         // per Greek / Cyrillic / Hebrew / Arabic letter beside a Latin one
    constexpr float FINAL_PENALTY = -5.0f;       // per Hebrew final letter directly followed by a letter ("Он" -> "־ם")
    constexpr float HINT_BONUS = 1.5f;           // per differing occurrence, for the hinted code page
    // the same between two Latin code pages (Windows-1250 / 1252 / 1254): their readings of the same bytes are all
    // plausible letters ("très" / "trčs"), so a known language has to decide; against another script the letters
    // themselves are strong evidence and the hint only settles close calls
    constexpr float LATIN_HINT_BONUS = 5.0f;
    // without a hint, per differing occurrence: Windows-1257 (Baltic) subtitles are rare, and a lone "ğ" read as "š"
    // must not turn a short Turkish file into a Baltic one ("Doğru" -> "Došru"); real Baltic text still wins
    // clearly (ā ē ī ū ņ ļ ķ ģ are rare or undefined in the other code pages)
    constexpr float RARE_PAGE_PRIOR = -1.0f;

    float prior(Charset c) {
        return c == Charset::Cp1257 ? RARE_PAGE_PRIOR : 0.0f;
    }

    float byteScore(const Weights &w, int page, int b, const Histogram &h) {
        if (!w.defined[page][b]) {
            return UNDEFINED_PENALTY * (float) h.count[b];
        }
        if (w.isLetterByte[page][b]) {
            float s = w.letter[page][b] * (float) h.count[b];
            if (w.isLowerByte[page][b]) {
                s += CASE_PENALTY * (float) h.beforeCapital[b];
            }
            if (w.nonLatinByte[page][b]) {
                s += MIX_PENALTY * (float) h.besideAscii[b];
            }
            if (w.finalForm[page][b]) {
                s += FINAL_PENALTY * (float) h.beforeLetter[b];
            }
            return s;
        }
        if (w.strayAccent[page][b]) {
            return SYMBOL_PENALTY * (float) h.besideLetter[b];   // "ˇVámonos" (Windows-1250) for "¡Vámonos"
        }
        return SYMBOL_PENALTY * (float) h.inWord[b];
    }

    bool latinPage(Charset c) {
        return c == Charset::Cp1250 || c == Charset::Cp1252 || c == Charset::Cp1254 || c == Charset::Cp1257;
    }

    // Pairwise comparison over the bytes two code pages read differently; the code page with the most wins is the
    // answer, a tie goes to the hint, then to the larger total margin, then to the order of LEGACY.
    // Code pages that read every byte present the same way produce the same text and count as one candidate
    // (represented by the one whose letter statistics fit best). Otherwise such look-alikes split the comparisons and
    // a third code page that narrowly beats each of them wins: German "weiß" (ß in 1250, 1252 and 1254) read as
    // Arabic "weiك".
    Charset chooseLegacy(const Histogram &h, const std::string &languageHint) {
        Charset hinted = Charset::Utf8;
        bool haveHint = subtext::codePageFor(languageHint, hinted);
        if (h.total == 0) {
            return haveHint ? hinted : Charset::Cp1252;
        }
        const Weights &w = weights();
        const char16_t *table[LEGACY_COUNT];
        float total[LEGACY_COUNT] = {};
        for (int p = 0; p < LEGACY_COUNT; p++) {
            table[p] = pageOf(LEGACY[p])->table;
            for (int b = 0; b < 128; b++) {
                if (h.count[b] != 0) {
                    total[p] += byteScore(w, p, b, h);
                }
            }
        }
        int rep[LEGACY_COUNT];
        for (int p = 0; p < LEGACY_COUNT; p++) {
            rep[p] = p;
            for (int q = 0; q < LEGACY_COUNT; q++) {
                bool same = true;
                for (int b = 0; b < 128 && same; b++) {
                    same = h.count[b] == 0 || table[p][b] == table[q][b];
                }
                if (same && (total[q] > total[rep[p]] + 0.0001f
                             || (total[q] > total[rep[p]] - 0.0001f && q < rep[p]))) {
                    rep[p] = q;
                }
            }
        }
        int hintedRep = -1;
        for (int p = 0; p < LEGACY_COUNT && haveHint; p++) {
            if (LEGACY[p] == hinted) {
                hintedRep = rep[p];
            }
        }
        int wins[LEGACY_COUNT] = {};
        float margin[LEGACY_COUNT] = {};   // summed score differences: breaks a tie in wins
        for (int a = 0; a < LEGACY_COUNT; a++) {
            for (int c = a + 1; c < LEGACY_COUNT; c++) {
                if (rep[a] != a || rep[c] != c) {
                    continue;
                }
                float sa = 0;
                float sc = 0;
                int differing = 0;
                for (int b = 0; b < 128; b++) {
                    if (h.count[b] == 0 || table[a][b] == table[c][b]) {
                        continue;
                    }
                    differing += h.count[b];
                    sa += byteScore(w, a, b, h);
                    sc += byteScore(w, c, b, h);
                }
                if (hintedRep == a || hintedRep == c) {
                    float bonus = (latinPage(LEGACY[a]) && latinPage(LEGACY[c]) ? LATIN_HINT_BONUS : HINT_BONUS)
                                  * (float) differing;
                    (hintedRep == a ? sa : sc) += bonus;
                } else if (!haveHint) {
                    sa += prior(LEGACY[a]) * (float) differing;
                    sc += prior(LEGACY[c]) * (float) differing;
                }
                if (sa > sc) {
                    wins[a]++;
                } else if (sc > sa) {
                    wins[c]++;
                }
                margin[a] += sa - sc;
                margin[c] += sc - sa;
            }
        }
        int best = -1;
        for (int p = 0; p < LEGACY_COUNT; p++) {
            if (rep[p] == p && (best < 0 || wins[p] > wins[best]
                                || (wins[p] == wins[best] && margin[p] > margin[best] + 0.001f))) {
                best = p;
            }
        }
        if (hintedRep >= 0 && (hintedRep == best || wins[hintedRep] == wins[best])) {
            return hinted;   // (the hinted code page reads the bytes like the winner, or ties with it)
        }
        return LEGACY[best];
    }

    // the length of the valid UTF-8 sequence at i (0 = not one)
    size_t utf8Sequence(const std::string &s, size_t i) {
        const unsigned char c = (unsigned char) s[i];
        if (c < 0x80) {
            return 1;
        }
        size_t len;
        char32_t cp;
        if (c >= 0xC2 && c <= 0xDF) {
            len = 2;
            cp = c & 0x1F;
        } else if (c >= 0xE0 && c <= 0xEF) {
            len = 3;
            cp = c & 0x0F;
        } else if (c >= 0xF0 && c <= 0xF4) {
            len = 4;
            cp = c & 0x07;
        } else {
            return 0;
        }
        if (i + len > s.size()) {
            return 0;
        }
        for (size_t k = 1; k < len; k++) {
            unsigned char cc = (unsigned char) s[i + k];
            if ((cc & 0xC0) != 0x80) {
                return 0;
            }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if ((len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF))
            || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return 0;   // overlong, out of range, surrogate
        }
        return len;
    }

    struct Utf8Scan {
        size_t multiByte = 0;   // valid sequences of 2-4 bytes
        size_t invalid = 0;     // bytes that start no valid sequence
    };

    Utf8Scan scanUtf8(const std::string &s, std::vector<bool> *invalidMask) {
        Utf8Scan r;
        if (invalidMask) {
            invalidMask->assign(s.size(), false);
        }
        size_t i = 0;
        while (i < s.size()) {
            size_t len = utf8Sequence(s, i);
            if (len == 0) {
                r.invalid++;
                if (invalidMask) {
                    (*invalidMask)[i] = true;
                }
                i++;
                continue;
            }
            if (len > 1) {
                r.multiByte++;
            }
            i += len;
        }
        return r;
    }

    void appendUtf8(std::string &out, char32_t cp) {
        if (cp < 0x80) {
            out += (char) cp;
        } else {
            out += utf8::encode(cp);
        }
    }

    // the code point of the valid sequence of `len` bytes at i
    char32_t sequenceValue(const std::string &s, size_t i, size_t len) {
        static const unsigned char LEAD[5] = {0, 0x7F, 0x1F, 0x0F, 0x07};
        char32_t cp = (unsigned char) s[i] & LEAD[len];
        for (size_t k = 1; k < len; k++) {
            cp = (cp << 6) | ((unsigned char) s[i + k] & 0x3F);
        }
        return cp;
    }

    // NG18-FIX2: what UTF-8 a subtitle file in a Latin code page can carry unchanged: punctuation and symbols
    // (U+2000-U+2BFF: quotes, dashes, the ellipsis, the euro, the music note) and pictographs (U+1F000-U+1FAFF). Read
    // with a Latin code page these are "â" or "ð" / "ğ" followed by two or three symbols, which no language writes.
    bool carriedUnchanged(char32_t cp) {
        return (cp >= 0x2000 && cp <= 0x2BFF) || (cp >= 0x1F000 && cp <= 0x1FAFF);
    }

    // the length of such a sequence at i, 0 if there is none
    size_t embeddedUtf8(const std::string &s, size_t i) {
        const unsigned char c = (unsigned char) s[i];
        if (c != 0xE2 && c != 0xF0) {
            return 0;
        }
        const size_t len = utf8Sequence(s, i);
        return len >= 3 && carriedUnchanged(sequenceValue(s, i, len)) ? len : 0;
    }

    bool startsWith(const std::string &s, const char *prefix) {
        return s.compare(0, strlen(prefix), prefix) == 0;
    }

    std::string lowerAscii(const std::string &s) {
        std::string out = s;
        for (char &c: out) {
            if (c >= 'A' && c <= 'Z') {
                c = (char) (c - 'A' + 'a');
            }
        }
        return out;
    }

    bool isDigit(char c) {
        return c >= '0' && c <= '9';
    }

    // "H:MM:SS,mmm" / "HH:MM:SS.mmm" at s[i]; i moves past it
    bool srtTime(const std::string &s, size_t &i) {
        size_t start = i;
        size_t d = 0;
        while (i < s.size() && isDigit(s[i]) && d < 3) {
            i++;
            d++;
        }
        if (d == 0 || i >= s.size() || s[i] != ':') {
            i = start;
            return false;
        }
        i++;
        for (int part = 0; part < 2; part++) {
            if (i + 2 > s.size() || !isDigit(s[i]) || !isDigit(s[i + 1])) {
                i = start;
                return false;
            }
            i += 2;
            if (part == 0) {
                if (i >= s.size() || s[i] != ':') {
                    i = start;
                    return false;
                }
                i++;
            }
        }
        if (i >= s.size() || (s[i] != ',' && s[i] != '.')) {
            i = start;
            return false;
        }
        i++;
        d = 0;
        while (i < s.size() && isDigit(s[i]) && d < 3) {
            i++;
            d++;
        }
        if (d == 0) {
            i = start;
            return false;
        }
        return true;
    }

    bool srtTimingLine(const std::string &line) {
        size_t i = 0;
        if (!srtTime(line, i)) {
            return false;
        }
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            i++;
        }
        if (line.compare(i, 3, "-->") != 0) {
            return false;
        }
        i += 3;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            i++;
        }
        return srtTime(line, i);
    }

    size_t digitsAt(const std::string &s, size_t &i) {
        size_t d = 0;
        while (i < s.size() && isDigit(s[i])) {
            i++;
            d++;
        }
        return d;
    }

    // [10][25]text or [10][]text (MPL2: FFmpeg mpl2dec.c)
    bool mpl2Line(const std::string &line) {
        size_t i = 0;
        if (line.compare(0, 1, "[") != 0) {
            return false;
        }
        i = 1;
        if (!digitsAt(line, i) || line.compare(i, 2, "][") != 0) {
            return false;
        }
        i += 2;
        digitsAt(line, i);
        return line.compare(i, 1, "]") == 0;
    }

    // h:mm:ss then ':', '=' or ' ' (optionally with .cc first): VPlayer / TMPlayer, as FFmpeg vplayerdec.c reads them
    bool vplayerLine(const std::string &line) {
        size_t i = 0;
        size_t h = digitsAt(line, i);
        if (h == 0 || h > 3 || line.compare(i, 1, ":") != 0) {
            return false;
        }
        i++;
        size_t m = digitsAt(line, i);
        if (m == 0 || m > 2 || line.compare(i, 1, ":") != 0) {
            return false;
        }
        i++;
        size_t s = digitsAt(line, i);
        if (s == 0 || s > 2) {
            return false;
        }
        if (line.compare(i, 1, ".") == 0) {
            i++;
            size_t f = digitsAt(line, i);
            if (f == 0 || f > 2) {
                return false;
            }
        }
        return i < line.size() && (line[i] == ':' || line[i] == '=' || line[i] == ' ');
    }

    // 00:00:01.00,00:00:02.50 (SubViewer 2: FFmpeg subviewerdec.c)
    bool subViewerTimingLine(const std::string &line) {
        size_t i = 0;
        for (int half = 0; half < 2; half++) {
            for (int part = 0; part < 3; part++) {
                if (!digitsAt(line, i) || line.compare(i, 1, part < 2 ? ":" : ".") != 0) {
                    return false;
                }
                i++;
            }
            if (!digitsAt(line, i)) {
                return false;
            }
            if (half == 0) {
                if (line.compare(i, 1, ",") != 0) {
                    return false;
                }
                i++;
            }
        }
        return true;
    }

    bool microDvdLine(const std::string &line) {
        size_t i = 0;
        if (i >= line.size() || line[i] != '{') {
            return false;
        }
        i++;
        size_t d = 0;
        while (i < line.size() && isDigit(line[i])) {
            i++;
            d++;
        }
        if (d == 0 || i >= line.size() || line[i] != '}') {
            return false;
        }
        i++;
        if (i >= line.size() || line[i] != '{') {
            return false;
        }
        i++;
        while (i < line.size() && isDigit(line[i])) {
            i++;
        }
        return i < line.size() && line[i] == '}';
    }
}

namespace subtext {

    const char *charsetName(Charset charset) {
        switch (charset) {
            case Charset::Utf8:
                return "UTF-8";
            case Charset::Utf16Le:
                return "UTF-16LE";
            case Charset::Utf16Be:
                return "UTF-16BE";
            case Charset::Cp1250:
                return "Windows-1250";
            case Charset::Cp1251:
                return "Windows-1251";
            case Charset::Cp1252:
                return "Windows-1252";
            case Charset::Cp1253:
                return "Windows-1253";
            case Charset::Cp1254:
                return "Windows-1254";
            case Charset::Cp1255:
                return "Windows-1255";
            case Charset::Cp1256:
                return "Windows-1256";
            default:
                return "Windows-1257";
        }
    }

    bool codePageFor(const std::string &language, Charset &out) {
        if (!tracks::isKnownLanguage(language)) {
            return false;
        }
        const std::string code = tracks::normalizeLanguage(language);
        static const struct {
            const char *codes;
            Charset charset;
        } MAP[] = {
                {"tur aze", Charset::Cp1254},
                {"pol ces slk hun hrv bos slv ron", Charset::Cp1250},
                {"rus ukr bul mkd", Charset::Cp1251},
                {"ell", Charset::Cp1253},
                {"heb", Charset::Cp1255},
                {"ara fas urd", Charset::Cp1256},
                {"lav lit est", Charset::Cp1257},
                {"eng deu fra spa ita por nld swe nor dan fin isl cat ind msa sqi", Charset::Cp1252}};
        for (const auto &m: MAP) {
            const char *p = m.codes;
            while (*p) {
                const char *end = strchr(p, ' ');
                size_t n = end ? (size_t) (end - p) : strlen(p);
                if (code.size() == n && code.compare(0, n, p, n) == 0) {
                    out = m.charset;
                    return true;
                }
                p += n;
                while (*p == ' ') {
                    p++;
                }
            }
        }
        return false;   // Serbian (Latin or Cyrillic), Kurdish, ... and scripts no Windows code page carries
    }

    const char16_t *codePageTable(Charset charset) {
        const Page *p = pageOf(charset);
        return p ? p->table : nullptr;
    }

    bool validUtf8(const std::string &bytes) {
        return scanUtf8(bytes, nullptr).invalid == 0;
    }

    Charset detect(const std::string &bytes, const std::string &languageHint) {
        if (startsWith(bytes, "\xEF\xBB\xBF")) {
            return Charset::Utf8;
        }
        if (startsWith(bytes, "\xFF\xFE")) {
            return Charset::Utf16Le;
        }
        if (startsWith(bytes, "\xFE\xFF")) {
            return Charset::Utf16Be;
        }
        // UTF-16 without a mark: text in it has a zero byte beside almost every Latin character
        size_t n = std::min(bytes.size(), (size_t) 8192) & ~(size_t) 1;
        if (n >= 32) {
            size_t zeroEven = 0;
            size_t zeroOdd = 0;
            for (size_t i = 0; i < n; i += 2) {
                zeroEven += bytes[i] == 0;
                zeroOdd += bytes[i + 1] == 0;
            }
            size_t pairs = n / 2;
            if (zeroOdd * 10 >= pairs * 3 && zeroEven * 20 < pairs) {
                return Charset::Utf16Le;
            }
            if (zeroEven * 10 >= pairs * 3 && zeroOdd * 20 < pairs) {
                return Charset::Utf16Be;
            }
        }
        Utf8Scan scan = scanUtf8(bytes, nullptr);
        if (scan.invalid == 0) {
            return Charset::Utf8;
        }
        // mostly UTF-8 with a few stray single bytes (joined files, a hand edit in another editor): UTF-8, repaired
        if (scan.multiByte >= 3 && scan.multiByte >= 4 * scan.invalid) {
            return Charset::Utf8;
        }
        return chooseLegacy(histogram(bytes, nullptr), languageHint);
    }

    std::string toUtf8(const std::string &bytes, Charset charset, Charset fallback) {
        std::string out;
        out.reserve(bytes.size() + bytes.size() / 4);
        switch (charset) {
            case Charset::Utf8: {
                const char16_t *fb = codePageTable(fallback);
                size_t i = startsWith(bytes, "\xEF\xBB\xBF") ? 3 : 0;
                while (i < bytes.size()) {
                    size_t len = utf8Sequence(bytes, i);
                    if (len > 0) {
                        out.append(bytes, i, len);
                        i += len;
                        continue;
                    }
                    unsigned char c = (unsigned char) bytes[i];
                    char16_t u = fb ? fb[c - 0x80] : 0;
                    appendUtf8(out, u ? (char32_t) u : 0xFFFD);
                    i++;
                }
                return out;
            }
            case Charset::Utf16Le:
            case Charset::Utf16Be: {
                const bool le = charset == Charset::Utf16Le;
                size_t i = (startsWith(bytes, "\xFF\xFE") || startsWith(bytes, "\xFE\xFF")) ? 2 : 0;
                auto unit = [&bytes, le](size_t at) -> char32_t {
                    unsigned char a = (unsigned char) bytes[at];
                    unsigned char b = (unsigned char) bytes[at + 1];
                    return le ? (char32_t) (a | (b << 8)) : (char32_t) ((a << 8) | b);
                };
                while (i + 1 < bytes.size()) {
                    char32_t u = unit(i);
                    i += 2;
                    if (u >= 0xD800 && u <= 0xDBFF) {
                        if (i + 1 < bytes.size()) {
                            char32_t lo = unit(i);
                            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                                i += 2;
                                appendUtf8(out, 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00));
                                continue;
                            }
                        }
                        appendUtf8(out, 0xFFFD);
                    } else if (u >= 0xDC00 && u <= 0xDFFF) {
                        appendUtf8(out, 0xFFFD);
                    } else {
                        appendUtf8(out, u);
                    }
                }
                return out;
            }
            default: {
                const char16_t *table = codePageTable(charset);
                const bool latin = latinPage(charset);
                for (size_t i = 0; i < bytes.size(); i++) {
                    const unsigned char c = (unsigned char) bytes[i];
                    if (c < 0x80) {
                        out += (char) c;
                        continue;
                    }
                    // NG18-FIX2: a UTF-8 punctuation mark or symbol inside a Latin code page's text (a Turkish file
                    // with an editor's curly quotes) is kept as such; read with the code page it was "â€œ"
                    const size_t len = latin ? embeddedUtf8(bytes, i) : 0;
                    if (len > 0) {
                        out.append(bytes, i, len);
                        i += len - 1;
                        continue;
                    }
                    char16_t u = table ? table[c - 0x80] : 0;
                    appendUtf8(out, u ? (char32_t) u : 0xFFFD);
                }
                return out;
            }
        }
    }

    const char *formatName(Format format) {
        switch (format) {
            case Format::Srt:
                return "SubRip";
            case Format::WebVtt:
                return "WebVTT";
            case Format::Ass:
                return "ASS";
            case Format::MicroDvd:
                return "MicroDVD";
            case Format::Sami:
                return "SAMI";
            case Format::SubViewer:
                return "SubViewer";
            case Format::Mpl2:
                return "MPL2";
            case Format::VPlayer:
                return "VPlayer";
            default:
                return "?";
        }
    }

    const char *formatExtension(Format format) {
        switch (format) {
            case Format::Srt:
                return "srt";
            case Format::WebVtt:
                return "vtt";
            case Format::Ass:
                return "ass";
            case Format::MicroDvd:
            case Format::SubViewer:
                return "sub";
            case Format::Sami:
                return "smi";
            case Format::Mpl2:
            case Format::VPlayer:
                return "txt";
            default:
                return "";
        }
    }

    // the format and the offset where its subtitles begin (NG19: fromStart)
    Format detectAt(const std::string &text, size_t &begin) {
        size_t i = startsWith(text, "\xEF\xBB\xBF") ? 3 : 0;
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')) {
            i++;
        }
        begin = i;
        if (text.compare(i, 6, "WEBVTT") == 0) {
            return Format::WebVtt;
        }
        std::string head = lowerAscii(text.substr(i, 16384));
        if (head.find("[script info]") != std::string::npos || head.find("[v4+ styles]") != std::string::npos
            || head.find("[v4 styles]") != std::string::npos
            || (head.find("[events]") != std::string::npos && head.find("dialogue:") != std::string::npos)) {
            return Format::Ass;
        }
        const size_t sami = head.find("<sami");
        if (sami != std::string::npos && head.find("<sync", sami) != std::string::npos) {
            begin = i + sami;
            return Format::Sami;
        }
        const size_t information = text.find("[INFORMATION]", i);
        const size_t end = std::min(text.size(), i + (size_t) 65536);
        size_t pos = i;
        int lines = 0;
        int mpl2 = 0;
        int vplayer = 0;
        size_t firstMpl2 = 0;
        size_t firstVPlayer = 0;
        while (pos < end && lines < 4000) {
            size_t nl = text.find('\n', pos);
            size_t stop = nl == std::string::npos || nl > end ? end : nl;
            std::string line = text.substr(pos, stop - pos);
            size_t b = line.find_first_not_of(" \t");
            if (b != std::string::npos) {
                line = line.substr(b);
                if (srtTimingLine(line)) {
                    return Format::Srt;
                }
                if (microDvdLine(line)) {
                    return Format::MicroDvd;
                }
                if (subViewerTimingLine(line)) {
                    begin = information != std::string::npos && information < pos ? information : pos + b;
                    return Format::SubViewer;
                }
                if (mpl2Line(line)) {
                    firstMpl2 = mpl2++ == 0 ? pos + b : firstMpl2;
                    if (mpl2 == 3) {
                        begin = firstMpl2;
                        return Format::Mpl2;
                    }
                }
                if (vplayerLine(line)) {
                    firstVPlayer = vplayer++ == 0 ? pos + b : firstVPlayer;
                    if (vplayer == 3) {
                        begin = firstVPlayer;
                        return Format::VPlayer;
                    }
                }
            }
            if (nl == std::string::npos) {
                break;
            }
            pos = nl + 1;
            lines++;
        }
        begin = i;
        return Format::Unknown;
    }

    Format detectFormat(const std::string &text) {
        size_t begin = 0;
        return detectAt(text, begin);
    }

    std::string fromStart(const std::string &text, Format format) {
        if (format != Format::Sami && format != Format::SubViewer && format != Format::Mpl2
            && format != Format::VPlayer) {
            return text;
        }
        size_t begin = 0;
        if (detectAt(text, begin) != format) {
            return text;
        }
        std::string out = text.substr(begin);
        if (format == Format::Sami) {
            size_t close = out.find('>');
            if (close != std::string::npos) {
                out.replace(0, close + 1, "<SAMI>");   // "<sami>", "<SAMI lang=...>": FFmpeg wants "<SAMI>"
            }
        }
        return out;
    }

    std::string guessLanguage(const std::string &text) {
        std::u32string u = utf8::decode(text.size() > 600000 ? text.substr(0, 600000) : text);
        size_t letters = 0;
        size_t nonAscii = 0;
        size_t turkish = 0;
        size_t words = 0;
        size_t english = 0;
        std::string word;
        auto endWord = [&]() {
            if (word.empty()) {
                return;
            }
            words++;
            static const char *const FUNCTION_WORDS[] = {
                    "the", "you", "and", "that", "what", "this", "your", "don't", "i'm", "it's", "are", "have", "with",
                    "for", "not", "but", "was", "they", "there", "know", "just", "can", "right", "yeah", "okay", "my",
                    "of", "to", "he", "she", "him", "her", "we", "will", "would", "could", "about", "here"};
            for (const char *f: FUNCTION_WORDS) {
                if (word == f) {
                    english++;
                    break;
                }
            }
            word.clear();
        };
        for (char32_t c: u) {
            bool ascii = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            if (ascii || c == '\'') {
                if (ascii) {
                    letters++;
                }
                if (word.size() < 16) {
                    word += (char) ((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
                }
                continue;
            }
            if (isLetter(c)) {
                letters++;
                nonAscii++;
                if (c == 0x131 || c == 0x130 || c == 0x15F || c == 0x15E || c == 0x11F || c == 0x11E) {
                    turkish++;
                }
                word += '#';   // a word with a non-ASCII letter is never an English function word
                continue;
            }
            endWord();
        }
        endWord();
        if (turkish >= 5 && turkish * 1000 >= letters * 3) {
            return "tur";
        }
        if (words >= 50 && nonAscii * 1000 <= letters && english * 100 >= words * 12) {
            return "eng";
        }
        return "";
    }

    namespace {
        // the byte a character stands for in UTF-8 that was read as Windows-1252, Windows-1254 or Latin-1 (where those
        // leave a byte undefined, a converter writes it as the C1 control of the same number); -1 for any other
        int misreadByte(char32_t u) {
            if (u < 0x100) {
                return (int) u;
            }
            for (Charset c: {Charset::Cp1252, Charset::Cp1254}) {
                const char16_t *table = codePageTable(c);
                for (int b = 0; b < 128; b++) {
                    if (table[b] == u) {
                        return 0x80 + b;
                    }
                }
            }
            return -1;
        }
    }

    std::string repairMojibake(const std::string &utf8Text) {
        if (!validUtf8(utf8Text)) {
            return utf8Text;
        }
        const std::u32string text = utf8::decode(utf8Text);
        // 1. The whole text read wrongly once: its characters, written back as the bytes they were read from, are
        //    valid UTF-8 with at least two characters of more than one byte. Correct text practically never is: a
        //    letter with an accent (é = E9) would have to be followed by just the right symbols, every time.
        std::string bytes;
        size_t multi = 0;
        bool whole = true;
        for (char32_t u: text) {
            const int b = misreadByte(u);
            if (b < 0) {
                whole = false;
                break;
            }
            bytes += (char) b;
        }
        if (whole && bytes != utf8Text) {
            const Utf8Scan scan = scanUtf8(bytes, nullptr);
            multi = scan.multiByte;
            if (scan.invalid == 0 && multi >= 2) {
                return bytes;
            }
        }
        // 2. Single punctuation marks and symbols read wrongly in otherwise correct text (a file of mixed encodings,
        //    converted by its provider): "â€œ" is U+201C, "â€™" U+2019. Only what embeddedUtf8() would carry: "â" /
        //    "ð" / "ğ" followed by symbols, which no language writes.
        std::string out;
        size_t repaired = 0;
        std::vector<size_t> lost;   // "â€" whose last byte was dropped (undefined in the code page): at out's offset
        for (size_t i = 0; i < text.size(); i++) {
            const char32_t u = text[i];
            const int lead = u == 0xE2 ? 0xE2 : (u == 0xF0 || u == 0x11F) ? 0xF0 : -1;
            bool done = false;
            if (lead >= 0) {
                const size_t len = lead == 0xE2 ? 3 : 4;
                std::string seq(1, (char) lead);
                for (size_t k = 1; k < len && i + k < text.size(); k++) {
                    const int b = misreadByte(text[i + k]);
                    if (b < 0x80 || b > 0xBF) {
                        break;
                    }
                    seq += (char) b;
                }
                if (seq.size() == len && utf8Sequence(seq, 0) == len && carriedUnchanged(sequenceValue(seq, 0, len))) {
                    out += seq;
                    i += len - 1;
                    repaired++;
                    done = true;
                } else if (lead == 0xE2 && seq.size() == 2 && (unsigned char) seq[1] == 0x80) {
                    lost.push_back(out.size());
                }
            }
            if (!done) {
                appendUtf8(out, u);
            }
        }
        if (repaired == 0) {
            return utf8Text;
        }
        // "â€" + a lost byte: of U+2000-U+203F only the closing quote's byte (9D) is undefined in both code pages and
        // used in subtitles; taken as such only beside other repaired marks. A U+FFFD after it (the lost byte) goes too.
        for (size_t k = lost.size(); k-- > 0;) {
            size_t end = lost[k] + 5;   // "â€" = C3 A2 E2 82 AC
            if (out.compare(end, 3, "\xEF\xBF\xBD") == 0) {
                end += 3;
            }
            out.replace(lost[k], end - lost[k], "\xE2\x80\x9D");
        }
        return out;
    }

    Result prepare(const std::string &bytes, const std::string &languageHint) {
        Result r;
        if (bytes.empty()) {
            r.error = "empty";
            return r;
        }
        if (bytes.size() > MAX_BYTES) {
            r.error = "too large";
            return r;
        }
        r.charset = detect(bytes, languageHint);
        Charset fallback = Charset::Cp1252;
        if (r.charset == Charset::Utf8) {
            std::vector<bool> mask;
            Utf8Scan scan = scanUtf8(bytes, &mask);
            if (scan.invalid > 0) {
                fallback = chooseLegacy(histogram(bytes, &mask), languageHint);
            }
        }
        r.text = toUtf8(bytes, r.charset, fallback);
        // a byte-order mark that is not at the very start (an empty first line, joined files) would sit in a cue
        for (size_t at = r.text.find("\xEF\xBB\xBF"); at != std::string::npos; at = r.text.find("\xEF\xBB\xBF", at)) {
            r.text.erase(at, 3);
        }
        r.text = repairMojibake(r.text);   // NG18-FIX2: text its provider already read wrongly
        if (r.text.find('\0') != std::string::npos) {
            r.text.clear();
            r.error = "binary data";
            return r;
        }
        r.format = detectFormat(r.text);
        if (r.format == Format::Unknown) {
            r.text.clear();
            r.error = "not a subtitle file";
            return r;
        }
        r.text = fromStart(r.text, r.format);   // NG19: where FFmpeg's demuxer looks for it
        r.converted = r.text != bytes;
        r.ok = true;
        return r;
    }
}

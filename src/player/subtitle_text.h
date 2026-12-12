// External subtitle text (host-testable, no platform calls): character set detection, conversion to UTF-8 and a
// format check, before a file is handed to mpv.
//
// Why V7 does this itself: the console's libmpv (PacBrew ps4-openorbis-libmpv 0.34.1-6) was built without iconv and
// without uchardet. mpv 0.34 then reads every subtitle file that is not valid UTF-8 as Latin-1
// (misc/charset_conv.c: "UTF-8-BROKEN" -> bstr_sanitize_utf8_latin1), so a Turkish Windows-1254 .srt shows
// "þ ð ý" for "ş ğ ı". Files are therefore converted here and mpv always gets UTF-8.
//
// Detection: byte-order marks; UTF-16 without a mark (zero bytes on one side); valid UTF-8 (also "mostly UTF-8" with a
// few stray single bytes, repaired with the legacy code page); otherwise one of eight Windows code pages, chosen by
// pairwise comparison of the letters each one would produce - only bytes the two candidates decode differently count,
// weighted by the letter frequencies of the code page's languages; code pages that read the file identically count as
// one candidate. A language hint (file name tag, the add-on's or server's language) settles close calls, and decides
// between the Latin code pages (1250 / 1252 / 1254 / 1257), whose readings of the same bytes are all plausible letters.
// Measured on short files (1-40 cues, 15 languages, 2026-11-27): Turkish (Windows-1254 / ISO-8859-9) and every file
// with a language hint read correctly; without a hint some short Polish, French, Portuguese and Romanian files are
// still read with the neighbouring Latin code page (2.8% of the sweep).

#ifndef PS4IPTV_PLAYER_SUBTITLE_TEXT_H
#define PS4IPTV_PLAYER_SUBTITLE_TEXT_H

#include <cstddef>
#include <string>

namespace subtext {

    // largest subtitle file read or downloaded (a feature film's SRT is 50-150 KB; styled ASS files reach a few MB)
    constexpr size_t MAX_BYTES = 6u * 1024 * 1024;

    enum class Charset {
        Utf8,
        Utf16Le,
        Utf16Be,
        Cp1250,   // Central European: Polish, Czech, Slovak, Hungarian, Croatian, Slovenian, Romanian
        Cp1251,   // Cyrillic
        Cp1252,   // Western European
        Cp1253,   // Greek
        Cp1254,   // Turkish
        Cp1255,   // Hebrew
        Cp1256,   // Arabic
        Cp1257    // Baltic: Latvian, Lithuanian, Estonian
    };

    // "UTF-8", "UTF-16LE", "Windows-1254" ...
    const char *charsetName(Charset charset);

    // the single-byte code page subtitles in a language usually use (ISO 639-1 / 639-2 codes or English names, any
    // case): "tr" / "tur" -> Cp1254. false when the language has no specific one (or is unknown / empty).
    bool codePageFor(const std::string &language, Charset &out);

    // the code page's characters for the bytes 0x80..0xFF (0 = not defined); nullptr for the Unicode charsets
    const char16_t *codePageTable(Charset charset);

    // strict UTF-8 validation (no overlong forms, no surrogates, nothing above U+10FFFF)
    bool validUtf8(const std::string &bytes);

    // the character set of a subtitle file's bytes. languageHint: what is known about its language ("" = nothing).
    Charset detect(const std::string &bytes, const std::string &languageHint);

    // the bytes as UTF-8 without a byte-order mark. Utf8: invalid single bytes are read with `fallback` (a code page)
    // instead of being dropped. Undefined code-page bytes become U+FFFD.
    std::string toUtf8(const std::string &bytes, Charset charset, Charset fallback = Charset::Cp1252);

    // NG18-FIX2: UTF-8 text that was read once with Windows-1252 / -1254 / Latin-1 and written again ("Ã§" for "ç",
    // "â€œ" for "“"), put right where that is certain: the whole text when all of it reads back to valid UTF-8 with
    // several characters of more than one byte, else only punctuation marks and symbols ("â€™" -> "’") in otherwise
    // correct text. Anything else (correct text, other mistakes) comes back unchanged.
    std::string repairMojibake(const std::string &utf8Text);

    enum class Format {
        Unknown,
        Srt,        // SubRip
        WebVtt,
        Ass,        // ASS / SSA
        MicroDvd,   // {start}{end}text (.sub text files)
        // NG19, read by FFmpeg 5.0's own demuxers on the console:
        Sami,       // <SAMI> ... <SYNC Start=1000> (.smi)
        SubViewer,  // [INFORMATION] ... 00:00:01.00,00:00:02.50 (SubViewer 2 .sub)
        Mpl2,       // [10][25]text (deciseconds; .txt)
        VPlayer     // 00:00:01.50:text, also TMPlayer's 00:00:01:text / 0:00:01=text (.txt)
    };

    // "SubRip", "WebVTT", "ASS", "MicroDVD", "SAMI", "SubViewer", "MPL2", "VPlayer", "?"
    const char *formatName(Format format);

    // the file extension of the format: "srt", "vtt", "ass", "sub", "smi", "txt"; "" for Unknown
    const char *formatExtension(Format format);

    // the format of UTF-8 subtitle text (looks at the beginning of the text only). MPL2 and VPlayer need three such
    // lines (they are plain text files: a note named like the video must not pass); one line decides the others.
    Format detectFormat(const std::string &utf8);

    // NG19: FFmpeg recognises SAMI, SubViewer, MPL2 and VPlayer only by the first bytes of the file ("<SAMI>", the first
    // timing line ...). The text from where the subtitles begin: leading blank lines and other text dropped, a SAMI
    // opening tag written "<SAMI>". Other formats come back unchanged.
    std::string fromStart(const std::string &utf8, Format format);

    // the language of UTF-8 subtitle text when it is evident: "tur" (Turkish-only letters ı ş ğ), "eng" (plain ASCII
    // text full of English function words); "" otherwise. Conservative on purpose: a wrong guess would select the
    // wrong subtitles automatically.
    std::string guessLanguage(const std::string &utf8);

    struct Result {
        bool ok = false;
        std::string text;                  // UTF-8, no byte-order mark
        Charset charset = Charset::Utf8;   // what the bytes were
        Format format = Format::Unknown;
        bool converted = false;            // text differs from the bytes (other charset, a mark, repaired bytes)
        std::string error;                 // when !ok: "empty", "too large", "binary data", "not a subtitle file"
    };

    // the whole check for one file: size, charset, conversion, binary data, format
    Result prepare(const std::string &bytes, const std::string &languageHint);
}

#endif // PS4IPTV_PLAYER_SUBTITLE_TEXT_H

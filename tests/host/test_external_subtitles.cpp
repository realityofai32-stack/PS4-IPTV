// External subtitles: charset detection / conversion (the console's mpv has no iconv: subtitle_text.h), format
// checks, sidecar file matching, the loader and its cache.

#include <cstdlib>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/core/utf8.h"
#include "../../src/player/external_subtitles.h"
#include "../../src/player/subtitle_files.h"
#include "../../src/player/subtitle_text.h"
#include "../../src/platform/fs.h"

using subtext::Charset;

namespace {

    // UTF-8 text -> the bytes a code page gives it (every character must exist in the code page)
    std::string encode(const std::string &utf8Text, Charset charset) {
        const char16_t *table = subtext::codePageTable(charset);
        std::string out;
        for (char32_t c: utf8::decode(utf8Text)) {
            if (c < 0x80) {
                out += (char) c;
                continue;
            }
            bool found = false;
            for (int b = 0; b < 128 && table; b++) {
                if (table[b] == c) {
                    out += (char) (0x80 + b);
                    found = true;
                    break;
                }
            }
            CHECK(found);
        }
        return out;
    }

    std::string utf16(const std::string &utf8Text, bool littleEndian, bool mark) {
        std::string out;
        auto unit = [&out, littleEndian](char32_t u) {
            unsigned char lo = (unsigned char) (u & 0xFF);
            unsigned char hi = (unsigned char) (u >> 8);
            out += (char) (littleEndian ? lo : hi);
            out += (char) (littleEndian ? hi : lo);
        };
        if (mark) {
            unit(0xFEFF);
        }
        for (char32_t c: utf8::decode(utf8Text)) {
            if (c >= 0x10000) {
                c -= 0x10000;
                unit(0xD800 + (c >> 10));
                unit(0xDC00 + (c & 0x3FF));
            } else {
                unit(c);
            }
        }
        return out;
    }

    // a SubRip file of `lines` cues repeating the sentences
    std::string srt(const std::vector<std::string> &sentences, int cues = 40) {
        std::string out;
        for (int i = 0; i < cues; i++) {
            int s = i * 3;
            out += std::to_string(i + 1) + "\r\n";
            char timing[64];
            snprintf(timing, sizeof(timing), "00:%02d:%02d,%03d --> 00:%02d:%02d,%03d\r\n", s / 60, s % 60, 120,
                     (s + 2) / 60, (s + 2) % 60, 880);
            out += timing;
            out += sentences[(size_t) i % sentences.size()] + "\r\n\r\n";
        }
        return out;
    }

    const std::vector<std::string> TURKISH = {
            "Merhaba, nasılsın? Bugün çok güzel bir gün.", "Şu adamı gördün mü? Işıkları kapat.",
            "Ağlamayı bırak, İstanbul'a gidiyoruz.", "Öğretmenimiz yarın gelmeyecek, değil mi?",
            "Böyle bir şey olacağını hiç düşünmemiştim.", "Çocuklar bahçede oynuyor, sessiz olun."};
    const std::vector<std::string> FRENCH = {
            "Je ne sais pas où il est allé.", "Très bien, à demain.", "C'était déjà fait, n'est-ce pas ?",
            "Où êtes-vous ? Ça va être génial.", "Il a été très gentil avec nous.", "Voilà, c'est fini."};
    const std::vector<std::string> GERMAN = {
            "Ich weiß nicht, wo er ist.", "Schöne Grüße aus München.", "Das Mädchen öffnet die Tür.",
            "Wir müssen jetzt gehen, es ist spät.", "Hör auf damit, das ist gefährlich."};
    // more "¿" than "ñ": Windows-1250 would read "¿" as "ż"
    const std::vector<std::string> SPANISH = {
            "¿Dónde está el niño?", "¡Qué bueno verte!", "¿Por qué no vienes?", "Mañana será otro día.",
            "¿Cómo estás? ¿Todo bien?", "¿Qué pasó aquí? No lo sé.", "¿Quién es él?"};
    const std::vector<std::string> POLISH = {
            "Nie wiem, gdzie on jest.", "Dziękuję bardzo, to była świetna zabawa.", "Zażółć gęślą jaźń.",
            "Musimy już iść, jest późno.", "Przestań, to niebezpieczne."};
    const std::vector<std::string> CZECH = {
            "Nevím, kde je.", "Děkuji mnohokrát, to bylo skvělé.", "Příliš žluťoučký kůň úpěl ďábelské ódy.",
            "Musíme už jít, je pozdě.", "Přestaň s tím, je to nebezpečné."};
    const std::vector<std::string> HUNGARIAN = {
            "Nem tudom, hol van.", "Köszönöm szépen, ez nagyszerű volt.", "Árvíztűrő tükörfúrógép.",
            "Most már mennünk kell, késő van.", "Hagyd abba, ez veszélyes."};
    const std::vector<std::string> RUSSIAN = {
            "Я не знаю, где он.", "Большое спасибо, это было здорово.",
            "Съешь же ещё этих мягких французских булок, да выпей чаю.", "Нам пора идти, уже поздно.",
            "Перестань, это опасно."};
    const std::vector<std::string> GREEK = {
            "Δεν ξέρω πού είναι.", "Ευχαριστώ πολύ, ήταν υπέροχο.", "Πρέπει να φύγουμε τώρα, είναι αργά.",
            "Σταμάτα, είναι επικίνδυνο.", "Ξεσκεπάζω την ψυχοφθόρα βδελυγμία."};
    const std::vector<std::string> HEBREW = {
            "אני לא יודע איפה הוא.", "תודה רבה, זה היה נהדר.", "אנחנו צריכים ללכת עכשיו, כבר מאוחר.",
            "תפסיק, זה מסוכן.", "שלום לכולם."};
    const std::vector<std::string> ARABIC = {
            "لا أعرف أين هو.", "شكرا جزيلا، كان ذلك رائعا.", "يجب أن نذهب الآن، لقد تأخر الوقت.",
            "توقف، هذا خطير.", "مرحبا بكم جميعا."};
    const std::vector<std::string> ENGLISH = {
            "I don't know where he is.", "Thank you so much, that was great.", "We have to go now, it's late.",
            "Stop it, that's dangerous.", "What are you doing here?", "You know what? I think we can do this.",
            "There is nothing to be afraid of.", "He said that she would be here at nine."};

    std::string freshDir(const std::string &name) {
        const char *base = std::getenv("PS4IPTV_TEST_TMP");
        std::string dir = fs::join(base ? base : ".", "extsubs-" + name);
        CHECK(std::system(("rm -rf '" + dir + "'").c_str()) == 0);
        fs::ensureDir(dir);
        return dir;
    }

    bool contains(const std::string &s, const std::string &part) {
        return s.find(part) != std::string::npos;
    }
}

TEST(subtitle_charset_turkish_windows_1254) {
    std::string text = srt(TURKISH);
    std::string bytes = encode(text, Charset::Cp1254);
    // no hint, a Turkish hint, even a wrong (English) hint: the Turkish letters decide
    CHECK(subtext::detect(bytes, "") == Charset::Cp1254);
    CHECK(subtext::detect(bytes, "tur") == Charset::Cp1254);
    CHECK(subtext::detect(bytes, "en") == Charset::Cp1254);
    std::string back = subtext::toUtf8(bytes, Charset::Cp1254);
    CHECK_EQ(back, text);
    // what mpv without iconv would have shown (Latin-1): never the result
    CHECK(!contains(back, "þ"));
    CHECK(!contains(back, "ý"));
    CHECK(!contains(back, "ð"));
    CHECK(contains(back, "Işıkları"));
    CHECK(contains(back, "Ağlamayı"));
}

TEST(subtitle_charset_latin_code_pages) {
    struct Case {
        const std::vector<std::string> *sentences;
        Charset charset;
        const char *lang;
    };
    const Case cases[] = {{&FRENCH, Charset::Cp1252, "fra"}, {&GERMAN, Charset::Cp1252, "deu"},
                          {&SPANISH, Charset::Cp1252, "spa"}, {&POLISH, Charset::Cp1250, "pol"},
                          {&CZECH, Charset::Cp1250, "ces"}, {&HUNGARIAN, Charset::Cp1250, "hun"}};
    for (const auto &c: cases) {
        std::string text = srt(*c.sentences);
        std::string bytes = encode(text, c.charset);
        // with a hint the result must be exact
        CHECK_EQ(subtext::toUtf8(bytes, subtext::detect(bytes, c.lang)), text);
        // without a hint the decoded text must still be right (Windows-1252 and -1254 read these texts the same)
        Charset guessed = subtext::detect(bytes, "");
        CHECK_EQ(subtext::toUtf8(bytes, guessed), text);
    }
}

TEST(subtitle_charset_non_latin_code_pages) {
    struct Case {
        const std::vector<std::string> *sentences;
        Charset charset;
        const char *lang;
    };
    const Case cases[] = {{&RUSSIAN, Charset::Cp1251, "rus"}, {&GREEK, Charset::Cp1253, "ell"},
                          {&HEBREW, Charset::Cp1255, "heb"}, {&ARABIC, Charset::Cp1256, "ara"}};
    for (const auto &c: cases) {
        std::string text = srt(*c.sentences);
        std::string bytes = encode(text, c.charset);
        CHECK(subtext::detect(bytes, c.lang) == c.charset);
        CHECK(subtext::detect(bytes, "") == c.charset);   // letter statistics alone
        CHECK_EQ(subtext::toUtf8(bytes, c.charset), text);
    }
}

TEST(subtitle_charset_unicode_forms) {
    std::string text = srt(TURKISH, 12);
    CHECK(subtext::detect(text, "") == Charset::Utf8);
    std::string bom = "\xEF\xBB\xBF" + text;
    CHECK(subtext::detect(bom, "") == Charset::Utf8);
    CHECK_EQ(subtext::toUtf8(bom, Charset::Utf8), text);   // the mark is dropped
    for (bool le: {true, false}) {
        for (bool mark: {true, false}) {
            std::string bytes = utf16(text, le, mark);
            Charset cs = subtext::detect(bytes, "");
            CHECK(cs == (le ? Charset::Utf16Le : Charset::Utf16Be));
            CHECK_EQ(subtext::toUtf8(bytes, cs), text);
        }
    }
    // a character outside the BMP survives UTF-16 (surrogate pair)
    std::string emoji = srt({"Gülümse \xF0\x9F\x98\x80 lütfen."}, 4);
    std::string bytes = utf16(emoji, true, true);
    CHECK_EQ(subtext::toUtf8(bytes, subtext::detect(bytes, "")), emoji);
    // an unpaired surrogate becomes U+FFFD instead of breaking the text
    std::string broken = "\xFF\xFE" + std::string("A\0\x00\xD8" "B\0", 6);
    CHECK_EQ(subtext::toUtf8(broken, Charset::Utf16Le), std::string("A\xEF\xBF\xBD" "B"));
}

TEST(subtitle_charset_mostly_utf8_is_repaired) {
    // a UTF-8 file with one line pasted from a Windows-1254 file
    std::string text = srt(TURKISH, 20);
    std::string bad = text + encode("99\r\n00:01:00,000 --> 00:01:01,000\r\nŞimdi gidelim.\r\n", Charset::Cp1254);
    CHECK(!subtext::validUtf8(bad));
    subtext::Result r = subtext::prepare(bad, "");
    CHECK(r.ok);
    CHECK(r.charset == Charset::Utf8);
    CHECK(r.converted);
    CHECK(contains(r.text, "Işıkları"));      // the UTF-8 part untouched
    CHECK(contains(r.text, "Şimdi gidelim"));  // the stray Windows-1254 bytes read as Turkish
    CHECK(subtext::validUtf8(r.text));
}

TEST(subtitle_charset_language_hints) {
    Charset cs = Charset::Utf8;
    CHECK(subtext::codePageFor("tr", cs) && cs == Charset::Cp1254);
    CHECK(subtext::codePageFor("Turkish", cs) && cs == Charset::Cp1254);
    CHECK(subtext::codePageFor("türkçe", cs) && cs == Charset::Cp1254);
    CHECK(subtext::codePageFor("pt-BR", cs) && cs == Charset::Cp1252);
    CHECK(subtext::codePageFor("cze", cs) && cs == Charset::Cp1250);
    CHECK(subtext::codePageFor("uk", cs) && cs == Charset::Cp1251);
    CHECK(subtext::codePageFor("he", cs) && cs == Charset::Cp1255);
    CHECK(subtext::codePageFor("fa", cs) && cs == Charset::Cp1256);
    CHECK(!subtext::codePageFor("", cs));
    CHECK(!subtext::codePageFor("und", cs));
    CHECK(!subtext::codePageFor("srp", cs));    // Latin or Cyrillic: left to the letters
    CHECK(!subtext::codePageFor("jpn", cs));
    CHECK(!subtext::codePageFor("1080p", cs));
    // Hungarian with only ő: the hint decides for Windows-1250 (ő), not -1252 (õ)
    std::string bytes = encode(srt({"Ő jön, ő megy."}, 6), Charset::Cp1250);
    CHECK(subtext::detect(bytes, "hun") == Charset::Cp1250);
    CHECK(contains(subtext::toUtf8(bytes, subtext::detect(bytes, "hun")), "ő megy"));
}

// one-line files: the misreadings a sweep over short subtitles found (2026-11-27), now fixed
TEST(subtitle_charset_short_files) {
    struct Case {
        const char *line;
        Charset charset;
        const char *hint;
    };
    const Case cases[] = {
            // code pages that read a byte the same way are one candidate (ß in 1250, 1252 and 1254): no Arabic "weiك"
            {"Ich weiß nicht, was ich sagen soll.", Charset::Cp1252, ""},
            // a known language decides between Latin code pages ("très", not "trčs"; "Mulţumesc", not "Mulşumesc")
            {"C'était très gentil.", Charset::Cp1252, "fr"},
            {"Tu es sûr ?", Charset::Cp1252, "fra"},
            {"Estão aqui.", Charset::Cp1252, "pt"},
            {"Mulţumesc.", Charset::Cp1250, "ro"},
            {"Kocham cię.", Charset::Cp1250, "pl"},
            // a spacing accent beside a letter is not text ("ˇVámonos" in Windows-1250)
            {"¡Vámonos ya!", Charset::Cp1252, ""},
            // Turkish stays Turkish with and without its tag, even in one short line
            {"Işıkları kapat.", Charset::Cp1254, ""},
            {"Ağır ol.", Charset::Cp1254, ""},
            {"ŞİMDİ Mİ?", Charset::Cp1254, ""},
            {"Iğdır'dan geldim.", Charset::Cp1254, "tr"},
            {"Doğru söylüyorsun, özür dilerim.", Charset::Cp1254, ""},   // one ğ: not Baltic "Došru"
            // Windows-1257 (Baltic), with and without a tag (a real Latvian file of Sintel's subtitles reads the same)
            {"Šim asmenim ir tumša pagātne.", Charset::Cp1257, "lv"},
            {"Nežinau, ką pasakyti. Viskas bus gerai.", Charset::Cp1257, "lt"},
            {"Kõik saab korda. Aitäh väga, šokolaad.", Charset::Cp1257, "et"},
    };
    for (const auto &c: cases) {
        std::string text = srt({c.line}, 1);
        std::string bytes = encode(text, c.charset);
        subtext::Result r = subtext::prepare(bytes, c.hint);
        CHECK(r.ok);
        CHECK_EQ(r.text, text);
    }
}

TEST(subtitle_charset_stray_byte_order_mark) {
    // a file that starts with an empty line and then a mark (a real French file of Sintel's subtitles does)
    const std::vector<std::string> line = {"Cette lame a un sombre passé."};
    std::string text = srt(line, 3);
    subtext::Result r = subtext::prepare("\r\n\xEF\xBB\xBF" + text, "fr");
    CHECK(r.ok);
    CHECK(r.text.find("\xEF\xBB\xBF") == std::string::npos);
    CHECK(contains(r.text, "sombre passé"));
}

// NG18-FIX2: the console showed "Dâ€™Antonio" and "â€œhayırâ€": UTF-8 punctuation read with a Latin code page.
namespace {
    // UTF-8 text -> what a converter makes of its bytes read as Windows-1252 (undefined bytes as C1 controls, or
    // dropped): the provider's mojibake
    std::string misread(const std::string &utf8Text, bool dropUndefined = false) {
        const char16_t *table = subtext::codePageTable(Charset::Cp1252);
        std::string out;
        for (unsigned char c: utf8Text) {
            if (c < 0x80) {
                out += (char) c;
            } else if (c >= 0xA0 || table[c - 0x80] != 0) {
                out += utf8::encode(c >= 0xA0 ? (char32_t) c : (char32_t) table[c - 0x80]);
            } else if (!dropUndefined) {
                out += utf8::encode(c);
            }
        }
        return out;
    }

    const std::vector<std::string> PUNCTUATED = {
            "D’Antonio dedi ki: “hayır” — bitti…", "‘Tamam’ dedi; “İstanbul’a” gidiyoruz – şimdi.",
            "♪ Gece yarısı şarkısı ♪", "Fiyatı 5 € değil, 50 €.", "Öğretmen “Çok güzel!” diye bağırdı."};
}

TEST(subtitle_charset_mixed_code_page_and_utf8_punctuation) {
    // a Windows-1254 Turkish file with an editor's UTF-8 quotes, apostrophes, dashes, ellipsis, euro and music notes
    std::string bytes;
    for (int i = 0; i < 30; i++) {
        // its Turkish letters outnumber the marks, so it reads as Windows-1254 (fewer: as UTF-8 with stray bytes)
        const std::string line = TURKISH[(size_t) i % TURKISH.size()] + " " + PUNCTUATED[(size_t) i % PUNCTUATED.size()];
        std::string mixed;
        for (char32_t c: utf8::decode(line)) {
            const std::string one = utf8::encode(c);
            mixed += c >= 0x2000 ? one : encode(one, Charset::Cp1254);
        }
        bytes += std::to_string(i + 1) + "\r\n00:00:0" + std::to_string(i % 10) + ",000 --> 00:00:0"
                 + std::to_string(i % 10) + ",900\r\n" + mixed + "\r\n\r\n";
    }
    subtext::Result r = subtext::prepare(bytes, "");
    CHECK(r.ok);
    CHECK(r.charset == Charset::Cp1254);
    for (const std::string &line: PUNCTUATED) {
        CHECK(contains(r.text, line));
    }
    CHECK(!contains(r.text, "â€"));
    CHECK(!contains(r.text, "\xEF\xBF\xBD"));
    // the same in ISO-8859-9 (Turkish letters at the same bytes as Windows-1254)
    CHECK(contains(subtext::prepare(std::string("1\n00:00:01,000 --> 00:00:02,000\n\"I\xFE\xFD"
                                                "k\" \xE2\x80\x9C" "a\xF0" "a\xE7\xE2\x80\x9D\n"), "tr").text,
                   "\"Işık\" “ağaç”"));
}

TEST(subtitle_charset_provider_mojibake_is_repaired) {
    // the console's two words, as a provider's converter writes them (the closing quote's byte 9D undefined)
    const std::string shown = "Dâ€™Antonio dedi ki: â€œhayırâ€\xC2\x9D";
    CHECK_EQ(subtext::repairMojibake(shown), std::string("D’Antonio dedi ki: “hayır”"));
    // ... or with that byte dropped: the closing quote only beside other repaired marks
    CHECK_EQ(subtext::repairMojibake("â€œhayırâ€ dedi."), std::string("“hayır” dedi."));
    CHECK_EQ(subtext::repairMojibake("Sadece â€ bu."), std::string("Sadece â€ bu."));
    for (const std::string &line: PUNCTUATED) {
        // marks in correct Turkish text
        std::string partial;
        for (char32_t c: utf8::decode(line)) {
            partial += c >= 0x2000 ? misread(utf8::encode(c)) : utf8::encode(c);
        }
        CHECK_EQ(subtext::repairMojibake(partial), line);
    }
    // the whole text read wrongly once (Windows-1252 / Latin-1): every language with a Latin, Greek, Cyrillic, Hebrew
    // or Arabic script comes back exactly
    for (const auto *set: {&TURKISH, &FRENCH, &GERMAN, &SPANISH, &POLISH, &CZECH, &HUNGARIAN, &RUSSIAN, &GREEK,
                           &HEBREW, &ARABIC, &PUNCTUATED}) {
        const std::string text = srt(*set, 12);
        CHECK_EQ(subtext::repairMojibake(misread(text)), text);
        // and the whole check as the loader runs it
        const subtext::Result r = subtext::prepare(misread(text), "");
        CHECK(r.ok && r.text == text);
    }
    // Windows-1254's own letters in the misreading (UTF-8 Cyrillic read as Turkish: "Ğ¿" for "п")
    const std::string cyr = "Привет, как дела?";
    std::string asTurkish;
    for (unsigned char c: cyr) {
        asTurkish += c < 0x80 ? std::string(1, (char) c)
                              : utf8::encode((char32_t) subtext::codePageTable(Charset::Cp1254)[c - 0x80]);
    }
    CHECK_EQ(subtext::repairMojibake(asTurkish), cyr);
}

TEST(subtitle_charset_correct_text_is_never_changed) {
    // correct text in every language and with every mark stays byte for byte, in each charset it can arrive in
    for (const auto *set: {&TURKISH, &FRENCH, &GERMAN, &SPANISH, &POLISH, &CZECH, &HUNGARIAN, &RUSSIAN, &GREEK,
                           &HEBREW, &ARABIC, &ENGLISH, &PUNCTUATED}) {
        const std::string text = srt(*set, 12);
        CHECK_EQ(subtext::repairMojibake(text), text);
        CHECK_EQ(subtext::prepare(text, "").text, text);
        CHECK_EQ(subtext::prepare("\xEF\xBB\xBF" + text, "").text, text);   // a byte-order mark
    }
    CHECK_EQ(subtext::prepare(encode(srt(TURKISH), Charset::Cp1254), "").text, srt(TURKISH));
    CHECK_EQ(subtext::prepare(encode(srt(FRENCH), Charset::Cp1252), "fr").text, srt(FRENCH));
    CHECK_EQ(subtext::prepare(encode(srt(GERMAN), Charset::Cp1252), "").text, srt(GERMAN));
    // look-alikes that are real text: capitals before a symbol, a lone "Â" or "â", Portuguese "IRMÃ”", "ð" in Icelandic
    for (const char *real: {"«NÃO», disse a IRMÃ” e saiu.", "ÉTÉ… puis l’AUTOMNE", "Â la carte, â€ fin", "Það var gott.",
                            "Ça coûte 5 €, à peu près.", "Ünlü “Âşık” şarkısı ♪", "⚽ Gol! 🎉", "x ≤ 5 → y"}) {
        CHECK_EQ(subtext::repairMojibake(real), std::string(real));
    }
    // ASS: tags, styles and timing untouched; only the misread marks inside the dialogue change
    const std::string ass = "[Script Info]\r\nScriptType: v4.00+\r\n\r\n[V4+ Styles]\r\nFormat: Name, Fontname\r\n"
                            "Style: Default,Arial\r\n\r\n[Events]\r\nFormat: Layer, Start, End, Style, Text\r\n"
                            "Dialogue: 0,0:00:01.00,0:00:02.50,Default,{\\i1}D’Antonio{\\i0}\\N“hayır” — {\\an8}evet…\r\n";
    std::string misreadMarks;
    for (char32_t c: utf8::decode(ass)) {
        misreadMarks += c >= 0x2000 ? misread(utf8::encode(c)) : utf8::encode(c);
    }
    const subtext::Result r = subtext::prepare(misreadMarks, "");
    CHECK(r.ok && r.format == subtext::Format::Ass);
    CHECK_EQ(r.text, ass);
}

TEST(subtitle_formats) {
    CHECK(subtext::detectFormat(srt(ENGLISH, 3)) == subtext::Format::Srt);
    CHECK(subtext::detectFormat("\xEF\xBB\xBF" "1\n0:00:01.5 --> 0:00:02.25\nHi\n") == subtext::Format::Srt);
    CHECK(subtext::detectFormat("WEBVTT\n\n00:01.000 --> 00:02.000\nHello\n") == subtext::Format::WebVtt);
    CHECK(subtext::detectFormat("[Script Info]\nScriptType: v4.00+\n\n[Events]\nDialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,Hi\n")
          == subtext::Format::Ass);
    CHECK(subtext::detectFormat("{100}{200}Hello|World\n{250}{300}Bye\n") == subtext::Format::MicroDvd);
    CHECK(subtext::detectFormat("<html><body>Not found</body></html>") == subtext::Format::Unknown);
    CHECK(subtext::detectFormat("{\"error\":\"rate limited\"}") == subtext::Format::Unknown);
    CHECK(subtext::detectFormat("") == subtext::Format::Unknown);
    CHECK_EQ(std::string(subtext::formatExtension(subtext::Format::WebVtt)), std::string("vtt"));

    subtext::Result empty = subtext::prepare("", "");
    CHECK(!empty.ok && empty.error == "empty");
    subtext::Result large = subtext::prepare(std::string(subtext::MAX_BYTES + 1, 'a'), "");
    CHECK(!large.ok && large.error == "too large");
    subtext::Result html = subtext::prepare("<html>404</html>", "");
    CHECK(!html.ok && html.error == "not a subtitle file");
    // a VobSub .sub (MPEG program stream) is binary, never shown as text
    std::string vobsub("\x00\x00\x01\xBA\x44\x00\x04\x00\x04\x01\x01\x89\xC3\xF8", 14);
    subtext::Result bin = subtext::prepare(vobsub + std::string(64, '\0'), "");
    CHECK(!bin.ok);
    subtext::Result ok = subtext::prepare(encode(srt(TURKISH), Charset::Cp1254), "");
    CHECK(ok.ok && ok.converted && ok.charset == Charset::Cp1254 && ok.format == subtext::Format::Srt);
    subtext::Result same = subtext::prepare(srt(ENGLISH), "");
    CHECK(same.ok && !same.converted);
}

// NG19: SAMI, SubViewer, MPL2, VPlayer / TMPlayer, and the start FFmpeg's probes look at
TEST(subtitle_formats_ng19) {
    using subtext::Format;
    const std::string sami = "<SAMI>\n<HEAD><STYLE TYPE=\"text/css\"><!-- .TRCC { lang: tr-TR; } --></STYLE></HEAD>\n"
                             "<BODY>\n<SYNC Start=1000><P Class=TRCC>Birinci satır\n<SYNC Start=2500><P>&nbsp;\n";
    CHECK(subtext::detectFormat(sami) == Format::Sami);
    CHECK_EQ(subtext::fromStart(sami, Format::Sami), sami);
    // a lowercase or attributed tag after blank lines: FFmpeg's probe reads exactly "<SAMI>" at the start
    const std::string loose = "\r\n\r\n<sami lang=\"tr\">\n<body><sync start=1000><p>Merhaba\n";
    CHECK(subtext::detectFormat(loose) == Format::Sami);
    CHECK_EQ(subtext::fromStart(loose, Format::Sami), std::string("<SAMI>\n<body><sync start=1000><p>Merhaba\n"));

    const std::string subviewer = "[INFORMATION]\n[TITLE]x\n[END INFORMATION]\n[SUBTITLE]\n00:00:01.00,00:00:02.50\n"
                                  "Hello[br]there\n\n00:00:03.00,00:00:04.50\nBye\n";
    CHECK(subtext::detectFormat(subviewer) == Format::SubViewer);
    CHECK_EQ(subtext::fromStart("\n\n" + subviewer, Format::SubViewer), subviewer);
    CHECK_EQ(subtext::fromStart("some header\n00:00:01.00,00:00:02.50\nHi\n", Format::SubViewer),
             std::string("00:00:01.00,00:00:02.50\nHi\n"));

    CHECK(subtext::detectFormat("[10][25]Hello|there\n[30][45]/Bye\n[60][]Open end\n") == Format::Mpl2);
    CHECK(subtext::detectFormat("00:00:01.50:Hello|there\n00:00:03.00:Bye\n00:00:04.50:\n") == Format::VPlayer);
    CHECK(subtext::detectFormat("00:00:01:Merhaba|dünya\n00:00:03:Hoşça kal\n00:00:05:\n") == Format::VPlayer);
    CHECK(subtext::detectFormat("0:00:01=Hi\n0:00:03=Bye\n0:00:05=\n") == Format::VPlayer);
    CHECK_EQ(subtext::fromStart("Title line\n00:00:01:A\n00:00:03:B\n00:00:05:C\n", Format::VPlayer),
             std::string("00:00:01:A\n00:00:03:B\n00:00:05:C\n"));
    // plain text named like the video: one or two time-like lines are not subtitles
    CHECK(subtext::detectFormat("Notes\nRuntime 1:52:10 total\n[1][2] see below\n") == Format::Unknown);
    CHECK(subtext::detectFormat("12:30:00: meeting\n13:00:00: lunch\nthat's it\n") == Format::Unknown);
    // the others come back unchanged
    CHECK_EQ(subtext::fromStart("\n1\n00:00:01,000 --> 00:00:02,000\nHi\n", Format::Srt),
             std::string("\n1\n00:00:01,000 --> 00:00:02,000\nHi\n"));
    CHECK_EQ(std::string(subtext::formatExtension(Format::Sami)), std::string("smi"));
    CHECK_EQ(std::string(subtext::formatExtension(Format::SubViewer)), std::string("sub"));
    CHECK_EQ(std::string(subtext::formatExtension(Format::Mpl2)), std::string("txt"));
    CHECK_EQ(std::string(subtext::formatName(Format::VPlayer)), std::string("VPlayer"));

    // prepare(): a trimmed start is a conversion (mpv gets the cache copy)
    subtext::Result trimmed = subtext::prepare("\r\n" + subviewer, "");
    CHECK(trimmed.ok && trimmed.format == Format::SubViewer && trimmed.converted && trimmed.text == subviewer);
    subtext::Result asIs = subtext::prepare(subviewer, "");
    CHECK(asIs.ok && !asIs.converted);
}

TEST(subtitle_sidecar_pictures) {
    std::vector<std::string> folder = {"Film.mkv", "Film.sup", "Film.en.idx", "Film.en.sub", "Film.tr.idx",
                                       "Film.smi", "Film.txt", "Film.nfo", "Film.de.SUB", "Film.de.IDX"};
    auto list = subfiles::match("Film.mkv", folder);
    auto find = [&list](const std::string &name) -> const subfiles::Sidecar * {
        for (const auto &s: list) {
            if (s.name == name) {
                return &s;
            }
        }
        return nullptr;
    };
    CHECK(find("Film.sup") && find("Film.sup")->picture && find("Film.sup")->exact);
    CHECK(find("Film.en.idx") && find("Film.en.idx")->picture && find("Film.en.idx")->lang == "eng");
    CHECK(!find("Film.en.sub"));   // the .idx's pictures, not a subtitle file of its own
    CHECK(!find("Film.tr.idx"));   // its .sub is missing
    CHECK(find("Film.de.IDX") && !find("Film.de.SUB"));
    CHECK(find("Film.smi") && !find("Film.smi")->picture);
    CHECK(find("Film.txt") && !find("Film.txt")->picture);
    CHECK(!find("Film.nfo"));
    CHECK_EQ(list.size(), (size_t) 5);
    CHECK(subfiles::isPictureName("a.SUP") && subfiles::isPictureName("a.idx") && !subfiles::isPictureName("a.sub")
          && !subfiles::isPictureName(".sup"));
}

TEST(subtitle_language_guess) {
    CHECK_EQ(subtext::guessLanguage(srt(TURKISH)), std::string("tur"));
    CHECK_EQ(subtext::guessLanguage(srt(ENGLISH)), std::string("eng"));
    CHECK_EQ(subtext::guessLanguage(srt(FRENCH)), std::string(""));
    CHECK_EQ(subtext::guessLanguage(srt(GERMAN)), std::string(""));
    CHECK_EQ(subtext::guessLanguage(srt(RUSSIAN)), std::string(""));
    CHECK_EQ(subtext::guessLanguage(srt(ENGLISH, 3)), std::string(""));   // too little text to say
}

TEST(subtitle_sidecar_matching) {
    std::vector<std::string> folder = {
            "Movie.mkv", "Movie.srt", "Movie.tr.srt", "MOVIE.EN.VTT", "Movie.Turkish.forced.srt", "Movie.en.sdh.ass",
            "Movie 2.srt", "Movie2.srt", "Other.srt", "Movie.srt.bak", "Movie.nfo", "Movie.pt-BR.srt",
            "Movie.1080p.srt", ".srt", "Movie.sub"};
    auto list = subfiles::match("Movie.mkv", folder);
    std::vector<std::string> names;
    for (const auto &s: list) {
        names.push_back(s.name);
    }
    CHECK_EQ(list.size(), (size_t) 8);
    CHECK_EQ(names[0], std::string("Movie.srt"));   // exact names first
    CHECK(list[0].exact && list[0].lang.empty());
    CHECK(list[1].exact && names[1] == "Movie.sub");
    auto find = [&list](const std::string &name) -> const subfiles::Sidecar * {
        for (const auto &s: list) {
            if (s.name == name) {
                return &s;
            }
        }
        return nullptr;
    };
    CHECK(find("Movie.tr.srt") && find("Movie.tr.srt")->lang == "tur");
    CHECK(find("MOVIE.EN.VTT") && find("MOVIE.EN.VTT")->lang == "eng");
    const subfiles::Sidecar *forced = find("Movie.Turkish.forced.srt");
    CHECK(forced && forced->lang == "tur" && forced->forced && !forced->sdh);
    const subfiles::Sidecar *sdh = find("Movie.en.sdh.ass");
    CHECK(sdh && sdh->lang == "eng" && sdh->sdh);
    CHECK(find("Movie.pt-BR.srt") && find("Movie.pt-BR.srt")->lang == "por");
    CHECK(find("Movie.1080p.srt") && find("Movie.1080p.srt")->lang.empty());
    CHECK(!find("Movie 2.srt") && !find("Movie2.srt") && !find("Other.srt") && !find("Movie.srt.bak"));
    CHECK(!find(".srt"));

    CHECK(subfiles::match("noextension", folder).empty());
    std::vector<std::string> many;
    for (int i = 0; i < 40; i++) {
        many.push_back("Film.l" + std::to_string(i) + ".srt");
    }
    CHECK_EQ(subfiles::match("Film.mp4", many).size(), subfiles::MAX_SIDECARS);
    CHECK_EQ(subfiles::languageOfTag("Türkçe"), std::string("tur"));
    CHECK_EQ(subfiles::languageOfTag("turkce"), std::string("tur"));
    CHECK_EQ(subfiles::languageOfTag("forced"), std::string(""));
}

TEST(subtitle_loader_local_files) {
    std::string dir = freshDir("local");
    std::string cache = fs::join(dir, "cache");
    // plain UTF-8: mpv reads the original, nothing is copied
    std::string utf8Path = fs::join(dir, "Movie.en.srt");
    CHECK(fs::writeFileReplace(utf8Path, srt(ENGLISH)));
    extsubs::Candidate a;
    a.location = utf8Path;
    a.lang = "eng";
    extsubs::Loaded out;
    std::string error;
    CHECK(extsubs::load(a, cache, nullptr, CancelToken(), out, error));
    CHECK_EQ(out.path, utf8Path);
    CHECK(!out.converted && out.lang == "eng" && out.title == "Movie.en.srt" && out.format == "SubRip");
    CHECK(!fs::isDir(cache));   // never created when not needed

    // Windows-1254 without a language tag: converted copy, language guessed from the text
    std::string legacyPath = fs::join(dir, "Movie.srt");
    CHECK(fs::writeFileReplace(legacyPath, encode(srt(TURKISH), Charset::Cp1254)));
    extsubs::Candidate b;
    b.location = legacyPath;
    CHECK(extsubs::load(b, cache, nullptr, CancelToken(), out, error));
    CHECK(out.converted && out.lang == "tur" && out.languageGuessed && out.charset == "Windows-1254");
    CHECK(out.path != legacyPath && out.path.compare(0, cache.size(), cache) == 0);
    std::string copy;
    CHECK(fs::readFile(out.path, copy, subtext::MAX_BYTES));
    CHECK(contains(copy, "Işıkları") && subtext::validUtf8(copy));
    CHECK(!contains(out.path, "Movie"));   // the cache name never repeats the file's name

    // missing / not a subtitle: an error that names no path
    extsubs::Candidate missing;
    missing.location = fs::join(dir, "nope.srt");
    CHECK(!extsubs::load(missing, cache, nullptr, CancelToken(), out, error));
    CHECK(error == "unreadable" && !contains(error, dir));
    std::string htmlPath = fs::join(dir, "Movie.fr.srt");
    CHECK(fs::writeFileReplace(htmlPath, "<html>oops</html>"));
    extsubs::Candidate html;
    html.location = htmlPath;
    CHECK(!extsubs::load(html, cache, nullptr, CancelToken(), out, error));
    CHECK_EQ(error, std::string("not a subtitle file"));
}

// NG19: picture subtitles next to a local video reach mpv as they are, checked by their first bytes
TEST(subtitle_loader_pictures) {
    std::string dir = freshDir("pictures");
    std::string cache = fs::join(dir, "cache");
    extsubs::Loaded out;
    std::string error;

    std::string sup("PG\x00\x00\x00\x00\x00\x00\x00\x00\x16\x00\x13", 13);
    sup += std::string(19, '\0');
    std::string supPath = fs::join(dir, "Film.tr.sup");
    CHECK(fs::writeFileReplace(supPath, sup + std::string(8u * 1024 * 1024, '\x01')));   // larger than MAX_BYTES
    extsubs::Candidate a;
    a.location = supPath;
    a.lang = "tr";
    CHECK(extsubs::load(a, cache, nullptr, CancelToken(), out, error));
    CHECK(out.path == supPath && out.format == "PGS" && out.lang == "tur" && !out.converted);
    CHECK(out.bytes > subtext::MAX_BYTES && out.title == "Film.tr.sup");
    CHECK(!fs::isDir(cache));

    std::string idxPath = fs::join(dir, "Film.idx");
    CHECK(fs::writeFileReplace(idxPath, "\xEF\xBB\xBF# VobSub index file, v7 (do not modify this line!)\nsize: 720x576\n"
                                        "palette: 000000, ffffff\n\nid: de, index: 0\ntimestamp: 00:00:01:000, filepos: 000000000\n"));
    extsubs::Candidate b;
    b.location = idxPath;
    CHECK(extsubs::load(b, cache, nullptr, CancelToken(), out, error));
    CHECK(out.path == idxPath && out.format == "VobSub" && out.lang == "deu" && !out.languageGuessed);

    std::string fake = fs::join(dir, "Film.en.sup");
    CHECK(fs::writeFileReplace(fake, "1\n00:00:01,000 --> 00:00:02,000\nnot pictures\n"));
    extsubs::Candidate c;
    c.location = fake;
    CHECK(!extsubs::load(c, cache, nullptr, CancelToken(), out, error));
    CHECK_EQ(error, std::string("not a Blu-ray subtitle file"));
    std::string badIdx = fs::join(dir, "Film.en.idx");
    CHECK(fs::writeFileReplace(badIdx, "hello"));
    extsubs::Candidate d;
    d.location = badIdx;
    CHECK(!extsubs::load(d, cache, nullptr, CancelToken(), out, error));
    CHECK_EQ(error, std::string("not a VobSub index"));
    extsubs::Candidate e;
    e.location = fs::join(dir, "missing.sup");
    CHECK(!extsubs::load(e, cache, nullptr, CancelToken(), out, error));
    CHECK_EQ(error, std::string("unreadable"));
}

TEST(subtitle_loader_downloads_and_cache) {
    std::string dir = freshDir("remote");
    std::string cache = fs::join(dir, "cache");
    int calls = 0;
    std::string seenAgent;
    extsubs::Fetch fetch = [&](const std::string &url, const std::string &agent, std::string &body, std::string &err,
                               const CancelToken &) {
        calls++;
        seenAgent = agent;
        if (contains(url, "fail")) {
            err = "HTTP 404";
            return false;
        }
        body = contains(url, "tr") ? encode(srt(TURKISH), Charset::Cp1254) : srt(ENGLISH);
        return true;
    };
    extsubs::Candidate c;
    c.origin = extsubs::Origin::Addon;
    c.location = "https://subs.example.com/download/tr/1234?token=secret";
    c.lang = "tur";
    c.label = "OpenSubtitles · Movie.2019.1080p";
    c.userAgent = "V7Test/1";
    extsubs::Loaded out;
    std::string error;
    CHECK(extsubs::load(c, cache, fetch, CancelToken(), out, error));
    CHECK_EQ(calls, 1);
    CHECK_EQ(seenAgent, std::string("V7Test/1"));
    CHECK(out.converted && out.lang == "tur" && !out.languageGuessed);
    CHECK_EQ(out.title, std::string("OpenSubtitles · Movie.2019.1080p"));
    CHECK(!contains(out.path, "secret") && !contains(out.path, "example"));
    // a UTF-8 download is still copied (mpv only opens local files), not "converted"
    extsubs::Candidate en = c;
    en.location = "https://subs.example.com/download/en/5";
    en.lang = "en";
    CHECK(extsubs::load(en, cache, fetch, CancelToken(), out, error));
    CHECK(!out.converted && fs::exists(out.path) && out.lang == "eng");
    // download failure: the fetch's own short reason
    extsubs::Candidate bad = c;
    bad.location = "https://subs.example.com/fail";
    CHECK(!extsubs::load(bad, cache, fetch, CancelToken(), out, error));
    CHECK_EQ(error, std::string("HTTP 404"));
    // no downloader: refused, nothing fetched
    CHECK(!extsubs::load(c, cache, nullptr, CancelToken(), out, error));
    // a canceled load stores nothing new
    CancelToken canceled;
    canceled.cancel();
    extsubs::Candidate late = c;
    late.location = "https://subs.example.com/download/tr/late";
    CHECK(!extsubs::load(late, cache, fetch, canceled, out, error));
    CHECK(!fs::exists(fs::join(cache, extsubs::cacheName(late.location, "srt"))));

    // the cache stays bounded: oldest files go first, foreign files are never touched
    CHECK(fs::writeFileReplace(fs::join(cache, "keep-me.txt"), "user file"));
    for (int i = 0; i < 10; i++) {
        CHECK(fs::writeFileReplace(fs::join(cache, extsubs::cacheName("x" + std::to_string(i), "srt")),
                                   std::string(1000, 'a')));
    }
    extsubs::trimCache(cache, 4, 1000000);
    int left = 0;
    for (const auto &e: fs::listDir(cache)) {
        left += e.name != "keep-me.txt";
    }
    CHECK_EQ(left, 4);
    CHECK(fs::exists(fs::join(cache, "keep-me.txt")));
    extsubs::trimCache(cache, 100, 2500);   // by size: two 1000-byte files fit
    left = 0;
    for (const auto &e: fs::listDir(cache)) {
        left += e.name != "keep-me.txt";
    }
    CHECK_EQ(left, 2);
    CHECK_EQ(extsubs::cacheName("abc", "vtt").size(), (size_t) 20);
    CHECK(extsubs::cacheName("abc", "vtt") != extsubs::cacheName("abd", "vtt"));
}

TEST(subtitle_language_order_and_ranking) {
    std::vector<std::string> order = extsubs::languageOrder("", "tr", "", "tr");
    CHECK(order == std::vector<std::string>({"tur", "eng"}));
    order = extsubs::languageOrder("off", "", "de", "en");
    CHECK(order == std::vector<std::string>({"deu", "eng"}));
    order = extsubs::languageOrder("fra", "Turkish", "eng", "tr");
    CHECK(order == std::vector<std::string>({"fra", "tur", "eng"}));
    std::vector<extsubs::Candidate> list;
    for (const char *l: {"fre", "", "eng", "tur", "ger", "tr"}) {
        extsubs::Candidate c;
        c.lang = l;
        c.location = std::string("https://example.com/") + l;
        list.push_back(c);
    }
    auto best = extsubs::preferred(list, {"tur", "eng"}, 4);
    CHECK_EQ(best.size(), (size_t) 4);
    CHECK_EQ(best[0].lang, std::string("tur"));   // both Turkish ones first, in their order
    CHECK_EQ(best[1].lang, std::string("tr"));
    CHECK_EQ(best[2].lang, std::string("eng"));
    CHECK_EQ(best[3].lang, std::string("fre"));   // then the rest as listed
    CHECK_EQ(std::string(extsubs::originName(extsubs::Origin::Server)), std::string("server"));
}

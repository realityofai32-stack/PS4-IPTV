#!/usr/bin/env bash
# NG18-FIX2: a short video with eight sidecar subtitle files in the encodings V7 must read (Local Media -> USB ->
# validation-media-ng7): each file's first cue names its encoding, so switching subtitle tracks on the console shows
# which one is on screen. Every file must show the same correct Turkish (or its language's) text: no "â€œ", "Ã§", "þ".
#   make_subtitle_fixtures.sh <output folder>
set -euo pipefail
export LC_ALL=C
out="${1:?output folder}"; mkdir -p "$out"
base=ng18fix2-subtitles-720p30
ffmpeg -nostdin -v error -y -f lavfi -i "testsrc2=size=1280x720:rate=30:duration=60" -f lavfi -i "anullsrc=r=48000:cl=stereo" \
  -map 0:v -map 1:a -c:v libx264 -preset veryfast -crf 30 -pix_fmt yuv420p -c:a aac -b:a 32k -shortest "$out/$base.mkv"
python3 -I - "$out" "$base" <<'PY'
import sys, os
out, base = sys.argv[1], sys.argv[2]
tr = ["D’Antonio dedi ki: “hayır” — İstanbul’a gidiyoruz…", "Şişli’de ığdırlı Çağlayan ile Öğün buluştu.",
      "‘Tamam’ dedi; “Üsküdar’a” gideceğiz – şimdi!", "Böyle bir şey olacağını hiç düşünmemiştim.",
      "Işıkları kapat, “gece” uzun olacak…"]
def srt(first, lines):
    cues = [first] + lines * 2
    s = ""
    for i, t in enumerate(cues):
        a, b = 1 + i * 5, 5 + i * 5
        s += f"{i + 1}\r\n00:00:{a:02d},000 --> 00:00:{b:02d},000\r\n{t}\r\n\r\n"
    return s
def write(name, data):
    with open(os.path.join(out, f"{base}.{name}.srt" if not name.endswith(".ass") else f"{base}.{name}"), "wb") as f:
        f.write(data)
write("1-utf8.tr", srt("[1] UTF-8", tr).encode("utf-8"))
write("2-utf8bom.tr", b"\xef\xbb\xbf" + srt("[2] UTF-8 BOM", tr).encode("utf-8"))
write("3-cp1254.tr", srt("[3] Windows-1254", tr).encode("cp1254"))
iso = [t.replace("’", "'").replace("‘", "'").replace("“", '"').replace("”", '"').replace("—", "-").replace("–", "-")
       .replace("…", "...") for t in tr]   # ISO-8859-9 has no curly quotes
write("4-iso8859-9.tr", srt("[4] ISO-8859-9", iso).encode("iso8859_9"))
fr = ["« Où êtes-vous ? » — l’été est là…", "Grüße aus München: „Schön“, sagte sie.", "¿Mañana? ¡Sí, señor!",
      "C’était déjà fait, n’est-ce pas ?"]
write("5-cp1252.fr", srt("[5] Windows-1252", fr).encode("cp1252"))
# Windows-1254 letters with an editor's UTF-8 punctuation (the console's "Dâ€™Antonio" case)
mixed = b"".join(ch.encode("utf-8") if ord(ch) >= 0x2000 else ch.encode("cp1254") for ch in srt("[6] 1254 + UTF-8 marks", tr))
write("6-mixed.tr", mixed)
# a provider's text already read wrongly once (UTF-8 bytes read as Windows-1252, its undefined 0x9D as U+009D)
def misread(text):
    raw = text.encode("utf-8")
    return "".join(bytes([b]).decode("cp1252") if b < 0x80 or bytes([b]).decode("cp1252", "replace") != "�"
                   else chr(b) for b in raw)
write("7-provider-mojibake.tr", srt("[7] provider mojibake", [misread(t) for t in tr]).encode("utf-8"))
ass = ("[Script Info]\r\nScriptType: v4.00+\r\nPlayResX: 1280\r\nPlayResY: 720\r\n\r\n[V4+ Styles]\r\n"
       "Format: Name, Fontname, Fontsize, PrimaryColour, OutlineColour, BorderStyle, Outline, Alignment\r\n"
       "Style: Default,Arial,40,&H00FFFFFF,&H00000000,1,2,2\r\n\r\n[Events]\r\n"
       "Format: Layer, Start, End, Style, Text\r\n")
multi = ["[8] UTF-8 ASS, {\\i1}italik{\\i0}, {\\c&H00FFFF&}renk{\\c}", "Türkçe: “hayır” — İğdır’a…",
         "Ελληνικά: Δεν ξέρω πού είναι.", "Русский: Большое спасибо!", "العربية: شكرا جزيلا", "עברית: תודה רבה",
         "{\\an8}Üstte: ‘Şimdi’ – ♪"]
for i, t in enumerate(multi * 2):
    ass += f"Dialogue: 0,0:00:{1 + i * 4:02d}.00,0:00:{4 + i * 4:02d}.50,Default,{t}\r\n"
write("8-multilingual.ass", ass.encode("utf-8"))
PY
(cd "$out" && sha256sum "$base".* > "SHA256SUMS-NG18FIX2-additions.txt")
ls -l "$out"

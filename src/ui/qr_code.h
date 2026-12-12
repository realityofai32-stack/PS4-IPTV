// NG27-FIX1: a QR code drawn by the console itself (third_party/qrcodegen, MIT): the Stremio sign-in link is shown
// as a code the phone's camera opens, never fetched as an image from a server.

#ifndef PS4IPTV_UI_QR_CODE_H
#define PS4IPTV_UI_QR_CODE_H

#include <cstdint>
#include <string>
#include <vector>

namespace qr {

    struct Matrix {
        int size = 0;                  // modules per side (0: the text could not be encoded)
        std::vector<uint8_t> dark;     // size * size, row by row: 1 = dark

        bool valid() const { return size > 0; }

        bool at(int x, int y) const { return dark[(size_t) y * (size_t) size + (size_t) x] != 0; }
    };

    // the text as a QR code (error correction M, the smallest version that holds it); invalid when too long
    Matrix encode(const std::string &text);

    // the code as an RGBA picture `side` pixels square: dark modules on white, a quiet zone of 4 modules, every module
    // the same whole number of pixels (sharp when drawn at its size); empty when side is too small for it
    std::vector<uint8_t> rgba(const Matrix &m, int side, int *moduleOut = nullptr);
}

#endif // PS4IPTV_UI_QR_CODE_H

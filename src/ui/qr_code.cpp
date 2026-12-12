#include "qr_code.h"

#include <exception>

#include "../../third_party/qrcodegen/qrcodegen.hpp"

namespace qr {

    Matrix encode(const std::string &text) {
        Matrix m;
        try {
            qrcodegen::QrCode code = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
            m.size = code.getSize();
            m.dark.resize((size_t) m.size * (size_t) m.size);
            for (int y = 0; y < m.size; y++) {
                for (int x = 0; x < m.size; x++) {
                    m.dark[(size_t) y * (size_t) m.size + (size_t) x] = code.getModule(x, y) ? 1 : 0;
                }
            }
        } catch (const std::exception &) {
            m = Matrix();   // too long for any version
        }
        return m;
    }

    std::vector<uint8_t> rgba(const Matrix &m, int side, int *moduleOut) {
        const int QUIET = 4;
        if (!m.valid() || side <= 0) {
            return {};
        }
        int module = side / (m.size + 2 * QUIET);
        if (module < 1) {
            return {};
        }
        if (moduleOut != nullptr) {
            *moduleOut = module;
        }
        std::vector<uint8_t> out((size_t) side * (size_t) side * 4, 255);
        int offset = (side - m.size * module) / 2;
        for (int y = 0; y < m.size; y++) {
            for (int x = 0; x < m.size; x++) {
                if (!m.at(x, y)) {
                    continue;
                }
                for (int py = 0; py < module; py++) {
                    uint8_t *row = &out[((size_t) (offset + y * module + py) * (size_t) side + (size_t) (offset + x * module)) * 4];
                    for (int px = 0; px < module; px++) {
                        row[px * 4 + 0] = 0;
                        row[px * 4 + 1] = 0;
                        row[px * 4 + 2] = 0;
                    }
                }
            }
        }
        return out;
    }
}

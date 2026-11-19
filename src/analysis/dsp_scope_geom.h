#pragma once
// Private helpers shared by Scopes.cpp and its unit tests: YUV<->RGB maths and vectorscope geometry.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace lp::dsp {

struct MatrixCoeffs { double kr, kb; };
inline MatrixCoeffs matrixCoeffs(int matrix) {
    switch (matrix) {
    case 601: return {0.299, 0.114};
    case 2020: return {0.2627, 0.0593};
    default: return {0.2126, 0.0722};
    }
}

// 8-bit Y/Cb/Cr codes -> normalized Y' (0..1) and Cb/Cr (-0.5..0.5, may exceed slightly).
inline void codesToNorm(int y, int u, int v, bool full, double& yn, double& cb, double& cr) {
    if (full) { yn = y / 255.0; cb = (u - 128) / 255.0; cr = (v - 128) / 255.0; }
    else      { yn = (y - 16) / 219.0; cb = (u - 128) / 224.0; cr = (v - 128) / 224.0; }
}

inline void normToRgb(double yn, double cb, double cr, MatrixCoeffs c, double& r, double& g, double& b) {
    r = yn + 2.0 * (1.0 - c.kr) * cr;
    b = yn + 2.0 * (1.0 - c.kb) * cb;
    g = (yn - c.kr * r - c.kb * b) / (1.0 - c.kr - c.kb);
}

inline void rgbToNorm(double r, double g, double b, MatrixCoeffs c, double& yn, double& cb, double& cr) {
    yn = c.kr * r + (1.0 - c.kr - c.kb) * g + c.kb * b;
    cb = (b - yn) / (2.0 * (1.0 - c.kb));
    cr = (r - yn) / (2.0 * (1.0 - c.kr));
}

inline uint8_t clamp8(double v) { return uint8_t(std::clamp(int(std::lround(v)), 0, 255)); }

// Vectorscope pixel position for normalized Cb/Cr (Cb right, Cr up) in a size x size image.
// Centre = (size-1)/2, scale = 0.92*(size-1) pixels per unit of normalized chroma.
inline void vectorscopePos(double cb, double cr, int size, double& x, double& y) {
    const double c = (size - 1) / 2.0, s = 0.92 * (size - 1);
    x = c + cb * s;
    y = c - cr * s;
}
inline int vectorscopeBoxHalf(int size) { return std::max(3, size * 3 / 100); }

} // namespace lp::dsp

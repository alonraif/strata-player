#pragma once
// Private DSP helper: small in-place radix-2 FFT (double precision, power-of-two sizes).
#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

namespace lp::dsp {

class Fft {
public:
    explicit Fft(size_t n) : n_(n), tw_(n / 2), rev_(n) {
        const double pi = 3.14159265358979323846;
        for (size_t i = 0; i < n / 2; ++i)
            tw_[i] = std::polar(1.0, -2.0 * pi * double(i) / double(n));
        size_t bits = 0;
        while ((size_t(1) << bits) < n) ++bits;
        for (size_t i = 0; i < n; ++i) {
            size_t r = 0;
            for (size_t b = 0; b < bits; ++b)
                if (i & (size_t(1) << b)) r |= size_t(1) << (bits - 1 - b);
            rev_[i] = r;
        }
    }
    size_t size() const { return n_; }
    // data.size() must equal size()
    void forward(std::vector<std::complex<double>>& d) const {
        for (size_t i = 0; i < n_; ++i)
            if (i < rev_[i]) std::swap(d[i], d[rev_[i]]);
        for (size_t len = 2; len <= n_; len <<= 1) {
            const size_t half = len / 2, step = n_ / len;
            for (size_t i = 0; i < n_; i += len)
                for (size_t k = 0; k < half; ++k) {
                    auto t = d[i + k + half] * tw_[k * step];
                    d[i + k + half] = d[i + k] - t;
                    d[i + k] += t;
                }
        }
    }
private:
    size_t n_;
    std::vector<std::complex<double>> tw_;
    std::vector<size_t> rev_;
};

} // namespace lp::dsp

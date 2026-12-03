//
//  AccelerateCompat.h
//  Kitbox
//
//  On Apple platforms this is just <Accelerate/Accelerate.h>. Elsewhere it is a
//  plain C++ stand-in for the handful of vDSP / vForce calls Transmute uses, so
//  the plugin and its checks build on Linux (CI, cloud sessions). The stand-in
//  keeps vDSP's conventions - the packed real FFT with its factor of two, the
//  Hann window's normalisation - but makes no claim to match Accelerate's
//  rounding bit for bit. The macOS build, the one that ships, never sees it.
//

#pragma once

#if defined (__APPLE__)
 #include <Accelerate/Accelerate.h>
#else

#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

using vDSP_Length = unsigned long;
using vDSP_Stride = long;

struct DSPSplitComplex { float* realp; float* imagp; };
struct DSPComplex { float real; float imag; };

enum { kFFTRadix2 = 0 };
enum { kFFTDirection_Forward = 1, kFFTDirection_Inverse = -1 };
enum { vDSP_HANN_DENORM = 0, vDSP_HANN_NORM = 2 };

struct OpaqueFFTSetup { vDSP_Length log2n; };
using FFTSetup = OpaqueFFTSetup*;

namespace kitbox_compat
{
    // In-place iterative radix-2 FFT; sign -1 forward, +1 inverse, unscaled.
    inline void fft (std::vector<std::complex<double>>& a, int sign)
    {
        const size_t n = a.size();
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1)
                j ^= bit;
            j ^= bit;
            if (i < j)
                std::swap (a[i], a[j]);
        }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const double angle = sign * 2.0 * M_PI / (double) len;
            const std::complex<double> wlen (std::cos (angle), std::sin (angle));
            for (size_t i = 0; i < n; i += len)
            {
                std::complex<double> w (1.0);
                for (size_t k = 0; k < len / 2; ++k)
                {
                    const auto u = a[i + k];
                    const auto v = a[i + k + len / 2] * w;
                    a[i + k] = u + v;
                    a[i + k + len / 2] = u - v;
                    w *= wlen;
                }
            }
        }
    }
}

inline FFTSetup vDSP_create_fftsetup (vDSP_Length log2n, int) { return new OpaqueFFTSetup { log2n }; }
inline void vDSP_destroy_fftsetup (FFTSetup setup) { delete setup; }

inline void vDSP_ctoz (const DSPComplex* c, vDSP_Stride ic, const DSPSplitComplex* z, vDSP_Stride iz, vDSP_Length n)
{
    // ic counts floats-pairs in units of DSPComplex/2 as in vDSP (2 = contiguous)
    for (vDSP_Length k = 0; k < n; ++k)
    {
        const auto& v = c[k * (vDSP_Length) ic / 2];
        z->realp[k * (vDSP_Length) iz] = v.real;
        z->imagp[k * (vDSP_Length) iz] = v.imag;
    }
}

inline void vDSP_ztoc (const DSPSplitComplex* z, vDSP_Stride iz, DSPComplex* c, vDSP_Stride ic, vDSP_Length n)
{
    for (vDSP_Length k = 0; k < n; ++k)
    {
        auto& v = c[k * (vDSP_Length) ic / 2];
        v.real = z->realp[k * (vDSP_Length) iz];
        v.imag = z->imagp[k * (vDSP_Length) iz];
    }
}

// vDSP's packed real FFT: forward gives 2 * DFT, DC in realp[0] and Nyquist in
// imagp[0]; inverse of that packing gives the unscaled real sum (so forward
// then inverse is 2N times the input).
inline void vDSP_fft_zrip (FFTSetup setup, const DSPSplitComplex* z, vDSP_Stride, vDSP_Length log2n, int direction)
{
    (void) setup;
    const size_t n = (size_t) 1 << log2n, half = n / 2;
    std::vector<std::complex<double>> a (n);

    if (direction == kFFTDirection_Forward)
    {
        for (size_t k = 0; k < half; ++k)
        {
            a[2 * k] = z->realp[k];
            a[2 * k + 1] = z->imagp[k];
        }
        kitbox_compat::fft (a, -1);
        z->realp[0] = (float) (2.0 * a[0].real());
        z->imagp[0] = (float) (2.0 * a[half].real());
        for (size_t k = 1; k < half; ++k)
        {
            z->realp[k] = (float) (2.0 * a[k].real());
            z->imagp[k] = (float) (2.0 * a[k].imag());
        }
    }
    else
    {
        a[0] = z->realp[0];
        a[half] = z->imagp[0];
        for (size_t k = 1; k < half; ++k)
        {
            a[k] = { z->realp[k], z->imagp[k] };
            a[n - k] = std::conj (a[k]);
        }
        kitbox_compat::fft (a, +1);
        for (size_t k = 0; k < half; ++k)
        {
            z->realp[k] = (float) a[2 * k].real();
            z->imagp[k] = (float) a[2 * k + 1].real();
        }
    }
}

inline void vDSP_zvmags (const DSPSplitComplex* a, vDSP_Stride ia, float* c, vDSP_Stride ic, vDSP_Length n)
{
    for (vDSP_Length k = 0; k < n; ++k)
    {
        const float re = a->realp[k * (vDSP_Length) ia], im = a->imagp[k * (vDSP_Length) ia];
        c[k * (vDSP_Length) ic] = re * re + im * im;
    }
}

inline void vDSP_hann_window (float* c, vDSP_Length n, int flag)
{
    const double scale = (flag & vDSP_HANN_NORM) ? 0.8165 : 0.5;
    for (vDSP_Length i = 0; i < n; ++i)
        c[i] = (float) (scale * (1.0 - std::cos (2.0 * M_PI * (double) i / (double) n)));
}

#define KITBOX_AT(p, s, i) (p)[(vDSP_Length) (i) * (vDSP_Length) (s)]

template <typename T> inline void kitbox_sve (const T* a, vDSP_Stride ia, T* c, vDSP_Length n)
{ T s = 0; for (vDSP_Length i = 0; i < n; ++i) s += KITBOX_AT (a, ia, i); *c = s; }
template <typename T> inline void kitbox_svesq (const T* a, vDSP_Stride ia, T* c, vDSP_Length n)
{ T s = 0; for (vDSP_Length i = 0; i < n; ++i) s += KITBOX_AT (a, ia, i) * KITBOX_AT (a, ia, i); *c = s; }
template <typename T> inline void kitbox_maxmgv (const T* a, vDSP_Stride ia, T* c, vDSP_Length n)
{ T m = 0; for (vDSP_Length i = 0; i < n; ++i) m = std::max (m, (T) std::abs (KITBOX_AT (a, ia, i))); *c = m; }

inline void vDSP_sve (const float* a, vDSP_Stride ia, float* c, vDSP_Length n) { kitbox_sve (a, ia, c, n); }
inline void vDSP_svesqD (const double* a, vDSP_Stride ia, double* c, vDSP_Length n) { kitbox_svesq (a, ia, c, n); }
inline void vDSP_meanv (const float* a, vDSP_Stride ia, float* c, vDSP_Length n) { kitbox_sve (a, ia, c, n); if (n) *c /= (float) n; }
inline void vDSP_measqvD (const double* a, vDSP_Stride ia, double* c, vDSP_Length n) { kitbox_svesq (a, ia, c, n); if (n) *c /= (double) n; }
inline void vDSP_rmsqvD (const double* a, vDSP_Stride ia, double* c, vDSP_Length n) { vDSP_measqvD (a, ia, c, n); *c = std::sqrt (*c); }
inline void vDSP_maxmgv (const float* a, vDSP_Stride ia, float* c, vDSP_Length n) { kitbox_maxmgv (a, ia, c, n); }
inline void vDSP_maxmgvD (const double* a, vDSP_Stride ia, double* c, vDSP_Length n) { kitbox_maxmgv (a, ia, c, n); }

inline void vDSP_vadd (const float* a, vDSP_Stride ia, const float* b, vDSP_Stride ib, float* c, vDSP_Stride ic, vDSP_Length n)
{ for (vDSP_Length i = 0; i < n; ++i) KITBOX_AT (c, ic, i) = KITBOX_AT (a, ia, i) + KITBOX_AT (b, ib, i); }
inline void vDSP_vmul (const float* a, vDSP_Stride ia, const float* b, vDSP_Stride ib, float* c, vDSP_Stride ic, vDSP_Length n)
{ for (vDSP_Length i = 0; i < n; ++i) KITBOX_AT (c, ic, i) = KITBOX_AT (a, ia, i) * KITBOX_AT (b, ib, i); }
inline void vDSP_vmulD (const double* a, vDSP_Stride ia, const double* b, vDSP_Stride ib, double* c, vDSP_Stride ic, vDSP_Length n)
{ for (vDSP_Length i = 0; i < n; ++i) KITBOX_AT (c, ic, i) = KITBOX_AT (a, ia, i) * KITBOX_AT (b, ib, i); }
inline void vDSP_vma (const float* a, vDSP_Stride ia, const float* b, vDSP_Stride ib, const float* c, vDSP_Stride ic, float* d, vDSP_Stride id, vDSP_Length n)
{ for (vDSP_Length i = 0; i < n; ++i) KITBOX_AT (d, id, i) = KITBOX_AT (a, ia, i) * KITBOX_AT (b, ib, i) + KITBOX_AT (c, ic, i); }
inline void vDSP_vsmul (const float* a, vDSP_Stride ia, const float* b, float* c, vDSP_Stride ic, vDSP_Length n)
{ const float s = *b; for (vDSP_Length i = 0; i < n; ++i) KITBOX_AT (c, ic, i) = KITBOX_AT (a, ia, i) * s; }
inline void vDSP_vsmulD (const double* a, vDSP_Stride ia, const double* b, double* c, vDSP_Stride ic, vDSP_Length n)
{ const double s = *b; for (vDSP_Length i = 0; i < n; ++i) KITBOX_AT (c, ic, i) = KITBOX_AT (a, ia, i) * s; }
inline void vDSP_vsaddD (const double* a, vDSP_Stride ia, const double* b, double* c, vDSP_Stride ic, vDSP_Length n)
{ const double s = *b; for (vDSP_Length i = 0; i < n; ++i) KITBOX_AT (c, ic, i) = KITBOX_AT (a, ia, i) + s; }
inline void vDSP_vsmaD (const double* a, vDSP_Stride ia, const double* b, const double* c, vDSP_Stride ic, double* d, vDSP_Stride id, vDSP_Length n)
{ const double s = *b; for (vDSP_Length i = 0; i < n; ++i) KITBOX_AT (d, id, i) = KITBOX_AT (a, ia, i) * s + KITBOX_AT (c, ic, i); }
inline void vDSP_vthrD (const double* a, vDSP_Stride ia, const double* b, double* c, vDSP_Stride ic, vDSP_Length n)
{ const double t = *b; for (vDSP_Length i = 0; i < n; ++i) { const double v = KITBOX_AT (a, ia, i); KITBOX_AT (c, ic, i) = v >= t ? v : t; } }
inline void vDSP_vrampD (const double* a, const double* b, double* c, vDSP_Stride ic, vDSP_Length n)
{ for (vDSP_Length i = 0; i < n; ++i) KITBOX_AT (c, ic, i) = *a + (double) i * *b; }
inline void vDSP_vdpsp (const double* a, vDSP_Stride ia, float* c, vDSP_Stride ic, vDSP_Length n)
{ for (vDSP_Length i = 0; i < n; ++i) KITBOX_AT (c, ic, i) = (float) KITBOX_AT (a, ia, i); }

#undef KITBOX_AT

// vForce, double precision (no f suffix); vvpows takes one scalar exponent.
inline void vvexp (double* y, const double* x, const int* n) { for (int i = 0; i < *n; ++i) y[i] = std::exp (x[i]); }
inline void vvlog (double* y, const double* x, const int* n) { for (int i = 0; i < *n; ++i) y[i] = std::log (x[i]); }
inline void vvsin (double* y, const double* x, const int* n) { for (int i = 0; i < *n; ++i) y[i] = std::sin (x[i]); }
inline void vvpows (double* z, const double* y, const double* x, const int* n) { for (int i = 0; i < *n; ++i) z[i] = std::pow (x[i], *y); }

#endif

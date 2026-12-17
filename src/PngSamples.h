#pragma once

#include <QImage>
#include <QtEndian>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

// PNG stores its samples in network order. Keep the low bits through
// premultiplication and use the same rounding as Qt at both precisions.
namespace PngSamples {

inline int sample16(const uchar *row, int x)
{
    return (qFromBigEndian<quint16>(row + x * 2) + 128u) / 257u;
}

#if defined(__SSE2__) || defined(_M_X64)
// The high and low halves of a 16x16 product give the premultiplied
// channel as high + ((low + high + 32768) >> 16). Add the two carries:
// first the rounding bias, then high. Comparisons are unsigned via the sign bit.
inline __m128i narrow(__m128i low, __m128i high)
{
    const auto biasCarry = _mm_srai_epi16(low, 15);
    const auto biasedHigh = _mm_xor_si128(high, _mm_set1_epi16(-32768));
    const auto sumCarry = _mm_cmpgt_epi16(biasedHigh, _mm_add_epi16(low, high));
    const auto sample = _mm_sub_epi16(_mm_sub_epi16(high, biasCarry), sumCarry);
    const auto biased = _mm_adds_epu16(sample, _mm_set1_epi16(128));
    return _mm_srli_epi16(_mm_sub_epi16(biased, _mm_srli_epi16(biased, 8)), 8);
}

template<bool Wide>
inline __m128i premultiplyPair(__m128i rgba)
{
    auto alpha = _mm_shufflelo_epi16(rgba, _MM_SHUFFLE(3, 3, 3, 3));
    alpha = _mm_shufflehi_epi16(alpha, _MM_SHUFFLE(3, 3, 3, 3));
    // Keep the alpha samples unchanged.
    constexpr short full = Wide ? -1 : 255;
    alpha = _mm_or_si128(alpha, _mm_set_epi16(full, 0, 0, 0, full, 0, 0, 0));
    const auto low = _mm_mullo_epi16(rgba, alpha);
    __m128i rgb;
    if constexpr (Wide) {
        rgb = narrow(low, _mm_mulhi_epu16(rgba, alpha));
    } else {
        const auto fixed = _mm_add_epi16(low, _mm_srli_epi16(low, 8));
        rgb = _mm_srli_epi16(_mm_add_epi16(fixed, _mm_set1_epi16(128)), 8);
    }
    const auto bgr = _mm_shufflelo_epi16(rgb, _MM_SHUFFLE(3, 0, 1, 2));
    return _mm_shufflehi_epi16(bgr, _MM_SHUFFLE(3, 0, 1, 2));
}

inline __m128i readPair16(const uchar *src)
{
    const auto raw = _mm_loadu_si128(reinterpret_cast<const __m128i *>(src));
    return _mm_or_si128(_mm_srli_epi16(raw, 8), _mm_slli_epi16(raw, 8));
}
#endif

inline void decodeRgba16(const uchar *src, uchar *dest, int width)
{
    int x = 0;
#if defined(__SSE2__) || defined(_M_X64)
    // SSE2 is part of the Windows x64 baseline. No aligned reads or overrun.
    for (; x + 4 <= width; x += 4) {
        const auto a = premultiplyPair<true>(readPair16(src + x * 8));
        const auto b = premultiplyPair<true>(readPair16(src + x * 8 + 16));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(dest + x * 4), _mm_packus_epi16(a, b));
    }
#endif
    for (; x < width; ++x) {
        const auto *p = src + x * 8;
        const auto rgba = QRgba64::fromRgba64(qFromBigEndian<quint16>(p),
            qFromBigEndian<quint16>(p + 2), qFromBigEndian<quint16>(p + 4), qFromBigEndian<quint16>(p + 6));
        reinterpret_cast<QRgb *>(dest)[x] = rgba.premultiplied().toArgb32();
    }
}

inline void decodeRgba8(uchar *row, int width)
{
    int x = 0;
#if defined(__SSE2__) || defined(_M_X64)
    for (; x + 4 <= width; x += 4) {
        auto *p = reinterpret_cast<__m128i *>(row + 4 * x);
        const auto raw = _mm_loadu_si128(p);
        const auto a = premultiplyPair<false>(_mm_unpacklo_epi8(raw, _mm_setzero_si128()));
        const auto b = premultiplyPair<false>(_mm_unpackhi_epi8(raw, _mm_setzero_si128()));
        _mm_storeu_si128(p, _mm_packus_epi16(a, b));
    }
#endif
    for (; x < width; ++x) {
        const auto *p = row + x * 4;
        reinterpret_cast<QRgb *>(row)[x] = qPremultiply(qRgba(p[0], p[1], p[2], p[3]));
    }
}

} // namespace PngSamples

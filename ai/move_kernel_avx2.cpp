// Compiled with AVX2 and FMA enabled, so nothing here, tile_columns included, may run unless
// kernel::avx2_available() said so.
#include "move_kernel.h"

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#include <vector>

namespace toranj_ai::kernel {
void axpy_avx2(float value, const float* row, float* output, std::size_t width) {
    const __m256 x = _mm256_set1_ps(value);
    for (std::size_t h = 0; h < width; h += 8)
        _mm256_storeu_ps(output + h, _mm256_fmadd_ps(x, _mm256_loadu_ps(row + h), _mm256_loadu_ps(output + h)));
}

void tile_columns(const float* weights, std::size_t width, float* tiled) {
    for (std::size_t h0 = 0; h0 < width; h0 += 32)
        for (std::size_t i = 0; i < width; ++i)
            for (std::size_t j = 0; j < 32; ++j) *tiled++ = weights[i * width + h0 + j];
}

namespace {
// ReLU leaves most inputs at zero. Weight rows that are zero for every candidate of a group add nothing,
// and adding zero leaves a sum unchanged, so skipping them cannot change any result.
void collect_active(const float* const* x, int group, std::size_t width, std::vector<unsigned>& active) {
    active.clear();
    for (std::size_t i = 0; i < width; ++i) {
        bool any = false;
        for (int k = 0; k < group; ++k) any |= x[k][i] != 0;
        if (any) active.push_back(static_cast<unsigned>(i));
    }
}
} // namespace

void dense_avx2(const float* input, std::size_t rows, std::size_t width, const float* tiled, const float* bias,
                float* output) {
    thread_local std::vector<unsigned> active;
    for (std::size_t k0 = 0; k0 < rows; k0 += 4) {
        const float* x[4] = {input + k0 * width, input + (k0 + 1) * width, input + (k0 + 2) * width,
                             input + (k0 + 3) * width};
        collect_active(x, 4, width, active);
        // Four candidates by 32 outputs stay in 16 registers while the active weight rows stream past.
        for (std::size_t h0 = 0; h0 < width; h0 += 32) {
            __m256 acc[4][4];
            for (int j = 0; j < 4; ++j) {
                const __m256 b = _mm256_loadu_ps(bias + h0 + 8 * j);
                for (int k = 0; k < 4; ++k) acc[k][j] = b;
            }
            const float* tile = tiled + h0 * width;
            for (const unsigned i : active) {
                const float* row = tile + i * 32;
                const __m256 r0 = _mm256_loadu_ps(row), r1 = _mm256_loadu_ps(row + 8), r2 = _mm256_loadu_ps(row + 16),
                             r3 = _mm256_loadu_ps(row + 24);
                for (int k = 0; k < 4; ++k) {
                    const __m256 v = _mm256_broadcast_ss(x[k] + i);
                    acc[k][0] = _mm256_fmadd_ps(v, r0, acc[k][0]);
                    acc[k][1] = _mm256_fmadd_ps(v, r1, acc[k][1]);
                    acc[k][2] = _mm256_fmadd_ps(v, r2, acc[k][2]);
                    acc[k][3] = _mm256_fmadd_ps(v, r3, acc[k][3]);
                }
            }
            for (int k = 0; k < 4; ++k)
                for (int j = 0; j < 4; ++j) _mm256_storeu_ps(output + (k0 + k) * width + h0 + 8 * j, acc[k][j]);
        }
    }
}
} // namespace toranj_ai::kernel
#endif

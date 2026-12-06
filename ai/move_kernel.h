#pragma once

#include <cstddef>

namespace toranj_ai::kernel {
// True when this CPU and operating system run AVX2 with FMA. Only then may the functions below be called.
bool avx2_available();

// output[k] += value * row for width floats. Width must be a multiple of 8.
void axpy_avx2(float value, const float* row, float* output, std::size_t width);

// Reorders a width x width matrix into column tiles of 32: tile t holds rows 0..width-1 of columns
// 32t..32t+31 one after another, so the hidden layer reads each tile front to back.
void tile_columns(const float* weights, std::size_t width, float* tiled);

// One hidden layer for a batch of candidates: output[k] = bias + sum_i input[k][i] * weights[i], with the
// weights in tile_columns order. Rows are padded to a multiple of 4 and width is a multiple of 32. Each
// candidate adds its inputs in ascending order, so its result does not depend on the rest of the batch.
void dense_avx2(const float* input, std::size_t rows, std::size_t width, const float* tiled, const float* bias,
                float* output);
} // namespace toranj_ai::kernel

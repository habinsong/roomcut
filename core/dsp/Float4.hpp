/*
 * Float4.hpp — four floats at a time, on the compiler's own vector type.
 */
#ifndef ROOMCUT_FLOAT4_HPP
#define ROOMCUT_FLOAT4_HPP

#include <cstring>

namespace roomcut {

typedef float Float4 __attribute__((vector_size(16)));

inline Float4 load4(const float* from) {
    Float4 v;
    std::memcpy(&v, from, sizeof v);
    return v;
}
inline void store4(float* to, Float4 v) { std::memcpy(to, &v, sizeof v); }
inline Float4 reversed(Float4 v) { return __builtin_shufflevector(v, v, 3, 2, 1, 0); }
inline float sum(Float4 v) { return (v[0] + v[1]) + (v[2] + v[3]); }

// Writes a0 b0 c0 d0 a1 b1 ...
inline void interleave4(float* to, Float4 a, Float4 b, Float4 c, Float4 d) {
    const Float4 abLow = __builtin_shufflevector(a, b, 0, 4, 1, 5), cdLow = __builtin_shufflevector(c, d, 0, 4, 1, 5);
    const Float4 abHigh = __builtin_shufflevector(a, b, 2, 6, 3, 7), cdHigh = __builtin_shufflevector(c, d, 2, 6, 3, 7);
    store4(to, __builtin_shufflevector(abLow, cdLow, 0, 1, 4, 5));
    store4(to + 4, __builtin_shufflevector(abLow, cdLow, 2, 3, 6, 7));
    store4(to + 8, __builtin_shufflevector(abHigh, cdHigh, 0, 1, 4, 5));
    store4(to + 12, __builtin_shufflevector(abHigh, cdHigh, 2, 3, 6, 7));
}

} // namespace roomcut

#endif // ROOMCUT_FLOAT4_HPP

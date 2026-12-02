/** \file shim.h
    The headers in src/shared/ use a dialect that is valid as both C++ and GLSL 4.50.

    A shared header is @include'd into a shader's @block, which sokol-shdc cross-compiles to every shader
    language HDRView targets, and #include'd by C++, where its functions are in namespace `shader`. The code
    uses only what the two languages share:
    - float only, with literals written 1.0f, so C++ does not promote to double;
    - mul(M, v) for a matrix product, since linalg's operator* is component-wise where GLSL's is not;
    - components as .x/.y/.z/.w and vectors built by constructors, since linalg has no .rgb or swizzles;
    - no assignment to a parameter, which SPIRV-Cross turns into an inout (in Metal, thread&) parameter;
    - no templates, lambdas, default arguments, `out` parameters or recursion, and only the builtins this
      file provides to C++. SHARED_PER_COMPONENT() below, and SHARED_ODD() in colorspace.h, stand in for
      the higher-order helpers a template would use; GLSL has no variadic macros, so they take a
      one-argument function.
*/

#ifndef HDRVIEW_SHARED_SHIM_H
#define HDRVIEW_SHARED_SHIM_H

#ifdef __cplusplus

#include "fwd.h"

#include <algorithm>
#include <cmath>

namespace shader
{
using vec2 = float2;
using vec3 = float3;
using vec4  = float4;
using ivec2 = int2;
using ivec3 = int3;
using mat3  = float3x3;

using la::dot;
using la::mul;
using la::normalize;
using std::abs;
using std::acos;
using std::asin;
using std::atan2;
using std::ceil;
using std::clamp;
using std::copysign;
using std::cos;
using std::exp;
using std::exp2;
using std::floor;
using std::log;
using std::log10;
using std::log2;
using std::max;
using std::min;
using std::pow;
using std::sin;
using std::sqrt;
} // namespace shader

// clang-format off
#define SHARED_FN    inline
#define SHARED_CONST inline constexpr
#define SHARED_BEGIN namespace shader {
#define SHARED_END   }
// clang-format on

#else

#define SHARED_FN
#define SHARED_CONST const
#define SHARED_BEGIN
#define SHARED_END
#define mul(a, b)   ((a) * (b))
#define log10(x)    (log(x) * 0.43429448190325182f)
#define atan2(y, x) atan(y, x)

// |a| with the sign of b; unlike C's, it treats -0 as positive, since shading languages cannot distinguish it from
// +0. It has another name because Metal has its own copysign(), which would collide with SPIRV-Cross's output.
float shim_copysign(float a, float b) { return b < 0.0f ? -abs(a) : abs(a); }
#define copysign(a, b) shim_copysign(a, b)

#endif

SHARED_BEGIN
/// \p x modulo \p n, in [0, n) whatever the sign of \p x, which GLSL's % does not guarantee.
SHARED_FN int floor_mod(int x, int n) { return x - n * int(floor(float(x) / float(n))); }
SHARED_END

/// Defines the vec3 overload of the one-argument float function \p f, applying it to each component.
#define SHARED_PER_COMPONENT(f)                                                                                        \
    SHARED_FN vec3 f(vec3 v) { return vec3(f(v.x), f(v.y), f(v.z)); }

#endif // HDRVIEW_SHARED_SHIM_H

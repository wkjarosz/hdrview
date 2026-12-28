//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "array2d.h"
#include "edit/progress.h"
#include "fwd.h"
#include "shared/envmap.h"

#include <array>

/// The ways an environment map can be flattened onto a rectangle.
/**
    Each mapping is a pair of functions between a direction and a point on the image, in one world frame.
*/
using EnvMapping = int;
enum EnvMapping_ : EnvMapping
{
    EnvMapping_Angular = 0,   ///< The polar angle is proportional to the distance from the center
    EnvMapping_MirrorBall,    ///< The image of a mirrored sphere
    EnvMapping_LatLong,       ///< Longitude across, latitude down; the usual exchange format
    EnvMapping_Cylindrical,   ///< Longitude across, height down, so each row covers equal solid angle
    EnvMapping_CubeMap,       ///< Six faces laid out as a vertical cross
    EnvMapping_CubeMapColumn, ///< Six faces stacked in one column, as OpenEXR stores them
    EnvMapping_EqualArea,     ///< Clarberg's equal-area square-to-sphere map

    EnvMapping_COUNT
};
// the shared mappings switch on the shader's constants
static_assert(EnvMapping_Angular == shader::ENVMAP_ANGULAR && EnvMapping_MirrorBall == shader::ENVMAP_MIRROR_BALL &&
              EnvMapping_LatLong == shader::ENVMAP_LAT_LONG && EnvMapping_Cylindrical == shader::ENVMAP_CYLINDRICAL &&
              EnvMapping_CubeMap == shader::ENVMAP_CUBE_MAP && EnvMapping_CubeMapColumn == shader::ENVMAP_CUBE_COLUMN &&
              EnvMapping_EqualArea == shader::ENVMAP_EQUAL_AREA);

const char *envmapping_name(int mapping);

/// The aspect ratio, width over height, of an image in \p mapping.
float envmapping_aspect(int mapping);

// The mappings are in src/shared/envmap.h, shared with the image shader: envmap_uv_to_xyz() and its inverse
// envmap_xyz_to_uv(), envmap_uv_is_valid() and nearest_valid_envmap_uv(), each taking an EnvMapping.
using shader::envmap_uv_is_valid;
using shader::envmap_uv_to_xyz;
using shader::envmap_xyz_to_uv;
using shader::nearest_valid_envmap_uv;

/// Where \p uv in the \p src mapping falls in the \p dst mapping.
inline float2 convert_envmap_uv(EnvMapping dst, EnvMapping src, float2 uv)
{
    return envmap_xyz_to_uv(dst, envmap_uv_to_xyz(src, uv));
}

/// Solid angle per unit image area at \p uv, in steradians; 0 off the sphere.
/**
    We weight integrals over the sphere by it, and it integrates to 4*pi over [0,1]^2 for every mapping. We compute
    it analytically, since a finite difference is wrong across cube seams.
*/
float envmap_jacobian(EnvMapping mapping, float2 uv);

/// How remapped_envmap() reads the source.
using EnvMapSampling = int;
enum EnvMapSampling_ : EnvMapSampling
{
    EnvMapSampling_Point = 0, ///< Supersample a Gaussian of a chosen width with bilinear reads
    EnvMapSampling_EWA        ///< Elliptical Gaussian over mip levels
};
static_assert(EnvMapSampling_Point == shader::ENVMAP_SAMPLE_SUPERSAMPLE &&
                  EnvMapSampling_EWA == shader::ENVMAP_SAMPLE_EWA,
              "EnvMapSampling must match src/shared/envmap.h");

/// The rotation that turns by \p yaw about +y, then \p pitch about +x, then \p roll about +z, all in radians.
/**
    R = Ry(yaw) Rx(pitch) Rz(roll): yaw turns the horizon around the up axis, pitch tips it, and roll turns about
    the view's forward axis.
*/
float3x3 envmap_rotation(float yaw, float pitch, float roll);
/// The yaw, pitch and roll of \p rotation, with pitch in [-pi/2, pi/2]; the inverse of envmap_rotation().
/**
    At a pitch of a quarter turn, yaw and roll rotate about the same axis and only their sum or difference is
    determined. This then returns \p roll as the roll and assigns the rest to the yaw.
*/
float3 envmap_euler(const float3x3 &rotation, float roll = 0.f);
/// The shortest rotation, as a unit quaternion (x, y, z, w), taking unit direction \p from to unit direction \p to.
float4 rotation_between(float3 from, float3 to);

/**
    Resample \p src, a \p src_mapping of the sphere, into \p dst_mapping at \p size, rotated by \p rotation.

    The output pixel in direction d takes its value from the source in direction rotation d. Both samplers filter
    each pixel with a Gaussian that we map into the source through the remap. Point sampling distributes
    \p supersample^2 bilinear reads as a Gaussian of \p sigma pixels and maps each one through the remap. EWA maps a
    Gaussian of half a pixel through the remap's local Jacobian, then reads the mip level that matches its minor
    axis at points along its major axis; for EWA, \p supersample is the maximum anisotropy. The samplers are
    envmap_supersample() and envmap_ewa() in src/shared/envmap_sample.h, which the image shader's preview also uses.
*/
Array2Df remapped_envmap(const Array2Df &src, int2 size, EnvMapping dst_mapping, EnvMapping src_mapping,
                         EnvMapSampling sampling = EnvMapSampling_Point, int supersample = 2, float sigma = 0.5f,
                         const float3x3 &rotation = float3x3{la::identity}, AtomicProgress progress = {});

/// The nine spherical harmonic coefficients of \p src, a \p mapping of incident radiance, in envmap_sh_basis()'s order.
/**
    We sum over the source samples, each weighted by its solid angle (envmap_jacobian()).
*/
std::array<float, 9> irradiance_coefficients(const Array2Df &src, EnvMapping mapping, AtomicProgress progress = {});

/// Convolve \p src, a \p mapping of incident radiance, with a clamped cosine, giving irradiance per direction.
/**
    We project \p src onto nine spherical harmonic coefficients (irradiance_coefficients()), which suffice because
    the cosine kernel falls off fast in frequency. The cost is therefore the sum of the two resolutions, not their
    product. Each output sample weights the coefficients by envmap_irradiance_weights() at its direction, as the
    image shader's preview does.
*/
Array2Df irradiance_envmap(const Array2Df &src, int2 size, EnvMapping mapping, AtomicProgress progress = {});

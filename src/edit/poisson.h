//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include "array2d.h"
#include "box.h"
#include "edit/progress.h"

/**
    Seamless paste by gradient-domain compositing (Perez et al., "Poisson Image Editing", SIGGRAPH 2003). Inside a
    mask, we solve for values whose Laplacian matches the source's and that equal the background at the mask's
    border, so that a pasted patch matches the surrounding illumination. We solve this discrete Poisson equation,
    which is sparse and symmetric positive-definite, by conjugate gradients.
*/

/// Values with \p source's Laplacian inside \p mask, and equal to \p background outside it.
/**
    The three arrays must be the same size, and \p mask must be zero along the array's border. We run at most
    \p iterations steps, and stop once the residual is below \p tolerance times its initial value. If
    \p progress is canceled, the result is a partial estimate, which the caller must discard.
*/
Array2Df poisson_blended(const Array2Df &background, const Array2Df &source, const Array2Df &mask, int iterations = 300,
                         float tolerance = 1e-4f, AtomicProgress progress = {});

/// The eight-neighbor discrete Laplacian of \p src, with clamped edges.
/**
    poisson_blended() inverts this operator, and applies it to the source for the guidance field.
*/
Array2Df laplacian(const Array2Df &src);

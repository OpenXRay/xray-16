#pragma once

#include "xrCore/_vector3d.h"

#include <cmath>

namespace CDB
{
ICF bool intersect_ray_aabb(const Fvector& min, const Fvector& max, const Fvector& position,
    const Fvector& inverse_direction, const Fvector& direction, Fvector& coord)
{
    bool inside = true;
    int plane = -1;
    double distance = 0.0;
    double speed = 1.0;

    // Compare times as distance/speed without using the rounded reciprocals.
    // Even an exact edge or corner hit can round outside an adjacent slab otherwise.
    for (int axis = 0; axis < 3; ++axis)
    {
        const double origin = position[axis];
        const bool below = origin < min[axis];
        if (!below && origin <= max[axis])
            continue;

        inside = false;
        // The scalar callers use a zero inverse for axes considered parallel.
        if (inverse_direction[axis] == 0.f)
            continue;

        const double velocity = direction[axis];
        if (below ? velocity <= 0.0 : velocity >= 0.0)
            return false;

        const double limit = below ? min[axis] : max[axis];
        const double axisDistance = std::abs(limit - origin);
        const double axisSpeed = std::abs(velocity);
        if (plane < 0 || axisDistance * speed > distance * axisSpeed)
        {
            plane = axis;
            distance = axisDistance;
            speed = axisSpeed;
            coord[axis] = static_cast<float>(limit);
        }
    }

    if (inside)
    {
        coord = position;
        return true;
    }
    if (plane < 0)
        return false;

    // Keep comparisons in the same denominator. Round coordinates only after accepting the hit.
    for (int axis = 0; axis < 3; ++axis)
    {
        if (axis == plane)
            continue;

        const double origin = position[axis];
        const double travel = distance * direction[axis];
        if (travel < (min[axis] - origin) * speed || travel > (max[axis] - origin) * speed)
            return false;
    }

    const double time = distance / speed;
    for (int axis = 0; axis < 3; ++axis)
    {
        if (axis != plane)
        {
            const double hit = position[axis] + time * direction[axis];
            // Floating-point rounding of the output must not put an accepted contact outside the box.
            const double lower = min[axis];
            const double upper = max[axis];
            coord[axis] = static_cast<float>(hit < lower ? lower : hit > upper ? upper : hit);
        }
    }
    return true;
}
} // namespace CDB

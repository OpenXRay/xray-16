#pragma once

#include "xrCore/_vector3d.h"

#include <cstring>

namespace CDB
{
ICF u32 float_bits(float value)
{
    u32 bits;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

ICF bool intersect_ray_aabb(const Fvector& min, const Fvector& max, const Fvector& position,
    const Fvector& inverse_direction, const Fvector& direction, Fvector& coord)
{
    Fvector MaxT;
    MaxT.x = MaxT.y = MaxT.z = -1.0f;
    bool Inside = true;

    // Find candidate planes.
    if (position[0] < min[0])
    {
        coord[0] = min[0];
        Inside = FALSE;
        if (float_bits(inverse_direction[0]))
            MaxT[0] = (min[0] - position[0]) * inverse_direction[0]; // Calculate T distances to candidate planes
    }
    else if (position[0] > max[0])
    {
        coord[0] = max[0];
        Inside = FALSE;
        if (float_bits(inverse_direction[0]))
            MaxT[0] = (max[0] - position[0]) * inverse_direction[0]; // Calculate T distances to candidate planes
    }
    if (position[1] < min[1])
    {
        coord[1] = min[1];
        Inside = FALSE;
        if (float_bits(inverse_direction[1]))
            MaxT[1] = (min[1] - position[1]) * inverse_direction[1]; // Calculate T distances to candidate planes
    }
    else if (position[1] > max[1])
    {
        coord[1] = max[1];
        Inside = FALSE;
        if (float_bits(inverse_direction[1]))
            MaxT[1] = (max[1] - position[1]) * inverse_direction[1]; // Calculate T distances to candidate planes
    }
    if (position[2] < min[2])
    {
        coord[2] = min[2];
        Inside = FALSE;
        if (float_bits(inverse_direction[2]))
            MaxT[2] = (min[2] - position[2]) * inverse_direction[2]; // Calculate T distances to candidate planes
    }
    else if (position[2] > max[2])
    {
        coord[2] = max[2];
        Inside = FALSE;
        if (float_bits(inverse_direction[2]))
            MaxT[2] = (max[2] - position[2]) * inverse_direction[2]; // Calculate T distances to candidate planes
    }

    // Ray origin inside bounding box
    if (Inside)
    {
        coord = position;
        return true;
    }

    // Get largest of the maxT's for final choice of intersection
    u32 WhichPlane = 0;
    if (MaxT[1] > MaxT[0])
        WhichPlane = 1;
    if (MaxT[2] > MaxT[WhichPlane])
        WhichPlane = 2;

    // Check final candidate actually inside box (if max < 0)
    if (float_bits(MaxT[WhichPlane]) & 0x80000000)
        return false;

    if (0 == WhichPlane)
    { // 1 & 2
        coord[1] = position[1] + MaxT[0] * direction[1];
        if ((coord[1] < min[1]) || (coord[1] > max[1]))
            return false;
        coord[2] = position[2] + MaxT[0] * direction[2];
        if ((coord[2] < min[2]) || (coord[2] > max[2]))
            return false;
        return true;
    }
    if (1 == WhichPlane)
    { // 0 & 2
        coord[0] = position[0] + MaxT[1] * direction[0];
        if ((coord[0] < min[0]) || (coord[0] > max[0]))
            return false;
        coord[2] = position[2] + MaxT[1] * direction[2];
        if ((coord[2] < min[2]) || (coord[2] > max[2]))
            return false;
        return true;
    }
    if (2 == WhichPlane)
    { // 0 & 1
        coord[0] = position[0] + MaxT[2] * direction[0];
        if ((coord[0] < min[0]) || (coord[0] > max[0]))
            return false;
        coord[1] = position[1] + MaxT[2] * direction[1];
        if ((coord[1] < min[1]) || (coord[1] > max[1]))
            return false;
        return true;
    }
    return false;
}
} // namespace CDB

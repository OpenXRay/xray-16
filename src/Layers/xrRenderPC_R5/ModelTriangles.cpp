#include "stdafx.h"
#include "ModelTriangles.h"
#include "LevelTriangles.h"
#include "Layers/xrRender/FVisual.h"
#include "Layers/xrRender/FProgressive.h"
#include "Layers/xrRender/SkeletonX.h"
#include "Layers/xrRender/FSkinnedTypes.h"

namespace xray::render::RENDER_NAMESPACE
{
bool SModelTriangles::Find(const dxRender_Visual* visual)
{
    const Fvisual* usual = dynamic_cast<const Fvisual*>(visual);
    skeleton = dynamic_cast<const CSkeletonX*>(visual);
    if (!skeleton || !usual || !usual->vCount || !usual->p_rm_Vertices || !usual->p_rm_Indices ||
        skeleton->RenderMode == CSkeletonX::RM_SKINNING_SOFT)
        return false;

    ID3D11Buffer* buffer = usual->p_rm_Vertices->GetBufferHandle();
    vertices = CHostBuffer::GetData(buffer);
    key = CHostBuffer::GetNumber(buffer);
    corner_count = usual->vCount;
    is_rigid = skeleton->RenderMode == CSkeletonX::RM_SINGLE || skeleton->RenderMode == CSkeletonX::RM_SINGLE_HQ;
    bone_count = is_rigid ? 1 : skeleton->RMS_bonecount;
    indices = reinterpret_cast<const u16*>(CHostBuffer::GetData(usual->p_rm_Indices->GetBufferHandle()));
    index_count = usual->iCount;
    first = 0;
    count = usual->dwPrimitives * 3;
    details = nullptr;
    if (const FProgressive* progressive = dynamic_cast<const FProgressive*>(usual))
    {
        details = &progressive->nSWI;
        first = details->sw[0].offset;
        count = details->sw[0].num_tris * 3;
    }
    return true;
}

// q_tc of FSkinnedTypes.h, back
static float GetPlace(float value)
{
    return value;
}

static float GetPlace(s16 value)
{
    return float(value) * (16.f / 32767.f);
}

// Where each format keeps the texture, the bones and their weights.
template <typename T>
static void SetRest(SModelTriangles::SCorner& to, const vertHW_1W<T>& from)
{
    to.place.set(GetPlace(from.TexCoord[0]), GetPlace(from.TexCoord[1]));
    to.bones = u32(from.get_bone()) << 24;
    to.weights = 0;
}

template <typename T>
static void SetRest(SModelTriangles::SCorner& to, const vertHW_2W<T>& from)
{
    to.place.set(GetPlace(from.TexCoord_and_index[0]), GetPlace(from.TexCoord_and_index[1]));
    to.bones = from.get_bone(1) | u32(from.get_bone(0)) << 24; // the weight is that of the second one
    to.weights = color_get_A(from.Normal_and_w);
}

template <typename T>
static void SetRest(SModelTriangles::SCorner& to, const vertHW_3W<T>& from)
{
    to.place.set(GetPlace(from.TexCoord_and_index[0]), GetPlace(from.TexCoord_and_index[1]));
    to.bones = from.get_bone(0) | from.get_bone(1) << 8 | u32(from.get_bone(2)) << 24;
    to.weights = color_get_A(from.Normal_and_w) | color_get_A(from.Tangent_and_w) << 8;
}

template <typename T>
static void SetRest(SModelTriangles::SCorner& to, const vertHW_4W<T>& from)
{
    to.place.set(GetPlace(from.TexCoord[0]), GetPlace(from.TexCoord[1]));
    to.bones =
        from.get_bone(0) | from.get_bone(1) << 8 | from.get_bone(2) << 16 | u32(from.get_bone(3)) << 24;
    to.weights = color_get_A(from.Normal_and_w) | color_get_A(from.Tangent_and_w) << 8 |
        color_get_A(from.Binormal_and_w) << 16;
}

template <class T>
static void SetCorners(xr_vector<SModelTriangles::SCorner>& corners, const void* vertices)
{
    // all the formats begin alike: the point, then the normal, the tangent and the binormal with something in alpha
    const T* from = static_cast<const T*>(vertices);
    for (SModelTriangles::SCorner& to : corners)
    {
        const u32* axes = reinterpret_cast<const u32*>(from->Position + 4);
        from->get_pos(to.P);
        to.N = axes[0] & 0xffffff;
        to.T = axes[1] & 0xffffff;
        to.B = axes[2] & 0xffffff;
        SetRest(to, *from++);
    }
}

void SModelTriangles::GetCorners(xr_vector<SCorner>& corners) const
{
    corners.resize(corner_count);
    switch (skeleton->RenderMode)
    {
    case CSkeletonX::RM_SINGLE:
    case CSkeletonX::RM_SKINNING_1B: SetCorners<vertHW_1W<s16>>(corners, vertices); break;
    case CSkeletonX::RM_SKINNING_2B: SetCorners<vertHW_2W<s16>>(corners, vertices); break;
    case CSkeletonX::RM_SKINNING_3B: SetCorners<vertHW_3W<s16>>(corners, vertices); break;
    case CSkeletonX::RM_SKINNING_4B: SetCorners<vertHW_4W<s16>>(corners, vertices); break;
    case CSkeletonX::RM_SINGLE_HQ:
    case CSkeletonX::RM_SKINNING_1B_HQ: SetCorners<vertHW_1W<float>>(corners, vertices); break;
    case CSkeletonX::RM_SKINNING_2B_HQ: SetCorners<vertHW_2W<float>>(corners, vertices); break;
    case CSkeletonX::RM_SKINNING_3B_HQ: SetCorners<vertHW_3W<float>>(corners, vertices); break;
    case CSkeletonX::RM_SKINNING_4B_HQ: SetCorners<vertHW_4W<float>>(corners, vertices); break;
    }
    if (is_rigid) // GetBones gives only that one
        for (SCorner& corner : corners)
            corner.bones = 0;
}

void SModelTriangles::GetBent(const Fmatrix& transform, xr_vector<vertRender>& corners) const
{
    xr_vector<SCorner> straight;
    xr_vector<Fmatrix> bones(bone_count);
    GetCorners(straight);
    for (u32 i = 0; i < bone_count; ++i)
        bones[i] = GetBone(i, transform);
    corners.resize(corner_count);
    for (u32 i = 0; i < corner_count; ++i)
    {
        const SCorner& from = straight[i];
        const Fvector normal = GetNormal(from.N);
        vertRender& to = corners[i];
        to.P.set(0.f, 0.f, 0.f);
        to.N.set(0.f, 0.f, 0.f);
        to.u = from.place.x;
        to.v = from.place.y;
        u32 rest = 255;
        for (u32 k = 0; k < 4; ++k)
        {
            const u32 weight = k < 3 ? from.weights >> k * 8 & 0xff : rest;
            if (!weight)
                continue;
            const Fmatrix& bone = bones[from.bones >> k * 8 & 0xff];
            Fvector moved;
            bone.transform_tiny(moved, from.P);
            to.P.mad(moved, weight / 255.f);
            bone.transform_dir(moved, normal);
            to.N.mad(moved, weight / 255.f);
            rest -= _min(weight, rest);
        }
    }
}

Fmatrix SModelTriangles::GetBone(u32 number, const Fmatrix& transform) const
{
    Fmatrix place;
    place.mul_43(transform, skeleton->Parent->LL_GetTransform_R(u16(is_rigid ? skeleton->RMS_boneid : number)));
    return place;
}

void SModelTriangles::GetBones(const Fmatrix& transform, xr_vector<Fvector4>& rows) const
{
    for (u32 i = 0; i < bone_count; ++i)
    {
        const Fmatrix place = GetBone(i, transform);
        rows.push_back(Fvector4().set(place._11, place._21, place._31, place._41));
        rows.push_back(Fvector4().set(place._12, place._22, place._32, place._42));
        rows.push_back(Fvector4().set(place._13, place._23, place._33, place._43));
    }
}
} // namespace xray::render::RENDER_NAMESPACE

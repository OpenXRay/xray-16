#include "stdafx.h"
#include "PostProcess.h"

#include <DirectXTex.h>

namespace xray::render::RENDER_NAMESPACE
{
static const float MIDDLE[4] = { .5f, .5f, .5f, .5f }; // of the exposure, there the eye begins

// Two bells over each other, the wide one and a narrow one: 1 to 7 steps away from the middle, and the middle itself.
static void GetWeights(float radius, float sum, Fvector4& near_steps, Fvector4& far_steps)
{
    float weights[8] = {};
    const float radii[2] = { radius, radius / 3.f };
    for (u32 k = 0; k < 2; ++k)
    {
        float bell[8];
        float total = 0.f;
        for (u32 i = 0; i < 8; ++i)
        {
            bell[i] = expf(-float(i * i) / (2.f * radii[k] * radii[k]));
            total += i ? 2.f * bell[i] : bell[i];
        }
        for (u32 i = 0; i < 8; ++i)
            weights[i] += sum * bell[i] / total;
    }
    near_steps.set(weights[1], weights[2], weights[3], weights[4]);
    far_steps.set(weights[5], weights[6], weights[7], weights[0]);
}

CPostProcess::CPostProcess()
{
    m_history_frame = u32(-1);
    m_history_view.identity();
    m_history_eye.set(0.f, 0.f, 0.f);
}

void CPostProcess::Create()
{
    CHECK_OR_EXIT(CreatePasses() && CreateTargets() && LoadNoise(),
        "DirectX 12 could not prepare the end of the frame, see the log.");
}

void CPostProcess::Destroy()
{
    if (m_root)
        HW12.WaitIdle();
    *this = CPostProcess();
}

void CPostProcess::Reset()
{
    HW12.WaitIdle();
    CHECK_OR_EXIT(CreateTargets(),
        "DirectX 12 could not prepare the end of the frame for this resolution, see the log.");
    m_depth.Reset();
    m_history_frame = u32(-1);
}

bool CPostProcess::CreatePasses()
{
    const struct
    {
        pcstr name;
        pcstr variant;
    } passes[PASSES] = {
        { "post_air" },
        { "post_smooth" },
        { "post_bright" },
        { "post_blur" },
        { "post_blur", "DOWN" },
        { "post_adapt" },
        { "post_adapt", "LAST" },
        { "post_mix" }
    };
    for (u32 i = 0; i < PASSES; ++i)
        if (!HW12.CreatePass(passes[i].name, passes[i].variant, m_root, m_passes[i]))
            return false;
    const D3D12_DESCRIPTOR_HEAP_DESC heap = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, VIEWS * 2 + MAX_COLOR_MAPS,
        D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE };
    CHECK_DX12(HW12.pDevice->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_descriptors)));
    m_color_maps.Create(m_descriptors.Get(), VIEWS * 2, MAX_COLOR_MAPS);
    return true;
}

bool CPostProcess::CreateTargets()
{
    const u32 width = HW.m_SceneWidth, height = HW.m_SceneHeight;
    if (!HW12.CreateShared(DXGI_FORMAT_R16G16B16A16_FLOAT, width, height, m_image) ||
        !HW12.CreateShared(DXGI_FORMAT_R8G8B8A8_UNORM, width, height, m_distortion, CHW12::EVEN) ||
        !HW12.CreateShared(DXGI_FORMAT_R16G16B16A16_FLOAT, width, height, m_drops) ||
        !HW12.CreateShared(DXGI_FORMAT_R32_FLOAT, 1, 1, m_exposure, MIDDLE) ||
        !HW12.CreateTarget(DXGI_FORMAT_R16G16B16A16_FLOAT, width, height, m_rough) ||
        !HW12.CreateTarget(DXGI_FORMAT_R16G16B16A16_FLOAT, Device.dwWidth, Device.dwHeight, m_history[0]) ||
        !HW12.CreateTarget(DXGI_FORMAT_R16G16B16A16_FLOAT, Device.dwWidth, Device.dwHeight, m_history[1]) ||
        !HW12.CreateTarget(DXGI_FORMAT_R32_FLOAT, width, height, m_history_distance[0]) ||
        !HW12.CreateTarget(DXGI_FORMAT_R32_FLOAT, width, height, m_history_distance[1]) ||
        !HW12.CreateTarget(DXGI_FORMAT_R16G16B16A16_FLOAT, BLOOM_size_X, BLOOM_size_Y, m_glow) ||
        !HW12.CreateTarget(DXGI_FORMAT_R16G16B16A16_FLOAT, BLOOM_size_X, BLOOM_size_Y, m_glow_between) ||
        !HW12.CreateTarget(DXGI_FORMAT_R32_FLOAT, 8, 8, m_luminance))
        return false;

    HW12.BeginPass();
    HW12.ClearShared(m_exposure.Get(), MIDDLE);
    HW12.EndPass();
    return true;
}

// The grain of the old film that the game lays over the picture when the player is ill.
bool CPostProcess::LoadNoise()
{
    string_path path;
    if (!FS.exist(path, "$game_textures$", "fx\\fx_noise2", ".dds"))
    {
        Msg("! DX12: no texture fx\\fx_noise2");
        return false;
    }
    DirectX::ScratchImage file;
    IReader* reader = FS.r_open(path);
    const HRESULT loaded =
        DirectX::LoadFromDDSMemory((const u8*)reader->pointer(), reader->length(), DirectX::DDS_FLAGS_NONE, nullptr,
            file);
    FS.r_close(reader);
    CHECK_DX12(loaded);

    HW12.BeginPass();
    const bool created = HW12.CreateTexture(file.GetImages(), file.GetImageCount(), 1, HW12.GetTemporary(), m_noise);
    HW12.EndPass();
    return created;
}

u32 CPostProcess::GetColorMap(const shared_str& name)
{
    if (!name.size())
        return u32(-1);
    if (!m_color_maps.IsLoaded(name))
    {
        HW12.BeginPass();
        m_color_maps.Load(name);
        HW12.EndPass();
    }
    return m_color_maps.Get(name);
}

// In the order of ROOT in post.h. What one frame gathers, the next one looks into.
void CPostProcess::CreateViews()
{
    const CDeferred& deferred = RImplementation.Deferred;
    const u32 step = HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_descriptors->GetCPUDescriptorHandleForHeapStart();
    for (u32 set = 0; set < 2; ++set)
    {
        ID3D12Resource* now = m_history[set].Get();
        ID3D12Resource* before = m_history[1 - set].Get();
        ID3D12Resource* read[READ] = { now, deferred.GetMotion(), m_distortion.Get(), deferred.GetPosition(),
            m_noise.Get(), m_glow.Get(), m_glow_between.Get(), m_luminance.Get(), m_rough.Get(), m_depth.Get(), before,
            m_history_distance[1 - set].Get(), RImplementation.Rays.GetAir(set), m_image.Get(), m_drops.Get() };
        ID3D12Resource* written[WRITTEN] = { m_glow.Get(), m_glow_between.Get(), m_luminance.Get(), m_exposure.Get(),
            HW12.GetScreen(), now, m_history_distance[set].Get(), m_rough.Get() };
        for (u32 i = 0; i < READ; ++i, descriptor.ptr += step)
            HW12.pDevice->CreateShaderResourceView(read[i], nullptr, descriptor);
        for (u32 i = 0; i < WRITTEN; ++i, descriptor.ptr += step)
            HW12.pDevice->CreateUnorderedAccessView(written[i], nullptr, nullptr, descriptor);
    }
}

bool CPostProcess::IsSmoothEnabled() const
{
    return !!ps_r5_flags.test(R5FLAG_AA);
}

// Halton's points: any few of them one after another lie evenly over the pixel. Never as far as half of it, there the
// next one begins.
float CPostProcess::GetMipBias() const
{
    // between the pixels there is room for more
    return ps_r__tf_Mipbias - (IsSmoothEnabled() ? .5f : 0.f) + log2f(float(HW.m_SceneHeight) / float(Device.dwHeight));
}

Fvector2 CPostProcess::GetJitter() const
{
    Fvector2 jitter = { 0.f, 0.f };
    if (IsSmoothEnabled())
        for (u32 axis = 0; axis < 2; ++axis)
        {
            const u32 base = 2 + axis;
            float share = 1.f;
            float point = 0.f;
            for (u32 i = Device.dwFrame % 16 + 1; i; i /= base)
            {
                share /= float(base);
                point += share * float(i % base);
            }
            (axis ? jitter.y : jitter.x) = point - 0.5f;
        }
    return jitter;
}

Fmatrix CPostProcess::GetJittered(const Fmatrix& project) const
{
    const Fvector2 jitter = GetJitter();
    Fmatrix shift, result;
    shift.translate(2.f * jitter.x / HW.m_SceneWidth, -2.f * jitter.y / HW.m_SceneHeight, 0.f);
    result.mul(shift, project);
    return result;
}

Fmatrix CPostProcess::GetUnproject() const
{
    Fmatrix view = Device.mView, project, result;
    view.c.set(0.f, 0.f, 0.f);
    project.mul(Device.mProject, view);
    project = GetJittered(project);
    DirectX::XMStoreFloat4x4((DirectX::XMFLOAT4X4*)&result,
        DirectX::XMMatrixInverse(nullptr, DirectX::XMLoadFloat4x4((const DirectX::XMFLOAT4X4*)&project)));
    return result;
}

void CPostProcess::Render(SParams& params)
{
    PIX_EVENT(POST_PROCESS);
    params.size.set(float(HW.m_SceneWidth), float(HW.m_SceneHeight));
    params.window.set(float(Device.dwWidth), float(Device.dwHeight));
    const bool has_distortion = RImplementation.o.distortion_enabled && RImplementation.Forward.HasDistortion();
    params.has_distortion = has_distortion ? 1.f : 0.f;
    GetWeights(ps_r2_ls_bloom_kernel_g, ps_r2_ls_bloom_kernel_scale, params.weights[0], params.weights[1]);
    GetWeights(ps_r2_ls_bloom_kernel_g * params.size.y / params.size.x, ps_r2_ls_bloom_kernel_scale, params.weights[2],
        params.weights[3]);

    // what lies with the rays and with CDeferred moves when the size of the scene changes
    ID3D12Resource* depth = RImplementation.Deferred.GetDepth();
    ID3D12Resource* position = RImplementation.Deferred.GetPosition();
    if (m_depth.Get() != depth)
    {
        HW12.WaitIdle();
        m_depth = depth;
        CreateViews();
    }
    const bool smooth = IsSmoothEnabled();
    const u32 set = Device.dwFrame % 2;
    params.unproject = GetUnproject();
    params.previous = m_history_view;
    params.eye_previous = m_history_eye;
    params.eye = Device.vCameraPosition;
    params.is_fresh = m_history_frame + 1 != Device.dwFrame;
    params.mblur = params.is_fresh ? 0.f : ps_r2_mblur;
    params.jitter = GetJitter();
    params.is_smooth = smooth;
    params.has_air = RImplementation.Rays.HasAir();
    params.has_motion = RImplementation.Deferred.HasMotion();
    params.sharpness = smooth ? .5f : 0.f;
    params.contrast = ps_r5_contrast;
    params.glow_share = ps_r5_glow;
    params.has_drops = RImplementation.Forward.HasDrops();
    m_history_view = Device.mFullTransform;
    m_history_eye = Device.vCameraPosition;
    m_history_frame = Device.dwFrame;

    HW12.BeginPass();
    ComPtr<ID3D12Resource>& constants = m_params[HW12.GetFrame()];
    if (!HW12.FillUpload(&params, sizeof(params), HW12.GetTemporary(), constants))
    {
        HW12.EndPass();
        return;
    }
    if (has_distortion)
        HW12.ClearShared(m_distortion.Get(), CHW12::EVEN);
    RImplementation.Forward.Render(m_image.Get(), has_distortion ? m_distortion.Get() : nullptr,
        params.has_drops ? m_drops.Get() : nullptr, position, depth);

    const D3D12_RESOURCE_STATES idle = D3D12_RESOURCE_STATE_COMMON;
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const D3D12_RESOURCE_STATES write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    ID3D12Resource* smoothed = m_history[set].Get();
    ID3D12Resource* distance = m_history_distance[set].Get();
    ID3D12Resource* glow = m_glow.Get();
    ID3D12Resource* between = m_glow_between.Get();
    ID3D12Resource* finished = HW12.GetScreen();
    const D3D12_RESOURCE_BARRIER before[7] = {
        CHW12::GetTransition(m_image.Get(), idle, read),
        CHW12::GetTransition(m_distortion.Get(), idle, read),
        CHW12::GetTransition(m_drops.Get(), idle, read),
        CHW12::GetTransition(position, idle, read),
        CHW12::GetTransition(m_exposure.Get(), idle, write),
        CHW12::GetTransition(finished, idle, write),
        CHW12::GetTransition(depth, idle, read),
    };
    const D3D12_RESOURCE_BARRIER after[7] = {
        CHW12::GetTransition(m_image.Get(), read, idle),
        CHW12::GetTransition(m_distortion.Get(), read, idle),
        CHW12::GetTransition(m_drops.Get(), read, idle),
        CHW12::GetTransition(position, read, idle),
        CHW12::GetTransition(m_exposure.Get(), write, idle),
        CHW12::GetTransition(finished, write, idle),
        CHW12::GetTransition(depth, read, idle),
    };
    const struct
    {
        u32 pass;
        u32 width;
        u32 height;
        u32 count;
        D3D12_RESOURCE_BARRIER barriers[3];
    } steps[PASSES] = {
        { PASS_AIR, HW.m_SceneWidth, HW.m_SceneHeight, 2,
            { CHW12::GetTransition(m_rough.Get(), read, write), CHW12::GetTransition(distance, read, write) } },
        { PASS_SMOOTH, Device.dwWidth, Device.dwHeight, 3,
            { CHW12::GetTransition(m_rough.Get(), write, read), CHW12::GetTransition(smoothed, read, write),
                CHW12::GetTransition(distance, write, read) } },
        { PASS_BRIGHT, BLOOM_size_X, BLOOM_size_Y, 2,
            { CHW12::GetTransition(glow, read, write), CHW12::GetTransition(smoothed, write, read) } },
        { PASS_ADAPT, 8, 8, 2,
            { CHW12::GetTransition(glow, write, read), CHW12::GetTransition(m_luminance.Get(), read, write) } },
        { PASS_ADAPT_LAST, 1, 1, 1, { CHW12::GetTransition(m_luminance.Get(), write, read) } },
        { PASS_BLUR, BLOOM_size_X, BLOOM_size_Y, 1, { CHW12::GetTransition(between, read, write) } },
        { PASS_BLUR_DOWN, BLOOM_size_X, BLOOM_size_Y, 2,
            { CHW12::GetTransition(between, write, read), CHW12::GetTransition(glow, read, write) } },
        { PASS_MIX, Device.dwWidth, Device.dwHeight, 1, { CHW12::GetTransition(glow, write, read) } },
    };
    HW12.BeginTime(CHW12::TIME_POST);
    ID3D12DescriptorHeap* heap = m_descriptors.Get();
    HW12.pList->SetDescriptorHeaps(1, &heap);
    HW12.pList->SetComputeRootSignature(m_root.Get());
    HW12.pList->SetComputeRootConstantBufferView(0, constants->GetGPUVirtualAddress());
    const u32 step = HW12.pDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_GPU_DESCRIPTOR_HANDLE views = m_descriptors->GetGPUDescriptorHandleForHeapStart();
    views.ptr += set * VIEWS * step;
    HW12.pList->SetComputeRootDescriptorTable(1, views);
    views.ptr += (2 - set) * VIEWS * step;
    HW12.pList->SetComputeRootDescriptorTable(2, views);
    HW12.pList->ResourceBarrier(7, before);
    for (u32 i = 0; i < PASSES; ++i)
    {
        HW12.pList->ResourceBarrier(steps[i].count, steps[i].barriers);
        HW12.pList->SetPipelineState(m_passes[steps[i].pass].Get());
        HW12.pList->Dispatch((steps[i].width + 7) / 8, (steps[i].height + 7) / 8, 1);
    }
    HW12.pList->ResourceBarrier(7, after);
    HW12.EndTime();
    HW12.EndPass();
}
} // namespace xray::render::RENDER_NAMESPACE

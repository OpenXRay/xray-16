#include "stdafx.h"
#include "HW12.h"

#include <DirectXTex.h>

#pragma comment(lib, "d3d12.lib")

namespace xray::render::RENDER_NAMESPACE
{
CHW12 HW12;
const float CHW12::EVEN[4] = { 127 / 255.f, 127 / 255.f, 0.f, 127 / 255.f };

CHW12::CHW12()
{
    for (u32 i = 0; i < FRAMES; ++i)
    {
        m_frames[i].used = 0;
        m_frames[i].span_count = 0;
        ZeroMemory(m_frames[i].host_sums, sizeof(m_frames[i].host_sums));
    }
    for (u32 i = 0; i < TIMES; ++i)
        m_time[i] = m_host_time[i] = 0.f;
    m_frame = 0;
    m_opened = u32(-1);
    m_fence_value = 0;
    m_frame_value = 0;
    m_span = 0;
    m_host_part = m_host_outer = TIME_IDLE;
    m_host_timer.Start();
}

bool CHW12::CreateDevice()
{
    ComPtr<ID3D12Device5> device;
    CHECK_DX12(D3D12CreateDevice(HW.m_pAdapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)));

    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options = {};
    CHECK_DX12(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options)));
    if (options.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
    {
        Msg("! DX12: this GPU has no DXR 1.1");
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC queue = {};
    CHECK_DX12(device->CreateCommandQueue(&queue, IID_PPV_ARGS(&m_queue)));
    for (u32 i = 0; i < FRAMES; ++i)
        CHECK_DX12(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(&m_frames[i].allocator)));
    CHECK_DX12(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_frames[0].allocator.Get(), nullptr,
        IID_PPV_ARGS(&pList)));
    CHECK_DX12(pList->Close());

    m_fence_value = 0;
    m_frame_value = 0;
    CHECK_DX12(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)));

    pDevice = device;

    const D3D12_DESCRIPTOR_HEAP_DESC target = { D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1 };
    CHECK_DX12(pDevice->CreateDescriptorHeap(&target, IID_PPV_ARGS(&m_target)));

    // two moments for every span, the start and the end
    D3D12_QUERY_HEAP_DESC times = { D3D12_QUERY_HEAP_TYPE_TIMESTAMP, FRAMES * MAX_SPANS * 2 };
    CHECK_DX12(pDevice->CreateQueryHeap(&times, IID_PPV_ARGS(&m_times)));
    if (!CreateBuffer(FRAMES * MAX_SPANS * 2 * sizeof(u64), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE,
            D3D12_RESOURCE_STATE_COPY_DEST, m_times_read))
        return false;

    Msg("* DX12: DXR tier %d.%d", options.RaytracingTier / 10, options.RaytracingTier % 10);
    return true;
}

void CHW12::DestroyDevice()
{
    if (pDevice)
        WaitIdle();
    m_swap_chain.Reset();
    m_screen.Reset();
    m_screen_view.Reset();
    m_screen_root.Reset();
    m_screen_pass.Reset();
    m_gamma.Reset();
    m_compiler.Reset();
    m_target.Reset();
    m_times_read.Reset();
    m_times.Reset();
    m_fence.Reset();
    pList.Reset();
    for (u32 i = 0; i < FRAMES; ++i)
    {
        m_frames[i] = SFrame();
        m_frames[i].used = 0;
        m_frames[i].span_count = 0;
    }
    m_opened = u32(-1);
    m_queue.Reset();
    pDevice.Reset();
}

//////////////////////////////////////////////////////////////////////////
// The window

bool CHW12::CreateSwapChain(const DXGI_SWAP_CHAIN_DESC& description)
{
    DXGI_SWAP_CHAIN_DESC1 chain = {};
    chain.Width = description.BufferDesc.Width;
    chain.Height = description.BufferDesc.Height;
    chain.Format = description.BufferDesc.Format;
    chain.SampleDesc.Count = 1;
    chain.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    chain.BufferCount = FRAMES;
    chain.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    ComPtr<IDXGIFactory2> factory;
    ComPtr<IDXGISwapChain1> created;
    CHECK_DX12(HW.m_pAdapter->GetParent(IID_PPV_ARGS(&factory)));
    CHECK_DX12(factory->CreateSwapChainForHwnd(m_queue.Get(), description.OutputWindow, &chain, nullptr, nullptr,
        &created));
    CHECK_DX12(created.As(&m_swap_chain));
    // the console of the game changes the size of the window, not the keys of the system
    factory->MakeWindowAssociation(description.OutputWindow, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);

    const D3D12_DESCRIPTOR_HEAP_DESC view = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1,
        D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE };
    CHECK_DX12(pDevice->CreateDescriptorHeap(&view, IID_PPV_ARGS(&m_screen_view)));
    return CreatePass("screen", nullptr, GetBlend(D3D12_BLEND_ONE, D3D12_BLEND_ZERO), chain.Format, m_screen_root,
        m_screen_pass);
}

bool CHW12::ResizeSwapChain(u32 width, u32 height)
{
    WaitIdle();
    CHECK_DX12(m_swap_chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0));
    return true;
}

bool CHW12::CreateScreen(u32 width, u32 height)
{
    WaitIdle();
    if (!CreateShared(DXGI_FORMAT_R8G8B8A8_UNORM, width, height, m_screen))
        return false;
    pDevice->CreateShaderResourceView(m_screen.Get(), nullptr, m_screen_view->GetCPUDescriptorHandleForHeapStart());
    return true;
}

void CHW12::ClearScreen(const Fcolor& color)
{
    const float values[4] = { color.r, color.g, color.b, color.a };
    BeginPass();
    ClearShared(m_screen.Get(), values);
    EndPass();
}

void CHW12::GetGammaControlCapabilities(DXGI_GAMMA_CONTROL_CAPABILITIES& capabilities) const
{
    capabilities.ScaleAndOffsetSupported = FALSE;
    capabilities.MinConvertedValue = 0.f;
    capabilities.MaxConvertedValue = 1.f;
    capabilities.NumGammaControlPoints = GAMMA_POINTS;
    for (u32 i = 0; i < GAMMA_POINTS; ++i)
        capabilities.ControlPointPositions[i] = i / float(GAMMA_POINTS - 1);
}

bool CHW12::SetGammaControl(const DXGI_GAMMA_CONTROL& control)
{
    if (m_gamma)
        GetTemporary().push_back(m_gamma);
    return CreateUpload(control.GammaCurve, GAMMA_POINTS * sizeof(DXGI_RGB), m_gamma);
}

void CHW12::Present()
{
    ComPtr<ID3D12Resource> buffer;
    if (!m_gamma || FAILED(m_swap_chain->GetBuffer(m_swap_chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer))))
        return;
    const D3D12_RESOURCE_BARRIER before[2] = { GetTransition(buffer.Get(), D3D12_RESOURCE_STATE_PRESENT,
                                                   D3D12_RESOURCE_STATE_RENDER_TARGET),
        GetTransition(m_screen.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) };
    const D3D12_RESOURCE_BARRIER after[2] = { GetTransition(buffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                  D3D12_RESOURCE_STATE_PRESENT),
        GetTransition(m_screen.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON) };
    BeginPass();
    pList->ResourceBarrier(2, before);
    SetTarget(buffer.Get());
    pList->SetDescriptorHeaps(1, m_screen_view.GetAddressOf());
    pList->SetPipelineState(m_screen_pass.Get());
    pList->SetGraphicsRootSignature(m_screen_root.Get());
    pList->SetGraphicsRootShaderResourceView(0, m_gamma->GetGPUVirtualAddress());
    pList->SetGraphicsRootDescriptorTable(1, m_screen_view->GetGPUDescriptorHandleForHeapStart());
    pList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    pList->DrawInstanced(3, 1, 0, 0);
    pList->ResourceBarrier(2, after);
    EndPass();
    const HRESULT shown = m_swap_chain->Present(psDeviceFlags.test(rsVSync) ? 1 : 0, 0);
    static HRESULT said = S_OK;
    if (FAILED(shown) && shown != said)
        Msg("! DX12: 0x%08x, the frame could not be shown; the device says 0x%08x", said = shown,
            pDevice->GetDeviceRemovedReason());
}

//////////////////////////////////////////////////////////////////////////
// The passes

void CHW12::BeginFrame()
{
    if (m_opened == Device.dwFrame)
        return;
    m_opened = Device.dwFrame;
    SFrame& frame = m_frames[++m_frame % FRAMES];
    Wait(frame.used);
    ReadTime();
    frame.span_count = 0;
    ZeroMemory(frame.host_sums, sizeof(frame.host_sums));
    frame.temporary.clear();
    frame.allocator->Reset();
}

void CHW12::BeginPass()
{
    BeginFrame();
    pList->Reset(m_frames[GetFrame()].allocator.Get(), nullptr);
}

void CHW12::EndPass()
{
    ExecuteCommandList(pList.Get());
}

bool CHW12::CreateCommandList(SCommandList& list)
{
    for (u32 i = 0; i < FRAMES; ++i)
        CHECK_DX12(pDevice->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&list.allocators[i])));
    CHECK_DX12(pDevice->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, list.allocators[0].Get(), nullptr,
        IID_PPV_ARGS(&list.pList)));
    CHECK_DX12(list.pList->Close());
    return true;
}

void CHW12::BeginPass(SCommandList& list, ETime part)
{
    BeginFrame();
    ID3D12CommandAllocator* allocator = list.allocators[GetFrame()].Get();
    allocator->Reset(); // the GPU is done with the last pass that had it, as with all of that frame
    list.pList->Reset(allocator, nullptr);
    list.span = BeginSpan(list.pList.Get(), part);
}

void CHW12::EndPass(SCommandList& list)
{
    EndSpan(list.pList.Get(), list.span);
    ExecuteCommandList(list.pList.Get());
    resources& temporary = GetTemporary();
    temporary.insert(temporary.end(), list.temporary.begin(), list.temporary.end());
    list.temporary.clear();
}

void CHW12::ExecuteCommandList(ID3D12GraphicsCommandList4* list)
{
    list->Close();
    ID3D12CommandList* lists[1] = { list };
    m_queue->ExecuteCommandLists(1, lists);
    m_queue->Signal(m_fence.Get(), ++m_fence_value);
    m_frames[GetFrame()].used = m_fence_value;
}

void CHW12::Wait(u64 value)
{
    const ETime outer = SetHostPart(TIME_WAIT);
    while (m_fence->GetCompletedValue() < value)
        SwitchToThread();
    SetHostPart(outer);
}

void CHW12::WaitIdle()
{
    m_queue->Signal(m_fence.Get(), ++m_fence_value);
    Wait(m_fence_value);
}

void CHW12::WaitFrame()
{
    Wait(m_frame_value);
    m_frame_value = m_fence_value;
}

//////////////////////////////////////////////////////////////////////////
// The buffers and the textures

HRESULT CHW12::CompileShader(ID3DBlob* text, LPCSTR entry, LPCSTR target, ID3DBlob** code, ID3DBlob** errors)
{
    if (!m_compiler)
    {
        const HMODULE library = LoadLibraryA("dxcompiler.dll");
        const DxcCreateInstanceProc create =
            library ? DxcCreateInstanceProc(GetProcAddress(library, "DxcCreateInstance")) : nullptr;
        if (!create)
        {
            Msg("! DX12: no dxcompiler.dll beside the game");
            return E_NOINTERFACE;
        }
        const HRESULT created = create(CLSID_DxcCompiler, IID_PPV_ARGS(&m_compiler));
        if (FAILED(created))
            return created;
    }

    wchar_t entry_wide[64], target_wide[16];
    mbstowcs_s(nullptr, entry_wide, entry, _TRUNCATE);
    mbstowcs_s(nullptr, target_wide, target, _TRUNCATE);
    LPCWSTR arguments[] = { L"-E", entry_wide, L"-T", target_wide };
    const DxcBuffer source = { text->GetBufferPointer(), text->GetBufferSize(), DXC_CP_ACP };
    ComPtr<IDxcResult> compiled;
    HRESULT result = m_compiler->Compile(&source, arguments, 4, nullptr, IID_PPV_ARGS(&compiled));
    if (FAILED(result))
        return result;
    compiled->GetStatus(&result);
    compiled->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(errors), nullptr);
    if (SUCCEEDED(result))
        result = compiled->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(code), nullptr);
    return result;
}

bool CHW12::LoadShader(LPCSTR name, LPCSTR extension, LPCSTR variant, ComPtr<ID3DBlob>& code)
{
    string_path path, file_name;
    xr_sprintf(path, "r5\\%s.%s", name, extension);
    IReader* text = FS.r_open("$game_shaders$", path);
    if (!text)
    {
        Msg("! DX12: no shader %s", path);
        return false;
    }
    xr_sprintf(path, SHADERS_CACHE "%s.%s\\%s", name, extension, variant ? variant : "main");
    FS.update_path(file_name, "$app_data_root$", path);

    string16 target;
    xr_sprintf(target, "%s_6_5", extension);
    const D3D_SHADER_MACRO defines[] = {
        { variant,  "1" },
        {    nullptr, nullptr }
    };
    const HRESULT loaded = RImplementation.shader_load(file_name, (LPCSTR)text->pointer(), text->length(), defines,
        "main", target, 0, &code);
    FS.r_close(text);
    CHECK_DX12(loaded);
    return true;
}

bool CHW12::CreatePass(LPCSTR name, LPCSTR variant, ComPtr<ID3D12RootSignature>& root,
    ComPtr<ID3D12PipelineState>& pass)
{
    ComPtr<ID3DBlob> code;
    if (!LoadShader(name, "cs", variant, code))
        return false;
    if (!root)
        CHECK_DX12(pDevice->CreateRootSignature(0, code->GetBufferPointer(), code->GetBufferSize(),
            IID_PPV_ARGS(&root)));
    D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline = {};
    pipeline.pRootSignature = root.Get();
    pipeline.CS.pShaderBytecode = code->GetBufferPointer();
    pipeline.CS.BytecodeLength = code->GetBufferSize();
    CHECK_DX12(pDevice->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(pass.ReleaseAndGetAddressOf())));
    return true;
}

// Fills in what is the same for all that draw.
bool CHW12::DoCreatePass(LPCSTR name, LPCSTR variant, D3D12_GRAPHICS_PIPELINE_STATE_DESC& pipeline,
    ComPtr<ID3D12RootSignature>& root, ComPtr<ID3D12PipelineState>& pass)
{
    ComPtr<ID3DBlob> corners, pixels;
    if (!LoadShader(name, "vs", variant, corners) || !LoadShader(name, "ps", variant, pixels))
        return false;

    if (!root)
        CHECK_DX12(pDevice->CreateRootSignature(0, corners->GetBufferPointer(), corners->GetBufferSize(),
            IID_PPV_ARGS(&root)));
    pipeline.pRootSignature = root.Get();
    pipeline.VS.pShaderBytecode = corners->GetBufferPointer();
    pipeline.VS.BytecodeLength = corners->GetBufferSize();
    pipeline.PS.pShaderBytecode = pixels->GetBufferPointer();
    pipeline.PS.BytecodeLength = pixels->GetBufferSize();
    pipeline.SampleMask = UINT_MAX;
    pipeline.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pipeline.RasterizerState.DepthClipEnable = TRUE;
    pipeline.SampleDesc.Count = 1;
    CHECK_DX12(pDevice->CreateGraphicsPipelineState(&pipeline, IID_PPV_ARGS(pass.ReleaseAndGetAddressOf())));
    return true;
}

D3D12_RENDER_TARGET_BLEND_DESC CHW12::GetBlend(D3D12_BLEND from, D3D12_BLEND to)
{
    const D3D12_RENDER_TARGET_BLEND_DESC blend = { TRUE, FALSE, from, to, D3D12_BLEND_OP_ADD, D3D12_BLEND_ONE,
        D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP,
        D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE };
    return blend;
}

bool CHW12::CreatePass(LPCSTR name, LPCSTR variant, const D3D12_RENDER_TARGET_BLEND_DESC& blend, DXGI_FORMAT format,
    ComPtr<ID3D12RootSignature>& root, ComPtr<ID3D12PipelineState>& pass, DXGI_FORMAT depth, D3D12_CULL_MODE cull,
    D3D12_PRIMITIVE_TOPOLOGY_TYPE topology)
{
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline = {};
    pipeline.PrimitiveTopologyType = topology;
    pipeline.BlendState.RenderTarget[0] = blend;
    pipeline.RasterizerState.CullMode = cull;
    pipeline.NumRenderTargets = 1;
    pipeline.RTVFormats[0] = format;
    pipeline.DSVFormat = depth;
    pipeline.DepthStencilState.DepthEnable = depth != DXGI_FORMAT_UNKNOWN;
    pipeline.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    return DoCreatePass(name, variant, pipeline, root, pass);
}

bool CHW12::CreatePass(LPCSTR name, LPCSTR variant, const DXGI_FORMAT* formats, u32 count,
    ComPtr<ID3D12RootSignature>& root, ComPtr<ID3D12PipelineState>& pass, D3D12_CULL_MODE cull)
{
    VERIFY(count <= D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline = {};
    pipeline.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pipeline.RasterizerState.CullMode = cull;
    pipeline.NumRenderTargets = count;
    for (u32 i = 0; i < count; ++i)
        pipeline.RTVFormats[i] = formats[i];
    pipeline.BlendState.IndependentBlendEnable = FALSE;
    pipeline.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pipeline.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pipeline.DepthStencilState.DepthEnable = TRUE;
    pipeline.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pipeline.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    return DoCreatePass(name, variant, pipeline, root, pass);
}

// The list takes the descriptor over when it is told of it, so one is enough for all.
void CHW12::SetTarget(ID3D12Resource* target)
{
    const D3D12_RESOURCE_DESC desc = target->GetDesc();
    const D3D12_CPU_DESCRIPTOR_HANDLE descriptor = m_target->GetCPUDescriptorHandleForHeapStart();
    const D3D12_VIEWPORT viewport = { 0.f, 0.f, float(desc.Width), float(desc.Height), 0.f, 1.f };
    const D3D12_RECT all = { 0, 0, LONG(desc.Width), LONG(desc.Height) };
    pDevice->CreateRenderTargetView(target, nullptr, descriptor);
    pList->OMSetRenderTargets(1, &descriptor, TRUE, nullptr);
    pList->RSSetViewports(1, &viewport);
    pList->RSSetScissorRects(1, &all);
}

void CHW12::ClearTarget()
{
    const float none[4] = { 0.f, 0.f, 0.f, 0.f };
    ClearTarget(none);
}

void CHW12::ClearTarget(const float (&color)[4])
{
    pList->ClearRenderTargetView(m_target->GetCPUDescriptorHandleForHeapStart(), color, 0, nullptr);
}

void CHW12::ClearShared(ID3D12Resource* texture, const float (&color)[4])
{
    const D3D12_RESOURCE_BARRIER before =
        GetTransition(texture, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const D3D12_RESOURCE_BARRIER after =
        GetTransition(texture, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
    pList->ResourceBarrier(1, &before);
    SetTarget(texture);
    ClearTarget(color);
    pList->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
    pList->ResourceBarrier(1, &after);
}

bool CHW12::CreateBuffer(u64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state,
    ComPtr<ID3D12Resource>& buffer)
{
    D3D12_HEAP_PROPERTIES properties = {};
    properties.Type = heap;
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = flags;
    CHECK_DX12(pDevice->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
        IID_PPV_ARGS(buffer.ReleaseAndGetAddressOf())));
    return true;
}

bool CHW12::CreateUpload(const void* data, u64 size, ComPtr<ID3D12Resource>& buffer)
{
    if (!CreateBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ,
        buffer))
        return false;
    void* mapped = nullptr;
    CHECK_DX12(buffer->Map(0, nullptr, &mapped));
    CopyMemory(mapped, data, (size_t)size);
    buffer->Unmap(0, nullptr);
    return true;
}

bool CHW12::CreateCopy(const void* data, u64 size, resources& temporary, ComPtr<ID3D12Resource>& buffer)
{
    ComPtr<ID3D12Resource> upload;
    if (!CreateUpload(data, size, upload) ||
        !CreateBuffer(size, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON, buffer))
        return false;
    pList->CopyBufferRegion(buffer.Get(), 0, upload.Get(), 0, size);
    const D3D12_RESOURCE_BARRIER readable =
        GetTransition(buffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    pList->ResourceBarrier(1, &readable);
    temporary.push_back(upload);
    return true;
}

bool CHW12::ReserveBuffer(u64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state,
    resources& temporary, ComPtr<ID3D12Resource>& buffer)
{
    if (buffer && buffer->GetDesc().Width >= size)
        return true;
    if (buffer)
    {
        temporary.push_back(buffer);
        size += size / 2;
    }
    return CreateBuffer(size, heap, flags, state, buffer);
}

bool CHW12::FillUpload(const void* data, u64 size, resources& temporary, ComPtr<ID3D12Resource>& buffer)
{
    if (!ReserveBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ,
            temporary, buffer))
        return false;
    void* mapped = nullptr;
    CHECK_DX12(buffer->Map(0, nullptr, &mapped));
    CopyMemory(mapped, data, (size_t)size);
    buffer->Unmap(0, nullptr);
    return true;
}

// The state of a texture that the shaders only read.
static const D3D12_RESOURCE_STATES READABLE =
    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

bool CHW12::CreateTexture(const DirectX::Image* images, u32 count, u32 layers, resources& temporary,
    ComPtr<ID3D12Resource>& texture)
{
    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = images->width;
    desc.Height = (UINT)images->height;
    desc.DepthOrArraySize = UINT16(layers);
    desc.MipLevels = UINT16(count / layers);
    desc.Format = images->format;
    desc.SampleDesc.Count = 1;
    CHECK_DX12(pDevice->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, READABLE, nullptr,
        IID_PPV_ARGS(texture.ReleaseAndGetAddressOf())));
    return FillTexture(images, count, temporary, texture.Get());
}

bool CHW12::FillTexture(const DirectX::Image* images, u32 count, resources& temporary, ID3D12Resource* texture)
{
    enum
    {
        MAX_IMAGES = 16
    };
    const D3D12_RESOURCE_DESC desc = texture->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT places[MAX_IMAGES];
    UINT rows[MAX_IMAGES];
    UINT64 row_sizes[MAX_IMAGES], size = 0;
    VERIFY(count <= MAX_IMAGES);
    pDevice->GetCopyableFootprints(&desc, 0, count, 0, places, rows, row_sizes, &size);

    ComPtr<ID3D12Resource> upload;
    u8* mapped = nullptr;
    if (!CreateBuffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ,
        upload))
        return false;
    CHECK_DX12(upload->Map(0, nullptr, (void**)&mapped));
    for (u32 i = 0; i < count; ++i)
        for (u32 y = 0; y < rows[i]; ++y)
            CopyMemory(mapped + places[i].Offset + y * places[i].Footprint.RowPitch,
                images[i].pixels + y * images[i].rowPitch, (size_t)row_sizes[i]);
    upload->Unmap(0, nullptr);

    const D3D12_RESOURCE_BARRIER before = GetTransition(texture, READABLE, D3D12_RESOURCE_STATE_COPY_DEST);
    const D3D12_RESOURCE_BARRIER after = GetTransition(texture, D3D12_RESOURCE_STATE_COPY_DEST, READABLE);
    pList->ResourceBarrier(1, &before);
    for (u32 i = 0; i < count; ++i)
    {
        D3D12_TEXTURE_COPY_LOCATION from = {}, to = {};
        from.pResource = upload.Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint = places[i];
        to.pResource = texture;
        to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.SubresourceIndex = i;
        pList->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    }
    pList->ResourceBarrier(1, &after);
    temporary.push_back(upload);
    return true;
}

bool CHW12::DoCreateTarget(DXGI_FORMAT format, u32 width, u32 height, D3D12_RESOURCE_STATES state, const float* color,
    ComPtr<ID3D12Resource>& texture)
{
    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE clear = { format };
    if (color)
        CopyMemory(clear.Color, color, sizeof(clear.Color));
    if (format == DXGI_FORMAT_D32_FLOAT)
    {
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        clear.DepthStencil.Depth = 1.f;
    }
    CHECK_DX12(pDevice->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, &clear,
        IID_PPV_ARGS(texture.ReleaseAndGetAddressOf())));
    return true;
}

bool CHW12::CreateTarget(DXGI_FORMAT format, u32 width, u32 height, ComPtr<ID3D12Resource>& texture, const float* color)
{
    return DoCreateTarget(format, width, height,
        format == DXGI_FORMAT_D32_FLOAT ? D3D12_RESOURCE_STATE_DEPTH_WRITE :
                                          D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
        color, texture);
}

bool CHW12::CreateShared(DXGI_FORMAT format, u32 width, u32 height, ComPtr<ID3D12Resource>& texture, const float* color)
{
    return DoCreateTarget(format, width, height, D3D12_RESOURCE_STATE_COMMON, color, texture);
}

bool CHW12::CaptureTexture(ID3D12Resource* texture, DirectX::ScratchImage& image)
{
    const D3D12_RESOURCE_DESC desc = texture->GetDesc();
    D3D12_TEXTURE_COPY_LOCATION from = {}, to = {};
    UINT64 size = 0;
    pDevice->GetCopyableFootprints(&desc, 0, 1, 0, &to.PlacedFootprint, nullptr, nullptr, &size);
    ComPtr<ID3D12Resource> buffer;
    if (!CreateBuffer(size, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, buffer))
        return false;
    from.pResource = texture;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    to.pResource = buffer.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    const D3D12_RESOURCE_BARRIER before =
        GetTransition(texture, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
    const D3D12_RESOURCE_BARRIER after =
        GetTransition(texture, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    BeginPass();
    pList->ResourceBarrier(1, &before);
    pList->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    pList->ResourceBarrier(1, &after);
    EndPass();
    WaitIdle();

    const u8* mapped = nullptr;
    const D3D12_RANGE nothing = { 0, 0 };
    CHECK_DX12(image.Initialize2D(desc.Format, (size_t)desc.Width, desc.Height, 1, 1));
    CHECK_DX12(buffer->Map(0, nullptr, (void**)&mapped));
    const DirectX::Image& pixels = *image.GetImage(0, 0, 0);
    for (size_t y = 0; y < pixels.height; ++y)
        CopyMemory(pixels.pixels + y * pixels.rowPitch, mapped + y * to.PlacedFootprint.Footprint.RowPitch,
            pixels.rowPitch);
    buffer->Unmap(0, &nothing);
    return true;
}

D3D12_RESOURCE_BARRIER CHW12::GetTransition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
    D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

//////////////////////////////////////////////////////////////////////////
// The time

void CHW12::BeginTime(ETime of)
{
    m_span = BeginSpan(pList.Get(), of);
    m_host_outer = SetHostPart(of);
}

void CHW12::EndTime()
{
    EndSpan(pList.Get(), m_span);
    SetHostPart(m_host_outer);
}

u32 CHW12::BeginSpan(ID3D12GraphicsCommandList4* list, ETime of)
{
    SFrame& frame = m_frames[GetFrame()];
    VERIFY(frame.span_count < MAX_SPANS);
    frame.spans[frame.span_count] = of;
    list->EndQuery(m_times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, (GetFrame() * MAX_SPANS + frame.span_count) * 2);
    return frame.span_count++;
}

void CHW12::EndSpan(ID3D12GraphicsCommandList4* list, u32 span)
{
    const u32 query = (GetFrame() * MAX_SPANS + span) * 2;
    list->EndQuery(m_times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query + 1);
    list->ResolveQueryData(m_times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query, 2, m_times_read.Get(),
        query * sizeof(u64));
}

CHW12::ETime CHW12::SetHostPart(ETime part)
{
    m_frames[GetFrame()].host_sums[m_host_part] += m_host_timer.GetElapsed_sec() * 1000.f;
    m_host_timer.Start();
    return std::exchange(m_host_part, part);
}

// Of the last time this one of FRAMES was drawn. What was not measured in it took no time.
void CHW12::ReadTime()
{
    const SFrame& frame = m_frames[GetFrame()];
    const u64* times = nullptr;
    u64 frequency = 0;
    const u32 first = GetFrame() * MAX_SPANS * 2;
    const D3D12_RANGE range = { first * sizeof(u64), (first + MAX_SPANS * 2) * sizeof(u64) };
    const D3D12_RANGE nothing = { 0, 0 };
    if (FAILED(m_queue->GetTimestampFrequency(&frequency)) || FAILED(m_times_read->Map(0, &range, (void**)&times)))
        return;
    float sums[TIMES] = {};
    for (u32 i = 0; i < frame.span_count; ++i)
        sums[frame.spans[i]] +=
            float(double(times[first + i * 2 + 1] - times[first + i * 2]) * 1000. / double(frequency));
    m_times_read->Unmap(0, &nothing);
    for (u32 i = 0; i < TIMES; ++i)
    {
        m_time[i] += (sums[i] - m_time[i]) * 0.05f;
        m_host_time[i] += (frame.host_sums[i] - m_host_time[i]) * 0.05f;
    }
}
} // namespace xray::render::RENDER_NAMESPACE

#pragma once

#include <d3d12.h>
#include <dxgi1_4.h>
#include <dxcapi.h>
#include <wrl/client.h>

namespace DirectX
{
struct Image;
class ScratchImage;
}

// Logs what failed and leaves the calling function with false.
#define CHECK_DX12(expression)                                                                \
    do                                                                                        \
    {                                                                                         \
        const HRESULT result = (expression);                                                  \
        if (FAILED(result))                                                                   \
        {                                                                                     \
            Msg("! DX12: 0x%08x at %s(%d): %s", result, __FUNCTION__, __LINE__, #expression); \
            return false;                                                                     \
        }                                                                                     \
    } while (0)

namespace xray::render::RENDER_NAMESPACE
{
// The DX12 device on the GPU of HW, and the way of the picture to the window.
class CHW12
{
public:
    template <class T>
    using ComPtr = Microsoft::WRL::ComPtr<T>;
    using resources = xr_vector<ComPtr<ID3D12Resource>>;

    static constexpr u32 FRAMES = 3; // that the GPU may be busy with
    static const float EVEN[4]; // the mask of a distortion where nothing bends the picture
    // The parts of a frame. From TIME_GAME on only the CPU is measured.
    enum ETime
    {
        TIME_DEFERRED,
        TIME_SCENE,
        TIME_SUN,
        TIME_LIGHTS,
        TIME_BOUNCE,
        TIME_MIRROR,
        TIME_AIR,
        TIME_SMOKE,
        TIME_COMBINE,
        TIME_FORWARD,
        TIME_POST,
        TIME_GAME,
        TIME_CALCULATE,
        TIME_WAIT,
        TIME_CULLING,
        TIME_COLLECT,
        TIME_RAYS, // what no other part of the light counts
        TIME_HUD,
        TIME_INTERFACE,
        TIME_PRESENT,
        TIME_IDLE, // from the end of a frame to the next one
        TIMES
    };
    // One beside pList that a task records while the main thread goes on with that: a single pass in a frame.
    struct SCommandList
    {
        ComPtr<ID3D12GraphicsCommandList4> pList;
        ComPtr<ID3D12CommandAllocator> allocators[FRAMES];
        resources temporary; // instead of GetTemporary, that takes it over at the end of the pass
        u32 span{};          // of the time of the pass
    };

    CHW12();

    // False if this GPU cannot trace rays from compute shaders.
    bool CreateDevice();
    void DestroyDevice();

    // The way to the window. If that is larger than the picture, the system stretches it: a full screen is a window
    // without a frame.
    bool CreateSwapChain(const DXGI_SWAP_CHAIN_DESC& description);
    bool ResizeSwapChain(u32 width, u32 height);
    // The finished picture, in the place of the buffer of the window.
    bool CreateScreen(u32 width, u32 height);
    ID3D12Resource* GetScreen() const { return m_screen.Get(); } // common between the passes
    void ClearScreen(const Fcolor& color);
    // As those of IDXGIOutput, that does not listen to a window: Present lays the curve over the picture.
    void GetGammaControlCapabilities(DXGI_GAMMA_CONTROL_CAPABILITIES& capabilities) const;
    bool SetGammaControl(const DXGI_GAMMA_CONTROL& control);
    void Present();

    // Opens pList; the first pass in a frame waits until the GPU is done with the oldest one.
    void BeginPass();
    void EndPass(); // sends the list off
    // The same for the list of a task, both on the main thread: what lies between them belongs to the task alone. The
    // GPU gets the lists in the order of their ends. All of the pass counts for that part, on the GPU only.
    bool CreateCommandList(SCommandList& list);
    void BeginPass(SCommandList& list, ETime part);
    void EndPass(SCommandList& list);
    void WaitIdle();
    // Once in a frame: until the GPU has done all that it was told before the last call, or the picture would fall
    // behind the input.
    void WaitFrame();

    // As D3DCompile, for the models from 6.0 on that it does not know: by dxcompiler.dll.
    HRESULT CompileShader(ID3DBlob* text, LPCSTR entry, LPCSTR target, ID3DBlob** code, ID3DBlob** errors);
    // A pass by the compute shader name.cs of gamedata\shaders\r5; if it comes in variants, the word tells which. The
    // root signature is taken from it unless there is one already.
    bool CreatePass(LPCSTR name, LPCSTR variant, ComPtr<ID3D12RootSignature>& root, ComPtr<ID3D12PipelineState>& pass);
    // One that draws triangles into a picture of this format, by name.vs and name.ps. The first of them fetches the
    // corners itself, and there is no depth buffer: the second one has to compare. With the format of one, what is
    // nearer in it hides them, and it stays as it is.
    bool CreatePass(LPCSTR name, LPCSTR variant, const D3D12_RENDER_TARGET_BLEND_DESC& blend, DXGI_FORMAT format,
        ComPtr<ID3D12RootSignature>& root, ComPtr<ID3D12PipelineState>& pass, DXGI_FORMAT depth = DXGI_FORMAT_UNKNOWN,
        D3D12_CULL_MODE cull = D3D12_CULL_MODE_NONE,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
    // The same into some pictures at once, with a depth buffer: only what is nearest stays, and of the triangles those
    // that face the eye.
    bool CreatePass(LPCSTR name, LPCSTR variant, const DXGI_FORMAT* formats, u32 count,
        ComPtr<ID3D12RootSignature>& root, ComPtr<ID3D12PipelineState>& pass,
        D3D12_CULL_MODE cull = D3D12_CULL_MODE_BACK);
    // The triangles go there from now on, all over it. It has to be in the state of a target.
    void SetTarget(ID3D12Resource* target);
    void ClearTarget(); // the last one, to 0
    void ClearTarget(const float (&color)[4]);
    void ClearShared(ID3D12Resource* texture,
        const float (&color)[4]); // one of CreateShared; there is no target afterwards

    // Which of FRAMES this one is, and what has to live until the GPU is done with it.
    u32 GetFrame() const { return m_frame % FRAMES; }
    resources& GetTemporary() { return m_frames[GetFrame()].temporary; }

    bool CreateBuffer(u64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state,
        ComPtr<ID3D12Resource>& buffer);
    bool CreateUpload(const void* data, u64 size, ComPtr<ID3D12Resource>& buffer);
    // The data in the memory of the GPU, for the shaders and the structures, once the list is executed.
    bool CreateCopy(const void* data, u64 size, resources& temporary, ComPtr<ID3D12Resource>& buffer);
    // The images are the levels of one texture, or with layers, its layers. They may lie in a file, nothing of them is
    // kept.
    bool CreateTexture(const DirectX::Image* images, u32 count, u32 layers, resources& temporary,
        ComPtr<ID3D12Resource>& texture);
    // As CreateTexture, but into one that is there already. The lists sent off before this still see the old images.
    bool FillTexture(const DirectX::Image* images, u32 count, resources& temporary, ID3D12Resource* texture);
    // One that only DX12 sees, for its shaders to write and for triangles, or a depth buffer.
    bool CreateTarget(DXGI_FORMAT format, u32 width, u32 height, ComPtr<ID3D12Resource>& texture,
        const float* color = nullptr); // that ClearTarget will give it, nullptr is 0
    // The same for one that several parts of the renderer work on: it is in the common state, and between the passes
    // each of them leaves it so.
    bool CreateShared(DXGI_FORMAT format, u32 width, u32 height, ComPtr<ID3D12Resource>& texture,
        const float* color = nullptr);
    // What is in it now, as DirectX::CaptureTexture. It is in the common state; the GPU has to finish first.
    bool CaptureTexture(ID3D12Resource* texture, DirectX::ScratchImage& image);
    // Keeps the buffer if it is big enough. The old one stays among the temporary: the GPU may still be reading it.
    bool ReserveBuffer(u64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state,
        resources& temporary, ComPtr<ID3D12Resource>& buffer);
    // As CreateUpload, but into the buffer of an earlier frame that the GPU is done with.
    bool FillUpload(const void* data, u64 size, resources& temporary, ComPtr<ID3D12Resource>& buffer);

    // Milliseconds of the GPU for every frame, averaged over the last ones. What the CPU does in between counts for the
    // same part.
    void BeginTime(ETime of);
    void EndTime();
    float GetTime(ETime of) const { return m_time[of]; }
    // The same of the CPU. It is always busy with one part, and all of them together are the frame. From now on it is
    // this one; gives back the one before.
    ETime SetHostPart(ETime part);
    float GetHostTime(ETime of) const { return m_host_time[of]; }

    static D3D12_RENDER_TARGET_BLEND_DESC GetBlend(D3D12_BLEND from, D3D12_BLEND to); // of the colour, alpha stays
    static D3D12_RESOURCE_BARRIER GetTransition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
        D3D12_RESOURCE_STATES after);

    ComPtr<ID3D12Device5> pDevice; // empty if there is none
    ComPtr<ID3D12GraphicsCommandList4> pList;

private:
    static constexpr u32 MAX_SPANS = 12; // of time measured in a frame
    static constexpr u32 GAMMA_POINTS = 256; // as many values as a colour of m_screen has

    struct SFrame
    {
        ComPtr<ID3D12CommandAllocator> allocator;
        resources temporary;
        u64 used;               // fence value after which it is free again
        ETime spans[MAX_SPANS]; // what was measured
        u32 span_count;
        float host_sums[TIMES]; // ms of the CPU, up to the first pass of the next frame
    };

    bool LoadShader(LPCSTR name, LPCSTR extension, LPCSTR variant, ComPtr<ID3DBlob>& code);
    bool DoCreatePass(LPCSTR name, LPCSTR variant, D3D12_GRAPHICS_PIPELINE_STATE_DESC& pipeline,
        ComPtr<ID3D12RootSignature>& root, ComPtr<ID3D12PipelineState>& pass);
    bool DoCreateTarget(DXGI_FORMAT format, u32 width, u32 height, D3D12_RESOURCE_STATES state, const float* color,
        ComPtr<ID3D12Resource>& texture);
    void BeginFrame(); // if it has not begun yet
    void ExecuteCommandList(ID3D12GraphicsCommandList4* list);
    void Wait(u64 value); // for m_fence
    u32 BeginSpan(ID3D12GraphicsCommandList4* list, ETime of); // gives back its number
    void EndSpan(ID3D12GraphicsCommandList4* list, u32 span);
    void ReadTime();

    ComPtr<ID3D12CommandQueue> m_queue;
    ComPtr<IDXGISwapChain3> m_swap_chain;
    ComPtr<ID3D12Resource> m_screen;
    ComPtr<ID3D12DescriptorHeap> m_screen_view; // what Present needs to draw it into the window
    ComPtr<ID3D12RootSignature> m_screen_root;
    ComPtr<ID3D12PipelineState> m_screen_pass;
    ComPtr<ID3D12Resource> m_gamma;
    ComPtr<IDxcCompiler3> m_compiler; // only if something had to be compiled
    SFrame m_frames[FRAMES];
    u32 m_frame;
    u32 m_opened; // Device.dwFrame that m_frame belongs to
    ComPtr<ID3D12Fence> m_fence;
    u64 m_fence_value;                     // the last one that the queue was told to signal
    u64 m_frame_value;                     // and the one at the last call of WaitFrame
    ComPtr<ID3D12DescriptorHeap> m_target; // what SetTarget needs for a moment
    ComPtr<ID3D12QueryHeap> m_times;
    ComPtr<ID3D12Resource> m_times_read;
    u32 m_span; // that EndTime ends
    float m_time[TIMES];
    CTimer m_host_timer; // since the last call of SetHostPart
    ETime m_host_part;
    ETime m_host_outer; // that EndTime goes back to
    float m_host_time[TIMES];
};

extern CHW12 HW12;
} // namespace xray::render::RENDER_NAMESPACE

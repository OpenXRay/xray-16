#pragma once

namespace xray::render::RENDER_NAMESPACE
{
// The shared code is written for the device of D3D11, and R5 has none: HW12 draws. What the shared code creates and
// fills stays in the memory of the CPU instead, and R5 takes it from there. These classes have only those methods of
// the device and of its context that the shared code calls.

// A vertex, index or constant buffer.
class CHostBuffer final : public ID3D11Buffer
{
public:
    CHostBuffer(const D3D_BUFFER_DESC& desc, const void* data);

    u8* GetData() { return m_data.data(); }
    // Of a buffer that the shared code holds. Every one of them comes from CHostDevice.
    static u8* GetData(ID3D11Buffer* buffer) { return static_cast<CHostBuffer*>(buffer)->GetData(); }
    static u32 GetSize(ID3D11Buffer* buffer) { return static_cast<CHostBuffer*>(buffer)->m_desc.ByteWidth; }
    // No other buffer ever gets it, not even one that is created in the same place later.
    static u32 GetNumber(ID3D11Buffer* buffer) { return static_cast<CHostBuffer*>(buffer)->m_number; }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // ID3D11DeviceChild
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** device) override { *device = nullptr; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override { return DXGI_ERROR_NOT_FOUND; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return S_OK; }

    // ID3D11Resource
    void STDMETHODCALLTYPE GetType(D3D11_RESOURCE_DIMENSION* type) override { *type = D3D_RESOURCE_DIMENSION_BUFFER; }
    void STDMETHODCALLTYPE SetEvictionPriority(UINT) override {}
    UINT STDMETHODCALLTYPE GetEvictionPriority() override { return 0; }

    // ID3D11Buffer
    void STDMETHODCALLTYPE GetDesc(D3D11_BUFFER_DESC* desc) override { *desc = m_desc; }

private:
    D3D_BUFFER_DESC m_desc;
    xr_vector<u8> m_data;
    std::atomic<u32> m_references{ 1 };
    const u32 m_number{ s_created++ };

    static inline std::atomic<u32> s_created;
};

class CHostDevice
{
public:
    HRESULT CreateBuffer(const D3D_BUFFER_DESC* desc, const D3D_SUBRESOURCE_DATA* data, ID3DBuffer** buffer);

    // Of the shaders for D3D11 only the constants are used, and those are read by reflection.
    HRESULT CreateVertexShader(const void*, size_t, ID3D11ClassLinkage*, ID3D11VertexShader** shader)
    {
        return CreateShader(shader);
    }
    HRESULT CreatePixelShader(const void*, size_t, ID3D11ClassLinkage*, ID3D11PixelShader** shader)
    {
        return CreateShader(shader);
    }
    HRESULT CreateGeometryShader(const void*, size_t, ID3D11ClassLinkage*, ID3D11GeometryShader** shader)
    {
        return CreateShader(shader);
    }
    HRESULT CreateHullShader(const void*, size_t, ID3D11ClassLinkage*, ID3D11HullShader** shader)
    {
        return CreateShader(shader);
    }
    HRESULT CreateDomainShader(const void*, size_t, ID3D11ClassLinkage*, ID3D11DomainShader** shader)
    {
        return CreateShader(shader);
    }
    HRESULT CreateComputeShader(const void*, size_t, ID3D11ClassLinkage*, ID3D11ComputeShader** shader)
    {
        return CreateShader(shader);
    }

    // for _SHOW_REF
    u32 AddRef() { return 1; }
    u32 Release() { return 1; }

private:
    template <class T>
    static HRESULT CreateShader(T** shader)
    {
        *shader = nullptr;
        return S_OK;
    }
};

class CHostContext
{
public:
    // All of the buffer, whatever is asked for.
    HRESULT Map(ID3D11Resource* resource, u32 subresource, D3D_MAP type, u32 flags, D3D11_MAPPED_SUBRESOURCE* mapped);
    void Unmap(ID3D11Resource*, u32) {}

    void ClearState() { m_is_scissored = false; }
    void RSSetScissorRects(u32 count, const D3D_RECT* rects);
    const Irect* GetScissor() const { return m_is_scissored ? &m_scissor : nullptr; } // nullptr lets all of it through

    // There is nothing to put marks into, and nothing is recorded to be executed later.
    HRESULT QueryInterface(REFIID, void** object);
    HRESULT FinishCommandList(BOOL, ID3D11CommandList** list);
    void ExecuteCommandList(ID3D11CommandList*, BOOL) {}

private:
    Irect m_scissor{};
    bool m_is_scissored{};
};
} // namespace xray::render::RENDER_NAMESPACE

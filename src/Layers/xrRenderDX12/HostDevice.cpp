#include "stdafx.h"
#include "HostDevice.h"

namespace xray::render::RENDER_NAMESPACE
{
CHostBuffer::CHostBuffer(const D3D_BUFFER_DESC& desc, const void* data) : m_desc(desc), m_data(desc.ByteWidth)
{
    if (data)
        CopyMemory(m_data.data(), data, desc.ByteWidth);
}

HRESULT CHostBuffer::QueryInterface(REFIID iid, void** object)
{
    const bool is_known = iid == __uuidof(IUnknown) || iid == __uuidof(ID3D11DeviceChild) ||
        iid == __uuidof(ID3D11Resource) || iid == __uuidof(ID3D11Buffer);
    *object = is_known ? this : nullptr;
    if (!is_known)
        return E_NOINTERFACE;
    AddRef();
    return S_OK;
}

ULONG CHostBuffer::AddRef()
{
    return ++m_references;
}

ULONG CHostBuffer::Release()
{
    const ULONG left = --m_references;
    if (!left)
    {
        CHostBuffer* self = this;
        xr_delete(self);
    }
    return left;
}

HRESULT CHostDevice::CreateBuffer(
    const D3D_BUFFER_DESC* desc, const D3D_SUBRESOURCE_DATA* data, ID3DBuffer** buffer)
{
    *buffer = xr_new<CHostBuffer>(*desc, data ? data->pSysMem : nullptr);
    return S_OK;
}

HRESULT CHostContext::Map(
    ID3D11Resource* resource, u32 /*subresource*/, D3D_MAP /*type*/, u32 /*flags*/, D3D11_MAPPED_SUBRESOURCE* mapped)
{
    D3D_RESOURCE_DIMENSION type;
    resource->GetType(&type);
    if (type != D3D_RESOURCE_DIMENSION_BUFFER)
        return E_INVALIDARG;
    mapped->pData = static_cast<CHostBuffer*>(resource)->GetData();
    mapped->RowPitch = 0;
    mapped->DepthPitch = 0;
    return S_OK;
}

void CHostContext::RSSetScissorRects(u32 count, const D3D_RECT* rects)
{
    m_is_scissored = count > 0;
    if (count)
        m_scissor.set(rects->left, rects->top, rects->right, rects->bottom);
}

HRESULT CHostContext::QueryInterface(REFIID, void** object)
{
    *object = nullptr;
    return E_NOINTERFACE;
}

HRESULT CHostContext::FinishCommandList(BOOL, ID3D11CommandList** list)
{
    *list = nullptr;
    return S_OK;
}
} // namespace xray::render::RENDER_NAMESPACE

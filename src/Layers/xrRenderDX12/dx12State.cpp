#include "stdafx.h"

// Instead of what is in xrRenderDX11/StateManager. CBackend tells these classes how to draw with D3D11. HW12 has it in
// its passes, and what a pass of the game wants is known from SState::state_code.
namespace xray::render::RENDER_NAMESPACE
{
dx11SamplerStateCache SSManager;

dx11SamplerStateCache::dx11SamplerStateCache() {}
dx11SamplerStateCache::~dx11SamplerStateCache() {}
void dx11SamplerStateCache::SetMaxAnisotropy(u32 /*uiMaxAniso*/) {}
void dx11SamplerStateCache::SetMipLODBias(float /*uiMipLODBias*/) {}

dx11State::dx11State() {}
dx11State::~dx11State() {}

dx11State* dx11State::Create(SimulatorStates& /*state_code*/)
{
    return xr_new<dx11State>();
}

HRESULT dx11State::Apply(CBackend& /*cmd_list*/)
{
    return S_OK;
}

void dx11State::Release()
{
    dx11State* self = this;
    xr_delete(self);
}

dx11StateManager::dx11StateManager(CBackend& cmd_list_in) : cmd_list(cmd_list_in) {}
dx11StateManager::~dx11StateManager() {}
void dx11StateManager::Reset() {}
void dx11StateManager::UnmapConstants() {}
void dx11StateManager::OverrideScissoring(bool /*bOverride*/, BOOL /*bValue*/) {}

dx11ShaderResourceStateCache::dx11ShaderResourceStateCache() {}
void dx11ShaderResourceStateCache::ResetDeviceState() {}
void dx11ShaderResourceStateCache::SetPSResource(u32 /*uiSlot*/, ID3DShaderResourceView* /*pRes*/) {}
void dx11ShaderResourceStateCache::SetGSResource(u32 /*uiSlot*/, ID3DShaderResourceView* /*pRes*/) {}
void dx11ShaderResourceStateCache::SetVSResource(u32 /*uiSlot*/, ID3DShaderResourceView* /*pRes*/) {}
void dx11ShaderResourceStateCache::SetHSResource(u32 /*uiSlot*/, ID3DShaderResourceView* /*pRes*/) {}
void dx11ShaderResourceStateCache::SetDSResource(u32 /*uiSlot*/, ID3DShaderResourceView* /*pRes*/) {}
void dx11ShaderResourceStateCache::SetCSResource(u32 /*uiSlot*/, ID3DShaderResourceView* /*pRes*/) {}
} // namespace xray::render::RENDER_NAMESPACE

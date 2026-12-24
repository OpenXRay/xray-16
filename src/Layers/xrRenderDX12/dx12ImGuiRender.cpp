#include "stdafx.h"

#include "Layers/xrRender/dxImGuiRender.h"

// Instead of dxImGuiRender.cpp: CInterface draws the windows of the editor. They stay within the window of the game:
// there is no ImGuiBackendFlags_RendererHasViewports here.
namespace xray::render::RENDER_NAMESPACE
{
void dxImGuiRender::Copy(IImGuiRender& _in)
{
    *this = *dynamic_cast<dxImGuiRender*>(&_in);
}

void dxImGuiRender::Frame() {}

void dxImGuiRender::Render(ImDrawData* data)
{
    RImplementation.Interface.Add(*data);
}

void dxImGuiRender::OnDeviceCreate(ImGuiContext* context)
{
    ImGui::SetAllocatorFunctions(
        [](size_t size, void* /*user_data*/)
        {
            return xr_malloc(size);
        },
        [](void* ptr, void* /*user_data*/)
        {
            xr_free(ptr);
        }
    );
    ImGui::SetCurrentContext(context);

    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = "xrRender";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
}

void dxImGuiRender::OnDeviceDestroy() {}
void dxImGuiRender::OnDeviceResetBegin() {}
void dxImGuiRender::OnDeviceResetEnd() {}
} // namespace xray::render::RENDER_NAMESPACE

#pragma once

#include <nvrhi/nvrhi.h>
#include <span>
#include "Include/xrRender/UIRender.h"
#include "Layers/xrRender/UIGeometryBatch.h"

namespace xray::render
{
class MaterialCache;
}

namespace xray::render::fg
{
class RenderDevice;

class FGUIRender : public IUIRender
{
public:
    FGUIRender();
    virtual ~FGUIRender();

    void CreateUIGeom() override {}

    void DestroyUIGeom() override {}

    void SetShader(IUIShader& shader) override;
    [[nodiscard]] IUIShader* GetCurrentUIShader() const { return m_currentUIShader; }
    void SetAlphaRef(int aref) override;
    [[nodiscard]] int GetCurrentAlphaRef() const { return m_currentAlphaRef; }
    void SetScissor(Irect* rect = nullptr) override;

    void PushPoint(float x, float y, float z, u32 C, float u, float v) override;

    void StartPrimitive(u32 iMaxVerts, ePrimitiveType primType, ePointType pointType) override;
    void FlushPrimitive() override;

    LPCSTR UpdateShaderName(LPCSTR tex_name, LPCSTR sh_name) override;

    void CacheSetXformWorld(const Fmatrix& M) override;
    void CacheSetCullMode(CullMode mode) override;

    void Initialize(RenderDevice* device, render::MaterialCache* matCache);
    void Shutdown();

    std::span<const ui::UIGeometryBatch> GetBatches() const;

    void Clear();

    void Draw(nvrhi::ICommandList* cmdList, nvrhi::IFramebuffer* framebuffer, u32 screenWidth, u32 screenHeight);

private:
    struct FrameBuffers
    {
        nvrhi::BufferHandle vertexBuffer;
        nvrhi::BufferHandle indexBuffer;
        size_t vertexCapacity = 0;
        size_t indexCapacity = 0;
    };

    bool CreateBuffers();
    bool CreateFrameBuffers(FrameBuffers& frame, size_t vertexCount, size_t indexCount);
    FrameBuffers& AcquireFrameBuffers(size_t vertexCount, size_t indexCount);
    void RenderBatchWithShader(nvrhi::ICommandList* cmdList, const ui::UIGeometryBatch& batch, render::MaterialPSO* pso, nvrhi::IFramebuffer* framebuffer,
        u32 screenWidth, u32 screenHeight, u32 vertexOffset, u32 indexOffset);

    ui::UIPrimitiveType ConvertPrimitiveType(ePrimitiveType primType);
    ui::UIGeometryBatch* GetOrCreateBatch(ui::UIPrimitiveType primType, bool isWorldSpace, size_t incomingVertexCount);

    IUIShader* m_currentUIShader = nullptr;
    int m_currentAlphaRef = -1;
    bool m_hasScissor = false;
    Irect m_scissorRect{};
    Fmatrix m_xformWorld;
    int m_cullMode = 0;

    ePrimitiveType m_primitiveType = ptNone;
    ePointType m_pointType = pttNone;
    u32 m_maxVerts = 0;
    xr_vector<ui::UIVertex> m_currentVertices;

    xr_vector<ui::UIGeometryBatch> m_batches;
    size_t m_batchCount = 0;
    xr_vector<ui::UIVertex> m_vertexScratch;
    xr_vector<u16> m_indexScratch;

    RenderDevice* m_device = nullptr;
    render::MaterialCache* m_matCache = nullptr;
    xr_vector<FrameBuffers> m_frames;
    u32 m_frameSlot = 0;
    u32 m_frameStamp = UINT32_MAX;
    size_t m_frameVertexUsed = 0;
    size_t m_frameIndexUsed = 0;
    bool m_initialized = false;
};
}

#include "stdafx.h"
#include "FontPassSetup.h"
#include "Layers/xrRender/FrameGraph/FrameGraph.h"
#include "Layers/xrRender/FrameGraph/PassResourceCache.h"
#include "Layers/xrRender/FrameGraph/RenderPassBuilder.h"
#include "Layers/xrRender/FrameGraphPasses/ShaderConstants.h"
#include "Layers/xrRender/RenderContext/RenderContext.h"
#include "Layers/xrRender/Geometry/MaterialCache.h"
#include "Layers/xrRender/ConstantSystem/FGConstantSystem.h"
#include "Layers/xrRender/fgUIRender.h"
#include "Layers/xrRender/r_FrameGraphRenderer.h"
#include "xrEngine/GameFont.h"
#include "xrUICore/ui_base.h"
#include "xrUICore/FontManager/FontManager.h"

namespace xray::render::fg::passes {

struct FontPassData {
    framegraph::VirtualResourceHandle output;
};

framegraph::VirtualResourceHandle setupFontPass(
    framegraph::FrameGraph& fg,
    framegraph::VirtualResourceHandle uiTarget)
{
    using namespace framegraph;

    auto& passData = fg.addCallbackPass<FontPassData>(
        "Font",
        [uiTarget](FrameGraph& builder, PassHandle passHandle, FontPassData& data) {
            RenderPassBuilder passBuilder(builder, passHandle);
            data.output = passBuilder.readWrite(uiTarget, ResourceState::RenderTarget);
        },
        [](const FontPassData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            if (GEnv.isDedicatedServer || !GEnv.UI)
                return;
            CFontManager* fontMgr = GEnv.UI->m_pFontManager;
            if (!fontMgr)
                return;

            auto* fgRenderer = static_cast<FrameGraphRenderer*>(GEnv.Render);
            auto* uiRender = fgRenderer ? fgRenderer->GetUIRender() : nullptr;
            auto* uiMatCache = fgRenderer ? fgRenderer->GetUIMaterialCache() : nullptr;
            nvrhi::ICommandList* cmdList = ctx->GetCommandList();
            auto* uiRT = fg.GetPhysicalTexture(data.output);
            if (!uiRender || !uiMatCache || !cmdList || !uiRT)
                return;

            uiRender->Clear();
            for (auto fontPtrPtr : fontMgr->m_all_fonts)
            {
                CGameFont* font = *fontPtrPtr;
                if (!font || !font->pFontRender || font->strings.empty())
                    continue;
                font->OnRender();
            }

            if (uiRender->GetBatches().empty())
                return;

            const auto& desc = uiRT->getDesc();
            nvrhi::FramebufferDesc fbDesc;
            fbDesc.addColorAttachment(uiRT);
            auto framebuffer = GetPassResourceCache().GetOrCreateFramebuffer(fbDesc, cmdList->getDevice());

            StaticGlobals cb = {};
            FillGlobalConstants(cb);
            const float w = float(std::max(desc.width, 1u));
            const float h = float(std::max(desc.height, 1u));
            cb.screen_res.set(w, h, 1.0f / w, 1.0f / h);
            xr_vector<MaterialPSO*> psos;
            for (const auto& batch : uiRender->GetBatches())
            {
                if (!batch.uiShader)
                    continue;
                MaterialPSO* matPSO = uiMatCache->GetOrCreateUIPSO(
                    batch.uiShader, batch.shaderElement, framebuffer, fg::PrimitiveTopology::TriangleList, false, batch.cullMode);
                if (matPSO && std::find(psos.begin(), psos.end(), matPSO) == psos.end())
                    psos.push_back(matPSO);
            }
            for (MaterialPSO* matPSO : psos)
                fgconstants::FGConstantSystem::TransitionStaticForUpload(matPSO, cmdList);
            cmdList->commitBarriers();
            for (MaterialPSO* matPSO : psos)
            {
                fgconstants::FGConstantSystem constants(matPSO);
                constants.SetStatic("screen_res", cb.screen_res);
                constants.CommitStatic(ctx);
            }
            uiRender->Draw(cmdList, framebuffer, desc.width, desc.height);
            uiRender->Clear();
        });

    return passData.output;
}

}

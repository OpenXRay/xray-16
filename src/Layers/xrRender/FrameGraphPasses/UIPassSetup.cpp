#include "stdafx.h"

#include "UIPassSetup.h"

#include "ShaderConstants.h"
#include "Layers/xrRender/FrameGraph/FrameGraph.h"
#include "Layers/xrRender/FrameGraph/PassResourceCache.h"
#include "Layers/xrRender/FrameGraph/RenderPassBuilder.h"
#include "Layers/xrRender/FrameGraph/VolatileConstantBufferPool.h"
#include "Layers/xrRender/RenderContext/RenderContext.h"
#include "Layers/xrRender/RenderContext/RenderDevice.h"
#include "Layers/xrRender/Geometry/MaterialCache.h"
#include "Layers/xrRender/fgUIRender.h"
#include "Layers/xrRender/fgFontRender.h"
#include "Layers/xrRender/r_FrameGraphRenderer.h"
#include "xrEngine/GameFont.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/IGame_Level.h"
#include "xrEngine/CustomHUD.h"
#include "xrUICore/ui_base.h"
#include "xrUICore/FontManager/FontManager.h"
#include "Layers/xrRender/Shader.h"
#include "Layers/xrRender/SH_Atomic.h"
#include "Layers/xrRender/FrameGraph/ShaderLoader.h"
#include "Layers/xrRender/ConstantSystem/FGConstantSystem.h"

#include <algorithm>

namespace xray::render::fg::passes {

using namespace xray::render::fgconstants;

static void UploadStaticGlobals(FGConstantSystem& constants, const StaticGlobals& cb) {
    constants.SetStatic("m_V", cb.m_V);
    constants.SetStatic("m_P", cb.m_P);
    constants.SetStatic("m_VP", cb.m_VP);
    constants.SetStatic("timers", cb.timers);
    constants.SetStatic("fog_plane", cb.fog_plane);
    constants.SetStatic("fog_params", cb.fog_params);
    constants.SetStatic("fog_color", cb.fog_color);
    constants.SetStatic("L_ambient", cb.L_ambient);
    constants.SetStatic("L_sun_color", Fvector4(cb.L_sun_color.x, cb.L_sun_color.y, cb.L_sun_color.z, 0.0f));
    constants.SetStatic("L_sun_dir_w", Fvector4(cb.L_sun_dir_w.x, cb.L_sun_dir_w.y, cb.L_sun_dir_w.z, 0.0f));
    constants.SetStatic("L_hemi_color", cb.L_hemi_color);
    constants.SetStatic("eye_position", Fvector4(cb.eye_position.x, cb.eye_position.y, cb.eye_position.z, 0.0f));
    constants.SetStatic("pos_decompression_params", cb.pos_decompression_params);
    constants.SetStatic("pos_decompression_params2", cb.pos_decompression_params2);
    constants.SetStatic("parallax", cb.parallax);
    constants.SetStatic("screen_res", cb.screen_res);
}

static fg::PrimitiveTopology GetBatchTopology(const ui::UIGeometryBatch& batch)
{
    switch (batch.primitiveType)
    {
    case ui::UIPrimitiveType::LineList:
        return fg::PrimitiveTopology::LineList;
    case ui::UIPrimitiveType::LineStrip:
        return fg::PrimitiveTopology::LineStrip;
    case ui::UIPrimitiveType::TriStrip:
        return fg::PrimitiveTopology::TriangleStrip;
    case ui::UIPrimitiveType::TriList:
    default:
        return fg::PrimitiveTopology::TriangleList;
    }
}

static void CommitUIStaticGlobals(
    FGUIRender* uiRender,
    render::MaterialCache* uiMatCache,
    nvrhi::IFramebuffer* framebuffer,
    fg::RenderContext* ctx,
    const StaticGlobals* customGlobals = nullptr)
{
    StaticGlobals staticGlobalsCB = {};
    if (customGlobals)
        staticGlobalsCB = *customGlobals;
    else
        FillGlobalConstants(staticGlobalsCB);

    xr_vector<MaterialPSO*> psos;
    for (const auto& batch : uiRender->GetBatches()) {
        if (!batch.uiShader)
            continue;
        MaterialPSO* matPSO = uiMatCache->GetOrCreateUIPSO(
            batch.uiShader, batch.shaderElement, framebuffer, GetBatchTopology(batch), batch.isWorldSpace, batch.cullMode);
        if (matPSO && std::find(psos.begin(), psos.end(), matPSO) == psos.end())
            psos.push_back(matPSO);
    }
    if (psos.empty())
        return;

    nvrhi::ICommandList* cmdList = ctx->GetCommandList();
    for (MaterialPSO* matPSO : psos)
        FGConstantSystem::TransitionStaticForUpload(matPSO, cmdList);
    cmdList->commitBarriers();

    for (MaterialPSO* matPSO : psos) {
        FGConstantSystem constants(matPSO);
        UploadStaticGlobals(constants, staticGlobalsCB);
        constants.CommitStatic(ctx);
    }
}

static void FlushUILayer(
    FGUIRender* uiRender,
    render::MaterialCache* uiMatCache,
    nvrhi::ICommandList* cmdList,
    nvrhi::IFramebuffer* framebuffer,
    fg::RenderContext* ctx,
    u32 width,
    u32 height)
{
    if (!uiRender->GetBatches().empty()) {
        CommitUIStaticGlobals(uiRender, uiMatCache, framebuffer, ctx);
        uiRender->Draw(cmdList, framebuffer, width, height);
        uiRender->Clear();
    }

    if (GEnv.isDedicatedServer || !GEnv.UI)
        return;
    CFontManager* fontMgr = GEnv.UI->m_pFontManager;
    if (!fontMgr)
        return;

    for (auto fontPtrPtr : fontMgr->m_all_fonts) {
        CGameFont* font = *fontPtrPtr;
        if (!font || !font->pFontRender || font->strings.empty())
            continue;
        auto* fr = static_cast<FGFontRender*>(font->pFontRender);
        fr->OnRender(*font);
        if (fr->HasWork())
            fr->Draw(cmdList, framebuffer);
    }
}

framegraph::VirtualResourceHandle setupWorldUIPass(
    framegraph::FrameGraph& fg,
    framegraph::VirtualResourceHandle sceneColor,
    framegraph::VirtualResourceHandle depthTarget,
    u32 width,
    u32 height)
{
    using namespace framegraph;

    auto& passData = fg.addCallbackPass<WorldUIPassData>(
        "WorldUI",

        [sceneColor, depthTarget, width, height](FrameGraph& builder, PassHandle passHandle, WorldUIPassData& data) {
            RenderPassBuilder passBuilder(builder, passHandle);
            data.width = width;
            data.height = height;
            if (depthTarget.is_valid())
                data.depth = passBuilder.read(depthTarget, ResourceState::DepthStencilRead);
            data.target = passBuilder.readWrite(sceneColor, ResourceState::RenderTarget);
        },

        [](const WorldUIPassData& data,
           const FrameGraph& fg,
           fg::RenderContext* ctx) {
            if (!g_pGamePersistent || !g_pGameLevel || !g_pGameLevel->bReady
                || g_pGamePersistent->IsMainMenuActive() || g_pGamePersistent->IsLoadingScreenShown())
                return;

            nvrhi::ICommandList* cmdList = ctx->GetCommandList();
            auto* colorRT = fg.GetPhysicalTexture(data.target);
            auto* depthRT = data.depth.is_valid() ? fg.GetPhysicalTexture(data.depth) : nullptr;
            if (!cmdList || !colorRT)
                return;

            auto* fgRenderer = static_cast<FrameGraphRenderer*>(GEnv.Render);
            auto* uiRender = fgRenderer->GetUIRender();
            auto* uiMatCache = fgRenderer->GetUIMaterialCache();
            if (!uiRender || !uiMatCache)
                return;

            nvrhi::FramebufferDesc fbDesc;
            fbDesc.addColorAttachment(colorRT);
            if (depthRT)
                fbDesc.setDepthAttachment(depthRT);
            auto framebuffer = GetPassResourceCache().GetOrCreateFramebuffer(fbDesc, cmdList->getDevice());

            uiRender->Clear();
            g_pGamePersistent->OnRenderWorld();
            if (!uiRender->GetBatches().empty()) {
                CommitUIStaticGlobals(uiRender, uiMatCache, framebuffer, ctx);
                uiRender->Draw(cmdList, framebuffer, data.width, data.height);
            }
            uiRender->Clear();

            if (g_pGameLevel->pHUD && g_pGameLevel->pHUD->RenderActiveItemUIQuery()) {
                uiRender->Clear();
                g_pGameLevel->pHUD->RenderActiveItemUI();
                if (!uiRender->GetBatches().empty()) {
                    StaticGlobals hudGlobals = {};
                    FillGlobalConstants(hudGlobals);
                    hudGlobals.m_VP.mul(hudGlobals.m_VP, hudGlobals.m_HudWarp);
                    CommitUIStaticGlobals(uiRender, uiMatCache, framebuffer, ctx, &hudGlobals);
                    uiRender->Draw(cmdList, framebuffer, data.width, data.height);
                }
                uiRender->Clear();
            }
        }
    );

    return passData.target;
}

framegraph::VirtualResourceHandle setupUIPass(
    framegraph::FrameGraph& fg,
    framegraph::VirtualResourceHandle interfaceLayer,
    u32 width,
    u32 height)
{
    using namespace framegraph;

    auto& passData = fg.addCallbackPass<UIPassData>(
        "UI",

        [interfaceLayer, width, height](FrameGraph& builder, PassHandle passHandle, UIPassData& data) {
            RenderPassBuilder passBuilder(builder, passHandle);

            data.width = width;
            data.height = height;

            data.target = passBuilder.readWrite(interfaceLayer, ResourceState::RenderTarget);
        },

        [](const UIPassData& data,
           const FrameGraph& fg,
           fg::RenderContext* ctx) {

            nvrhi::ICommandList* cmdList = ctx->GetCommandList();

            auto* interfaceRT = fg.GetPhysicalTexture(data.target);

            if (!interfaceRT) {
                return;
            }

            nvrhi::FramebufferDesc fbDesc;
            fbDesc.addColorAttachment(interfaceRT);
            auto framebuffer = GetPassResourceCache().GetOrCreateFramebuffer(fbDesc, cmdList->getDevice());

            if (!g_pGamePersistent) {
                Msg("* [UIPass] No GamePersistent");
                return;
            }

            auto* fgRenderer = static_cast<FrameGraphRenderer*>(GEnv.Render);
            auto* uiRender = fgRenderer->GetUIRender();
            auto* uiMatCache = fgRenderer->GetUIMaterialCache();

            if (!uiRender || !uiMatCache) {
                Msg("! [UIPass] UI infrastructure not initialized");
                return;
            }

            uiRender->Clear();

            g_pGamePersistent->OnRenderInGameUI();
            FlushUILayer(uiRender, uiMatCache, cmdList, framebuffer, ctx, data.width, data.height);

            g_pGamePersistent->OnRenderPPUI_main();
            FlushUILayer(uiRender, uiMatCache, cmdList, framebuffer, ctx, data.width, data.height);

            if (g_pGamePersistent->IsLoadingScreenShown()) {
                g_pGamePersistent->load_draw_internal();
                FlushUILayer(uiRender, uiMatCache, cmdList, framebuffer, ctx, data.width, data.height);
            }

            g_pGamePersistent->OnRenderSequencers();
            FlushUILayer(uiRender, uiMatCache, cmdList, framebuffer, ctx, data.width, data.height);
        }
    );

    return passData.target;
}

framegraph::VirtualResourceHandle setupCursorPass(
    framegraph::FrameGraph& fg,
    framegraph::VirtualResourceHandle uiTarget,
    u32 width,
    u32 height)
{
    using namespace framegraph;

    auto& passData = fg.addCallbackPass<CursorPassData>(
        "Cursor",

        [uiTarget, width, height](FrameGraph& builder, PassHandle passHandle, CursorPassData& data) {
            RenderPassBuilder passBuilder(builder, passHandle);

            data.width = width;
            data.height = height;

            data.uiTarget = passBuilder.readWrite(uiTarget, ResourceState::RenderTarget);
        },

        [](const CursorPassData& data,
           const FrameGraph& fg,
           fg::RenderContext* ctx) {

            nvrhi::ICommandList* cmdList = ctx->GetCommandList();

            auto* uiRT = fg.GetPhysicalTexture(data.uiTarget);

            if (!uiRT) {
                Msg("! [CursorPass] Failed to get UI texture");
                return;
            }

            nvrhi::FramebufferDesc fbDesc;
            fbDesc.addColorAttachment(uiRT);
            auto framebuffer = GetPassResourceCache().GetOrCreateFramebuffer(fbDesc, cmdList->getDevice());

            if (!g_pGamePersistent) {
                Msg("* [CursorPass] No GamePersistent");
                return;
            }

            auto* fgRenderer = static_cast<FrameGraphRenderer*>(GEnv.Render);
            auto* uiRender = fgRenderer->GetUIRender();
            auto* uiMatCache = fgRenderer->GetUIMaterialCache();

            if (!uiRender || !uiMatCache) {
                Msg("! [CursorPass] UI infrastructure not initialized");
                return;
            }

            IUIRender* oldRenderer = GEnv.UIRender;
            uiRender->Clear();
            GEnv.UIRender = uiRender;

            g_pGamePersistent->OnRenderCursor();

            GEnv.UIRender = oldRenderer;

            FlushUILayer(uiRender, uiMatCache, cmdList, framebuffer, ctx, data.width, data.height);
        }
    );

    return passData.uiTarget;
}

}

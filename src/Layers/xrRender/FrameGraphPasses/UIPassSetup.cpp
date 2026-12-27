#include "stdafx.h"

#include "UIPassSetup.h"

#include "ShaderConstants.h"
#include "Layers/xrRender/FrameGraph/BindingSetBuilder.h"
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
    u32 width,
    u32 height,
    const StaticGlobals* customGlobals = nullptr)
{
    StaticGlobals staticGlobalsCB = {};
    if (customGlobals)
        staticGlobalsCB = *customGlobals;
    else
        FillGlobalConstants(staticGlobalsCB);

    const float w = float(std::max(width, 1u));
    const float h = float(std::max(height, 1u));
    staticGlobalsCB.screen_res.set(w, h, 1.0f / w, 1.0f / h);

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
    if (!GEnv.isDedicatedServer && GEnv.UI && GEnv.UI->m_pFontManager) {
        for (auto fontPtrPtr : GEnv.UI->m_pFontManager->m_all_fonts) {
            CGameFont* font = *fontPtrPtr;
            if (!font || !font->pFontRender || font->strings.empty())
                continue;
            font->OnRender();
        }
    }

    if (!uiRender->GetBatches().empty()) {
        CommitUIStaticGlobals(uiRender, uiMatCache, framebuffer, ctx, width, height);
        uiRender->Draw(cmdList, framebuffer, width, height);
        uiRender->Clear();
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
                CommitUIStaticGlobals(uiRender, uiMatCache, framebuffer, ctx, data.width, data.height);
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
                    CommitUIStaticGlobals(uiRender, uiMatCache, framebuffer, ctx, data.width, data.height, &hudGlobals);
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

framegraph::VirtualResourceHandle setupPPUIPass(
    framegraph::FrameGraph& fg,
    framegraph::VirtualResourceHandle interfaceLayer,
    u32 width,
    u32 height)
{
    using namespace framegraph;

    ResourceDesc distortDesc;
    distortDesc.type = ResourceDesc::Type::Texture2D;
    distortDesc.width = width;
    distortDesc.height = height;
    distortDesc.format = nvrhi::Format::RGBA8_UNORM;
    distortDesc.isRenderTarget = true;
    distortDesc.isTransient = true;
    distortDesc.debugName = "rt_InterfaceDistort";
    const VirtualResourceHandle distortRT = fg.CreateTexture("rt_InterfaceDistort", distortDesc);

    ResourceDesc outDesc = distortDesc;
    outDesc.debugName = "rt_InterfaceWarped";
    const VirtualResourceHandle warpedRT = fg.CreateTexture("rt_InterfaceWarped", outDesc);

    struct PPUIDistortData {
        VirtualResourceHandle distort;
        u32 width = 0;
        u32 height = 0;
    };

    auto& distortPass = fg.addCallbackPass<PPUIDistortData>(
        "PPUI_Distort",
        [distortRT, width, height](FrameGraph& builder, PassHandle passHandle, PPUIDistortData& data) {
            RenderPassBuilder passBuilder(builder, passHandle);
            data.width = width;
            data.height = height;
            data.distort = passBuilder.write(distortRT, ResourceState::RenderTarget);
        },
        [](const PPUIDistortData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            if (!ctx)
                return;
            nvrhi::ICommandList* cmdList = ctx->GetCommandList();
            auto* distortTex = fg.GetPhysicalTexture(data.distort);
            if (!cmdList || !distortTex)
                return;

            nvrhi::IDevice* device = cmdList->getDevice();
            auto& cache = GetPassResourceCache();
            cmdList->clearTextureFloat(distortTex, nvrhi::AllSubresources, nvrhi::Color(127.0f / 255.0f, 127.0f / 255.0f, 0.0f, 0.0f));

            if (!g_pGamePersistent)
                return;

            auto* fgRenderer = static_cast<FrameGraphRenderer*>(GEnv.Render);
            auto* uiRender = fgRenderer ? fgRenderer->GetUIRender() : nullptr;
            auto* uiMatCache = fgRenderer ? fgRenderer->GetUIMaterialCache() : nullptr;
            if (uiRender && uiMatCache) {
                nvrhi::FramebufferDesc distFbDesc;
                distFbDesc.addColorAttachment(distortTex);
                auto distFb = cache.GetOrCreateFramebuffer(distFbDesc, device);
                uiRender->Clear();
                g_pGamePersistent->OnRenderPPUI_PP();
                FlushUILayer(uiRender, uiMatCache, cmdList, distFb, ctx, data.width, data.height);
            }
        }
    );

    struct PPUIApplyData {
        VirtualResourceHandle source;
        VirtualResourceHandle distort;
        VirtualResourceHandle output;
        u32 width = 0;
        u32 height = 0;
    };

    auto& applyData = fg.addCallbackPass<PPUIApplyData>(
        "PPUI_Magnifier",
        [interfaceLayer, distortPass, warpedRT, width, height](FrameGraph& builder, PassHandle passHandle, PPUIApplyData& data) {
            RenderPassBuilder passBuilder(builder, passHandle);
            data.width = width;
            data.height = height;
            data.source = passBuilder.read(interfaceLayer, ResourceState::ShaderResource);
            data.distort = passBuilder.read(distortPass.distort, ResourceState::ShaderResource);
            data.output = passBuilder.write(warpedRT, ResourceState::RenderTarget);
        },
        [](const PPUIApplyData& data, const FrameGraph& fg, fg::RenderContext* ctx) {
            if (!ctx)
                return;
            nvrhi::ICommandList* cmdList = ctx->GetCommandList();
            auto* sourceTex = fg.GetPhysicalTexture(data.source);
            auto* distortTex = fg.GetPhysicalTexture(data.distort);
            auto* outputTex = fg.GetPhysicalTexture(data.output);
            if (!cmdList || !sourceTex || !distortTex || !outputTex)
                return;

            nvrhi::IDevice* device = cmdList->getDevice();
            auto& cache = GetPassResourceCache();

            struct PPUIShaderCache {
                nvrhi::IDevice* device = nullptr;
                nvrhi::ShaderHandle vs;
                nvrhi::ShaderHandle ps;
                nvrhi::BindingLayoutHandle layout;
            };
            static PPUIShaderCache s_ppui;

            auto* loader = GEnv.Render ? GEnv.Render->GetShaderLoader() : nullptr;
            auto* vsRefl = loader ? loader->GetCachedReflection("fullscreen", ".vs") : nullptr;
            auto* psRefl = loader ? loader->GetCachedReflection("ui_magnifier", ".ps") : nullptr;

            if (loader && (s_ppui.device != device || !s_ppui.vs || !s_ppui.ps || !s_ppui.layout || !vsRefl || !psRefl)) {
                auto vsRes = loader->LoadVertexShader("fullscreen");
                auto psRes = loader->LoadPixelShader("ui_magnifier");
                if (vsRes.handle && psRes.handle && vsRes.reflection && psRes.reflection) {
                    s_ppui = {
                        device,
                        vsRes.handle,
                        psRes.handle,
                        cache.GetOrCreateBindingLayoutFromReflection(*vsRes.reflection, *psRes.reflection, device)
                    };
                    vsRefl = loader->GetCachedReflection("fullscreen", ".vs");
                    psRefl = loader->GetCachedReflection("ui_magnifier", ".ps");
                }
            }

            if (!s_ppui.vs || !s_ppui.ps || !s_ppui.layout || !vsRefl || !psRefl)
            {
                cmdList->copyTexture(outputTex, nvrhi::TextureSlice(), sourceTex, nvrhi::TextureSlice());
                return;
            }

            BindingSetBuilder bsb(*vsRefl, *psRefl, device, "PPUI_Magnifier");
            bsb.Texture("t_Interface", sourceTex)
               .Texture("t_Distort", distortTex);
            auto bindingSet = cache.GetOrCreateBindingSet(bsb.Build(), s_ppui.layout, device);

            nvrhi::GraphicsPipelineDesc pipeDesc;
            pipeDesc.setVertexShader(s_ppui.vs);
            pipeDesc.setPixelShader(s_ppui.ps);
            pipeDesc.addBindingLayout(s_ppui.layout);
            pipeDesc.setPrimType(nvrhi::PrimitiveType::TriangleList);
            pipeDesc.renderState.blendState.targets[0].setBlendEnable(false);
            pipeDesc.renderState.depthStencilState.setDepthTestEnable(false);
            pipeDesc.renderState.depthStencilState.setDepthWriteEnable(false);
            pipeDesc.renderState.rasterState.setCullMode(nvrhi::RasterCullMode::None);

            nvrhi::FramebufferDesc outFbDesc;
            outFbDesc.addColorAttachment(outputTex);
            auto outFb = cache.GetOrCreateFramebuffer(outFbDesc, device);
            nvrhi::FramebufferInfoEx outFbInfo;
            outFbInfo.addColorFormat(outputTex->getDesc().format);
            auto pipeline = cache.GetOrCreatePipeline("PPUI_Magnifier", pipeDesc, outFbInfo, device);
            if (!pipeline || !bindingSet)
            {
                cmdList->copyTexture(outputTex, nvrhi::TextureSlice(), sourceTex, nvrhi::TextureSlice());
                return;
            }

            nvrhi::GraphicsState state;
            state.pipeline = pipeline;
            state.framebuffer = outFb;
            state.viewport.addViewportAndScissorRect(nvrhi::Viewport(float(data.width), float(data.height)));
            state.addBindingSet(bindingSet);
            cmdList->setGraphicsState(state);
            cmdList->draw(nvrhi::DrawArguments().setVertexCount(3));
        }
    );

    return applyData.output;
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

#pragma once

#include "Layers/xrRender/D3DXRenderBase.h"

#include "Layers/xrRender/PSLibrary.h"

#include "Layers/xrRender_R2/r2_types.h"

#include "Layers/xrRender/HOM.h"
#include "Layers/xrRender/DetailManager.h"
#include "Layers/xrRender/ModelPool.h"
#include "Layers/xrRender/WallmarksEngine.h"

#include "Layers/xrRender/Light_DB.h"
#include "Layers/xrRender/LightTrack.h"

#include "xrEngine/IRenderable.h"
#include "xrCore/FMesh.hpp"

#include "r5_console.h"
#include "r5_rendertarget.h"
#include "RayTracer.h"
#include "PostProcess.h"
#include "Deferred.h"
#include "Forward.h"
#include "Interface.h"
#include "Wind.h"

// where the compiled shaders are kept, in $app_data_root$
#define SHADERS_CACHE "shaders_cache_oxr" DELIMITER "r5" DELIMITER

namespace xray::render::RENDER_NAMESPACE
{
class dxRender_Visual;

// The renderer on DirectX 12 with ray tracing. It shares the resources, the models, the particles and the culling with
// the other renderers, and has a frame of its own: r5_R_render.cpp.
class CRender final : public D3DXRenderBase
{
public:
    enum
    {
        PHASE_NORMAL = 0, // E[0]
        PHASE_SMAP = 1, // E[1]
    };

    enum
    {
        MSAA_ATEST_NONE = 0x0,
        MSAA_ATEST_DX10_0_ATOC = 0x1,
        MSAA_ATEST_DX10_1_NATIVE = 0x2,
        MSAA_ATEST_DX10_1_ATOC = 0x3,
    };

public:
    // What the shared code and the shaders of the game ask for. Most of it is off: HW12 does that work in its own way.
    struct _options
    {
        u32 ssao_blur_on : 1;
        u32 ssao_opt_data : 1;
        u32 ssao_half_data : 1;
        u32 ssao_hbao : 1;
        u32 ssao_hdao : 1;
        u32 hbao_vectorized : 1;

        u32 rain_smapsize : 16;
        u32 smapsize : 16;
        u32 fp16_filter : 1;
        u32 fp16_blend : 1;
        u32 HW_smap : 1;
        u32 HW_smap_PCF : 1;
        u32 HW_smap_FETCH4 : 1;

        u32 ffp : 1;

        u32 distortion : 1;
        u32 distortion_enabled : 1;
        u32 mblur : 1;

        u32 sunfilter : 1;
        u32 sunstatic : 1;
        u32 sjitter : 1;
        u32 noshadows : 1;
        u32 Tshadows : 1;
        u32 oldshadowcascades : 1;
        u32 disasm : 1;
        u32 advancedpp : 1;

        u32 msaa : 1;
        u32 msaa_opt : 1;
        u32 gbuffer_opt : 1;
        u32 dx11_sm4_1 : 1;
        u32 volumetricfog : 1;
        u32 msaa_alphatest : 2;
        u32 msaa_samples : 4;

        u32 minmax_sm : 2;

        u32 tessellation : 1;

        u32 forcegloss : 1;
        u32 forceskinw : 1;

        float forcegloss_v;
    } o{};

public:
    // Sector detection and visibility
    IRender_Sector::sector_id_t last_sector_id{ IRender_Sector::INVALID_SECTOR_ID };
    u32 uLastLTRACK{};
    xrXRC Sectors_xrc;
    CDB::MODEL* rmPortals{};
    CHOM HOM;
    Task* ProcessHOMTask{};

    // Who draws
    CRayTracer Rays;
    CPostProcess Post;
    CDeferred Deferred;
    CForward Forward;
    CInterface Interface;
    CWind Wind;

    // Global vertex-buffer container
    xr_vector<FSlideWindowItem> SWIs;
    xr_vector<ref_shader> Shaders;
    typedef svector<VertexElement, MAXD3DDECLLENGTH + 1> VertexDeclarator;
    xr_vector<VertexDeclarator> nDC, xDC;
    xr_vector<VertexStagingBuffer> nVB, xVB;
    xr_vector<IndexStagingBuffer> nIB, xIB;
    xr_vector<dxRender_Visual*> Visuals;
    CPSLibrary PSLibrary;

    CDetailManager* Details{};
    CModelPool* Models{};
    CWallmarksEngine* Wallmarks{};

    CRenderTarget* Target{};

    CLight_DB Lights;
    xr_vector<light*> Lights_LastFrame; // for light.cpp, always empty here

    bool m_bFirstFrameAfterReset{};
    bool m_fast_geom_loaded{}; // for r2_loader.cpp, always false here

private:
    // Loading / Unloading
    void LoadBuffers(CStreamReader* fs, bool alternative);
    void LoadVisuals(IReader* fs);
    void LoadLights(IReader* fs);
    void LoadSectors(IReader* fs);
    void LoadSWIs(CStreamReader* fs);
    void Load3DFluid();

public:
    void render_main();
    void render_forward();
    static Fmatrix get_hud_project();

public:
    ShaderElement* rimp_select_sh_static(dxRender_Visual* pVisual, float cdist_sq, u32 phase);
    ShaderElement* rimp_select_sh_dynamic(dxRender_Visual* pVisual, float cdist_sq, u32 phase);
    VertexElement* getVB_Format(int id, bool alternative = false);
    VertexStagingBuffer* getVB(int id, bool alternative = false);
    IndexStagingBuffer* getIB(int id, bool alternative = false);
    FSlideWindowItem* getSWI(int id);
    IRenderVisual* model_CreatePE(LPCSTR name);

    auto get_largest_sector() const { return largest_sector_id; }

    ICF void apply_object(CBackend& cmd_list, IRenderable* O)
    {
        if (!O || !O->renderable_ROS())
            return;

        CROS_impl& LT = *static_cast<CROS_impl*>(O->renderable_ROS());
        LT.update_smooth(O);
        cmd_list.o_hemi = 0.75f * LT.get_hemi();
        cmd_list.o_sun = 0.75f * LT.get_sun();
        CopyMemory(cmd_list.o_hemi_cube, LT.get_hemi_cube(), CROS_impl::NUM_FACES * sizeof(float));
    }

    // Says once in the log what this renderer cannot draw, or as what it draws it.
    void LeaveOut(const SPass* pass) { Deferred.LeaveOut(pass); }
    void Replace(const SPass* pass, pcstr kind) { Deferred.Replace(pass, kind); }
    // Of the scene, for what lies in it but is drawn later.
    ID3D12Resource* GetDepth() const { return Deferred.GetDepth(); }

public:
    // feature level
    GenerationLevel GetGeneration() const override { return IRender::GENERATION_R2; }
    bool is_sun_static() override { return o.sunstatic; }

    // Scripts and the game ask this to choose between the ways of DX11 and of OpenGL.
    BackendAPI GetBackendAPI() const override { return IRender::BackendAPI::D3D11; }
    u32 get_dx_level() override { return 0x000A0001; }
    pcstr getShaderPath() override { return "r3\\"; }
    // A video plays on the walls as well, and only yuv2rgb.ps of the interface would turn its colours into usual ones.
    bool HWSupportsShaderYUV2RGB() override { return false; }

    bool IsFastGeomSupported() const { return m_fast_geom_loaded; }

    // Loading / Unloading
    void create() override;
    void destroy() override;
    void reset_begin() override;
    void reset_end() override;

    void level_Load(IReader*) override;
    void level_Unload() override;

    // Of a texture: where its file is and how much memory it will take, without opening it; and how large it is.
    u32 texture_find(pcstr fname, string_path& path);
    void texture_size(pcstr path, u32& width, u32& height);

    HRESULT shader_compile(pcstr name, IReader* fs,
        pcstr pFunctionName, pcstr pTarget, u32 Flags, void*& result) override;
    // The code of a shader of R5: from its file in SHADERS_CACHE, or compiled, if the text and all that it includes are
    // not those of the file.
    HRESULT shader_load(pcstr file_name, pcstr text, size_t size, const D3D_SHADER_MACRO* defines, pcstr entry,
        pcstr target, u32 flags, ID3DBlob** code);

    // Information
    void DumpStatistics(class IGameFont& font, class IPerformanceAlert* alert) override;
    ref_shader getShader(int id);
    IRenderVisual* getVisual(int id) override;

    // Main
    void add_Visual(u32 context_id, IRenderable* root, IRenderVisual* V, Fmatrix& m) override;
    // wallmarks
    void add_StaticWallmark(ref_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V);
    void add_StaticWallmark(IWallMarkArray* pArray, const Fvector& P, float s, CDB::TRI* T, Fvector* V) override;
    void add_StaticWallmark(const wm_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V) override;
    void clear_static_wallmarks() override;
    void add_SkeletonWallmark(intrusive_ptr<CSkeletonWallmark> wm);
    void add_SkeletonWallmark(const Fmatrix* xf, CKinematics* obj, ref_shader& sh, const Fvector& start,
        const Fvector& dir, float size);
    void add_SkeletonWallmark(const Fmatrix* xf, IKinematics* obj, IWallMarkArray* pArray, const Fvector& start,
        const Fvector& dir, float size) override;

    //
    IBlender* blender_create(CLASS_ID cls);
    void blender_destroy(IBlender*&);

    //
    IRender_ObjectSpecific* ros_create(IRenderable* parent) override;
    void ros_destroy(IRender_ObjectSpecific*&) override;

    // Lighting
    IRender_Light* light_create() override;
    IRender_Glow* glow_create() override;

    // Models
    IRenderVisual* model_CreateParticles(LPCSTR name) override;
    IRender_DetailModel* model_CreateDM(IReader* F);
    IRenderVisual* model_Create(LPCSTR name, IReader* data = nullptr) override;
    IRenderVisual* model_CreateChild(LPCSTR name, IReader* data) override;
    IRenderVisual* model_Duplicate(IRenderVisual* V) override;
    void model_Delete(IRenderVisual*& V, bool bDiscard) override;
    void model_Delete(IRender_DetailModel*& F);
    void model_Logging(bool bEnable) override { Models->Logging(bEnable); }
    void models_Prefetch() override;
    void models_Clear(bool b_complete) override;

    // Occlusion culling
    bool occ_visible(vis_data& V) override;
    bool occ_visible(Fbox& B) override;
    bool occ_visible(sPoly& P) override;

    // Main
    void OnCameraUpdated() override;

    void Clear() override;
    void End() override;
    void ClearTarget() override;

    void Calculate() override;
    void Render() override;
    void RenderMenu() override;

    void Screenshot(ScreenshotMode mode = SM_NORMAL, pcstr name = nullptr) override;
    void OnFrame() override;

    void BeforeWorldRender() override;
    void AfterWorldRender() override;

    void SetPostProcessParams(const SPPInfo& ppi) override;

    // Render mode
    void rmNear(CBackend& cmd_list);
    void rmFar(CBackend& cmd_list);
    void rmNormal(CBackend& cmd_list);

    // Constructor/destructor/loader
    CRender();
    ~CRender() override;

    void addShaderOption(pcstr name, pcstr value);
    void clearAllShaderOptions() { m_ShaderOptions.clear(); }

private:
    xr_vector<D3D_SHADER_MACRO> m_ShaderOptions;

    IRender_Sector::sector_id_t largest_sector_id{ IRender_Sector::INVALID_SECTOR_ID };
};

extern CRender RImplementation;
} // namespace xray::render::RENDER_NAMESPACE

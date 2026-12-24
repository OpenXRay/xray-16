#pragma once

#include "Layers/xrRenderDX12/HW12.h"
#include "Wind.h"

struct FSlideWindowItem;
class Task;

namespace xray::render::RENDER_NAMESPACE
{
class dxRender_Visual;
class CFilm;
struct SModelTriangles;

// What the light falls on, drawn by HW12 before it: the level itself with its trees and its grass, who lives there,
// what the player holds, and the marks on all of that. CForward draws what comes after the light.
class CDeferred
{
public:
    CDeferred();

    void Create();
    void Destroy();
    void Reset(); // the scene has another size

    // The geometry of the level and the meshes of RImplementation.Visuals with all their textures.
    void Load();
    void Unload();
    // The rays build their scene of it. nullptr if it could not be loaded.
    ID3D12Resource* GetVertices(u32 vb) const { return m_vertices[vb].Get(); }
    ID3D12Resource* GetIndices(u32 ib) const { return m_indices[ib].Get(); }

    // The surfaces of this frame, for who works on them. Between the passes they lie in the common state.
    ID3D12Resource* GetPosition() const { return m_position.Get(); } // as $user$position of R4
    ID3D12Resource* GetColor() const { return m_color.Get(); }       // as $user$albedo
    ID3D12Resource* GetDepth() const { return m_depth.Get(); }
    ID3D12Resource* GetShine() const { return m_shine.Get(); } // how much shines by itself, one number
    static float GetShine(const dxRender_Visual* visual, const ShaderElement* element);

    // For this frame. The area is that on the screen, as CalcSSA has it. False if it is nothing for this class.
    bool AddMesh(const dxRender_Visual* visual, float area, bool is_near);
    bool AddModel(IRenderable* root, const dxRender_Visual* visual, const Fmatrix& transform, float area,
        const ShaderElement* element);
    bool HasMesh(const dxRender_Visual* visual) const { return m_meshes.count(visual) != 0; }
    // A tuft of grass, as deferred.vs reads it.
    struct STuft
    {
        Fvector4 to_world[3]; // rows
        Fvector4 light;       // of the sun, and of the sky in w
    };
    // The kind is that of CDetailManager::objects. The wave tells how it goes through the world and when it is, the
    // wind how far it takes the blades; without wind they stand still.
    void AddGrass(u32 kind, const Fvector4& wave, const Fvector2& wind, const xr_vector<STuft>& tufts);
    // What the shared code draws by itself while this runs comes here: the trees that are so far away that a picture
    // of them will do, the holes of bullets and the blood, the screen of a detector.
    template <class T>
    void Collect(T draw)
    {
        m_is_collecting = true;
        draw();
        m_is_collecting = false;
    }
    bool IsCollecting() const { return m_is_collecting; }
    void Add(const SHostDraw& draw);
    // Neither this class nor CForward or CInterface knows how to draw with it: the log tells that once.
    void LeaveOut(const SPass* pass);
    // The same, but something can stand in for it: what has this shader is drawn as something of this kind.
    void Replace(const SPass* pass, pcstr kind);
    // A task draws what has come here, until EndRender. In between nothing may come, and nobody reads the surfaces.
    const Task& BeginRender();
    void EndRender(const Task& drawing); // waits for it and sends its list off
    // Where what moves by itself was in the last frame: motion in deferred.ps. A thing for compute shaders to read
    // between the passes.
    bool HasMotion() const;
    ID3D12Resource* GetMotion() const { return m_motion.Get(); }

private:
    template <class T>
    using ComPtr = CHW12::ComPtr<T>;

    enum
    {
        PASS_SOLID,
        PASS_GROUND,
        PASS_MODEL,
        PASS_TREE,
        PASS_HOLES,
        PASS_MODEL_HOLES,
        PASS_TREE_HOLES,
        PASS_GRASS,
        PASS_LOD,
        PASS_LEVEL_MARK,
        PASS_LEVEL_MARK_OVER,
        PASS_MARK,
        PASS_BLOOD,
        PASS_BODY_MARK,
        PASS_BODY_BLOOD,
        PASS_SCREEN,
        PASS_SHINE,
        PASS_MODEL_SHINE,
        PASSES
    };
    enum
    {
        VIEW_WORLD,
        VIEW_HANDS,
        VIEW_MARKS,
        VIEWS
    };
    // The surfaces that are drawn into, the first four of them at once: in the order of deferred.ps.
    enum
    {
        TARGET_POSITION,
        TARGET_COLOR,
        TARGET_DEPTH,
        TARGET_MOTION,
        TARGET_SHINE,
        TARGETS
    };
    enum
    {
        MAX_PICTURES = 2048
    };

    struct SParams;
    struct STree;
    struct STufts;
    struct SBlade;
    // How a mesh is drawn, draw in deferred.h.
    struct SDraw
    {
        u32 first;
        u32 stride;
        u32 place_offset;
        u32 light_offset;
        u32 base;
        u32 bump;
        u32 bump_rest;
        u32 detail;
        u32 detail_bump;
        u32 detail_bump_rest;
        u32 light_map;
        u32 mode;
        float material;
        float detail_scale;
        Fvector2 heights; // the lowest and the highest that there are in bump_rest
        u32 grounds[4];
        u32 ground_bumps[4];
    };
    struct SLook
    {
        SDraw draw;
        u32 pass;    // PASSES if HW12 does not know such a shader
        CFilm* film; // that plays in its base, nullptr if none does. The shader keeps it
    };
    struct SMesh
    {
        SLook looks[2]; // from near and from afar
        u32 vb;
        u32 ib;
        u32 first; // index
        u32 count;
        const FSlideWindowItem* details;
        const CWind::STree* tree; // nullptr if it is none
        float shine;              // by itself, 0 for most things
    };
    struct SGrass // a kind of it, as CDetailManager::objects has them
    {
        SLook look;
        u32 first; // index
        u32 count;
    };
    // A mesh of a model, one for all of its copies in the level.
    struct SModel
    {
        ComPtr<ID3D12Resource> vertices;
        ComPtr<ID3D12Resource> indices; // nullptr if it could not be loaded
    };
    struct SKnownLook
    {
        ref_pass held; // or another one could come to lie in the same place
        SLook look;
    };
    struct SGrassPart
    {
        u32 kind;
        Fvector4 wave;
        Fvector2 wind;
        u32 first; // of m_tufts
        u32 count;
    };
    // Where a model stands, body in deferred.h.
    struct SBody
    {
        Fvector sky; // how much of it comes from the sides of the world that the axes point to,
        u32 first_bone;
        Fvector sky_back;      // and from the others
        u32 first_bone_before; // of the last frame; the same ones if it was not seen there
    };
    struct SMarks
    {
        const SLook* look;
        u32 pass;
        u32 first; // byte of m_mark_corners
        u32 count;
    };
    // What the next frame has to know of this one.
    struct SFrame
    {
        Fmatrix view_project[2]; // without the shift; SetView
        Fvector eye;
        xr_vector<Fvector4> bones;
        xr_map<const dxRender_Visual*, u32> places; // the first bone of each
    };
    struct SBatch
    {
        const SLook* look;
        ID3D12Resource* vertices;
        ID3D12Resource* indices;
        float area;
        float radius; // of what stands still, 0 for a model
        u32 first;
        u32 count;
        const CWind::STree* tree; // nullptr if it is none
        u32 body;                 // of m_bodies, for a model
        bool in_hands;
        float shine;
    };
    // Four corners each, all of them lie in m_quad_corners.
    struct SQuads
    {
        const SLook* look;
        u32 first; // byte
        u32 count;
    };

    bool CreateTargets();
    void CreateViews();
    D3D12_CPU_DESCRIPTOR_HANDLE GetTargetView(u32 target) const;
    u32 LoadTexture(CTexture* texture); // u32(-1) if there is none
    const Fvector2& GetHeights(const shared_str& name,
        u32 mode); // SDraw::heights, in the alpha or, PAINTED, in the colours
    // For the GPU, in the order of RImplementation.nVB and nIB.
    void AddVertices(const void* data, u32 size);
    void AddIndices(const void* data, u32 size);
    void LoadMesh(const dxRender_Visual* visual);
    void LoadGrass();
    bool LoadModel(const SModelTriangles& triangles, SModel& model);
    bool CreateIndices(const void* data, u32 size, ComPtr<ID3D12Resource>& buffer);
    // The first pass of what the light falls on, nullptr if it is something else.
    static const SPass* GetPass(const ShaderElement* element);
    // The shape is that of what has the shader: PASS_SOLID for a mesh of the level, PASS_TREE, PASS_MODEL, PASS_GRASS,
    // and PASSES for what comes to Add, there only the shader tells. False if HW12 cannot draw it.
    bool FindLook(const SPass* pass, u32 shape, SLook& look);
    const SLook& GetLook(const SPass* pass, u32 shape); // loaded when it is seen for the first time
    bool IsNew(const SPass* pass); // false once the log knows of its shader
    // The detail that is enough for so large an area: calcLOD, and FProgressive::Render or CSkeletonX_PM::Render.
    static void SetDetail(const FSlideWindowItem* details, SBatch& batch);
    // The task: it and all that it calls record into m_list and load nothing.
    void Draw();
    void SetTargets(u32 first, u32 count); // one after another, with the depth buffer
    void SetView(ID3D12Resource* params, u32 view);
    void DrawGrass();
    void DrawQuads();
    void DrawMarks(ID3D12Resource* params);
    void DrawShine(ID3D12Resource* params);

    CHW12::SCommandList m_list; // only for Draw, what is loaded goes through that of HW12
    ComPtr<ID3D12RootSignature> m_root;
    ComPtr<ID3D12PipelineState> m_passes[PASSES];
    ComPtr<ID3D12DescriptorHeap> m_descriptors;
    ComPtr<ID3D12DescriptorHeap> m_target_views;
    ComPtr<ID3D12DescriptorHeap> m_depth_view; // of m_depth_buffer
    ComPtr<ID3D12Resource> m_params[CHW12::FRAMES];

    ComPtr<ID3D12Resource> m_position;
    ComPtr<ID3D12Resource> m_color;
    ComPtr<ID3D12Resource> m_depth; // what m_depth_buffer has, for the shaders
    ComPtr<ID3D12Resource> m_depth_buffer;
    ComPtr<ID3D12Resource> m_motion;
    u32 m_motion_frame; // Device.dwFrame of the last one
    ComPtr<ID3D12Resource> m_shine;

    xr_vector<ComPtr<ID3D12Resource>> m_vertices; // the last ones are those of the grass, if there is any
    xr_vector<ComPtr<ID3D12Resource>> m_indices;
    xr_map<shared_str, u32> m_textures;
    xr_vector<ComPtr<ID3D12Resource>> m_pictures;
    xr_map<shared_str, Fvector2> m_heights;
    u64 m_loading; // bytes that wait for the GPU to take them over
    xr_map<const dxRender_Visual*, SMesh> m_meshes;
    xr_map<u32, SModel> m_models; // by SModelTriangles::key
    xr_map<const SPass*, SKnownLook> m_looks;
    bool m_is_collecting;
    xr_vector<SBatch> m_batches; // of this frame
    xr_vector<SBody> m_bodies;   // of this frame
    SFrame m_now;
    SFrame m_before;
    ComPtr<ID3D12Resource> m_bones_upload[CHW12::FRAMES];
    xr_vector<SGrass> m_grass;
    xr_vector<SGrassPart> m_grass_parts; // of this frame
    xr_vector<STuft> m_tufts;
    ComPtr<ID3D12Resource> m_tufts_upload[CHW12::FRAMES];
    xr_vector<SQuads> m_quads; // of this frame
    xr_vector<u8> m_quad_corners;
    ComPtr<ID3D12Resource> m_quads_upload[CHW12::FRAMES];
    xr_vector<SBatch> m_level_marks; // of this frame
    xr_vector<SMarks> m_marks;       // of this frame
    xr_vector<FVF::LIT> m_mark_corners;
    ComPtr<ID3D12Resource> m_marks_upload[CHW12::FRAMES];
    xr_vector<shared_str> m_told; // shaders that the log knows of
};
} // namespace xray::render::RENDER_NAMESPACE

#pragma once

#include "Layers/xrRenderDX12/HW12.h"
#include "ModelTriangles.h"
#include "Wind.h"

class ISpatial;
class Task;

namespace xray::render::RENDER_NAMESPACE
{
class CDetail;
class light;
struct SLevelTriangles;

// The light of the frame by ray tracing: the level, the models and the grass are its scene, HW12 does the work. It
// falls on what CDeferred has drawn, and the picture goes to CPostProcess.
class CRayTracer
{
public:
    CRayTracer();

    void Create();
    void Destroy();
    void Reset(); // the scene has another size

    // Builds the scene of the level. CDeferred has its geometry already.
    void Load();
    void Unload();

    // The shadow of the sun, for Combine.
    void RenderSun(const Fvector& direction);

    // The light of all the lamps around at once, for Combine.
    void RenderLamps();

    // The light that comes from the sky and from what the sun and the lamps light, for Combine.
    void RenderBounce();

    // What is seen in the surfaces that shine, for Combine and for CForward: the water.
    void RenderMirror();

    // The light that hangs in the air. It stays on HW12: a small picture for even frames and one for odd ones, if there
    // is any in this one.
    void RenderAir();
    bool HasAir() const;
    ID3D12Resource* GetAir(u32 frame) const { return m_air_history[frame % 2].Get(); }
    ID3D12Resource* GetMirror() const { return m_mirror.Get(); }
    ID3D12Resource* GetSmoke() const { return m_smoke.Get(); }

    // How much light comes to the smoke and to all that flies there, for CForward.
    void RenderSmoke();
    // What the picture of the sky looks like over the horizon, on the average of all sides, as brightness. The list has
    // to be open.
    Fvector GetHorizon();

    // The light and the colours of the surfaces come together, with the fog and the sky, in the picture of
    // CPostProcess.
    void Combine();

    // The models of the frame, before its first rays: the objects around are asked to draw themselves, and while it is
    // collecting, the renderer hands over what they draw instead of sorting it. ReleaseModels ends their frame. What
    // CDeferred draws is not needed yet, it may still be busy. Without a sun there is no direction.
    void BuildModels(const Fvector* sun_direction);
    bool IsCollecting() const { return !!m_collecting; }
    void AddModel(dxRender_Visual* visual, const Fmatrix& transform);
    void ReleaseModels();
    // How many objects BuildModels has asked in the last frame.
    struct SObjectCount
    {
        u32 all;
        u32 unseen;  // of all: the picture has not asked them
        u32 updated; // of unseen: the game updates them in the next frame only because of that
    };
    const SObjectCount& GetObjectCount() const { return m_object_count; }

    bool IsBounceEnabled() const;
    bool IsMirrorEnabled() const;
    bool IsAirEnabled() const;
    bool IsSmokeEnabled() const;

    // The lamps around the camera, seen or not, the nearest first: what lies behind the back lights the walls as well.
    static const float LAMP_DISTANCE;
    typedef xr_vector<std::pair<float, light*>> lamps; // with how far away their light begins
    const lamps& GetLampsAround();
    // The lamps of the game end after a few metres, for the shadow maps; with the rays they fade out as real ones do.
    static float GetReach(float range);
    // If it hangs under a ceiling. The game knows nothing of its shade, there it shines to all sides.
    bool IsHanging(const light& lamp);
    // One without a shadow that stands for light thrown back from the walls: it is weak, or hangs beside a real one.
    bool IsFill(const light& lamp);
    // What burns or glows without being a lamp: a fire, an anomaly, a screen. The light of a fire is made of its
    // particles as they are now.
    struct SGlow
    {
        shared_str name;
        Fvector position;
        Fvector color;
        float core;    // as light::core, 0 if a lamp of the game shines for it
        float radius;  // of what glows
        Fvector arm;   // from the middle to the end of what is long
        Fvector axis;  // where it shines to, the shorter, the more it shines to all sides
        bool is_model; // the rays find the thing itself

        // Its place, its shape and where it shines to, from the triangles of its panes. Returns how large they are
        // together, 0 if there is nothing of them.
        float SetBody(const xr_vector<vertRender>& corners, const u16* indices, u32 count);
    };
    const xr_vector<SGlow>& GetGlows() const { return m_glows; }
    // The panes that its light comes from: those of its model if they shine, or else those of the level.
    const SGlow* FindBody(const light& lamp) const;
    // A soft ball of smoke or of dust, that light gets through only in part.
    struct SPuff
    {
        Fvector position;
        float radius;
        float thickness; // as in bounce.h
    };

private:
    template <class T>
    using ComPtr = CHW12::ComPtr<T>;
    typedef CHW12::resources resources;

    enum
    {
        PASS_SUN,
        PASS_SUN_MORE,
        PASS_FILTER,
        PASS_FILTER_SUN,
        PASS_LAMPS,
        PASS_LAMPS_GATHER,
        PASS_LAMPS_FILTER,
        PASS_BOUNCE,
        PASS_BOUNCE_GATHER,
        PASS_BOUNCE_FILTER,
        PASS_BOUNCE_FILTER_BACK,
        PASS_BOUNCE_SPREAD,
        PASS_MIRROR,
        PASS_MIRROR_GATHER,
        PASS_AIR,
        PASS_AIR_GATHER,
        PASS_SMOKE,
        PASS_COMBINE,
        PASS_FLOOD_GROUND,
        PASS_FLOOD,
        PASS_SURFACES,
        PASSES
    };
    // descriptors, one after another: of the passes, of the passes of the bounce for even and for odd frames, the
    // transparency, the skies, the colours
    enum
    {
        VIEWS = 6,
        BOUNCE_READ = 29,
        BOUNCE_WRITTEN = 22,
        BOUNCE_VIEWS = BOUNCE_READ + BOUNCE_WRITTEN,
        MAX_TEXTURES = 1024,
        MAX_SKIES = 64,
        MAX_COLORS = 2048
    };
    enum
    {
        FIRST_TEXTURE = VIEWS + BOUNCE_VIEWS * 2,
        FIRST_SKY = FIRST_TEXTURE + MAX_TEXTURES,
        FIRST_COLOR = FIRST_SKY + MAX_SKIES,
        DESCRIPTORS = FIRST_COLOR + MAX_COLORS
    };
    enum
    {
        MAX_LAMPS = 128,
        MAX_MODELS = 512,
        MAX_PUFFS = 64
    }; // that the bounce and the mirrors know of
    enum
    {
        MAX_FACES = 1 << 19
    }; // triangles of all the models of a level
    enum
    {
        FLOOD_SIZE = 512
    }; // of the map of the water, as in bounce.h
    enum
    {
        MODEL = 0x800000
    }; // InstanceID of the models, as in rays.h: they have no line among the surfaces
    enum
    {
        AIR = 4
    }; // pixels of the frame along a side of one of the air
    // The bent models stand in one structure for each kind of rays that sees them.
    enum
    {
        BENT_MODELS,
        BENT_PLAYER,
        BENT_SHINING,
        BENT_STRUCTURES
    };

    // What a mesh of the level is made of, and if it has holes, what tells them. As in rays.h.
    struct SSurface
    {
        Fvector albedo;
        u32 first_normal;
        u32 first_uv;
        u32 texture;
        float uv_scale;
        u32 color;
    };
    // A triangle of a model, as face in rays.h.
    struct SFace
    {
        u32 uv[3];
        u32 normal;     // in the model, for one that never bends
        u16 corners[4]; // three vertices of its mesh, the fourth is not used
    };
    // What a mesh of a model is made of, as model_surface in bounce.h.
    struct SModelSurface
    {
        u32 color;
        u32 first_face;
        u32 first_vertex; // of the bent ones, NOT_BENT if it never bends
        float shine;
    };
    // The transparency of a texture, very small.
    struct SOpacity
    {
        u32 width;
        xr_vector<u8> pixels; // none if it is all solid
    };
    struct SLoading; // what is needed only while the scene is being built

    // What the GPU may still be reading while the CPU prepares the next frame.
    struct SFrame
    {
        ComPtr<ID3D12Resource> instances;
        ComPtr<ID3D12Resource> bones;
        ComPtr<ID3D12Resource> bounce; // SBounce
    };
    // What is built anew in every frame keeps its buffers.
    struct SStructure
    {
        ComPtr<ID3D12Resource> resource;
        ComPtr<ID3D12Resource> scratch;
    };
    // As in skinning.cs.
    struct SVertex
    {
        Fvector position;
        u32 bones;   // four numbers of a byte
        u32 weights; // of the first three bones, the last one takes what is left
    };
    // A mesh of a model, one for all of its copies in the level.
    struct SModel
    {
        ComPtr<ID3D12Resource> vertices;
        ComPtr<ID3D12Resource> indices;
        ComPtr<ID3D12Resource> structure; // only if it hangs on a single bone and never bends
        u32 vertex_count;
        u32 index_count; // 0 if the rays cannot take it
        u32 first_face;  // among m_faces, NO_FACES if there was no room
        SGlow body;      // with a structure: its shape before its bone moves it
        float area;      // and how large it is, both from SGlow::SetBody
    };
    struct SRays; // params of the shaders
    struct SBounce;

    struct SBentModel
    {
        const SModel* model;
        u32 first_bone;
        u32 first_vertex;
    };

    bool CreatePasses();
    bool CreateTargets();
    void CreateViews();
    bool GetMesh(const dxRender_Visual* visual, SLoading& loading, D3D12_RAYTRACING_GEOMETRY_DESC& mesh,
        SSurface& surface);
    bool GetMesh(const CDetail& grass, SLoading& loading, D3D12_RAYTRACING_GEOMETRY_DESC& mesh, SSurface& surface);
    u32 GetColor(const dxRender_Visual* visual, resources& temporary);
    u32 LoadColor(const shared_str& name, resources& temporary);
    const Fvector& GetAlbedo(u32 color) const; // on the average; of a film as it is now
    float GetOpacity(u32 color, const Fvector2& from, const Fvector2& to) const; // of a part of it, on the average
    const SModel& GetModel(const SModelTriangles& triangles);
    bool LoadModel(const SModelTriangles& triangles, SModel& model);
    u32 GetTexture(const shared_str& name, SLoading& loading);
    u32 GetSky(const shared_str& name);
    void GetLamps(SBounce& bounce);
    void GetPuffs(SBounce& bounce);
    bool FillBounce(); // the first one in a frame also makes m_surface of what CDeferred has drawn
    bool DoFillBounce();
    void Flood();
    bool BuildScene(SLoading& loading);
    bool BuildStructure(const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& inputs, resources& temporary,
        SStructure& structure);
    bool BuildMeshes(const D3D12_RAYTRACING_GEOMETRY_DESC* meshes, u32 count, resources& temporary,
        ComPtr<ID3D12Resource>& structure);
    bool DoBuildModels(const Task& grass); // AddGrass, that may still be running
    void CollectModels(const Fvector* sun_direction);
    void LoadGlows(const SLevelTriangles& triangles);
    void AddGlow(dxRender_Visual* visual);
    void AddGlow(const SModel& model, const SModelTriangles& triangles, const Fmatrix& transform, u32 color,
        float shine);
    void AddGlow(SGlow glow);
    void AddGrass();
    bool BeginPass();
    void EndPass();
    void FillRays(SRays& rays) const;
    void Trace(const SRays& rays, u32 pass, u32 last_filter); // pass and the one after it

    SFrame m_frames[CHW12::FRAMES];
    ComPtr<ID3D12DescriptorHeap> m_descriptors;
    ComPtr<ID3D12RootSignature> m_root;
    ComPtr<ID3D12PipelineState> m_passes[PASSES];
    ComPtr<ID3D12Resource> m_between[2];  // what the passes hand on to each other
    ComPtr<ID3D12Resource> m_shadow;      // of the sun
    ComPtr<ID3D12Resource> m_gathered[2]; // the same for the bounce, of half the size
    ComPtr<ID3D12Resource> m_history[2];  // what the bounce brought up to the last frame and up to this one
    ComPtr<ID3D12Resource> m_history_distance[2];
    ComPtr<ID3D12Resource> m_ways[2]; // from where the light of m_gathered comes
    ComPtr<ID3D12Resource> m_ways_history[2];
    ComPtr<ID3D12Resource> m_seen; // in the mirrors in this frame
    ComPtr<ID3D12Resource> m_mirror_history[2];
    ComPtr<ID3D12Resource> m_bounce; // what comes out of all that
    ComPtr<ID3D12Resource> m_air;
    ComPtr<ID3D12Resource> m_air_history[2];
    u32 m_air_frame; // Device.dwFrame of the last one
    ComPtr<ID3D12Resource> m_smoke_history[2];
    u32 m_smoke_frame;  // Device.dwFrame of the last one
    float m_flash_time; // Device.fTimeGlobal when a lamp last went on
    bool m_has_smoke;   // or dust: something flies around
    ComPtr<ID3D12Resource> m_lamp_sum;
    ComPtr<ID3D12Resource> m_lamp_share;
    ComPtr<ID3D12Resource> m_lamp_history[2];
    u32 m_sun_frame;    // Device.dwFrame that the sun was done in
    u32 m_lit_frame;    // and the lamps
    u32 m_bounce_frame; // Device.dwFrame that the constants were filled for
    lamps m_lamps;
    xr_vector<SGlow> m_glows;
    xr_vector<SPuff> m_puffs;
    u32 m_lamps_frame;      // Device.dwFrame that they were found in
    u32 m_history_frame;    // Device.dwFrame of the last one
    Fmatrix m_history_view; // Device.mFullTransform of that frame
    Fvector m_history_eye;

    // the scene
    resources m_structures;                                // the solid level, the level with holes, every kind of tree
    xr_vector<D3D12_RAYTRACING_INSTANCE_DESC> m_instances; // where they stand, and after them the models of the frame
    u32 m_static_instances;
    xr_vector<std::pair<u32, const CWind::STree*>> m_swaying; // the instances that lean in the wind
    resources m_grass;  // a tuft of every kind of CDetailManager, empty if the rays cannot take it
    u32 m_first_grass;  // the surface of the first of them
    SStructure m_scene; // built of the instances
    ComPtr<ID3D12Resource> m_uvs;
    ComPtr<ID3D12Resource> m_surfaces;
    ComPtr<ID3D12Resource> m_normals;
    resources m_textures;            // their transparency only
    resources m_colors;              // the textures themselves, small
    xr_vector<Fvector> m_albedos;    // and what they are on the average
    xr_vector<SOpacity> m_opacities; // and where they can be looked through
    xr_vector<ref_texture> m_films;  // and what plays in them: CFilm::Find
    xr_map<shared_str, u32> m_color_indices;
    xr_map<shared_str, u32> m_sky_indices;
    resources m_skies;
    xr_vector<Fvector> m_horizons;  // what they look like on the average just over it
    xr_vector<SGlow> m_level_glows; // the panes of the lamps that are a part of the level, some tens

    // the models
    xr_map<u32, SModel> m_models; // by SModelTriangles::key
    ComPtr<ID3D12RootSignature> m_skinning_root;
    ComPtr<ID3D12PipelineState> m_skinning;
    ComPtr<ID3D12Resource> m_bent_vertices;
    SStructure m_bent_structures[BENT_STRUCTURES]; // where they stand
    ComPtr<ID3D12Resource> m_faces; // of every model that was ever near, they do not change with its pose
    u32 m_face_count;
    xr_vector<SFace> m_new_faces; // the last ones of them, DoBuildModels brings them there
    u32 m_most_models;            // meshes in one frame, for the log
    SObjectCount m_object_count;  // for the log as well
    // of this frame
    xr_vector<ISpatial*> m_objects;
    xr_set<const dxRender_Visual*> m_taken; // of this frame
    xr_vector<SBentModel> m_bent;              // one structure after another
    u32 m_bent_ends[BENT_STRUCTURES];          // and where each of them ends there
    xr_vector<SModelSurface> m_rigid_surfaces; // in the order of their instances
    xr_vector<SModelSurface> m_bent_surfaces;
    xr_vector<Fvector4> m_bones;
    u32 m_bent_count; // vertices
    u32 m_collecting; // InstanceMask that what casts a shadow gets now, 0 if nobody is asked to draw
    xr_vector<D3D12_RAYTRACING_INSTANCE_DESC> m_tufts; // the grass, from AddGrass while the models are collected

    // the surfaces of the frame, of CDeferred
    ComPtr<ID3D12Resource> m_depth;
    ComPtr<ID3D12Resource> m_albedo;
    ComPtr<ID3D12Resource> m_position;
    ComPtr<ID3D12Resource> m_light; // what shines by itself
    ComPtr<ID3D12Resource> m_motion;

    ComPtr<ID3D12Resource> m_surface; // normals and gloss, made of them
    ComPtr<ID3D12Resource> m_water;
    u32 m_water_frame;               // Device.dwFrame of its waves
    float m_wetness;                 // of the land: 1 after half a minute of rain, 0 again some minutes after it
    ComPtr<ID3D12Resource> m_ground; // flood.cs: the land around the eye,
    ComPtr<ID3D12Resource> m_flood;  // and the rain that stands on it
    Fvector2 m_flood_corner;         // where the two begin
    Fvector2 m_flood_made;           // the corner that they are made for, another one asks for Flood()
    ComPtr<ID3D12Resource> m_mirror;
    ComPtr<ID3D12Resource> m_smoke;
    u32 m_width;
    u32 m_height;
};
} // namespace xray::render::RENDER_NAMESPACE

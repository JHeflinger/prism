#ifndef RSTRUCTS_H
#define RSTRUCTS_H

#define CGLM_FORCE_DEPTH_ZERO_TO_ONE

#include "data/strings.h"
#include "renderer/vulkan/vconfig.h"
#include <vulkan/vulkan.h>
#include <easyprofile.h>
#include <easybasics.h>
#include <cglm/cglm.h>
#include <raylib.h>
#include <stddef.h>

#ifndef NO_MESH_MANIPULATION_SUPPORT
#include <cholmod.h>
#endif

#define LAMBERTIAN_MODEL 2
#define MIRROR_MODEL 5
#define DIELECTRIC_MODEL 7
#define SUBSURFACE_MODEL 11

typedef uint32_t MaterialID;
typedef uint32_t TriangleID;
typedef uint32_t VertexID;
typedef uint32_t LightID;
typedef uint32_t TextureHandle; // 0 = no texture, otherwise texture index + 1

#define NO_UV ((uint32_t)-1)
#define NO_UVS NO_UV, NO_UV, NO_UV

typedef enum {
    TEXSLOT_EMISSION = 0,
    TEXSLOT_AMBIENT,
    TEXSLOT_DIFFUSE,
    TEXSLOT_SPECULAR,
    TEXSLOT_ABSORBTION,
    TEXSLOT_DISPERSION,
    TEXSLOT_SCATTERING,
    TEXSLOT_ANISOTROPY,
    TEXSLOT_SCALE,
    TEXSLOT_SUBSURFACE,
    TEXSLOT_IOR,
    TEXSLOT_SHINY,
    TEXSLOT_NORMAL,
    MATERIAL_TEXTURE_SLOTS
} MaterialTextureSlot;

typedef enum {
    TEXFILTER_BILINEAR = 0,
    TEXFILTER_TRILINEAR,
    TEXFILTER_ANISOTROPIC,
    TEXFILTER_NEAREST,
    TEXFILTER_COUNT
} TexFilterMode;

#define DEFAULT_MAX_ANISOTROPY 16

typedef enum {
    LIGHT_MODE_STANDARD = 0,
    LIGHT_MODE_PROJECTOR,
    LIGHT_MODE_IBL,
    LIGHT_MODE_COUNT
} LightMode;

typedef struct {
    VertexID a;
    VertexID b;
} Edge;

typedef struct {
    TriangleID a;
    TriangleID b;
    float weight;
    vec3 pij;
} EdgeMeta;

DECLARE_ARRLIST(Edge);
DECLARE_ARRLIST(TriangleID);
DECLARE_ARR_ARRLIST(vec4);
DECLARE_ARR_ARRLIST(vec3);
DECLARE_ARR_ARRLIST(vec2);
DECLARE_HASHMAP(VertexID, BOOL, Locks);
DECLARE_HASHMAP(Edge, EdgeMeta, EdgeGlue);
DECLARE_HASHMAP(Edge, uint32_t, EdgeIndex);
uint64_t HashEdge(Edge edge);
DECLARE_ARR_ARRLIST(mat4);

#define PREVIEW_PIPELINE_FLAGS    0b110000111111111
#define SIMULATE_PIPELINE_FLAGS   0b000010000000000
#define PATHTRACE_PIPELINE_FLAGS  0b111101011111111
#define HEADLESS_PIPELINE_FLAGS   0b001101011111111
#define BVH_PIPELINE_FLAGS        0b000000011111110
#define VERTEX_SHADER_FLAG        0b1
#define CENTROID_SHADER_FLAG      0b10
#define HISTOGRAM_SHADER_FLAG     0b100
#define HISTORY_SHADER_FLAG       0b1000
#define SCATTER_SHADER_FLAG       0b10000
#define LEAVES_SHADER_FLAG        0b100000
#define BVH_SHADER_FLAG           0b1000000
#define REBIND_SHADER_FLAG        0b10000000
#define DEFAULT_SHADER_FLAG       0b100000000
#define PATHTRACE_SHADER_FLAG     0b1000000000
#define FLUID_SHADER_FLAG         0b10000000000
#define DENOISE_SHADER_FLAG       0b100000000000
#define TONEMAP_SHADER_FLAG       0b1000000000000
#define ANALYZE_SHADER_FLAG       0b10000000000000
#define OVERLAY_SHADER_FLAG       0b100000000000000

typedef uint32_t PipelineFlags;

typedef struct {
    vec3 position;
    vec3 look;
    vec3 up;
	float fov;
    float aperature;
    float focus;
    BOOL ortho;
    float orthosize;
} SimpleCamera;

typedef struct {
    alignas(4) uint32_t a;
    alignas(4) uint32_t b;
    alignas(4) uint32_t c;
    alignas(4) uint32_t an;
    alignas(4) uint32_t bn;
    alignas(4) uint32_t cn;
    alignas(4) MaterialID material;
    alignas(4) uint32_t at;
    alignas(4) uint32_t bt;
    alignas(4) uint32_t ct;
} Triangle;
DECLARE_ARRLIST(Triangle);

typedef struct {
    alignas(16) vec3 position;
    alignas(16) vec3 logscale;
    alignas(16) vec4 rotation;
    alignas(4) float opacity;
    alignas(16) vec3 shdc;
} GaussianSplat;
DECLARE_ARRLIST(GaussianSplat);

typedef struct {
    alignas(16) vec3 min;
    alignas(16) vec3 max;
} AxisAlignedBoundingBox;

typedef struct {
    alignas(16) vec3 min;
    alignas(16) vec3 max;
    alignas(4) uint32_t left;
    alignas(4) uint32_t right;
    alignas(4) uint32_t parent;
    alignas(4) uint32_t counter;
} BVHNode;

#define BVH_LEAF_BIT 0x80000000u

typedef struct {
    alignas(16) vec3 lmin;
    alignas(4) uint32_t left;
    alignas(16) vec3 lmax;
    alignas(4) uint32_t pad0;
    alignas(16) vec3 rmin;
    alignas(4) uint32_t right;
    alignas(16) vec3 rmax;
    alignas(4) uint32_t pad1;
} FlatBVHNode;
_Static_assert(sizeof(FlatBVHNode) == 64, "FlatBVHNode must be 64 bytes! Otherwise what's the point!");

typedef struct {
    alignas(16) vec3 emission;
    alignas(16) vec3 ambient;
    alignas(16) vec3 diffuse;
    alignas(16) vec3 specular;
    alignas(16) vec3 absorbtion;
    alignas(16) vec3 dispersion;
    alignas(16) vec3 scattering;
    alignas(4) float anisotropy;
    alignas(4) float scale;
    alignas(4) float subsurface;
    alignas(4) float ior;
    alignas(4) float shiny;
    alignas(4) uint32_t model;
    alignas(4) TextureHandle textures[MATERIAL_TEXTURE_SLOTS];
} SurfaceMaterial;
DECLARE_ARRLIST(SurfaceMaterial);

typedef struct {
    alignas(4) uint32_t tid;
    alignas(4) float distance;
} RayGenerator;

typedef struct {
    uint32_t value;
    BOOL exists;
} Schrodingnum;

typedef struct {
	RenderTexture2D target[CPUSWAP_LENGTH];
	size_t index;
    void* reference[CPUSWAP_LENGTH];
} CPUSwap;

typedef struct {
    size_t max_normals;
    size_t max_uvs;
    size_t max_vertices;
    size_t max_triangles;
    size_t max_splats;
    size_t max_emissives;
    size_t max_aliases;
    size_t max_materials;
    size_t max_lights;
    size_t max_sim_size;
    size_t max_meshes;
    size_t max_skins;
    size_t max_poses;
    size_t num_normals; // TODO: do we even need these num trackings now?
    size_t num_uvs;
    size_t num_vertices;
    size_t num_triangles;
    size_t num_splats;
    size_t num_emissives;
    size_t num_materials;
    size_t num_lights;
    size_t num_sim_size;
    size_t num_meshes;
    size_t num_skins;
    size_t num_poses;
    BOOL update_normals;
    BOOL update_uvs;
    BOOL update_vertices;
    BOOL update_triangles;
    BOOL update_splats;
    BOOL update_materials;
    BOOL update_lights;
    BOOL update_simulation;
    BOOL update_meshes;
    BOOL update_skins;
    BOOL update_poses;
    BOOL update_emissives;
    BOOL refresh_emissives;
    size_t update_bvh;
} ChangeSet;

typedef struct {
    VkPhysicalDeviceMemoryBudgetPropertiesEXT heap_budget;
    VkPhysicalDeviceMemoryProperties2 heap_props;
    double update_interval;
    double update_timer;
	BOOL available;
} GPUStatCache;

typedef struct {
    size_t submitted;
    size_t samples;
    float variance;
    float noise;
} VarianceStats;

typedef struct {
    ez_Profiler profile;
    GPUStatCache cache;
    size_t accumulation;
    VarianceStats variance[CPUSWAP_LENGTH];
} RendererStats;

typedef struct {
    alignas(16) vec3 position;
    alignas(16) vec3 color;
    alignas(16) vec3 direction;
    alignas(4) float penumbra;
    alignas(4) float angle;
    alignas(4) TextureHandle texture;
    alignas(4) uint32_t mode;
    alignas(4) float projsize;
    alignas(4) float rotation;
    alignas(4) float size;
} SceneLight;
DECLARE_ARRLIST(SceneLight);

typedef struct {
    alignas(4) uint32_t halfedge;
    alignas(16) vec3 position;
    alignas(16) vec3 normal;
} ManifoldVertex;
DECLARE_ARRLIST(ManifoldVertex);

typedef struct {
    alignas(4) uint32_t halfedge;
} ManifoldEdge;
DECLARE_ARRLIST(ManifoldEdge);

typedef struct {
    alignas(4) uint32_t halfedge;
    alignas(4) MaterialID material;
} ManifoldFace;
DECLARE_ARRLIST(ManifoldFace);

typedef struct {
    alignas(4) uint32_t twin;
    alignas(4) uint32_t next;
    alignas(4) uint32_t vertex;
    alignas(4) uint32_t edge;
    alignas(4) uint32_t face;
} ManifoldHalfEdge;
DECLARE_ARRLIST(ManifoldHalfEdge);

typedef struct {
    ARRLIST_ManifoldVertex vertices;
    ARRLIST_ManifoldEdge edges;
    ARRLIST_ManifoldFace faces;
    ARRLIST_ManifoldHalfEdge halfedges;
    float sigma; // used for filtering
} ManifoldMesh;

typedef struct {
    size_t rows;
    size_t nnz;
    double* values;
    size_t* cindices;
    size_t* rpointers;
    size_t* rcounts;
    size_t* cursor;
    double* diag;
    size_t* v2f;
    size_t* f2v;
    vec3* b;
    vec4* originals;
    mat3* rotations;
    mat3* covariance;
    size_t max_nnz;
    size_t max_rows;
    #ifndef NO_MESH_MANIPULATION_SUPPORT
    cholmod_sparse* A;
    cholmod_factor* L;
    #endif
    int* Ai_back;
    vec3* z;
    vec3* u;
    vec3* normals;
    float* areas;
} ARAPData;

typedef struct {
    size_t width;
    size_t height;
    size_t length;
    size_t x;
    size_t y;
    size_t z;
    float density;
    float lifetime;
    float timer;
} FluidSource;
DECLARE_ARRLIST(FluidSource);

typedef struct {
    BOOL global;
    size_t width;
    size_t height;
    size_t length;
    size_t x;
    size_t y;
    size_t z;
    vec3 force;
} FluidForce;
DECLARE_ARRLIST(FluidForce);

typedef struct {
    float timestep;
    float diffusion;
    float dissipation;
    float viscosity;
    size_t width;
    size_t length;
    size_t height;
    size_t iterations;
    vec3* velocity;
    vec3* vswap;
    float* density;
    float* dswap;
    float* pressure;
    float* divergence;
    ARRLIST_FluidForce forces;
    ARRLIST_FluidSource sources;
    ARRLIST_DynamicString forcenames;
    ARRLIST_DynamicString sourcenames;
    uint32_t style;
} FluidSimulation;
#define SimSize(fs) (((fs).width+2)*((fs).length+2)*((fs).height+2))
#define SimIndex(fs, x, y, z) ((x) + ((fs).width + 2)*(y) + ((fs).width + 2)*((fs).height + 2)*(z))
#define SimSwapV(fs) { vec3* t = (fs).velocity; (fs).velocity = (fs).vswap; (fs).vswap = t; }
#define SimSwapD(fs) { float* t = (fs).density; (fs).density = (fs).dswap; (fs).dswap = t; }

typedef struct { // ends are inclusive, not exclusive!
    alignas(4) uint32_t disabled;
    alignas(4) VertexID start;
    alignas(4) VertexID end;
    alignas(4) TriangleID tstart;
    alignas(4) TriangleID tend;
    alignas(4) VertexID skinstart;
    alignas(4) uint32_t pose;
    alignas(4) uint32_t sstart;
    alignas(4) uint32_t send;
    alignas(16) vec3 center;
    alignas(16) vec3 extents;
    alignas(16) vec3 translate;
    alignas(16) vec3 rotate;
    alignas(16) vec3 scale;
    alignas(16) mat4 transform;
    alignas(4) uint32_t filter;
    alignas(4) uint32_t raydiff;
    alignas(4) uint32_t anisotaps;
} MeshDescriptor;
DECLARE_ARRLIST(MeshDescriptor);

#define MAX_BONE_INFLUENCES 4
#define MAX_BONES 512

typedef struct {
    alignas(4) VertexID indices[MAX_BONE_INFLUENCES];
    alignas(4) float weights[MAX_BONE_INFLUENCES];
} VertexSkin;
DECLARE_ARRLIST(VertexSkin);

#define BONE_FLAG_DEFORM      0b1     // influences the skin (auto weights only consider deforming bones)
#define BONE_FLAG_CONNECTED   0b10    // head is glued to the parent's tail while editing the rest pose
#define BONE_FLAG_INITIALIZED 0b100   // tail/flags were computed or authored (imported bones get them on submission)
#define BONE_FLAG_HIDDEN      0b1000  // not drawn or pickable in the viewport

typedef struct {
    char name[256];
    mat4 inversebind;
    mat4 localbind;
    size_t parent;
    vec3 tail;
    uint32_t flags;
} Bone;

typedef struct {
    Bone bones[MAX_BONES];
    size_t bonecount;
} Skeleton;
DECLARE_ARRLIST(Skeleton);

typedef enum {
    KEY_INTERP_LINEAR = 0,
    KEY_INTERP_STEP,
    KEY_INTERP_SMOOTH,
    KEY_INTERP_COUNT
} KeyInterpolation;

typedef struct {
    float time;
    vec3 value;
    uint32_t interp; // KeyInterpolation
} Vec3Key;
DECLARE_ARRLIST(Vec3Key);

typedef struct {
    float time;
    float value[4]; // quaternion xyzw, using float so 8 byte aligned
    uint32_t interp;
} QuatKey;
DECLARE_ARRLIST(QuatKey);

typedef struct {
    char name[256];
    ARRLIST_Vec3Key positions;
    ARRLIST_QuatKey rotations;
    ARRLIST_Vec3Key scales;
} BoneChannel;
DECLARE_ARRLIST(BoneChannel);

typedef enum {
    ANIMATION_IMPORTED = 0,
    ANIMATION_AUTHORED = 1,
} AnimationMode;

typedef struct {
    char name[256];
    float duration;
    float tps;
    ARRLIST_BoneChannel channels;
    uint32_t mode; // AnimationMode
} Animation;
DECLARE_ARRLIST(Animation);

typedef struct {
    vec3 location;
    float rotation[4]; // quaternion xyzw (plain floats, see QuatKey)
    vec3 scale;
} BonePose;

#define MAX_IK_CONSTRAINTS 32
#define IK_NO_BONE ((uint32_t)-1)

typedef struct {
    uint32_t enabled;
    uint32_t bone;
    uint32_t target;
    uint32_t pole;
    uint32_t chain;
    uint32_t iterations;
    float influence;
    float poleangle;
    uint32_t matchrotation;
} IKConstraint;

typedef struct {
    size_t meshid;
    Skeleton skeleton;
    ARRLIST_Animation animations;
    ARRLIST_DynamicString names;
    size_t current;
    float time;
    BOOL looping;
    BOOL playing;
    BOOL enable;
    BOOL _enable;
    size_t previous;
    float ptime;
    float bweight;
    float bduration;
    BOOL blending;
    BOOL synced;
    BOOL rest;
    BOOL dirty;
    float evaltime;
    size_t evalclip;
    uint32_t posed[MAX_BONES / 32];
    BonePose overrides[MAX_BONES];
    IKConstraint ik[MAX_IK_CONSTRAINTS];
    uint32_t numik;
    mat4 locals[MAX_BONES];
    mat4 globals[MAX_BONES];
} MeshAnimation;
DECLARE_ARRLIST(MeshAnimation);

typedef struct {
    float fps;
    float start;
    float end;
    float frame;
    BOOL playing;
    BOOL looping;
    BOOL autokey;
    float speed;
} AnimationTimeline;

typedef struct {
    size_t style;
    uint32_t iterations;
    float cube_lambda;
    float cube_rho;
    size_t addm;
} ARAPConfig;

typedef struct {
    vec3 position;
    vec3 u;
    vec3 v;
    vec3 w;
    float focal;
    BOOL ortho;
    float orthoscale;
    float width;
    float height;
} ViewProjection;

typedef enum {
    DEBUG_NONE = 0,
    DEBUG_NORMALS = 1,
    DEBUG_BVH = 2,
    DEBUG_BOUNCES = 3,
    DEBUG_SSS_PATH = 4,
    DEBUG_SSS_COST = 5,
    DEBUG_VARIANCE = 6,
    DEBUG_UVS = 7,
    DEBUG_TRANSPORT_VARIANCE = 8
} DebugConfig;

typedef struct {
    float whitepoint;
    float gamma;
    size_t maxbounces;
    size_t maxsssbounces;
    size_t multiplier;
    BOOL normals;
    BOOL direct;
    BOOL grid;
    BOOL async;
    BOOL showdof;
    BOOL directonly;
    BOOL scenelighting;
    BOOL scenelightingonly;
    BOOL scenelightshadows;
    BOOL spectral;
    BOOL screenspace;
    BOOL splatshadows;
    BOOL wireframe;
    BOOL reset;
    BOOL denoise;
    BOOL splatocclusion;
    BOOL gsssenabled;
    BOOL exitsss;
    size_t denoiseiterations;
    float denoisecolor;
    float denoisenormal;
    float denoisedepth;
    DebugConfig debug;
    PipelineFlags flags;
    ARAPConfig arap;
    Vector2 resolution;
} RendererConfig;

typedef struct {
    SimpleCamera core;
    RendererConfig config;
} SceneCamera;
DECLARE_ARRLIST(SceneCamera);

typedef struct {
    alignas(4) float probability;
    alignas(4) uint32_t alias;
    alignas(4) float pmf;
} EmissionAlias;
DECLARE_ARRLIST(EmissionAlias);

typedef struct {
    ManifoldMesh manifold;
    ARRLIST_vec4 vertices;
    ARRLIST_vec4 normals;
    ARRLIST_vec2 uvs;
    ARRLIST_SceneLight lights;
    ARRLIST_DynamicString lightnames;
    ARRLIST_Triangle triangles;
    ARRLIST_GaussianSplat splats;
    ARRLIST_TriangleID emissives;
    ARRLIST_EmissionAlias aliases;
    ARRLIST_SurfaceMaterial materials;
    ARRLIST_DynamicString materialnames;
    ARRLIST_Skeleton skeletons;
    ARRLIST_MeshAnimation animations;
    ARRLIST_VertexSkin skins;
    ARRLIST_mat4 poses;
    HASHMAP_Locks locks;
    HASHMAP_EdgeGlue glue;
    ARRLIST_Edge edges;
    ARAPData arap;
    FluidSimulation fluid;
    ChangeSet changes;
    AxisAlignedBoundingBox bounds;
    ARRLIST_MeshDescriptor meshes;
    ARRLIST_DynamicString meshnames;
    ARRLIST_SceneCamera cameras;
    ARRLIST_DynamicString cameranames;
    ARRLIST_uint32_t gsss;
    ARRLIST_uint32_t textures;
    size_t primarycamera;
    size_t maxprimitives;
    size_t mostprimitives;
    AnimationTimeline timeline;
} Geometry;

#endif

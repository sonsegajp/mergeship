#pragma once

#if defined(ENABLE_DX11) || defined(ENABLE_DX12)

#ifdef __cplusplus
#include "../interpreter.h"
#include <cstdint>
#include <string>
#include "gfx_rendering_api.h"
#include "d3d11.h"
#include "d3dcompiler.h"

namespace Fast {

struct PerFrameCB {
    uint32_t noise_frame;
    float noise_scale;
    uint32_t padding[2]; // constant buffers must be multiples of 16 bytes in size
};

struct PerDrawCB {
    struct Texture {
        uint32_t width;
        uint32_t height;
        uint32_t linear_filtering;
        uint32_t padding;
    } mTextures[SHADER_MAX_TEXTURES];
};

struct PerPrimDepthCB {
    float prim_depth;
    float _pad[3]; // 16-byte CB alignment
};

struct Coord {
    int x, y;
};

struct TextureData {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> resource_view;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_state;
    uint32_t width;
    uint32_t height;
    bool linear_filtering;
};

struct FramebufferDX11 {
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> render_target_view;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth_stencil_view;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> depth_stencil_srv;
    uint32_t texture_id;
    bool has_depth_buffer;
    uint32_t msaa_level;
};

struct ShaderProgramD3D11 {
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex_shader;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel_shader;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> input_layout;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend_state;

    uint64_t shader_id0;
    uint64_t shader_id1;
    uint8_t numInputs;
    uint8_t numFloats;
    bool usedTextures[SHADER_MAX_TEXTURES];
};

class GfxWindowBackendDXGI;

class GfxRenderingAPIDX11 final : public GfxRenderingAPI {
  public:
    GfxRenderingAPIDX11() = default;
    ~GfxRenderingAPIDX11() override;
    GfxRenderingAPIDX11(GfxWindowBackendDXGI* backend);
    const char* GetName() override;
    int GetMaxTextureSize() override;
    GfxClipParameters GetClipParameters() override;
    void UnloadShader(struct ShaderProgram* oldPrg) override;
    void LoadShader(struct ShaderProgram* newPrg) override;
    struct ShaderProgram* CreateAndLoadNewShader(uint64_t shaderId0, uint64_t shaderId1) override;
    struct ShaderProgram* LookupShader(uint64_t shaderId0, uint64_t shaderId1) override;
    void ShaderGetInfo(struct ShaderProgram* prg, uint8_t* numInputs, bool usedTextures[2]) override;
    void ClearShaderCache() override;
    uint32_t NewTexture() override;
    void SelectTexture(int tile, uint32_t textureId) override;
    void UploadTexture(const uint8_t* rgba32Buf, uint32_t width, uint32_t height) override;
    void SetSamplerParameters(int sampler, bool linear_filter, uint32_t cms, uint32_t cmt) override;
    void SetDepthTestAndMask(bool depth_test, bool z_upd) override;
    void SetCurrentPrimDepth(float depth) override;
    void SetZmodeDecal(bool decal) override;
    void SetViewport(int x, int y, int width, int height) override;
    void SetScissor(int x, int y, int width, int height) override;
    void SetUseAlpha(bool useAlpha) override;
    void SetBlendMode(uint32_t mode, const uint8_t constantColor[4]) override;
    void DrawTriangles(float buf_vbo[], size_t buf_vbo_len, size_t buf_vbo_num_tris) override;
    void Init() override;
    void OnResize() override;
    void StartFrame() override;
    void EndFrame() override;
    void FinishRender() override;
    int CreateFramebuffer() override;
    void UpdateFramebufferParameters(int fb_id, uint32_t width, uint32_t height, uint32_t msaa_level,
                                     bool opengl_invertY, bool render_target, bool has_depth_buffer,
                                     bool can_extract_depth) override;
    void StartDrawToFramebuffer(int fbId, float noiseScale) override;
    void CopyFramebuffer(int fbDstId, int fbSrcId, int srcX0, int srcY0, int srcX1, int srcY1, int dstX0, int dstY0,
                         int dstX1, int dstY1) override;
    void ClearFramebuffer(bool color, bool depth) override;
    void ClearColorTransparent() override;
    void SetAlphaCoverage(bool on) override;
    void ReadFramebufferToCPU(int fbId, uint32_t width, uint32_t height, uint16_t* rgba16Buf) override;
    void ResolveMSAAColorBuffer(int fbIdTarger, int fbIdSrc) override;
    std::unordered_map<std::pair<float, float>, uint16_t, hash_pair_ff>
    GetPixelDepth(int fb_id, const std::set<std::pair<float, float>>& coordinates) override;
    void* GetFramebufferTextureId(int fbId) override;
    void SelectTextureFb(int fbId) override;
    void DeleteTexture(uint32_t texId) override;
    void SetTextureFilter(FilteringMode mode) override;
    FilteringMode GetTextureFilter() override;
    void SetSrgbMode() override;
    ImTextureID GetTextureById(int id) override;

    PFN_D3D11_CREATE_DEVICE mDX11CreateDevice;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> mContext;
    Microsoft::WRL::ComPtr<ID3D11Device> mDevice;
    GfxWindowBackendDXGI* mWindowBackend = nullptr;
    D3D_FEATURE_LEVEL mFeatureLevel;

  private:
    void CreateDepthStencilObjects(uint32_t width, uint32_t height, uint32_t msaa_count, ID3D11DepthStencilView** view,
                                   ID3D11ShaderResourceView** srv);

    HMODULE mDX11Module;

    HMODULE mCompilerModule;
    pD3DCompile mD3dCompile;

    uint32_t mMsaaNumQualityLevels[D3D11_MAX_MULTISAMPLE_SAMPLE_COUNT];

    Microsoft::WRL::ComPtr<ID3D11RasterizerState> mRasterizerState;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> mDepthStencilState;
    Microsoft::WRL::ComPtr<ID3D11Buffer> mVertexBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> mPerFrameCb;
    Microsoft::WRL::ComPtr<ID3D11Buffer> mPerDrawCb;
    Microsoft::WRL::ComPtr<ID3D11Buffer> mPerPrimDepthCb;
    Microsoft::WRL::ComPtr<ID3D11Buffer> mCoordBuffer;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> mCoordBufferSrv;
    Microsoft::WRL::ComPtr<ID3D11Buffer> mDepthValueOutputBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> mDepthValueOutputBufferCopy;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> mDepthValueOutputUav;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> mComputeShader;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> mComputeShaderMsaa;
    Microsoft::WRL::ComPtr<ID3DBlob> mComputeShaderMsaaBlob;
    size_t mCoordBufferSize;

#if DEBUG_D3D
    Microsoft::WRL::ComPtr<ID3D11Debug> debug;
#endif

    PerFrameCB mPerFrameCbData;
    PerDrawCB mPerDrawCbData;
    PerPrimDepthCB mPerPrimDepthCbData;

    std::map<std::pair<uint64_t, uint64_t>, struct ShaderProgramD3D11> mShaderProgramPool;

    std::vector<struct TextureData> mTextures;
    int mCurrentTile;
    uint32_t mCurrentTextureIds[SHADER_MAX_TEXTURES] = {};

    std::vector<FramebufferDX11> mFrameBuffers;

    // Current state

    struct ShaderProgramD3D11* mShaderProgram;

    int32_t mRenderTargetHeight;
    int mCurrentFramebuffer;
    FilteringMode mCurrentFilterMode = FILTER_NONE;

    // Previous states (to prevent setting states needlessly)

    struct ShaderProgramD3D11* mLastShaderProgram = nullptr;
    uint32_t mLastVertexBufferStride = 0;
    Microsoft::WRL::ComPtr<ID3D11BlendState> mLastBlendState = nullptr;
    // MergeShip2: G_SETBLENDMODE_EX. One blend state per mode; 0 = the shader program's own.
    uint32_t mCurrentBlendMode = 0;
    float mCurrentBlendFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float mLastBlendFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    std::map<uint32_t, Microsoft::WRL::ComPtr<ID3D11BlendState>> mBlendModeStates;
    bool mAlphaCoverage = false; // (MergeShip2, G_REGS_EX 14)
    Microsoft::WRL::ComPtr<ID3D11BlendState> mCoverageBlend;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> mLastResourceViews[SHADER_MAX_TEXTURES] = { nullptr, nullptr };
    Microsoft::WRL::ComPtr<ID3D11SamplerState> mLastSamplerStates[SHADER_MAX_TEXTURES] = { nullptr, nullptr };

    D3D_PRIMITIVE_TOPOLOGY mLastPrimitaveTopology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;

    // Cached staging texture for ReadFramebufferToCPU — avoids CreateTexture2D/Release per frame
    Microsoft::WRL::ComPtr<ID3D11Texture2D> mReadbackStaging;
    uint32_t mReadbackStagingW = 0;
    uint32_t mReadbackStagingH = 0;

    // MergeShip2 real-time shadows (appended): one pass over the whole framebuffer, made when first asked for.
  public:
    void ApplyShadows(int shadowFb, const float cameraInverse[4][4], const float light[4][4], const float lightDir[3],
                      const float params[124], const int viewport[4]) override;

  private:
    Microsoft::WRL::ComPtr<ID3D11VertexShader> mShadowVs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> mShadowPs[2]; // the framebuffer's depth plain, and multisampled
    Microsoft::WRL::ComPtr<ID3D11Buffer> mShadowCb;
    Microsoft::WRL::ComPtr<ID3D11BlendState> mShadowBlend;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> mShadowDepthOff;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> mShadowRaster;
    bool mShadowFailed = false;

  public:
    bool StartShadowMap(int size, bool clip) override;

  private:
    Microsoft::WRL::ComPtr<ID3D11Texture2D> mShadowMap; // depth alone, 16 bits a texel
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> mShadowMapDsv;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> mShadowMapSrv;
    int mShadowMapSize = 0;
    int mShadowMapIdle = 0; // frames since it was last drawn into
    bool mShadowMapDrawing = false; // between StartShadowMap and the next StartDrawToFramebuffer
    bool mShadowMapClip = false;    // (while drawing it) the near side cuts
    Microsoft::WRL::ComPtr<ID3D11SamplerState> mShadowSampler; // the map read as "is this depth in the light?"
    // (with lamps about, the pass writes the finished colour from a copy of the picture: ApplyShadows)
    Microsoft::WRL::ComPtr<ID3D11PixelShader> mShadowReadPs[2];
    Microsoft::WRL::ComPtr<ID3D11BlendState> mShadowPlain; // no blending: the colour as the shader gives it
    // A copy of the framebuffer in use, one sample a pixel, for a pass that reads the picture it writes.
    bool CopyScene();
    Microsoft::WRL::ComPtr<ID3D11Texture2D> mSceneCopy;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> mSceneCopySrv;
    uint32_t mSceneCopyWidth = 0;
    uint32_t mSceneCopyHeight = 0;
    uint32_t mSceneCopyFormat = 0;
    int mSceneCopyIdle = 0; // frames since it was last asked for
    bool mSceneCopyFailed = false;

    // MergeShip2 water (appended; not a GfxRenderingAPI function: interpreter.cpp reaches it through
    // MergeShipApplyWater in gfx_direct3d11.cpp). One pass over the framebuffer where the world's opaque surfaces are
    // drawn and nothing else yet: where a view ray meets one of the game's water surfaces before what is drawn
    // there, the water is drawn -- the bed seen through it, bent by ripples and deepening in colour, the world and
    // the sky reflected in it, foam along its shores and the sun's glint.
  public:
    bool ApplyWater(const float camera[4][4], const float cameraInverse[4][4], const float* params,
                    const int viewport[4]); // false: nothing was drawn

  private:
    Microsoft::WRL::ComPtr<ID3D11VertexShader> mWaterVs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> mWaterPs[2]; // the framebuffer's depth plain, and multisampled
    Microsoft::WRL::ComPtr<ID3D11Buffer> mWaterCb;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> mWaterSampler;
    Microsoft::WRL::ComPtr<ID3D11BlendState> mWaterBlend; // the colour as given, the framebuffer's alpha left
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> mWaterDepthOff;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> mWaterRaster;
    bool mWaterFailed = false;

    // MergeShip2 weather and particles (appended; reached as the water is, through MergeShipApplyParticles): rain,
    // falling leaves, motes in the light, fireflies, embers, snow, drawn about the eye where the world is finished
    // and before the picture's look.
  public:
    void ApplyParticles(const float camera[4][4], const float cameraInverse[4][4], const float* params,
                        const int viewport[4]);

  private:
    Microsoft::WRL::ComPtr<ID3D11VertexShader> mParticleVs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> mParticlePs[2]; // the framebuffer's depth plain, and multisampled
    Microsoft::WRL::ComPtr<ID3D11Buffer> mParticleCb;
    Microsoft::WRL::ComPtr<ID3D11BlendState> mParticleBlend[2]; // laid over by alpha; added (what glows)
    bool mParticleFailed = false;

    // MergeShip2, the finished picture's glow and look (appended): gfx_rendering_api.h, ApplyPost.
  public:
    void ApplyPost(const float cameraInverse[4][4], const float params[48], const int viewport[4]) override;

  private:
    struct PostTarget {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        uint32_t width = 0;
        uint32_t height = 0;
    };
    Microsoft::WRL::ComPtr<ID3D11VertexShader> mPostVs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> mPostPs[3];      // a half, the bright parts, growing
    Microsoft::WRL::ComPtr<ID3D11PixelShader> mPostFinalPs[2]; // the framebuffer's depth plain, and multisampled
    Microsoft::WRL::ComPtr<ID3D11Buffer> mPostCb;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> mPostSampler;
    Microsoft::WRL::ComPtr<ID3D11BlendState> mPostPlain; // the colour as the shader gives it
    Microsoft::WRL::ComPtr<ID3D11BlendState> mPostAdd;   // added to what is there
    Microsoft::WRL::ComPtr<ID3D11BlendState> mPostKeepAlpha; // the colour as given, the framebuffer's alpha left
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> mPostDepthOff;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> mPostRaster;
    PostTarget mPostSoft[3]; // the picture at a half, a quarter and an eighth of its size
    PostTarget mPostGlow[5]; // what glows, from a quarter of the picture's size down to a 64th
    uint32_t mPostWidth = 0;
    uint32_t mPostHeight = 0;
    uint32_t mPostFormat = 0;
    int mPostIdle = 0; // frames since it was last run
    bool mPostFailed = false;
};

std::string gfx_direct3d_common_build_shader(size_t& numFloats, const CCFeatures& cc_features,
                                             bool include_root_signature, bool three_point_filtering, bool use_srgb);
} // namespace Fast
#endif
#endif

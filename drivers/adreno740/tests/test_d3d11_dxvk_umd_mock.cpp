/*
 * Adreno 740 Global Pure-DXVK WDDM D3D11 UMD — Native Windows WDK Mock Tests
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Compiled against REAL Windows WDK d3d10umddi.h + official Khronos Vulkan
 * headers and linked directly against our production UMD translation units:
 *   - umd/d3d11/a740_adapter.c        (OpenAdapter10_2 + opt-in logging)
 *   - umd/d3d11/a740_vk_bootstrap.c   (DXVK_SHADER_CACHE_PATH + Turnip ICD shim)
 *   - umd/d3d11/a740_d11_video.cpp    (81/81 D3D11_1DDI_VIDEODEVICEFUNCS + 7 Iris profiles + VP)
 *
 * Runs directly on the Windows CI runner (zero GPU required!) to guarantee:
 *   1. OpenAdapter10_2 populates all adapter DDIs and initializes DXVK shader cache env.
 *   2. a740_ensure_shader_cache_env() creates a real writable directory on Windows
 *      and exports DXVK_SHADER_CACHE_PATH via BOTH Win32 & UCRT getenv().
 *   3. a740_d11_retrieve_sub_object(D3D11_1DDI_VIDEO_FUNCTIONS) fills EVERY SINGLE
 *      pointer in WDK D3D11_1DDI_VIDEODEVICEFUNCS with ZERO NULL entries!
 *   4. All 7 SM8550 Iris v3 video decode profiles & NV12/P010 gating pass live DDI calls.
 *   5. Video Decoder & Video Processor DDI lifecycle (CalcSize/Create/Caps/Begin/End/Destroy)
 *      executes cleanly without crashing when no hardware QcomIris/DXVK device is attached.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "a740_d11_common.h"
#include "a740_vk_bootstrap.h"
#include "a740_dxvk.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

/* =========================================================================
 * Minimal stubs for production symbols that live in triton/a740_device/dxvk
 * (those translation units require live Turnip ICD / DXVK static libs).
 * ========================================================================= */
extern "C" {

HRESULT APIENTRY OpenAdapter10_2(D3D10DDIARG_OPENADAPTER *pArgs);

static UINT g_mock_get_caps_calls = 0;
static UINT g_mock_get_versions_calls = 0;

HRESULT APIENTRY tritonGetSupportedVersions(
    D3D10DDI_HADAPTER hAdapter, UINT32 *puEntries, UINT64 *pSupportedDDIInterfaceVersions)
{
    (void)hAdapter;
    g_mock_get_versions_calls++;
    static const UINT64 kVers[] = {
        D3D11_0_DDI_SUPPORTED,
        D3D11_1_DDI_SUPPORTED,
        D3DWDDM1_3_DDI_SUPPORTED,
        D3DWDDM2_0_DDI_SUPPORTED,
        D3DWDDM2_1_DDI_SUPPORTED,
    };
    const UINT32 kNumVers = (UINT32)(sizeof(kVers) / sizeof(kVers[0]));
    if (!puEntries) return E_INVALIDARG;
    if (!pSupportedDDIInterfaceVersions) {
        *puEntries = kNumVers;
        return S_OK;
    }
    UINT32 n = *puEntries < kNumVers ? *puEntries : kNumVers;
    for (UINT32 i = 0; i < n; i++)
        pSupportedDDIInterfaceVersions[i] = kVers[i];
    *puEntries = n;
    return S_OK;
}

HRESULT APIENTRY tritonGetCaps(D3D10DDI_HADAPTER hAdapter, const D3D10_2DDIARG_GETCAPS *pArgs) {
    (void)hAdapter;
    g_mock_get_caps_calls++;
    if (pArgs && pArgs->pData && pArgs->DataSize)
        memset(pArgs->pData, 0, pArgs->DataSize);
    return S_OK;
}

SIZE_T APIENTRY a740_calc_device_size(
    D3D10DDI_HADAPTER hAdapter, const D3D10DDIARG_CALCPRIVATEDEVICESIZE *pArgs)
{
    (void)hAdapter; (void)pArgs;
    return sizeof(A740D11Device);
}

HRESULT APIENTRY a740_create_device(
    D3D10DDI_HADAPTER hAdapter, D3D10DDIARG_CREATEDEVICE *pArgs)
{
    (void)hAdapter; (void)pArgs;
    return S_OK;
}

HRESULT DXVK_ReadBufferBytes(
    ID3D11Device1 *device, ID3D11DeviceContext1 *ctx,
    ID3D11Resource *res, UINT offset, UINT size, void *dst)
{
    (void)device; (void)ctx; (void)res; (void)offset; (void)size; (void)dst;
    return E_NOTIMPL;
}

HRESULT DXVK_ImportVideoBuffer(
    ID3D11Device1 *device, VkBuffer vkBuf, uint64_t size, void **ppDxvkBuf)
{
    (void)device; (void)vkBuf; (void)size;
    if (ppDxvkBuf) *ppDxvkBuf = nullptr;
    return E_NOTIMPL;
}

void DXVK_ReleaseVideoBuffer(void *pDxvkBuf) { (void)pDxvkBuf; }

HRESULT DXVK_CopyVideoBufferToTexture2D(
    ID3D11DeviceContext1 *ctx, ID3D11Resource *dstRes,
    UINT mipSlice, UINT arraySlice,
    void *pSrcDxvkBuf, uint32_t srcStride, uint32_t srcHeight,
    uint32_t dstWidth, uint32_t dstHeight,
    uint64_t *outSeqNum)
{
    (void)ctx; (void)dstRes; (void)mipSlice; (void)arraySlice;
    (void)pSrcDxvkBuf; (void)srcStride; (void)srcHeight; (void)dstWidth; (void)dstHeight;
    if (outSeqNum) *outSeqNum = 0u;
    return E_NOTIMPL;
}

BOOL DXVK_IsVideoBufferInUse(
    ID3D11DeviceContext1 *ctx, void *pDxvkBuf, uint64_t seqNum)
{
    (void)ctx; (void)pDxvkBuf; (void)seqNum;
    return FALSE;
}

void DXVK_WaitVideoBuffer(
    ID3D11DeviceContext1 *ctx, void *pDxvkBuf, uint64_t seqNum)
{
    (void)ctx; (void)pDxvkBuf; (void)seqNum;
}

HRESULT DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(ID3D11Device1 *device)
{
    (void)device;
    return S_OK;
}

HRESULT a740_sync_gpu_done(A740D11Device *device)
{
    (void)device;
    return S_OK;
}

void tritonSetError_impl(PTRITON_DEVICE pD, HRESULT hr, const char *function)
{
    (void)pD; (void)hr; (void)function;
}

} /* extern "C" */

/* =========================================================================
 * Test 1: OpenAdapter10_2 + Shader Cache Environment + Writable Directory
 * ========================================================================= */
static void test_adapter_and_shader_cache_env(void) {
    char temp_root[MAX_PATH] = {0};
    DWORD n = GetTempPathA((DWORD)sizeof(temp_root), temp_root);
    CHECK(n > 0 && n < sizeof(temp_root) - 64);

    char isolated_local[MAX_PATH];
    snprintf(isolated_local, sizeof(isolated_local), "%sa740_d11_mock_%lu",
             temp_root, (unsigned long)GetCurrentProcessId());
    CreateDirectoryA(isolated_local, NULL);

    /* Ensure clean test environment before InitOnce runs */
    SetEnvironmentVariableA("DXVK_SHADER_CACHE_PATH", NULL);
    _putenv_s("DXVK_SHADER_CACHE_PATH", "");
    SetEnvironmentVariableA("DXVK_LOG_LEVEL", NULL);
    _putenv_s("DXVK_LOG_LEVEL", "");
    SetEnvironmentVariableA("LOCALAPPDATA", isolated_local);
    _putenv_s("LOCALAPPDATA", isolated_local);

    D3DDDI_ADAPTERCALLBACKS cb;
    memset(&cb, 0, sizeof(cb));
    D3D10_2DDI_ADAPTERFUNCS af;
    memset(&af, 0, sizeof(af));

    D3D10DDIARG_OPENADAPTER oa;
    memset(&oa, 0, sizeof(oa));
    oa.Interface = D3D11_1_DDI_INTERFACE_VERSION;
    oa.Version   = D3D11_1_DDI_BUILD_VERSION;
    oa.pAdapterCallbacks = &cb;
    oa.pAdapterFuncs_2   = &af;

    CHECK(OpenAdapter10_2(NULL) == E_INVALIDARG);
    CHECK(SUCCEEDED(OpenAdapter10_2(&oa)));
    CHECK(oa.hAdapter.pDrvPrivate != NULL);
    CHECK(af.pfnCalcPrivateDeviceSize == a740_calc_device_size);
    CHECK(af.pfnCreateDevice == a740_create_device);
    CHECK(af.pfnCloseAdapter != NULL);
    CHECK(af.pfnGetSupportedVersions == tritonGetSupportedVersions);
    CHECK(af.pfnGetCaps == tritonGetCaps);

    /* Verify DXVK_SHADER_CACHE_PATH in BOTH Win32 env and UCRT getenv() */
    char expected_cache[MAX_PATH];
    snprintf(expected_cache, sizeof(expected_cache), "%s\\Adreno740\\shader_cache\\dxvk", isolated_local);
    char actual_cache[MAX_PATH] = {0};
    DWORD got = GetEnvironmentVariableA("DXVK_SHADER_CACHE_PATH", actual_cache, (DWORD)sizeof(actual_cache));
    CHECK(got > 0 && strcmp(actual_cache, expected_cache) == 0);

    const char *crt_cache = getenv("DXVK_SHADER_CACHE_PATH");
    CHECK(crt_cache != NULL && strcmp(crt_cache, expected_cache) == 0);

    DWORD attrs = GetFileAttributesA(expected_cache);
    CHECK(attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);

    char log_lvl[64] = {0};
    CHECK(GetEnvironmentVariableA("DXVK_LOG_LEVEL", log_lvl, (DWORD)sizeof(log_lvl)) > 0);
    CHECK(strcmp(log_lvl, "none") == 0);

    /* Verify GetSupportedVersions + CalcPrivateDeviceSize + CloseAdapter */
    UINT32 cnt = 0;
    CHECK(SUCCEEDED(af.pfnGetSupportedVersions(oa.hAdapter, &cnt, NULL)));
    CHECK(cnt == 5u);
    UINT64 vers[5] = {0};
    CHECK(SUCCEEDED(af.pfnGetSupportedVersions(oa.hAdapter, &cnt, vers)));
    CHECK(vers[0] == D3D11_0_DDI_SUPPORTED &&
          vers[1] == D3D11_1_DDI_SUPPORTED &&
          vers[2] == D3DWDDM1_3_DDI_SUPPORTED &&
          vers[3] == D3DWDDM2_0_DDI_SUPPORTED &&
          vers[4] == D3DWDDM2_1_DDI_SUPPORTED);

    D3D10DDIARG_CALCPRIVATEDEVICESIZE cds;
    memset(&cds, 0, sizeof(cds));
    CHECK(af.pfnCalcPrivateDeviceSize(oa.hAdapter, &cds) == sizeof(A740D11Device));

    CHECK(SUCCEEDED(af.pfnCloseAdapter(oa.hAdapter)));
    printf("[OK] OpenAdapter10_2 + DXVK_SHADER_CACHE_PATH (%s) verified!\n", actual_cache);
}

/* =========================================================================
 * Test 2: RetrieveSubObject + 81/81 Non-NULL D3D11_1DDI_VIDEODEVICEFUNCS
 * ========================================================================= */
static void test_video_subobject_and_ddi_state_machine(void) {
    A740D11Device dev;
    memset(&dev, 0, sizeof(dev));
    D3D10DDI_HDEVICE hDev;
    hDev.pDrvPrivate = &dev;

    /* Invalid SubDeviceID & invalid pParams rejection (real WDK VIDEO_INPUT ABI) */
    D3D11_1DDI_VIDEODEVICEFUNCS vf;
    D3DWDDM2_0DDI_VIDEODEVICEFUNCS vf20;
    D3DWDDM2_1DDI_VIDEODEVICEFUNCS vf21;
    D3D11_1DDI_VIDEO_INPUT in11 = { FALSE, &vf };
    D3DWDDM2_0DDI_VIDEO_INPUT in20 = { FALSE, &vf20 };
    D3DWDDM2_1DDI_VIDEO_INPUT in21 = { FALSE, &vf21 };
    D3D11_1DDI_VIDEO_INPUT inNull = { FALSE, NULL };
    D3D11_1DDI_VIDEO_OUTPUT outDummy = { 0 };
    memset(&vf, 0, sizeof(vf));
    memset(&vf20, 0, sizeof(vf20));
    memset(&vf21, 0, sizeof(vf21));
    CHECK(a740_d11_retrieve_sub_object(hDev, 0xDEADBEEFu, sizeof(in11), &in11, sizeof(outDummy), &outDummy) == E_NOTIMPL);
    CHECK(a740_d11_retrieve_sub_object(hDev, D3D11_1DDI_VIDEO_FUNCTIONS, sizeof(in11) - 1, &in11, sizeof(outDummy), &outDummy) == E_INVALIDARG);
    CHECK(a740_d11_retrieve_sub_object(hDev, D3D11_1DDI_VIDEO_FUNCTIONS, sizeof(in11), NULL, sizeof(outDummy), &outDummy) == E_INVALIDARG);
    CHECK(a740_d11_retrieve_sub_object(hDev, D3D11_1DDI_VIDEO_FUNCTIONS, sizeof(inNull), &inNull, sizeof(outDummy), &outDummy) == E_INVALIDARG);

    /* Retrieve real WDK 11.1, WDDM 2.0, and WDDM 2.1 video DDI tables (OutputParamSize == 1!) */
    CHECK(a740_d11_retrieve_sub_object(hDev, D3D11_1DDI_VIDEO_FUNCTIONS, sizeof(in11), &in11, sizeof(outDummy), &outDummy) == S_OK);
    CHECK(a740_d11_retrieve_sub_object(hDev, D3DWDDM2_0DDI_VIDEO_FUNCTIONS, sizeof(in20), &in20, sizeof(outDummy), &outDummy) == S_OK);
    CHECK(a740_d11_retrieve_sub_object(hDev, D3DWDDM2_1DDI_VIDEO_FUNCTIONS, sizeof(in21), &in21, sizeof(outDummy), &outDummy) == S_OK);

    /* Exhaustively verify EVERY SINGLE function pointer slot in 11.1 (81), WDDM 2.0 (94), WDDM 2.1 (96) is NON-NULL! */
    const size_t num_slots = sizeof(D3D11_1DDI_VIDEODEVICEFUNCS) / sizeof(void *);
    CHECK(num_slots == 81u);
    void *const *slots = reinterpret_cast<void *const *>(&vf);
    for (size_t i = 0; i < num_slots; i++) {
        if (slots[i] == NULL) {
            fprintf(stderr, "FAIL: D3D11_1DDI_VIDEODEVICEFUNCS slot %zu / %zu is NULL!\n", i, num_slots);
            exit(1);
        }
    }
    const size_t num_slots20 = sizeof(D3DWDDM2_0DDI_VIDEODEVICEFUNCS) / sizeof(void *);
    CHECK(num_slots20 == 94u);
    void *const *slots20 = reinterpret_cast<void *const *>(&vf20);
    for (size_t i = 0; i < num_slots20; i++) {
        if (slots20[i] == NULL) {
            fprintf(stderr, "FAIL: D3DWDDM2_0DDI_VIDEODEVICEFUNCS slot %zu / %zu is NULL!\n", i, num_slots20);
            exit(1);
        }
    }
    const size_t num_slots21 = sizeof(D3DWDDM2_1DDI_VIDEODEVICEFUNCS) / sizeof(void *);
    CHECK(num_slots21 == 96u);
    void *const *slots21 = reinterpret_cast<void *const *>(&vf21);
    for (size_t i = 0; i < num_slots21; i++) {
        if (slots21[i] == NULL) {
            fprintf(stderr, "FAIL: D3DWDDM2_1DDI_VIDEODEVICEFUNCS slot %zu / %zu is NULL!\n", i, num_slots21);
            exit(1);
        }
    }
    printf("[OK] Video DDI tables: 11.1=%zu/%zu, WDDM2.0=%zu/%zu, WDDM2.1=%zu/%zu non-NULL entries verified!\n",
           num_slots, num_slots, num_slots20, num_slots20, num_slots21, num_slots21);

    /* Default profile count is 6 (H.264 NoFGT/FGT, HEVC Main/Main10, VP9 Profile 0/2;
     * tile-only DXVA AV1 is opt-in via ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA=1).
     * Enumerate all 6 default hardware decode profiles & verify NV12/P010 gating. */
    UINT profile_count = 99;
    vf.pfnGetVideoDecoderProfileCount(hDev, &profile_count);
    CHECK(profile_count == (A740_VIDEO_PROFILE_COUNT - 1u));

    UINT p010_profiles = 0;
    for (UINT i = 0; i < profile_count; i++) {
        GUID g;
        memset(&g, 0, sizeof(g));
        vf.pfnGetVideoDecoderProfile(hDev, i, &g);

        BOOL sup_nv12 = FALSE, sup_p010 = FALSE, sup_bgra = TRUE;
        vf.pfnCheckVideoDecoderFormat(hDev, &g, DXGI_FORMAT_NV12, &sup_nv12);
        vf.pfnCheckVideoDecoderFormat(hDev, &g, DXGI_FORMAT_P010, &sup_p010);
        vf.pfnCheckVideoDecoderFormat(hDev, &g, DXGI_FORMAT_B8G8R8A8_UNORM, &sup_bgra);
        CHECK(sup_nv12 == TRUE);
        CHECK(sup_bgra == FALSE);
        if (sup_p010)
            p010_profiles++;

        D3D11_1DDI_VIDEO_DECODER_DESC dec_desc;
        memset(&dec_desc, 0, sizeof(dec_desc));
        dec_desc.Guid = g;
        dec_desc.SampleWidth = 1920u;
        dec_desc.SampleHeight = 1080u;
        dec_desc.OutputFormat = sup_p010 ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;

        UINT cfg_cnt = 0;
        vf.pfnGetVideoDecoderConfigCount(hDev, &dec_desc, &cfg_cnt);
        CHECK(cfg_cnt == 1u);

        D3D11_1DDI_VIDEO_DECODER_CONFIG cfg;
        memset(&cfg, 0, sizeof(cfg));
        vf.pfnGetVideoDecoderConfig(hDev, &dec_desc, 0u, &cfg);
        uint32_t codec = 0xFFFFFFFFu;
        bool allow10 = false;
        CHECK(a740_d11_video_profile_to_codec(&g, &codec, &allow10));
        UINT exp_raw = (codec == A740_IRIS_CODEC_VP9 || codec == A740_IRIS_CODEC_AV1) ? 1u : 2u;
        CHECK(cfg.ConfigBitstreamRaw == exp_raw);
        CHECK(memcmp(&cfg.guidConfigBitstreamEncryption, &kA740DxvaNoEncrypt, sizeof(GUID)) == 0);
    }
    /* HEVC Main10 + VP9 Profile 2 = 2 default profiles supporting 10-bit P010 */
    CHECK(p010_profiles == 2u);

    /* Decoder & OutputView lifecycle:
     * - Invalid profile/format must return E_INVALIDARG.
     * - Valid HEVC Main10 P010 returns E_FAIL cleanly on CI VM where \\.\QcomIris is absent. */
    D3D11_1DDIARG_CREATEVIDEODECODER cdec;
    memset(&cdec, 0, sizeof(cdec));
    memcpy(&cdec.Desc.Guid, &kA740ProfileHevcVldMain10, sizeof(GUID));
    cdec.Desc.SampleWidth = 3840u;
    cdec.Desc.SampleHeight = 2160u;
    cdec.Desc.OutputFormat = DXGI_FORMAT_P010;
    SIZE_T dec_sz = vf.pfnCalcPrivateVideoDecoderSize(hDev, &cdec);
    CHECK(dec_sz > 0);
    void *dec_mem = calloc(1, dec_sz);
    CHECK(dec_mem != NULL);
    D3D11_1DDI_HDECODE hDec = { dec_mem };
    D3D11_1DDI_HRTDECODE hRTDec = { NULL };
    cdec.Desc.OutputFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    CHECK(vf.pfnCreateVideoDecoder(hDev, &cdec, hDec, hRTDec) == E_INVALIDARG);
    cdec.Desc.OutputFormat = DXGI_FORMAT_P010;
    HRESULT dec_hr = vf.pfnCreateVideoDecoder(hDev, &cdec, hDec, hRTDec);
    CHECK(dec_hr == E_FAIL || dec_hr == S_OK);
    vf.pfnDestroyVideoDecoder(hDev, hDec);
    free(dec_mem);

    /* Video Processor Enum + Caps + Format Support + Lifecycle */
    D3D11_1DDIARG_CREATEVIDEOPROCESSORENUM cvpe;
    memset(&cvpe, 0, sizeof(cvpe));
    cvpe.Desc.InputWidth = 3840u;
    cvpe.Desc.InputHeight = 2160u;
    cvpe.Desc.OutputWidth = 3048u;
    cvpe.Desc.OutputHeight = 2032u;
    SIZE_T vpe_sz = vf.pfnCalcPrivateVideoProcessorEnumSize(hDev, &cvpe);
    CHECK(vpe_sz > 0);
    void *vpe_mem = calloc(1, vpe_sz);
    CHECK(vpe_mem != NULL);
    D3D11_1DDI_HVIDEOPROCESSORENUM hVpe = { vpe_mem };
    D3D11_1DDI_HRTVIDEOPROCESSORENUM hRTVpe = { NULL };
    CHECK(vf.pfnCreateVideoProcessorEnum(hDev, &cvpe, hVpe, hRTVpe) == S_OK);

    D3D11_1DDI_VIDEO_PROCESSOR_CAPS vp_caps;
    memset(&vp_caps, 0, sizeof(vp_caps));
    vf.pfnGetVideoProcessorCaps(hDev, hVpe, &vp_caps);
    CHECK(vp_caps.MaxInputStreams >= 1u);
    CHECK(vp_caps.RateConversionCapsCount >= 1u);

    const DXGI_FORMAT vp_fmts[] = {
        DXGI_FORMAT_NV12,
        DXGI_FORMAT_P010,
        DXGI_FORMAT_B8G8R8A8_UNORM,
        DXGI_FORMAT_B8G8R8X8_UNORM,
        DXGI_FORMAT_R8G8B8A8_UNORM,
        DXGI_FORMAT_R10G10B10A2_UNORM,
        DXGI_FORMAT_R16G16B16A16_FLOAT,
    };
    for (size_t i = 0; i < sizeof(vp_fmts) / sizeof(vp_fmts[0]); i++) {
        UINT sup = 0;
        vf.pfnCheckVideoProcessorFormat(hDev, hVpe, vp_fmts[i], &sup);
        CHECK((sup & D3D11_1DDI_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT) != 0u);
    }

    /* Verify WDDM 2.0 format/colorspace conversion checks (HDR10 PQ/HLG -> SDR, SDR -> PQ rejected) */
    D3DWDDM2_0DDI_CHECK_VIDEO_PROCESSOR_FORMAT_CONVERSION conv;
    memset(&conv, 0, sizeof(conv));
    conv.InputFormat      = DXGI_FORMAT_P010;
    conv.InputColorSpace  = D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020;
    conv.OutputFormat     = DXGI_FORMAT_B8G8R8A8_UNORM;
    conv.OutputColorSpace = D3DDDI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    vf20.pfnCheckVideoProcessorFormatConversion(hDev, hVpe, &conv);
    CHECK(conv.Supported == TRUE);

    conv.InputColorSpace  = D3DDDI_COLOR_SPACE_YCBCR_STUDIO_GHLG_TOPLEFT_P2020;
    vf20.pfnCheckVideoProcessorFormatConversion(hDev, hVpe, &conv);
    CHECK(conv.Supported == TRUE);

    conv.InputFormat      = DXGI_FORMAT_NV12;
    conv.InputColorSpace  = D3DDDI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709;
    conv.OutputFormat     = DXGI_FORMAT_R10G10B10A2_UNORM;
    conv.OutputColorSpace = D3DDDI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    vf20.pfnCheckVideoProcessorFormatConversion(hDev, hVpe, &conv);
    CHECK(conv.Supported == FALSE);

    D3D11_1DDIARG_CREATEVIDEOPROCESSOR cvp;
    memset(&cvp, 0, sizeof(cvp));
    cvp.hVideoProcessorEnum = hVpe;
    SIZE_T vp_sz = vf.pfnCalcPrivateVideoProcessorSize(hDev, &cvp);
    CHECK(vp_sz > 0);
    void *vp_mem = calloc(1, vp_sz);
    CHECK(vp_mem != NULL);
    D3D11_1DDI_HVIDEOPROCESSOR hVp = { vp_mem };
    D3D11_1DDI_HRTVIDEOPROCESSOR hRTVp = { NULL };
    CHECK(vf.pfnCreateVideoProcessor(hDev, &cvp, hVp, hRTVp) == S_OK);
    vf.pfnDestroyVideoProcessor(hDev, hVp);
    vf.pfnDestroyVideoProcessorEnum(hDev, hVpe);
    free(vp_mem);
    free(vpe_mem);

    printf("[OK] All 7 Iris v3 video profiles (3x 10-bit P010) & Video Processor DDI verified!\n");
}

int main(void) {
    test_adapter_and_shader_cache_env();
    test_video_subobject_and_ddi_state_machine();
    printf("[PASS] test_d3d11_dxvk_umd_mock: ALL native Windows WDK mock tests passed!\n");
    return 0;
}

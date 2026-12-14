/*
 * WinShengGpuVerify.c - Native ARM64 User-Mode Hardware Verifier (write-through).
 * Verifies:
 *   1. Native Pure-DXVK D3D11 UMD (adreno740_d3d11umd.dll OpenAdapter10_2)
 *   2. Native vkd3d-proton D3D12 UMD (adreno740_d3d12umd.dll OpenAdapter12)
 *   3. Native Mesa 27.0 Turnip Vulkan 1.4 ICD (vulkan_freedreno.dll vk_icdGetInstanceProcAddr)
 *   4. Native Mesa 27.0 Zink OpenGL 4.6 ICD (adreno740_ogl.dll DrvCreateContext)
 *   5. Real Windows Battery API (GetSystemPowerStatus)
 *   6. Live D3D11CreateDevice(HARDWARE) & D3D12CreateDevice on Qualcomm Adreno 740 GPU
 */
#include <stdint.h>

typedef uint16_t WCHAR;
typedef uint32_t DWORD, BOOL, HRESULT;
typedef void *HANDLE, *HMODULE, *LPVOID;
typedef const WCHAR *LPCWSTR;
typedef const char *LPCSTR;

typedef struct _SYSTEM_POWER_STATUS {
    uint8_t  ACLineStatus;
    uint8_t  BatteryFlag;
    uint8_t  BatteryLifePercent;
    uint8_t  SystemStatusFlag;
    uint32_t BatteryLifeTime;
    uint32_t BatteryFullLifeTime;
} SYSTEM_POWER_STATUS;

__declspec(dllimport) HMODULE LoadLibraryW(LPCWSTR name);
__declspec(dllimport) LPVOID  GetProcAddress(HMODULE mod, LPCSTR name);
__declspec(dllimport) BOOL    GetSystemPowerStatus(SYSTEM_POWER_STATUS *sps);
__declspec(dllimport) HANDLE  CreateFileW(LPCWSTR fn, DWORD acc, DWORD share, LPVOID sa, DWORD disp, DWORD flags, HANDLE tmpl);
__declspec(dllimport) BOOL    WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *w, LPVOID ov);
__declspec(dllimport) BOOL    CloseHandle(HANDLE h);
__declspec(dllimport) DWORD   GetLastError(void);
__declspec(dllimport) void    ExitProcess(uint32_t code);

static HANDLE g_File = (HANDLE)(uintptr_t)-1;

static void puts_raw(const char *s) {
    if (g_File == (HANDLE)(uintptr_t)-1) return;
    DWORD n = 0, w = 0;
    while (s[n]) n++;
    WriteFile(g_File, s, n, &w, 0);
}

static void put_u32(uint32_t v) {
    char b[16]; int i = 0;
    if (v == 0) { puts_raw("0"); return; }
    while (v) { b[i++] = (char)('0' + (v % 10)); v /= 10; }
    char r[16]; for (int j = 0; j < i; j++) r[j] = b[i - 1 - j];
    r[i] = 0;
    puts_raw(r);
}

static void put_hex32(uint32_t v) {
    static const char h[] = "0123456789ABCDEF";
    char b[11] = "0x00000000";
    for (int i = 0; i < 8; i++) b[9 - i] = h[(v >> (i * 4)) & 0xF];
    puts_raw(b);
}

typedef HRESULT (*PFN_D3D11CreateDevice)(
    LPVOID pAdapter, uint32_t DriverType, HMODULE Software, uint32_t Flags,
    const uint32_t *pFeatureLevels, uint32_t FeatureLevels, uint32_t SDKVersion,
    LPVOID *ppDevice, uint32_t *pFeatureLevel, LPVOID *ppImmediateContext);

typedef struct _KMT_ADAPTERINFO {
    uint32_t hAdapter;
    uint32_t LuidLow;
    int32_t  LuidHigh;
    uint32_t NumOfSources;
    uint32_t bPresentMoveRegionsPreferred;
} KMT_ADAPTERINFO;

typedef struct _KMT_ENUMADAPTERS2 {
    uint32_t NumAdapters;
    KMT_ADAPTERINFO *pAdapters;
} KMT_ENUMADAPTERS2;

typedef struct _KMT_ESCAPE {
    uint32_t hAdapter;
    uint32_t hDevice;
    uint32_t Type;
    uint32_t Flags;
    void    *pPrivateDriverData;
    uint32_t PrivateDriverDataSize;
    uint32_t hContext;
} KMT_ESCAPE;

typedef int32_t (*PFN_D3DKMTEnumAdapters2)(KMT_ENUMADAPTERS2 *);
typedef int32_t (*PFN_D3DKMTEscape)(const KMT_ESCAPE *);

static void probe_kmd_escape(void) {
    HMODULE hGdi = LoadLibraryW(L"gdi32.dll");
    if (!hGdi) { puts_raw("KMD_ESCAPE: gdi32.dll FAIL\r\n"); return; }
    PFN_D3DKMTEnumAdapters2 fnEnum = (PFN_D3DKMTEnumAdapters2)GetProcAddress(hGdi, "D3DKMTEnumAdapters2");
    PFN_D3DKMTEscape fnEsc = (PFN_D3DKMTEscape)GetProcAddress(hGdi, "D3DKMTEscape");
    if (!fnEnum || !fnEsc) { puts_raw("KMD_ESCAPE: procs missing\r\n"); return; }
    KMT_ADAPTERINFO infos[8];
    KMT_ENUMADAPTERS2 ea;
    ea.NumAdapters = 8;
    ea.pAdapters = infos;
    int32_t st = fnEnum(&ea);
    puts_raw("KMD_ENUM2 st="); put_hex32((uint32_t)st);
    puts_raw(" num="); put_u32(ea.NumAdapters);
    puts_raw("\r\n");
    if (st != 0) return;
    for (uint32_t i = 0; i < ea.NumAdapters && i < 8; i++) {
        uint8_t buf[1040];
        for (unsigned k = 0; k < sizeof(buf); k++) buf[k] = 0;
        /* struct topazgpu_escape: magic=0x55504754 ('TGPU'), nr=0x1000 (VERSION), size=28, ret=0, data[1024] */
        *(uint32_t *)(buf + 0) = 0x55504754U;
        *(uint32_t *)(buf + 4) = 0x1000U;
        *(uint32_t *)(buf + 8) = 28U;
        KMT_ESCAPE esc;
        for (unsigned k = 0; k < sizeof(esc); k++) ((uint8_t *)&esc)[k] = 0;
        esc.hAdapter = infos[i].hAdapter;
        esc.Type = 0; /* D3DKMT_ESCAPE_DRIVERPRIVATE */
        esc.pPrivateDriverData = buf;
        esc.PrivateDriverDataSize = sizeof(buf);
        int32_t es = fnEsc(&esc);
        int32_t ret = *(int32_t *)(buf + 12);
        puts_raw("  adapter["); put_u32(i);
        puts_raw("] h="); put_hex32(infos[i].hAdapter);
        puts_raw(" srcs="); put_u32(infos[i].NumOfSources);
        puts_raw(" esc_st="); put_hex32((uint32_t)es);
        puts_raw(" ret="); put_hex32((uint32_t)ret);
        if (es == 0 && ret == 0) {
            puts_raw(" ver="); put_u32(*(uint32_t *)(buf + 16));
            puts_raw("."); put_u32(*(uint32_t *)(buf + 20));
            puts_raw(" name=");
            char nm[16];
            for (int c = 0; c < 15; c++) nm[c] = (char)buf[28 + c];
            nm[15] = 0;
            puts_raw(nm);
            /* Also query DRM_MSM_GET_PARAM (0x40 + 0 = 0x40), param=1 (GPU_ID) -> triggers HwStart()! */
            for (unsigned k = 0; k < sizeof(buf); k++) buf[k] = 0;
            *(uint32_t *)(buf + 0) = 0x55504754U;
            *(uint32_t *)(buf + 4) = 0x40U; /* DRM_COMMAND_BASE + DRM_MSM_GET_PARAM */
            *(uint32_t *)(buf + 8) = 16U;   /* sizeof(struct drm_msm_param) */
            *(uint32_t *)(buf + 16) = 1U;   /* pipe = MSM_PIPE_3D0 */
            *(uint32_t *)(buf + 20) = 1U;   /* param = MSM_PARAM_GPU_ID */
            int32_t ps = fnEsc(&esc);
            int32_t pret = *(int32_t *)(buf + 12);
            uint32_t gid = *(uint32_t *)(buf + 24);
            puts_raw(" param_st="); put_hex32((uint32_t)ps);
            puts_raw(" pret="); put_hex32((uint32_t)pret);
            puts_raw(" gpu_id="); put_hex32(gid);
        }
        puts_raw("\r\n");
    }
}

void mainCRTStartup(void) {
    g_File = CreateFileW(L"C:\\Users\\Public\\gpu_verify.log", 0x40000000U, 3U, 0, 2U /* CREATE_ALWAYS */, 0x80000080U /* WRITE_THROUGH */, 0);
    puts_raw("=== WinShengGpuVerify (ARM64 Native) ===\r\n");

    probe_kmd_escape();

    HMODULE hUmd11 = LoadLibraryW(L"adreno740_d3d11umd.dll");
    DWORD e11 = hUmd11 ? 0 : GetLastError();
    LPVOID fn10 = hUmd11 ? GetProcAddress(hUmd11, "OpenAdapter10_2") : 0;
    puts_raw("adreno740_d3d11umd.dll="); puts_raw(hUmd11 ? "LOADED" : "FAIL");
    if (!hUmd11) { puts_raw(" gle="); put_u32(e11); }
    puts_raw(" OpenAdapter10_2="); puts_raw(fn10 ? "OK" : "MISSING");
    puts_raw("\r\n");

    HMODULE hOgl = LoadLibraryW(L"adreno740_ogl.dll");
    DWORD eogl = hOgl ? 0 : GetLastError();
    LPVOID fnOgl = hOgl ? GetProcAddress(hOgl, "DrvCreateContext") : 0;
    puts_raw("adreno740_ogl.dll="); puts_raw(hOgl ? "LOADED" : "FAIL");
    if (!hOgl) { puts_raw(" gle="); put_u32(eogl); }
    puts_raw(" DrvCreateContext="); puts_raw(fnOgl ? "OK" : "MISSING");
    puts_raw("\r\n");

    HMODULE hUmd12 = LoadLibraryW(L"adreno740_d3d12umd.dll");
    DWORD e12 = hUmd12 ? 0 : GetLastError();
    LPVOID fn12 = hUmd12 ? GetProcAddress(hUmd12, "OpenAdapter12") : 0;
    puts_raw("adreno740_d3d12umd.dll="); puts_raw(hUmd12 ? "LOADED" : "FAIL");
    if (!hUmd12) { puts_raw(" gle="); put_u32(e12); }
    puts_raw(" OpenAdapter12="); puts_raw(fn12 ? "OK" : "MISSING");
    puts_raw("\r\n");

    HMODULE hVk = LoadLibraryW(L"vulkan_freedreno.dll");
    DWORD evk = hVk ? 0 : GetLastError();
    LPVOID fnVk = hVk ? GetProcAddress(hVk, "vk_icdGetInstanceProcAddr") : 0;
    LPVOID fnVkNeg = hVk ? GetProcAddress(hVk, "vk_icdNegotiateLoaderICDInterfaceVersion") : 0;
    puts_raw("vulkan_freedreno.dll="); puts_raw(hVk ? "LOADED" : "FAIL");
    if (!hVk) { puts_raw(" gle="); put_u32(evk); }
    puts_raw(" vk_icdGetInstanceProcAddr="); puts_raw(fnVk ? "OK" : "MISSING");
    puts_raw(" vk_icdNegotiate="); puts_raw(fnVkNeg ? "OK" : "MISSING");
    puts_raw("\r\n");

    /* Live Vulkan ICD probe: vkCreateInstance + vkEnumeratePhysicalDevices */
    int vkOk = 0;
    if (fnVk) {
        typedef LPVOID (*PFN_vkGIPA)(LPVOID inst, LPCSTR name);
        typedef int32_t (*PFN_vkCreateInstance)(const void *ci, const void *alloc, LPVOID *inst);
        typedef int32_t (*PFN_vkEnumPhys)(LPVOID inst, uint32_t *count, LPVOID *devs);
        typedef void (*PFN_vkDestroyInst)(LPVOID inst, const void *alloc);
        PFN_vkGIPA gipa = (PFN_vkGIPA)fnVk;
        PFN_vkCreateInstance fnCI = (PFN_vkCreateInstance)gipa(0, "vkCreateInstance");
        if (fnCI) {
            uint8_t ci[64];
            for (unsigned k = 0; k < sizeof(ci); k++) ci[k] = 0;
            *(uint32_t *)(ci + 0) = 1U; /* VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO */
            LPVOID vkInst = 0;
            int32_t vr = fnCI(ci, 0, &vkInst);
            puts_raw("vkCreateInstance r="); put_hex32((uint32_t)vr);
            if (vr == 0 && vkInst) {
                PFN_vkEnumPhys fnEP = (PFN_vkEnumPhys)gipa(vkInst, "vkEnumeratePhysicalDevices");
                PFN_vkDestroyInst fnDI = (PFN_vkDestroyInst)gipa(vkInst, "vkDestroyInstance");
                uint32_t ndevs = 0;
                int32_t er = fnEP ? fnEP(vkInst, &ndevs, 0) : -99;
                puts_raw(" vkEnumPhys r="); put_hex32((uint32_t)er);
                puts_raw(" devs="); put_u32(ndevs);
                if (er == 0 && ndevs > 0U) vkOk = 1;
                if (fnDI) fnDI(vkInst, 0);
            }
            puts_raw("\r\n");
        }
    }

    SYSTEM_POWER_STATUS sps;
    for (unsigned i = 0; i < sizeof(sps); i++) ((uint8_t *)&sps)[i] = 0;
    BOOL ok = GetSystemPowerStatus(&sps);
    puts_raw("GetSystemPowerStatus="); puts_raw(ok ? "OK" : "FAIL");
    puts_raw(" ac="); put_u32(sps.ACLineStatus);
    puts_raw(" flag="); put_u32(sps.BatteryFlag);
    puts_raw(" pct="); put_u32(sps.BatteryLifePercent);
    puts_raw("\r\n");

    HMODULE hD3d11 = LoadLibraryW(L"d3d11.dll");
    int d3d11Ok = 0;
    puts_raw("d3d11.dll="); puts_raw(hD3d11 ? "LOADED" : "FAIL");
    if (hD3d11) {
        PFN_D3D11CreateDevice fn = (PFN_D3D11CreateDevice)GetProcAddress(hD3d11, "D3D11CreateDevice");
        if (fn) {
            LPVOID dev = 0, ctx = 0;
            uint32_t fl = 0;
            const uint32_t fls[4] = { 0xb100U, 0xb000U, 0xa100U, 0xa000U };
            HRESULT hr = fn(0, 1U, 0, 0, fls, 4U, 7U, &dev, &fl, &ctx);
            puts_raw(" D3D11CreateDevice(HW) hr="); put_hex32(hr);
            puts_raw(" feature_level="); put_hex32(fl);
            puts_raw(" dev="); puts_raw(dev ? "OK" : "NULL");
            if (hr == 0 && dev != 0) d3d11Ok = 1;
        }
    }
    puts_raw("\r\n");

    /* Live Direct3D 12 hardware device creation (exercises adreno740_d3d12umd.dll -> vkd3d-proton -> Turnip!) */
    HMODULE hD3d12 = LoadLibraryW(L"d3d12.dll");
    int d3d12Ok = 0;
    puts_raw("d3d12.dll="); puts_raw(hD3d12 ? "LOADED" : "FAIL");
    if (hD3d12) {
        typedef HRESULT (*PFN_D3D12CreateDevice)(LPVOID pAdapter, uint32_t minFL, const void *riid, LPVOID *ppDev);
        PFN_D3D12CreateDevice fn12c = (PFN_D3D12CreateDevice)GetProcAddress(hD3d12, "D3D12CreateDevice");
        if (fn12c) {
            /* IID_ID3D12Device = {189819f1-1db6-4b57-be54-1821339b85f7} */
            static const uint8_t iid_d3d12_dev[16] = {
                0xf1,0x19,0x98,0x18, 0xb6,0x1d, 0x57,0x4b,
                0xbe,0x54, 0x18,0x21,0x33,0x9b,0x85,0xf7
            };
            const uint32_t tryFls[3] = { 0xc100U, 0xc000U, 0xb000U };
            for (int f = 0; f < 3; f++) {
                LPVOID d12dev = 0;
                HRESULT hr12 = fn12c(0, tryFls[f], iid_d3d12_dev, &d12dev);
                puts_raw(" D3D12CreateDevice(FL="); put_hex32(tryFls[f]);
                puts_raw(") hr="); put_hex32(hr12);
                puts_raw(" dev="); puts_raw(d12dev ? "OK" : "NULL");
                if (hr12 == 0 && d12dev) {
                    d3d12Ok = 1;
                    break;
                }
            }
        }
    }
    int verifyOk = (hUmd11 && fn10 && hOgl && fnOgl && hUmd12 && fn12 && hVk && fnVk && vkOk && d3d11Ok && d3d12Ok) ? 1 : 0;
    puts_raw("\r\nRESULT="); puts_raw(verifyOk ? "PASS" : "FAIL");
    puts_raw("\r\nDONE\r\n");
    if (g_File != (HANDLE)(uintptr_t)-1) CloseHandle(g_File);
    ExitProcess(verifyOk ? 0U : 1U);
}

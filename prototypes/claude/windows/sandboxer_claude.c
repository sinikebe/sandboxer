/*
 * Prototype de Claude, version Windows native (non définitive).
 *
 * Au lancement : mesure du temps par pas sur CPU (1 fil et plusieurs fils) et
 * sur GPU (Direct3D 11, shaders de calcul), validation pixel à pixel contre la
 * référence C, puis affichage de la simulation en direct.
 * Les résultats s'affichent dans la console et sont écrits dans
 * resultats-sandboxer.txt à côté de l'exe.
 *
 * Touches : Espace pause, R réinitialiser, 1 scène du besoin, 2 scène active,
 * Haut/Bas pas par image, M matériau du pinceau, B relancer la mesure.
 * Clic gauche : pinceau.
 *
 * Même cœur que la version native et web : ../c/sim.h.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <immintrin.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../c/sim.h"

enum { W = 1920, H = 1080, GRAINE = 1 };
static const uint32_t EMPREINTE_NATIVE = 0x7be7c4a1u; /* scène active, 300 pas */

/* ---------- journal : console + fichier ---------- */
static FILE *journal;
static void ecrire(const char *f, ...) {
    va_list a;
    va_start(a, f); vprintf(f, a); va_end(a);
    if (journal) { va_start(a, f); vfprintf(journal, f, a); va_end(a); fflush(journal); }
    fflush(stdout);
}
static double horloge(void) {
    static LARGE_INTEGER fr; LARGE_INTEGER t;
    if (!fr.QuadPart) QueryPerformanceFrequency(&fr);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)fr.QuadPart;
}
static int cmpd(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y);
}

/* ---------- CPU sur plusieurs fils (barrière par attente active) ---------- */
static atomic_int generation, termines, arret;
static grille *fg; static uint32_t fsel; static int fo, nfils = 1;
static void tranche(int id) {
    grille *g = fg; uint32_t sel = fsel; int o = fo;
    for (int y = o + 2 * id; y + 1 < g->hp; y += 2 * nfils) { CORPS_PAS_TABLE(1) }
}
static DWORD WINAPI travailleur(LPVOID p) {
    int id = (int)(intptr_t)p, vu = 0;
    for (;;) {
        int gnr;
        while ((gnr = atomic_load(&generation)) == vu) {
            if (atomic_load(&arret)) return 0;
            _mm_pause();
        }
        vu = gnr; tranche(id); atomic_fetch_add(&termines, 1);
    }
}
static void pas_fils(grille *g, uint32_t graine, uint32_t pas) {
    fg = g; fo = (int)(pas & 1u); fsel = sel_du_pas(graine, pas);
    atomic_store(&termines, 0);
    atomic_fetch_add(&generation, 1);
    tranche(0);
    while (atomic_load(&termines) < nfils - 1) _mm_pause();
}
static HANDLE fils[256];
static void demarrer_fils(int n) {
    nfils = n < 1 ? 1 : n > 256 ? 256 : n;
    atomic_store(&arret, 0); atomic_store(&generation, 0);
    for (int i = 1; i < nfils; i++) fils[i] = CreateThread(NULL, 0, travailleur, (LPVOID)(intptr_t)i, 0, NULL);
}
static void arreter_fils(void) {
    atomic_store(&arret, 1);
    for (int i = 1; i < nfils; i++) { WaitForSingleObject(fils[i], INFINITE); CloseHandle(fils[i]); }
}

/* ---------- Direct3D 11 ---------- */
static ID3D11Device *dev; static ID3D11DeviceContext *ctx; static IDXGISwapChain *chaine;
static ID3D11RenderTargetView *rtv;
static ID3D11Buffer *grilleB[2], *tableB, *cbPas, *cbPinceau, *cbRendu, *lecture;
static ID3D11ShaderResourceView *srv[2], *tableSRV;
static ID3D11UnorderedAccessView *uav[2];
static ID3D11ComputeShader *csPas, *csPinceau;
static ID3D11VertexShader *vs; static ID3D11PixelShader *ps;
static int LIGNE, HP, MOTS, OCTETS, clientW, clientH;
static uint32_t pas_gpu;
static char nom_gpu[256];
static uint8_t memoire_cpu[TAILLE_GRILLE(W, H)];

static const char *HLSL =
"cbuffer P : register(b0) { uint pas; uint graine; uint p0; uint p1; };\n"
"cbuffer B : register(b1) { int bx; int by; int br; uint bm; };\n"
"cbuffer R : register(b2) { float2 taille; float2 r0; };\n"
"StructuredBuffer<uint> src : register(t0);\n"
"StructuredBuffer<uint> table : register(t1);\n"
"#ifndef GRAPHIQUE\n"
"RWStructuredBuffer<uint> dst : register(u0);\n"
"uint hash32(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }\n"
"uint lire(uint g, uint c, uint d, int lx) { uint m = lx < 4 ? g : (lx < 8 ? c : d); return (m >> ((uint)(lx & 3) * 8u)) & 0xffu; }\n"
"uint poser(uint m, uint i, uint v) { uint s = i * 8u; return (m & ~(0xffu << s)) | (v << s); }\n"
"[numthreads(64, 1, 1)] void pas_cs(uint3 id : SV_DispatchThreadID) {\n"
"  uint w = id.x; uint o = pas & 1u; uint y = o + 2u * id.y;\n"
"  if (w >= MOTS || y + 1u >= HP) return;\n"
"  uint sel = hash32(graine ^ hash32(pas));\n"
"  uint r0i = y * MOTS; uint r1i = r0i + MOTS;\n"
"  uint c0 = src[r0i + w]; uint c1 = src[r1i + w];\n"
"  uint g0 = 0, g1 = 0, d0 = 0, d1 = 0;\n"
"  if (w > 0u) { g0 = src[r0i + w - 1u]; g1 = src[r1i + w - 1u]; }\n"
"  if (w + 1u < MOTS) { d0 = src[r0i + w + 1u]; d1 = src[r1i + w + 1u]; }\n"
"  uint s0 = c0, s1 = c1; int base = (int)(4u * w);\n"
"  for (int k = 0; k < 3; k++) {\n"
"    int x0 = base - (int)o + 2 * k;\n"
"    if (x0 > base + 3) break;\n"
"    if (x0 < 0 || x0 + 1 >= LIGNE) continue;\n"
"    int lx = x0 - base + 4;\n"
"    uint a = lire(g0, c0, d0, lx), b = lire(g0, c0, d0, lx + 1);\n"
"    uint c = lire(g1, c1, d1, lx), d = lire(g1, c1, d1, lx + 1);\n"
"    uint s = a | (b << 2) | (c << 4) | (d << 6);\n"
"    uint al = hash32((y * (uint)LIGNE + (uint)x0) ^ sel) & 15u;\n"
"    uint i = (s << 4) | al;\n"
"    uint r = (table[i >> 2] >> ((i & 3u) * 8u)) & 0xffu;\n"
"    if (x0 >= base) { s0 = poser(s0, (uint)(x0 - base), r & 3u); s1 = poser(s1, (uint)(x0 - base), (r >> 4) & 3u); }\n"
"    if (x0 + 1 <= base + 3) { s0 = poser(s0, (uint)(x0 + 1 - base), (r >> 2) & 3u); s1 = poser(s1, (uint)(x0 + 1 - base), r >> 6); }\n"
"  }\n"
"  dst[r0i + w] = s0; dst[r1i + w] = s1;\n"
"}\n"
"[numthreads(8, 8, 1)] void pinceau_cs(uint3 id : SV_DispatchThreadID) {\n"
"  int y = by - br + (int)id.y; int mx = (bx - br) / 4 + (int)id.x;\n"
"  if (y < 1 || y > HV || mx < 0 || mx >= (int)MOTS) return;\n"
"  uint w = dst[(uint)y * MOTS + (uint)mx];\n"
"  for (uint k = 0; k < 4u; k++) {\n"
"    int x = mx * 4 + (int)k; int dx = x - bx; int dy = y - by;\n"
"    if (x < 1 || x > WV || dx * dx + dy * dy > br * br) continue;\n"
"    uint s = k * 8u; if (((w >> s) & 0xffu) == 3u) continue;\n"
"    w = (w & ~(0xffu << s)) | (bm << s);\n"
"  }\n"
"  dst[(uint)y * MOTS + (uint)mx] = w;\n"
"}\n"
"#endif\n"
"float4 vs_main(uint i : SV_VertexID) : SV_Position { float2 p = float2((i << 1) & 2, i & 2); return float4(p * float2(2, -2) + float2(-1, 1), 0, 1); }\n"
"float4 ps_main(float4 q : SV_Position) : SV_Target {\n"
"  uint x = min((uint)(q.x / taille.x * WV), WV - 1) + 1; uint y = min((uint)(q.y / taille.y * HV), HV - 1) + 1;\n"
"  uint m = (src[y * MOTS + (x >> 2)] >> ((x & 3u) * 8u)) & 0xffu;\n"
"  float3 c[4] = { float3(0.86, 0.91, 0.94), float3(0.16, 0.42, 0.72), float3(0.85, 0.69, 0.40), float3(0.23, 0.21, 0.19) };\n"
"  return float4(c[min(m, 3u)], 1);\n"
"}\n";

typedef HRESULT (WINAPI *fn_compile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *,
                                     LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);
static fn_compile compiler;
static ID3DBlob *compiler_shader(const char *entree, const char *profil, int graphique) {
    char mots[16], hp[16], ligne[16], wv[16], hv[16];
    snprintf(mots, 16, "%du", MOTS); snprintf(hp, 16, "%du", HP); snprintf(ligne, 16, "%d", LIGNE);
    snprintf(wv, 16, "%du", W); snprintf(hv, 16, "%du", H);
    D3D_SHADER_MACRO m[] = { { "MOTS", mots }, { "HP", hp }, { "LIGNE", ligne }, { "WV", wv }, { "HV", hv }, { graphique ? "GRAPHIQUE" : NULL, "1" }, { NULL, NULL } };
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = compiler(HLSL, strlen(HLSL), "sim.hlsl", m, NULL, entree, profil, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr)) {
        ecrire("Erreur de compilation du shader %s :\n%s\n", entree, err ? (char *)ID3D10Blob_GetBufferPointer(err) : "?");
        return NULL;
    }
    return code;
}

static ID3D11Buffer *tampon(UINT octets, UINT bind, D3D11_USAGE usage, UINT cpu, UINT misc, UINT pas_struct, const void *init) {
    D3D11_BUFFER_DESC d = { octets, usage, bind, cpu, misc, pas_struct };
    D3D11_SUBRESOURCE_DATA s = { init, 0, 0 };
    ID3D11Buffer *b = NULL;
    if (FAILED(ID3D11Device_CreateBuffer(dev, &d, init ? &s : NULL, &b))) { ecrire("CreateBuffer a échoué\n"); exit(1); }
    return b;
}
static ID3D11Buffer *cb(UINT octets) {
    return tampon(octets, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE, 0, 0, NULL);
}
static void ecrire_cb(ID3D11Buffer *b, const void *p, size_t n) {
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
    memcpy(m.pData, p, n);
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)b, 0);
}

static void creer_rtv(void) {
    ID3D11Texture2D *fond = NULL;
    IDXGISwapChain_GetBuffer(chaine, 0, &IID_ID3D11Texture2D, (void **)&fond);
    ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)fond, NULL, &rtv);
    ID3D11Texture2D_Release(fond);
}

static int init_d3d(HWND fen) {
    HMODULE dc = LoadLibraryA("d3dcompiler_47.dll");
    if (dc) compiler = (fn_compile)(void *)GetProcAddress(dc, "D3DCompile");
    if (!compiler) { ecrire("d3dcompiler_47.dll introuvable.\n"); return 0; }

    /* Choisir l'adaptateur qui a le plus de mémoire vidéo dédiée (GPU discret). */
    IDXGIFactory1 *fab = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&fab))) return 0;
    IDXGIAdapter1 *meilleur = NULL, *a = NULL; SIZE_T vram = 0;
    for (UINT i = 0; IDXGIFactory1_EnumAdapters1(fab, i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 d; IDXGIAdapter1_GetDesc1(a, &d);
        if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && (!meilleur || d.DedicatedVideoMemory > vram)) {
            if (meilleur) IDXGIAdapter1_Release(meilleur);
            meilleur = a; vram = d.DedicatedVideoMemory;
            WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, nom_gpu, sizeof nom_gpu, NULL, NULL);
        } else IDXGIAdapter1_Release(a);
    }
    D3D_FEATURE_LEVEL niveaux[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    HRESULT hr = D3D11CreateDevice((IDXGIAdapter *)meilleur, meilleur ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
                                   NULL, 0, niveaux, 2, D3D11_SDK_VERSION, &dev, NULL, &ctx);
    if (FAILED(hr)) hr = D3D11CreateDevice((IDXGIAdapter *)meilleur, meilleur ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
                                           NULL, 0, niveaux + 1, 1, D3D11_SDK_VERSION, &dev, NULL, &ctx);
    if (FAILED(hr)) { ecrire("Impossible de créer le périphérique Direct3D 11 (0x%08lx).\n", (unsigned long)hr); return 0; }
    ecrire("GPU : %s (%llu Mo dédiés)\n", nom_gpu, (unsigned long long)(vram >> 20));

    DXGI_SWAP_CHAIN_DESC sc = { 0 };
    sc.BufferDesc.Width = clientW; sc.BufferDesc.Height = clientH;
    sc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sc.SampleDesc.Count = 1; sc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sc.BufferCount = 2;
    sc.OutputWindow = fen; sc.Windowed = TRUE; sc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(IDXGIFactory1_CreateSwapChain(fab, (IUnknown *)dev, &sc, &chaine))) {
        sc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD; sc.BufferCount = 1;
        if (FAILED(IDXGIFactory1_CreateSwapChain(fab, (IUnknown *)dev, &sc, &chaine))) { ecrire("CreateSwapChain a échoué\n"); return 0; }
    }
    IDXGIFactory1_MakeWindowAssociation(fab, fen, DXGI_MWA_NO_ALT_ENTER);
    if (meilleur) IDXGIAdapter1_Release(meilleur);
    IDXGIFactory1_Release(fab);
    creer_rtv();

    grille g; grille_vide(&g, W, H, memoire_cpu);
    LIGNE = g.ligne; HP = g.hp; MOTS = LIGNE / 4; OCTETS = LIGNE * HP;
    construire_table();
    for (int i = 0; i < 2; i++) {
        grilleB[i] = tampon(OCTETS, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, 0,
                            D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, memoire_cpu);
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = { DXGI_FORMAT_UNKNOWN, D3D11_SRV_DIMENSION_BUFFER };
        sd.Buffer.FirstElement = 0; sd.Buffer.NumElements = OCTETS / 4;
        ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)grilleB[i], &sd, &srv[i]);
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = { DXGI_FORMAT_UNKNOWN, D3D11_UAV_DIMENSION_BUFFER };
        ud.Buffer.FirstElement = 0; ud.Buffer.NumElements = OCTETS / 4;
        ID3D11Device_CreateUnorderedAccessView(dev, (ID3D11Resource *)grilleB[i], &ud, &uav[i]);
    }
    tableB = tampon(4096, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4, TABLE);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = { DXGI_FORMAT_UNKNOWN, D3D11_SRV_DIMENSION_BUFFER };
    sd.Buffer.FirstElement = 0; sd.Buffer.NumElements = 1024;
    ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)tableB, &sd, &tableSRV);
    cbPas = cb(16); cbPinceau = cb(16); cbRendu = cb(16);
    lecture = tampon(OCTETS, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ, 0, 0, NULL);

    ID3DBlob *b;
    if (!(b = compiler_shader("pas_cs", "cs_5_0", 0))) return 0;
    ID3D11Device_CreateComputeShader(dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &csPas); ID3D10Blob_Release(b);
    if (!(b = compiler_shader("pinceau_cs", "cs_5_0", 0))) return 0;
    ID3D11Device_CreateComputeShader(dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &csPinceau); ID3D10Blob_Release(b);
    if (!(b = compiler_shader("vs_main", "vs_5_0", 1))) return 0;
    ID3D11Device_CreateVertexShader(dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &vs); ID3D10Blob_Release(b);
    if (!(b = compiler_shader("ps_main", "ps_5_0", 1))) return 0;
    ID3D11Device_CreatePixelShader(dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &ps); ID3D10Blob_Release(b);
    return 1;
}

static void charger_gpu(int scene) {
    grille g; grille_vide(&g, W, H, memoire_cpu);
    if (scene) scene_active(&g, GRAINE); else scene_demo(&g);
    for (int i = 0; i < 2; i++) ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)grilleB[i], 0, NULL, memoire_cpu, 0, 0);
    pas_gpu = 0;
}

static ID3D11ShaderResourceView *srv_nul[2];
static ID3D11UnorderedAccessView *uav_nul[1];

static void avancer_gpu(int n) {
    ID3D11DeviceContext_CSSetShader(ctx, csPas, NULL, 0);
    ID3D11DeviceContext_CSSetConstantBuffers(ctx, 0, 1, &cbPas);
    for (int i = 0; i < n; i++, pas_gpu++) {
        int s = pas_gpu & 1;
        uint32_t p[4] = { pas_gpu, GRAINE, 0, 0 };
        ecrire_cb(cbPas, p, 16);
        ID3D11DeviceContext_CSSetShaderResources(ctx, 0, 2, srv_nul);
        ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, 0, 1, &uav[1 - s], NULL);
        ID3D11ShaderResourceView *v[2] = { srv[s], tableSRV };
        ID3D11DeviceContext_CSSetShaderResources(ctx, 0, 2, v);
        ID3D11DeviceContext_Dispatch(ctx, (MOTS + 63) / 64, HP / 2, 1);
    }
    ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, 0, 1, uav_nul, NULL);
    ID3D11DeviceContext_CSSetShaderResources(ctx, 0, 2, srv_nul);
}

static void peindre_gpu(int x, int y, int r, int m) {
    int p[4] = { x, y, r, m };
    ecrire_cb(cbPinceau, p, 16);
    ID3D11DeviceContext_CSSetShader(ctx, csPinceau, NULL, 0);
    ID3D11DeviceContext_CSSetConstantBuffers(ctx, 1, 1, &cbPinceau);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, 0, 1, &uav[pas_gpu & 1], NULL);
    ID3D11DeviceContext_Dispatch(ctx, (2 * r / 4 + 2 + 7) / 8, (2 * r + 1 + 7) / 8, 1);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(ctx, 0, 1, uav_nul, NULL);
}

static void attendre_gpu(void) {
    D3D11_QUERY_DESC qd = { D3D11_QUERY_EVENT, 0 }; ID3D11Query *q;
    ID3D11Device_CreateQuery(dev, &qd, &q);
    ID3D11DeviceContext_End(ctx, (ID3D11Asynchronous *)q);
    BOOL fini = FALSE;
    while (ID3D11DeviceContext_GetData(ctx, (ID3D11Asynchronous *)q, &fini, sizeof fini, 0) != S_OK || !fini) _mm_pause();
    ID3D11Query_Release(q);
}

static void lire_gpu(uint8_t *sortie) {
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)lecture, (ID3D11Resource *)grilleB[pas_gpu & 1]);
    D3D11_MAPPED_SUBRESOURCE m;
    ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)lecture, 0, D3D11_MAP_READ, 0, &m);
    memcpy(sortie, m.pData, OCTETS);
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)lecture, 0);
}

/* Temps GPU par pas mesuré par requêtes d'horodatage, sur n pas. */
static double mesurer_gpu(int n) {
    D3D11_QUERY_DESC dj = { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 }, ts = { D3D11_QUERY_TIMESTAMP, 0 };
    ID3D11Query *qd, *q0, *q1;
    ID3D11Device_CreateQuery(dev, &dj, &qd); ID3D11Device_CreateQuery(dev, &ts, &q0); ID3D11Device_CreateQuery(dev, &ts, &q1);
    ID3D11DeviceContext_Begin(ctx, (ID3D11Asynchronous *)qd);
    ID3D11DeviceContext_End(ctx, (ID3D11Asynchronous *)q0);
    avancer_gpu(n);
    ID3D11DeviceContext_End(ctx, (ID3D11Asynchronous *)q1);
    ID3D11DeviceContext_End(ctx, (ID3D11Asynchronous *)qd);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d; UINT64 t0, t1;
    while (ID3D11DeviceContext_GetData(ctx, (ID3D11Asynchronous *)qd, &d, sizeof d, 0) != S_OK) Sleep(0);
    while (ID3D11DeviceContext_GetData(ctx, (ID3D11Asynchronous *)q0, &t0, sizeof t0, 0) != S_OK) Sleep(0);
    while (ID3D11DeviceContext_GetData(ctx, (ID3D11Asynchronous *)q1, &t1, sizeof t1, 0) != S_OK) Sleep(0);
    ID3D11Query_Release(qd); ID3D11Query_Release(q0); ID3D11Query_Release(q1);
    if (d.Disjoint || !d.Frequency) return -1;
    return (double)(t1 - t0) / (double)d.Frequency * 1e3 / n;
}

static uint32_t fnv_brut(const uint8_t *c) {
    uint32_t e = 2166136261u;
    for (int y = 1; y <= H; y++) for (int x = 1; x <= W; x++) { e ^= c[y * LIGNE + x]; e *= 16777619u; }
    return e;
}
static int compter_brut(const uint8_t *c, uint8_t m) {
    int n = 0;
    for (int y = 1; y <= H; y++) for (int x = 1; x <= W; x++) n += c[y * LIGNE + x] == m;
    return n;
}

/* Traite les messages en attente pour que la fenêtre ne passe pas en « ne répond pas ». */
static void pomper(void) {
    MSG m;
    while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); }
}

/* ---------- mesure complète ---------- */
static const char *NOMS_SCENES[2] = { "besoin", "active" };
typedef void (*fn_pas)(grille *, uint32_t, uint32_t);

static void mesure(HWND fen) {
    SetWindowTextA(fen, "Sandboxer (Claude) - mesure en cours, patiente...");
    SYSTEM_INFO si; GetSystemInfo(&si);
    char cpu[128] = "inconnu"; DWORD t = sizeof cpu;
    RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString", RRF_RT_REG_SZ, NULL, cpu, &t);
    ecrire("\n=== Mesure Sandboxer (prototype Claude), monde %dx%d ===\n", W, H);
    ecrire("CPU : %s, %lu cœurs logiques\nGPU : %s\n\n", cpu, (unsigned long)si.dwNumberOfProcessors, nom_gpu);

    /* GPU */
    ecrire("GPU Direct3D 11, table de transition (horodatage GPU, 3 x 2000 pas après 300 pas de chauffe)\n");
    for (int s = 0; s < 2; s++) {
        double v[3];
        charger_gpu(s); avancer_gpu(300); attendre_gpu();
        for (int r = 0; r < 3; r++) {
            v[r] = mesurer_gpu(2000);
            if (v[r] < 0) { double a = horloge(); avancer_gpu(2000); attendre_gpu(); v[r] = (horloge() - a) * 1e3 / 2000; }
        }
        qsort(v, 3, sizeof v[0], cmpd);
        pomper();
        ecrire("  scène %-7s %8.4f ms/pas  (%.4f-%.4f)  %9.0f pas/s\n", NOMS_SCENES[s], v[1], v[0], v[2], 1e3 / v[1]);
    }
    /* Débit réel vu du CPU, soumissions comprises */
    charger_gpu(1); avancer_gpu(300); attendre_gpu();
    double t0 = horloge(); avancer_gpu(2000); attendre_gpu();
    ecrire("  scène active, chronomètre CPU, soumissions comprises : %.4f ms/pas\n\n", (horloge() - t0) * 1e3 / 2000);

    /* CPU */
    int n = (int)si.dwNumberOfProcessors;
    demarrer_fils(n);
    struct { const char *nom; fn_pas f; int pas; } var[] = {
        { "CPU 1 fil, référence", pas_reference, 60 }, { "CPU 1 fil, table", pas_table, 150 },
        { "CPU 1 fil, table + saut", pas_table_saut, 300 }, { "CPU n fils, table + saut", pas_fils, 600 },
    };
    static uint8_t mem[TAILLE_GRILLE(W, H)];
    ecrire("CPU (médiane de 3 mesures, n = %d fils)\n", nfils);
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < 4; i++) {
            double v[3];
            for (int r = 0; r < 3; r++) {
                grille g; grille_vide(&g, W, H, mem);
                if (s) scene_active(&g, GRAINE); else scene_demo(&g);
                double a = horloge();
                for (uint32_t p = 0; p < (uint32_t)var[i].pas; p++) var[i].f(&g, GRAINE, p);
                v[r] = (horloge() - a) * 1e3 / var[i].pas;
            }
            qsort(v, 3, sizeof v[0], cmpd);
            pomper();
            ecrire("  scène %-7s %-26s %8.3f ms/pas  %8.0f pas/s\n", NOMS_SCENES[s], var[i].nom, v[1], 1e3 / v[1]);
        }

    /* Validation : GPU contre CPU sur 300 pas de la scène active */
    grille g; grille_vide(&g, W, H, mem); scene_active(&g, GRAINE);
    int eau0 = compter(&g, EAU), sable0 = compter(&g, SABLE);
    for (uint32_t p = 0; p < 300; p++) pas_fils(&g, GRAINE, p);
    uint32_t e_cpu = empreinte(&g);
    arreter_fils();
    static uint8_t lu[TAILLE_GRILLE(W, H)];
    charger_gpu(1); avancer_gpu(300); lire_gpu(lu);
    uint32_t e_gpu = fnv_brut(lu);
    int eau1 = compter_brut(lu, EAU), sable1 = compter_brut(lu, SABLE);
    ecrire("\nValidation (scène active, 300 pas)\n");
    ecrire("  empreinte GPU %08x, CPU %08x, attendue %08x : %s\n", e_gpu, e_cpu, EMPREINTE_NATIVE,
           e_gpu == e_cpu && e_cpu == EMPREINTE_NATIVE ? "IDENTIQUE" : "DIFFÉRENTE");
    ecrire("  eau %d -> %d, sable %d -> %d : %s\n", eau0, eau1, sable0, sable1,
           eau0 == eau1 && sable0 == sable1 ? "conservés" : "NON conservés");
    ecrire("=== Fin de la mesure. Résultats aussi dans resultats-sandboxer.txt ===\n\n");
}

/* ---------- fenêtre ---------- */
static int souris_bas, souris_x, souris_y, en_pause, scene_courante, ppi = 4, materiau = SABLE, relancer;
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case WM_LBUTTONDOWN: SetCapture(h); souris_bas = 1; /* fallthrough */
    case WM_MOUSEMOVE: souris_x = (short)LOWORD(l); souris_y = (short)HIWORD(l); return 0;
    case WM_LBUTTONUP: ReleaseCapture(); souris_bas = 0; return 0;
    case WM_KEYDOWN:
        switch (w) {
        case VK_SPACE: en_pause = !en_pause; break;
        case 'R': charger_gpu(scene_courante); break;
        case '1': scene_courante = 0; charger_gpu(0); break;
        case '2': scene_courante = 1; charger_gpu(1); break;
        case VK_UP: if (ppi < 256) ppi *= 2; break;
        case VK_DOWN: if (ppi > 1) ppi /= 2; break;
        case 'M': materiau = materiau == SABLE ? EAU : materiau == EAU ? AIR : SABLE; break;
        case 'B': relancer = 1; break;
        case VK_ESCAPE: DestroyWindow(h); break;
        }
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

int main(void) {
    SetConsoleOutputCP(CP_UTF8);
    char chemin[MAX_PATH]; GetModuleFileNameA(NULL, chemin, MAX_PATH);
    char *fin = strrchr(chemin, '\\'); if (fin) strcpy(fin + 1, "resultats-sandboxer.txt");
    journal = fopen(chemin, "w");
    SetProcessDPIAware();

    RECT zone; SystemParametersInfoA(SPI_GETWORKAREA, 0, &zone, 0);
    double ech = 1.0, zw = (zone.right - zone.left) * 0.92, zh = (zone.bottom - zone.top) * 0.88;
    if (W * ech > zw) ech = zw / W;
    if (H * ech > zh) ech = zh / H;
    clientW = (int)(W * ech); clientH = (int)(H * ech);
    WNDCLASSA wc = { CS_OWNDC, proc, 0, 0, GetModuleHandleA(NULL), NULL, LoadCursor(NULL, IDC_CROSS), NULL, NULL, "sandboxer" };
    RegisterClassA(&wc);
    DWORD style = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX;
    RECT r = { 0, 0, clientW, clientH }; AdjustWindowRect(&r, style, FALSE);
    HWND fen = CreateWindowA("sandboxer", "Sandboxer (Claude)", style, zone.left + 20, zone.top + 20,
                             r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    if (!init_d3d(fen)) { ecrire("Échec de l'initialisation Direct3D 11. Appuie sur Entrée.\n"); getchar(); return 1; }
    ShowWindow(fen, SW_SHOW);

    mesure(fen);
    ecrire("Touches : Espace pause, R réinitialiser, 1/2 scène, Haut/Bas pas par image, M matériau, B mesurer, Échap quitter.\n");
    charger_gpu(0);

    float taille[4] = { (float)clientW, (float)clientH, 0, 0 };
    D3D11_VIEWPORT vp = { 0, 0, (float)clientW, (float)clientH, 0, 1 };
    double t_titre = horloge(); int cpt_pas = 0, cpt_img = 0;
    MSG msg;
    for (;;) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto fin;
            TranslateMessage(&msg); DispatchMessageA(&msg);
        }
        if (relancer) { relancer = 0; mesure(fen); charger_gpu(scene_courante); }
        if (souris_bas)
            peindre_gpu(souris_x * W / clientW + 1, souris_y * H / clientH + 1, 14, materiau);
        if (!en_pause) { avancer_gpu(ppi); cpt_pas += ppi; }
        ecrire_cb(cbRendu, taille, 16);
        ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &rtv, NULL);
        ID3D11DeviceContext_RSSetViewports(ctx, 1, &vp);
        ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11DeviceContext_VSSetShader(ctx, vs, NULL, 0);
        ID3D11DeviceContext_PSSetShader(ctx, ps, NULL, 0);
        ID3D11DeviceContext_PSSetConstantBuffers(ctx, 2, 1, &cbRendu);
        ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 1, &srv[pas_gpu & 1]);
        ID3D11DeviceContext_Draw(ctx, 3, 0);
        ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 1, srv_nul);
        IDXGISwapChain_Present(chaine, 1, 0);
        cpt_img++;
        double t = horloge();
        if (t - t_titre > 0.5) {
            char titre[200];
            snprintf(titre, sizeof titre, "Sandboxer (Claude) - %s - %.0f pas/s, %.0f images/s, %d pas/image, pinceau %s%s",
                     NOMS_SCENES[scene_courante], cpt_pas / (t - t_titre), cpt_img / (t - t_titre), ppi,
                     materiau == SABLE ? "sable" : materiau == EAU ? "eau" : "air", en_pause ? " - PAUSE" : "");
            SetWindowTextA(fen, titre);
            t_titre = t; cpt_pas = cpt_img = 0;
        }
    }
fin:
    if (journal) fclose(journal);
    return 0;
}

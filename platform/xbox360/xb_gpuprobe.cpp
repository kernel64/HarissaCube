// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include <xtl.h>
#include <xgraphics.h>
#include <d3d9gpu.h>
#include <ppcintrinsics.h>
#include <stdio.h>
#include <string.h>

#include "../../core/common/cx_types.h"
#include "../../core/common/cx_log.h"

extern "C" DWORD __stdcall MmGetPhysicalAddress(void *address);

namespace {

enum { W = 64, H = 32 };
enum { M_BYTES = 0, M_FLOAT = 1, M_SHORTS = 2, M_CONTROL = 3 };

const char *kVs =
    "float4 cIdx : register(c0);\n"
    "float4 cMode : register(c1);\n"
    "struct VOut { float4 p : POSITION; float4 v : TEXCOORD0; };\n"
    "VOut main(int i : INDEX)\n"
    "{\n"
    "    VOut o;\n"
    "    float fi = i;\n"
    "    float s = floor((fi + 0.5) / 3.0);\n"
    "    float corner = fi - s * 3.0;\n"
    "    float idx = cIdx.x + s * cIdx.y;\n"
    "    float4 v;\n"
    "    asm { vfetch v, idx, position0 };\n"
    "    float px = s + (corner > 0.5 && corner < 1.5 ? 1.0 : 0.0);\n"
    "    float py = cIdx.z + (corner > 1.5 ? 1.0 : 0.0);\n"
    "    o.p = float4(px / 32.0 - 1.0, 1.0 - py / 16.0, 0.5, 1.0);\n"
    "    float4 r;\n"
    "    if (cMode.x < 0.5) r = v / 255.0;\n"
    "    else if (cMode.x < 1.5)\n"
    "    {\n"
    "        float e = cMode.y + s * cMode.z;\n"
    "        float q = floor(v.x * 4.0 + 0.5);\n"
    "        r = float4(v.x == e ? 1.0 : 0.0, v.x > e ? 1.0 : 0.0, (q - floor(q / 256.0) * 256.0) / 255.0, 1.0);\n"
    "    }\n"
    "    else if (cMode.x < 2.5)\n"
    "    {\n"
    "        float2 u = v.xy + 32768.0;\n"
    "        float2 hi = floor(u / 256.0);\n"
    "        float2 lo = u - hi * 256.0;\n"
    "        r = float4(hi.x, lo.x, hi.y, lo.y) / 255.0;\n"
    "    }\n"
    "    else r = float4(s, cIdx.z, 64.0, 128.0) / 255.0;\n"
    "    o.v = r;\n"
    "    return o;\n"
    "}\n";

const char *kPs =
    "float4 main(float4 v : TEXCOORD0) : COLOR { return v; }\n";

IDirect3DVertexShader9 *compile_vs(IDirect3DDevice9 *dev, const char *src)
{
    LPD3DXBUFFER code = NULL, err = NULL;
    IDirect3DVertexShader9 *vs = NULL;
    if (FAILED(D3DXCompileShader(src, (UINT)strlen(src), NULL, NULL, "main", "vs_3_0", 0, &code, &err, NULL)))
    {
        CX_WARN("[probe] vertex shader: %s", err ? (const char *)err->GetBufferPointer() : "?");
        if (err) err->Release();
        return NULL;
    }
    dev->CreateVertexShader((const DWORD *)code->GetBufferPointer(), &vs);
    code->Release();
    return vs;
}

IDirect3DPixelShader9 *compile_ps(IDirect3DDevice9 *dev, const char *src)
{
    LPD3DXBUFFER code = NULL, err = NULL;
    IDirect3DPixelShader9 *ps = NULL;
    if (FAILED(D3DXCompileShader(src, (UINT)strlen(src), NULL, NULL, "main", "ps_3_0", 0, &code, &err, NULL)))
    {
        CX_WARN("[probe] pixel shader: %s", err ? (const char *)err->GetBufferPointer() : "?");
        if (err) err->Release();
        return NULL;
    }
    dev->CreatePixelShader((const DWORD *)code->GetBufferPointer(), &ps);
    code->Release();
    return ps;
}

struct Probe
{
    IDirect3DDevice9 *dev;
    IDirect3DVertexShader9 *vs;
    IDirect3DPixelShader9 *ps;
    IDirect3DSurface9 *rt;
    IDirect3DTexture9 *tex;
    u32 out[H][W];
};

void draw_row(Probe *p, int row, DWORD gpuBase, u32 bytes, D3DDECLTYPE type, u32 endian, float first, float step,
              int mode, float e0 = 0, float de = 0)
{
    D3DVERTEXELEMENT9 el[2] = { { 0, 0, (DWORD)type, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 }, D3DDECL_END() };
    IDirect3DVertexDeclaration9 *decl = NULL;
    D3DVertexBuffer vb;
    float c[8] = { first, step, (float)row, 0, (float)mode, e0, de, 0 };
    if (FAILED(p->dev->CreateVertexDeclaration(el, &decl)) || !decl)
    {
        CX_WARN("[probe] row %d: no vertex declaration", row);
        return;
    }
    XGSetVertexBufferHeader(bytes, 0, D3DPOOL_DEFAULT, 0, &vb);
    vb.Format.BaseAddress = gpuBase >> 2;
    vb.Format.Size = bytes >> 2;
    vb.Format.Endian = endian;
    p->dev->SetVertexDeclaration(decl);
    p->dev->SetStreamSource(0, &vb, 0, 4);
    p->dev->SetVertexShader(p->vs);
    p->dev->SetPixelShader(p->ps);
    p->dev->SetVertexShaderConstantF(0, c, 2);
    p->dev->DrawVertices(D3DPT_RECTLIST, 0, W * 3);
    p->dev->SetStreamSource(0, NULL, 0, 0);
    p->dev->BlockUntilIdle();
    decl->Release();
}

int read_back(Probe *p)
{
    D3DLOCKED_RECT lr;
    u32 i;
    p->dev->Resolve(D3DRESOLVE_RENDERTARGET0, NULL, p->tex, NULL, 0, 0, NULL, 0.0f, 0, NULL);
    p->dev->BlockUntilIdle();
    if (FAILED(p->tex->LockRect(0, &lr, NULL, D3DLOCK_READONLY))) return -1;
    for (i = 0; i < W * H * 4; i += 128) __dcbf(i, lr.pBits);
    XGUntileSurface(p->out, W * 4, NULL, lr.pBits, W, H, NULL, 4);
    p->tex->UnlockRect(0);
    return 0;
}

void log_row(Probe *p, int row, const char *what, int n)
{
    char buf[600];
    int len = 0, k;
    for (k = 0; k < n && len < (int)sizeof(buf) - 32; k++)
    {
        u32 v = p->out[row][k];
        len += _snprintf(buf + len, sizeof(buf) - len, " %u.%u.%u.%u", (v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF, v >> 24);
    }
    buf[sizeof(buf) - 1] = 0;
    CX_INFO("[probe] row %d %s:%s", row, what, buf);
}

}

void XbGpuProbe(IDirect3DDevice9 *dev)
{
    Probe *p = new Probe;
    IDirect3DSurface9 *oldRt = NULL, *oldDs = NULL;
    D3DSURFACE_PARAMETERS sp;
    D3DVIEWPORT9 vp;
    u8 *phys = NULL, *big = NULL;
    u32 i, k;
    memset(p, 0, sizeof(*p));
    p->dev = dev;

    big = (u8 *)VirtualAlloc(NULL, 24u << 20, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);
    if (big)
    {
        u32 runs = 1, lo = 0xFFFFFFFFu, hi = 0, prev = 0;
        for (i = 0; i < (24u << 20); i += 65536)
        {
            u32 a;
            big[i] = 1;
            a = MmGetPhysicalAddress(big + i);
            if (i && a != prev + 65536) runs++;
            if (a < lo) lo = a;
            if (a > hi) hi = a;
            prev = a;
        }
        CX_INFO("[probe] 24 MB of 64 KB pages at %p: %u physical runs, physical %08X-%08X (span %u MB)", big, runs, lo,
                hi + 65535, (hi + 65536 - lo) >> 20);
    }
    phys = (u8 *)XPhysicalAlloc(65536, MAXULONG_PTR, 4096, PAGE_READWRITE);
    CX_INFO("[probe] XPhysicalAlloc cached block %p: MmGetPhysicalAddress %08X, GPU address %08X", phys,
            phys ? MmGetPhysicalAddress(phys) : 0, phys ? GPU_CONVERT_CPU_TO_GPU_ADDRESS(phys) : 0);

    p->vs = compile_vs(dev, kVs);
    p->ps = compile_ps(dev, kPs);
    memset(&sp, 0, sizeof(sp));
    sp.Base = 2040;
    sp.HierarchicalZBase = 0xFFFFFFFF;
    if (FAILED(dev->CreateRenderTarget(W, H, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, 0, &p->rt, &sp))) p->rt = NULL;
    if (FAILED(dev->CreateTexture(W, H, 1, D3DUSAGE_CPU_CACHED_MEMORY, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &p->tex, NULL)))
        p->tex = NULL;
    if (!p->vs || !p->ps || !p->rt || !p->tex || !phys || !big)
    {
        CX_WARN("[probe] setup failed (vs %p ps %p rt %p tex %p phys %p big %p)", p->vs, p->ps, p->rt, p->tex, phys, big);
        goto done;
    }

    for (i = 0; i < 1024; i++) phys[i] = (u8)i;
    for (i = 0; i < 64; i++) ((float *)(phys + 1024))[i] = 1.5f + (float)i * 0.25f;
    for (i = 0; i < 64; i++) ((u16 *)(phys + 2048))[i] = (u16)(0x8000 + i * 3);
    for (k = 0; k < 4096; k += 128) __dcbst(k, phys);
    __sync();
    for (i = 0; i < 256; i++) big[i] = (u8)(255 - i);
    for (i = 0; i < 256; i++) big[(4u << 20) + 12288 + i] = (u8)(i ^ 0x5A);
    for (k = 0; k < 256; k += 128) __dcbst(k, big);
    for (k = 0; k < 256; k += 128) __dcbst(k, big + (4u << 20) + 12288);
    __sync();

    dev->GetRenderTarget(0, &oldRt);
    dev->GetDepthStencilSurface(&oldDs);
    dev->SetRenderTarget(0, p->rt);
    dev->SetDepthStencilSurface(NULL);
    vp.X = vp.Y = 0;
    vp.Width = W;
    vp.Height = H;
    vp.MinZ = 0;
    vp.MaxZ = 1;
    dev->SetViewport(&vp);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_HALFPIXELOFFSET, TRUE);
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0x11223344u, 1.0f, 0);
    static const char *const kWhat[14] = {
        "control (want s.0.64.128)", "ubyte4 8in32 (memory 0 1 2 3 / 4 5 6 7)", "ubyte4 none", "ubyte4 8in16",
        "ubyte4 16in32", "float1 8in32 (equal, greater, round(4v), 255; want 255.0.6.255 255.0.7.255)", "float1 none",
        "short2 8in32 (hi.lo x, hi.lo y +32768; memory 8000 8003 / 8006 8009)", "short2 8in16", "short2 none",
        "64 KB page (memory 255 254 253 252)", "64 KB page 4 MB + 12 KB in (memory 90 91 88 89)",
        "no dcbst (memory 100 101 102 103)", "index 7 s (memory 0 1 2 3 / 28 29 30 31 / 56 57 58 59)" };
#define ONE(n, ...)                                                                       do                                                                                    {                                                                                         dev->Clear(0, NULL, D3DCLEAR_TARGET, 0x11223344u, 1.0f, 0);                           draw_row(p, 0, __VA_ARGS__);                                                          if (!read_back(p)) log_row(p, 0, kWhat[n], 4);                                        else CX_WARN("[probe] readback failed");                                          } while (0)
    {
        DWORD g = GPU_CONVERT_CPU_TO_GPU_ADDRESS(phys);
        DWORD bigPhys = MmGetPhysicalAddress(big), farPhys = MmGetPhysicalAddress(big + (4u << 20) + 12288);
        ONE(0, g, 65536, D3DDECLTYPE_UBYTE4, GPUENDIAN_8IN32, 0, 1, M_CONTROL);
        ONE(1, g, 65536, D3DDECLTYPE_UBYTE4, GPUENDIAN_8IN32, 0, 1, M_BYTES);
        ONE(2, g, 65536, D3DDECLTYPE_UBYTE4, GPUENDIAN_NONE, 0, 1, M_BYTES);
        ONE(3, g, 65536, D3DDECLTYPE_UBYTE4, GPUENDIAN_8IN16, 0, 1, M_BYTES);
        ONE(4, g, 65536, D3DDECLTYPE_UBYTE4, GPUENDIAN_16IN32, 0, 1, M_BYTES);
        ONE(5, g, 65536, D3DDECLTYPE_FLOAT1, GPUENDIAN_8IN32, 256, 1, M_FLOAT, 1.5f, 0.25f);
        ONE(6, g, 65536, D3DDECLTYPE_FLOAT1, GPUENDIAN_NONE, 256, 1, M_FLOAT, 1.5f, 0.25f);
        ONE(7, g, 65536, D3DDECLTYPE_SHORT2, GPUENDIAN_8IN32, 512, 1, M_SHORTS);
        ONE(8, g, 65536, D3DDECLTYPE_SHORT2, GPUENDIAN_8IN16, 512, 1, M_SHORTS);
        ONE(9, g, 65536, D3DDECLTYPE_SHORT2, GPUENDIAN_NONE, 512, 1, M_SHORTS);
        ONE(10, bigPhys & ~3u, 65536, D3DDECLTYPE_UBYTE4, GPUENDIAN_8IN32, 0, 1, M_BYTES);
        ONE(11, farPhys & ~3u, 4096, D3DDECLTYPE_UBYTE4, GPUENDIAN_8IN32, 0, 1, M_BYTES);
        for (i = 0; i < 256; i++) phys[4096 + i] = (u8)(i + 100);
        ONE(12, g, 65536, D3DDECLTYPE_UBYTE4, GPUENDIAN_8IN32, 1024, 1, M_BYTES);
        ONE(13, g, 65536, D3DDECLTYPE_UBYTE4, GPUENDIAN_8IN32, 0, 7, M_BYTES);
        CX_INFO("[probe] GPU addresses: physical block %08X, big block %08X, big + 4 MB 12 KB %08X", g, bigPhys, farPhys);
    }
    dev->SetRenderTarget(0, oldRt);
    dev->SetDepthStencilSurface(oldDs);
done:
    if (oldRt) oldRt->Release();
    if (oldDs) oldDs->Release();
    if (p->rt) p->rt->Release();
    if (p->tex) p->tex->Release();
    if (p->vs) p->vs->Release();
    if (p->ps) p->ps->Release();
    if (phys) XPhysicalFree(phys);
    if (big) VirtualFree(big, 0, MEM_RELEASE);
    delete p;
    CX_INFO("[probe] done");
}

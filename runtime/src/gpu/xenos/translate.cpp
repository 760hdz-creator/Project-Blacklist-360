#include <windows.h>
#include <d3dcompiler.h>
#include <gpu/xenos/shader_recompiler.h>
#include <gpu/xenos/translate.h>

// SM5 replacement for XenosRecomp's bindless/Vulkan shader_common.h. Texture helpers are macros:
// SM5 only indexes resource arrays with literals, and the translator passes literal slots.
static const char kCommonSm5[] = R"HLSL(
#define FLT_MIN asfloat(0xff7fffff)
#define FLT_MAX asfloat(0x7f7fffff)
#define SPEC_CONSTANT_R11G11B10_NORMAL (1 << 0)
#define SPEC_CONSTANT_ALPHA_TEST       (1 << 1)
#define select(c, a, b) ((c) ? (a) : (b))

cbuffer VertexShaderConstants : register(b0) { float4 g_VSConstants[256]; };
cbuffer PixelShaderConstants : register(b1) { float4 g_PSConstants[256]; };
cbuffer SharedConstants : register(b2)
{
    uint4 g_BoolWords[2];    // bool constants (0x4900), 256 bits
    uint4 g_Loops[8];        // loop constants (0x4908)
    uint4 g_Fetch[48];       // vertex fetch constants (0x4800), 2 dwords per slot
    uint g_SpecConstantsValue;
    float g_AlphaThreshold;
    float2 g_HalfPixelOffset;
    uint g_Vte;              // PA_CL_VTE_CNTL
    float3 g_VpScale;        // PA_CL_VPORT_X/Y/ZSCALE
    float4 g_VpOffset;       // PA_CL_VPORT_X/Y/ZOFFSET, w unused
    float4 g_WindowToNdc;    // x, y: 2 / render target size; z, w: window offset in pixels
    uint g_ColorClamp;       // bit n: oCn goes to a 7e3 target (clamped like the EDRAM store)
    uint g_AlphaFunc;        // RB_COLORCONTROL bits 0-2 (never, <, ==, <=, >, !=, >=, always)
    uint g_Tex3DIs2D;        // bit n: fetch constant n is not a 3D texture (tfetch3D samples g_Tex2D)
    uint g_ParamGen;         // PS param-gen register + 1, 0 = off
    float2 g_PositionScale;  // 1 / (internal resolution scale x MSAA samples) per axis: SV_Position -> guest pixels
    float g_PointSize;       // constant point sprite diameter (guest pixels)
    uint g_PointMinMax;      // PA_SU_POINT_MINMAX raw
    uint4 g_TexSwizzle[8];   // per fetch slot: 0 = none, else 0x1000 | fetch swizzle (resolve copies)
    float4 g_Ucp[6];         // user clip planes PA_CL_UCP_0..5 (guest clip space)
    uint g_UcpEnable;        // bit n: plane n clips (PA_CL_CLIP_CNTL bits 0-5)
    uint g_ExportBase;       // PS memexport window: guest physical byte base of g_Export
    uint g_ExportBytes;      // and its size (0 = no window bound)
    uint g_SharedPad;
    float4 g_ColorExpBias;   // per RT: 2^RB_COLOR_INFO color_exp_bias (EDRAM store scale)
};
// Texture fetch result exponent bias: x 2^exp_adjust (fetch constant dword 3 bits 13-18, signed;
// Xenia applies it to every tfetch). Conviction's HDR resolves (k_16_16_16_16 signed integer,
// copy bias +10) read back with a negative one.
float4 TexExp(float4 v, uint t)
{
    const uint d = 6 * t + 3;
    const int e = int(g_Fetch[d >> 2][d & 3] << 13) >> 26;
    return e ? v * asfloat(0x3F800000 + (e << 23)) : v;
}
// Fetch-constant swizzle for textures bound raw (resolve copies): 0-3 = X-W, 4 = 0, 5 = 1.
float4 TexSwizzle(float4 v, uint t)
{
    v = TexExp(v, t);
    const uint s = g_TexSwizzle[t >> 2][t & 3];
    if (s == 0)
        return v;
    float4 o;
    [unroll] for (uint i = 0; i < 4; i++)
    {
        const uint c = (s >> (i * 3)) & 7;
        o[i] = c < 4 ? v[c] : c == 5 ? 1.0 : 0.0;
    }
    return o;
}
uint g_SpecConstants() { return g_SpecConstantsValue; }
// Alpha test against RB_ALPHA_REF: < 0 = kill (fed to clip()).
float XenosAlphaTest(float a)
{
    float r = g_AlphaThreshold;
    bool ok;
    switch (g_AlphaFunc)
    {
    case 0: ok = false; break;
    case 1: ok = a < r; break;
    case 2: ok = a == r; break;
    case 3: ok = a <= r; break;
    case 4: ok = a > r; break;
    case 5: ok = a != r; break;
    case 6: ok = a >= r; break;
    default: ok = true; break;
    }
    return ok ? 1.0 : -1.0;
}

// Xenos viewport transform (PA_CL_VTE_CNTL: bits 0-5 scale/offset enables, 8 xy not divided
// by w, 9 z not divided, 10 exported w is W itself; clear = it already holds 1/W), then window
// pixels -> host clip space (y down).
static float4 s_GuestPos = 0.0; // exported position before the transform (user clip planes, VS main wrapper)
float4 XenosViewport(float4 p)
{
    s_GuestPos = p;
    uint vte = g_Vte;
    float invW = (vte & 0x400) ? (p.w != 0.0 ? 1.0 / p.w : 1.0) : p.w;
    float w = invW != 0.0 ? 1.0 / invW : 1.0;
    float3 s = p.xyz;
    if (!(vte & 0x100)) s.xy *= invW;
    if (!(vte & 0x200)) s.z *= invW;
    if (vte & 0x01) s.x *= g_VpScale.x;
    if (vte & 0x02) s.x += g_VpOffset.x;
    if (vte & 0x04) s.y *= g_VpScale.y;
    if (vte & 0x08) s.y += g_VpOffset.y;
    if (vte & 0x10) s.z *= g_VpScale.z;
    if (vte & 0x20) s.z += g_VpOffset.z;
    // Far-only depth nudge for non-writing depth tests (sky layers; draw_state.cpp): w = signed epsilon.
    // Only vertices in front of the camera: behind it z/w is negative too, and nudging those (then
    // multiplied by a negative w) tilts near-plane-crossing triangles below their Z prepass depth
    // (Kinshasa alley wall, Iceland ramp, Cozumel floor went black under GEQUAL).
    if (w > 0.0 && (g_VpOffset.w > 0.0 ? s.z < 1e-4 : (g_VpOffset.w < 0.0 && s.z > 1.0 - 1e-4))) s.z += g_VpOffset.w;
    // D3D9 half-pixel offset at internal scale > 1: exact (0.5 guest) except on integer edges,
    // which take 0.5 host pixel so integer-edged rects (the 1x1..16x16 luminance chain) cover
    // exactly the host pixels of the guest pixels they cover at scale 1. Half-integer edges (D3D9
    // quads, e.g. -0.5..255.5 per predicated tile) then keep their last host row/column.
    float2 onEdge = step(abs(s.xy - round(s.xy)), 1e-3);
    s.xy += g_HalfPixelOffset * lerp(1.0, g_PositionScale, onEdge) + g_WindowToNdc.zw;
    return float4((s.x * g_WindowToNdc.x - 1.0) * w, (1.0 - s.y * g_WindowToNdc.y) * w, s.z * w, w);
}

Texture2D<float4> g_Tex2D[32] : register(t0);
Texture3D<float4> g_Tex3D[32] : register(t32);
TextureCube<float4> g_TexCube[32] : register(t64);
ByteAddressBuffer g_Memory : register(t96); // guest physical memory from address 0
SamplerState g_Samp[16] : register(s0);

#ifdef SCDA_LOOP_FALLBACK
#define SCDA_LOOP_ATTR [loop]
#else
#define SCDA_LOOP_ATTR
#endif

// Guest texel size of fetch slot n (fetch constant dword 2: width - 1 bits 0-12, height - 1 bits 13-25) for
// texel offsets, bilinear weights and pixel coordinates. The host size was wrong for resolve copies at an
// internal scale: at Scale 4 the texture is 4x larger, so blur and bloom kernels (offsets in guest texels)
// shrank to a quarter and glows got tight and over-bright. Host size when the slot holds no texture constant.
float2 Dims2DSlot(Texture2D<float4> t, uint n)
{
    const uint d0 = 6 * n, d2 = 6 * n + 2;
    if ((g_Fetch[d0 >> 2][d0 & 3] & 3) == 2)
    {
        const uint size = g_Fetch[d2 >> 2][d2 & 3];
        return float2((size & 0x1FFF) + 1, ((size >> 13) & 0x1FFF) + 1);
    }
    uint w, h;
    t.GetDimensions(w, h);
    return float2(w, h);
}
#define Dims2D(t) Dims2DSlot(g_Tex2D[t], t)

#ifndef SCDA_VERTEX
// PS memexport (eA = r32, eM0-4 = r33-37; Project Zero fresh fb50d74). Stream constant: eA.x = 0x40000000 |
// base >> 2 (bits), eA.y = 2^23 + element index (float add), eA.z = 0x4B000000 | format info (bits 8-13
// format, bit 17 integer), eA.w = 2^23 + a small count. g_Export is a window of guest physical memory
// [g_ExportBase, +g_ExportBytes) the renderer seeds and copies back. Only k_8 (format 2): l3d visibility bytes.
RWByteAddressBuffer g_Export : register(u7);
void MemExport(float4 eA, float4 eM)
{
    const uint info = asuint(eA.z);
    const int index = int(asuint(eA.y)) - 0x4B000000;
    const uint addr = (asuint(eA.x) & 0x3FFFFFFF) * 4 + uint(index) - g_ExportBase;
    if (((info >> 8) & 0x3F) != 2 || index < 0 || addr >= g_ExportBytes)
        return;
    const uint v = (info & 0x20000) ? uint(clamp(eM.x, 0.0, 255.0)) : uint(saturate(eM.x) * 255.0 + 0.5);
    const uint shift = (addr & 3) * 8;
    g_Export.InterlockedAnd(addr & ~3u, ~(0xFFu << shift));
    g_Export.InterlockedOr(addr & ~3u, v << shift);
    g_Export.InterlockedMin(4194296, addr); // written range [min, max] at the buffer's last 8 bytes:
    g_Export.InterlockedMax(4194300, addr); // only that is copied back to guest RAM
}
#endif

// Vertex shaders have no derivatives: sample mip 0 (SCDA_VERTEX is defined by CompileHlsl).
// SCDA_LOOP_FALLBACK (second compile, shader_compiler.cpp): fxc could not unroll a loop holding
// gradient samples (X3511/X3570); the dispatcher is then a real [loop] and samples take mip 0.
#if defined(SCDA_VERTEX) || defined(SCDA_LOOP_FALLBACK)
#define SAMPLE(tex, s, c) tex.SampleLevel(s, c, 0)
#else
#define SAMPLE(tex, s, c) tex.Sample(s, c)
#endif
// 1D textures are bound as one-row 2D textures (DecodeTextureFetch: height 1).
#define tfetch1D(t, s, u) TexSwizzle(SAMPLE(g_Tex2D[t], g_Samp[(s) & 15], float2(u, 0.5)), t)
#define tfetch2D(t, s, uv, off) TexSwizzle(SAMPLE(g_Tex2D[t], g_Samp[(s) & 15], (uv) + (off) / Dims2D(t)), t)
#define tfetch2DBicubic(t, s, uv, off) tfetch2D(t, s, uv, off)
#define getWeights2D(t, s, uv, off) (isnan(uv) ? 0.0 : frac((uv) * Dims2D(t) + (off) - 0.5))
// A 3D fetch of a 2D texture reads slice 0: the 2D binding (g_Tex3D itself is never bound).
#define tfetch3D(t, s, uvw) TexExp((g_Tex3DIs2D >> (t)) & 1 ? SAMPLE(g_Tex2D[t], g_Samp[(s) & 15], (uvw).xy) : SAMPLE(g_Tex3D[t], g_Samp[(s) & 15], uvw), t)
#define tfetchCube(t, s, uvw, cmd) TexExp(SAMPLE(g_TexCube[t], g_Samp[(s) & 15], (uvw).z ? (cmd).cubeMapDirections[1] : (cmd).cubeMapDirections[0]), t)
#define getPixelCoord(t, uv) (Dims2D(t) * (uv))
// Register LOD (SetTextureLod + use_register_lod): an explicit mip level.
#define SAMPLE_LOD(tex, s, c, l) tex.SampleLevel(s, c, l)
#define tfetch2DLod(t, s, uv, off, l) TexSwizzle(SAMPLE_LOD(g_Tex2D[t], g_Samp[(s) & 15], (uv) + (off) / Dims2D(t), l), t)
#define tfetch3DLod(t, s, uvw, l) TexExp((g_Tex3DIs2D >> (t)) & 1 ? SAMPLE_LOD(g_Tex2D[t], g_Samp[(s) & 15], (uvw).xy, l) : SAMPLE_LOD(g_Tex3D[t], g_Samp[(s) & 15], uvw, l), t)
#define tfetchCubeLod(t, s, uvw, cmd, l) TexExp(SAMPLE_LOD(g_TexCube[t], g_Samp[(s) & 15], (uvw).z ? (cmd).cubeMapDirections[1] : (cmd).cubeMapDirections[0], l), t)

struct CubeMapData
{
    float3 cubeMapDirections[2];
    uint cubeMapIndex;
};

// Xenos cube: x = T, y = S, z = 2 * major axis (signed), w = face (Xenia kCube; ties Z > Y > X). The
// fetch samples the saved direction, so w is our direction index instead of the face. Shaders read T/S/ma
// too (Blacklist's water: register LOD = max(T, c)), so they must hold the hardware values.
float4 cube(float4 value, inout CubeMapData cubeMapData)
{
    uint index = cubeMapData.cubeMapIndex;
    // fxc cannot write a local array at a dynamic index inside branches (X3500).
    if (index == 0)
        cubeMapData.cubeMapDirections[0] = value.xyz;
    else
        cubeMapData.cubeMapDirections[1] = value.xyz;
    ++cubeMapData.cubeMapIndex;
    float3 d = value.xyz, a = abs(d);
    float t, sc, ma;
    if (a.z >= a.x && a.z >= a.y)
    {
        t = -d.y; sc = d.z < 0.0 ? -d.x : d.x; ma = d.z;
    }
    else if (a.y >= a.x)
    {
        t = d.y < 0.0 ? -d.z : d.z; sc = d.x; ma = d.y;
    }
    else
    {
        t = -d.y; sc = d.x < 0.0 ? d.z : -d.z; ma = d.x;
    }
    return float4(t, sc, 2.0 * ma, index);
}

float4 dst(float4 src0, float4 src1)
{
    return float4(1.0, src0.y * src1.y, src0.z, src1.w);
}

float4 max4(float4 src0)
{
    return max(max(src0.x, src0.y), max(src0.z, src0.w));
}

float computeMipLevel(float2 pixelCoord)
{
    float2 dx = ddx(pixelCoord);
    float2 dy = ddy(pixelCoord);
    return max(0.0, 0.5 * log2(max(dot(dx, dx), dot(dy, dy))));
}

// GPU endian modes: 0 none, 1 8-in-16, 2 8-in-32, 3 16-in-32.
uint SwapDword(uint v, uint e)
{
    if (e == 1) return ((v >> 8) & 0x00FF00FF) | ((v << 8) & 0xFF00FF00);
    if (e == 2) return (v >> 24) | ((v >> 8) & 0xFF00) | ((v << 8) & 0xFF0000) | (v << 24);
    if (e == 3) return (v >> 16) | (v << 16);
    return v;
}

float Unorm(uint v, uint bits) { return float(v) / float((1u << bits) - 1u); }
float Snorm(uint v, uint bits)
{
    int s = int(v << (32 - bits)) >> (32 - bits);
    return max(float(s) / float((1u << (bits - 1)) - 1u), -1.0);
}
float Sint(uint v, uint bits) { return float(int(v << (32 - bits)) >> (32 - bits)); }
float Comp(uint v, uint bits, uint isSigned, uint normalized)
{
    if (normalized) return isSigned ? Snorm(v, bits) : Unorm(v, bits);
    return isSigned ? Sint(v, bits) : float(v);
}

// Xenos vertex fetch from guest memory. Fetch constant: dword0 = byte address | type,
// dword1 = size | endian; addresses are physical (29 bits). stride/offset are in dwords. Formats: Xenia's VertexFormat values.
float4 FetchVertex(uint slot, float index, int offset, uint stride, uint format, uint isSigned, uint normalized)
{
    uint4 g = g_Fetch[slot >> 1];
    uint2 fc = (slot & 1) ? g.zw : g.xy;
    uint endian = fc.y & 3;
    uint addr = (fc.x & 0x1FFFFFFC) + (uint(max(index, 0.0)) * stride + uint(offset)) * 4; // index: floored/rounded by the caller
    uint4 d;
    d.x = SwapDword(g_Memory.Load(addr), endian);
    d.y = SwapDword(g_Memory.Load(addr + 4), endian);
    d.z = SwapDword(g_Memory.Load(addr + 8), endian);
    d.w = SwapDword(g_Memory.Load(addr + 12), endian);
    switch (format)
    {
    case 6:  // 8_8_8_8
        return float4(Comp(d.x & 0xFF, 8, isSigned, normalized), Comp((d.x >> 8) & 0xFF, 8, isSigned, normalized),
                      Comp((d.x >> 16) & 0xFF, 8, isSigned, normalized), Comp(d.x >> 24, 8, isSigned, normalized));
    case 7:  // 2_10_10_10
        return float4(Comp(d.x & 0x3FF, 10, isSigned, normalized), Comp((d.x >> 10) & 0x3FF, 10, isSigned, normalized),
                      Comp((d.x >> 20) & 0x3FF, 10, isSigned, normalized), Comp(d.x >> 30, 2, isSigned, normalized));
    case 16: // 10_11_11
        return float4(Comp(d.x & 0x3FF, 10, isSigned, normalized), Comp((d.x >> 10) & 0x7FF, 11, isSigned, normalized),
                      Comp(d.x >> 21, 11, isSigned, normalized), 1.0);
    case 17: // 11_11_10
        return float4(Comp(d.x & 0x7FF, 11, isSigned, normalized), Comp((d.x >> 11) & 0x7FF, 11, isSigned, normalized),
                      Comp(d.x >> 22, 10, isSigned, normalized), 1.0);
    case 25: // 16_16
        return float4(Comp(d.x & 0xFFFF, 16, isSigned, normalized), Comp(d.x >> 16, 16, isSigned, normalized), 0.0, 1.0);
    case 26: // 16_16_16_16
        return float4(Comp(d.x & 0xFFFF, 16, isSigned, normalized), Comp(d.x >> 16, 16, isSigned, normalized),
                      Comp(d.y & 0xFFFF, 16, isSigned, normalized), Comp(d.y >> 16, 16, isSigned, normalized));
    case 31: // 16_16_FLOAT
        return float4(f16tof32(d.x), f16tof32(d.x >> 16), 0.0, 1.0);
    case 32: // 16_16_16_16_FLOAT
        return float4(f16tof32(d.x), f16tof32(d.x >> 16), f16tof32(d.y), f16tof32(d.y >> 16));
    case 33: // 32
        return float4(Comp(d.x, 32, isSigned, 0), 0.0, 0.0, 1.0);
    case 34: // 32_32
        return float4(Comp(d.x, 32, isSigned, 0), Comp(d.y, 32, isSigned, 0), 0.0, 1.0);
    case 35: // 32_32_32_32
        return float4(Comp(d.x, 32, isSigned, 0), Comp(d.y, 32, isSigned, 0), Comp(d.z, 32, isSigned, 0), Comp(d.w, 32, isSigned, 0));
    case 36: // 32_FLOAT
        return float4(asfloat(d.x), 0.0, 0.0, 1.0);
    case 37: // 32_32_FLOAT
        return float4(asfloat(d.x), asfloat(d.y), 0.0, 1.0);
    case 57: // 32_32_32_FLOAT
        return float4(asfloat(d.x), asfloat(d.y), asfloat(d.z), 1.0);
    case 38: // 32_32_32_32_FLOAT
    default:
        return asfloat(d);
    }
}
)HLSL";

static std::string BuildInclude()
{
    std::string s = kCommonSm5;
    char line[512];
    // Bool constants b0..b255 and literal texture/sampler slots used by the translator.
    for (int n = 0; n < 256; n++)
    {
        snprintf(line, sizeof(line), "#define b%d ((g_BoolWords[%d][%d] >> %d) & 1)\n", n, n >> 7, (n >> 5) & 3, n & 31);
        s += line;
    }
    // Loop constants i0..i31 (Xenia: count bits 0-7, aL start 8-15, signed step 16-23).
    for (int n = 0; n < 32; n++)
    {
        snprintf(line, sizeof(line), "#define i%d int4(g_Loops[%d][%d] & 0xFF, (g_Loops[%d][%d] >> 8) & 0xFF, int(g_Loops[%d][%d] << 8) >> 24, 0)\n",
            n, n >> 2, n & 3, n >> 2, n & 3, n >> 2, n & 3);
        s += line;
    }
    for (int n = 0; n < 32; n++)
    {
        snprintf(line, sizeof(line),
            "#define s%d_Texture2DDescriptorIndex %d\n#define s%d_Texture3DDescriptorIndex %d\n"
            "#define s%d_TextureCubeDescriptorIndex %d\n#define s%d_SamplerDescriptorIndex %d\n"
            "#define s%d_Texture1DDescriptorIndex %d\n",
            n, n, n, n, n, n, n, n, n, n);
        s += line;
    }
    return s;
}

TranslateResult TranslateShader(const ShaderBlob& blob)
{
    TranslateResult r;
    size_t dwords = blob.ucode.size();
    // Control flow comes in 3-dword pairs; anything shorter or ragged is not valid microcode.
    if (dwords < 3 || dwords % 3)
    {
        r.error = "microcode size " + std::to_string(dwords) + " dwords is not a whole number of 3-dword groups";
        return r;
    }
    // Big-endian copy. recompileBody rejects exec addresses past the end; the CF walk stays inside.
    std::vector<be<uint32_t>> code(dwords);
    for (size_t i = 0; i < dwords; i++)
        code[i].value = byteSwap(blob.ucode[i]);
    static const std::string include = BuildInclude();
    ShaderRecompiler rec;
    rec.recompileRaw(code.data(), uint32_t(dwords * 4), blob.type == ShaderType::Pixel, include);
    if (!rec.error.empty())
    {
        r.error = rec.error;
        return r;
    }
    r.hlsl = std::move(rec.out);
    if (blob.type == ShaderType::Vertex)
    {
        // Wrap main: user clip planes (PA_CL_UCP) as clip distances of the exported position, e.g.
        // the water reflection/refraction passes (plane 0) that must not show what lies past the surface.
        size_t at = r.hlsl.find("void main(");
        if (at != std::string::npos)
        {
            r.hlsl.replace(at, 10, "void xenos_main(");
            // Memory export (eA/eM# written): each written eM# is appended to g_MemExportLog as
            // {eA bits, k, eM# bits}; the renderer applies them to guest memory after the draw (format
            // packing, endian, bounds on the CPU). Counter (bytes) at 0, records from 16.
            size_t uses = 0;
            for (size_t p = r.hlsl.find("oMemExport3"); p != std::string::npos; p = r.hlsl.find("oMemExport3", p + 1))
                uses++;
            r.memexport = uses > 12; // 6 declarations + 6 initialisations
            if (r.memexport)
                r.hlsl += R"HLSL(
RWByteAddressBuffer g_MemExportLog : register(u7);
void MemExportRecord(uint k, float4 m)
{
    if (asuint(m.x) == 0x7FA0BEEFu || asuint(oMemExport32.x) == 0x7FA0BEEFu)
        return;
    uint at;
    g_MemExportLog.InterlockedAdd(0, 36, at);
    at += 16;
    if (at + 36 > (4u << 20))
        return;
    g_MemExportLog.Store4(at, asuint(oMemExport32));
    g_MemExportLog.Store(at + 16, k);
    g_MemExportLog.Store4(at + 20, asuint(m));
}
#define MEMEXPORT_FLUSH MemExportRecord(0, oMemExport33); MemExportRecord(1, oMemExport34); MemExportRecord(2, oMemExport35); MemExportRecord(3, oMemExport36); MemExportRecord(4, oMemExport37);
)HLSL";
            else
                r.hlsl += "\n#define MEMEXPORT_FLUSH\n";
            r.hlsl += R"HLSL(
void main(in uint iVertexId : SV_VertexID, out float4 oPos : SV_Position, out float4 oT[16] : TEXCOORD0, out float4 oPts : POINTSIZE,
    out float4 oClip0 : SV_ClipDistance0, out float2 oClip1 : SV_ClipDistance1)
{
    xenos_main(iVertexId, oPos, oT, oPts);
    MEMEXPORT_FLUSH
    float d[6];
    [unroll] for (uint i = 0; i < 6; i++)
        d[i] = (g_UcpEnable >> i) & 1 ? dot(s_GuestPos, g_Ucp[i]) : 0.0;
    oClip0 = float4(d[0], d[1], d[2], d[3]);
    oClip1 = float2(d[4], d[5]);
}
)HLSL";
        }
    }
    if (blob.type == ShaderType::Pixel)
    {
        // Wrap main: clamp outputs bound to 7e3 targets (the host target is FP16).
        size_t at = r.hlsl.find("void main(");
        if (at != std::string::npos)
        {
            r.hlsl.replace(at, 10, "void xenos_main(");
            // Param gen for memexport shaders: the guest-integer pixel (Blacklist/Conviction l3d visibility PS
            // indexes objects by x + 256 y; pixel (0, 0) must give object 0). Others: the pixel centre.
            // Depth export (oDepth written): it was a local of xenos_main and never reached the target, so a
            // depth-restore quad (Blacklist draw 470: G-buffer depth back into EDRAM) wrote its own z, 0.
            // Such shaders get a file-scope oDepth and an SV_Depth output; others keep early depth.
            size_t depthUses = 0;
            for (size_t p = r.hlsl.find("oDepth"); p != std::string::npos; p = r.hlsl.find("oDepth", p + 1))
                depthUses++;
            const std::string kDecl = "\tfloat oDepth = 0.0;";
            if (depthUses > 1 && r.hlsl.find(kDecl) != std::string::npos)
            {
                r.hlsl.replace(r.hlsl.find(kDecl), kDecl.size(), "\toDepth = 0.0;");
                r.hlsl.insert(r.hlsl.find("void xenos_main("), "static float oDepth;\n");
                r.hlsl += "\n#define PS_DEPTH_PARAM , out float oDepthOut : SV_Depth\n#define PS_DEPTH_STORE oDepthOut = oDepth;\n";
            }
            else
                r.hlsl += "\n#define PS_DEPTH_PARAM\n#define PS_DEPTH_STORE\n";
            if (r.hlsl.find("MemExport(r32") != std::string::npos)
                r.hlsl += "\n#define PARAM_GEN_POS(p) floor((p) * g_PositionScale)\n";
            else
                r.hlsl += "\n#define PARAM_GEN_POS(p) ((p) * g_PositionScale)\n";
            r.hlsl += R"HLSL(
// 7e3 store: rgb [0, 31.875], 7-bit mantissa (steps of 1/512 below 0.25), 2-bit alpha. Bits 4-7 also round
// rgb to the 7e3 steps (near-black values become 0 as in EDRAM; the FP16 host target kept them).
float3 Round7e3(float3 v) { float3 s = exp2(floor(log2(max(v, 0.25))) - 7.0); return round(v / s) * s; }
float4 Clamp7e3(float4 c, uint n)
{
    if (!((g_ColorClamp >> n) & 1))
        return c;
    c = float4(clamp(c.rgb, 0.0, 31.875), saturate(c.a));
    if ((g_ColorClamp >> (n + 4)) & 1)
        c.rgb = Round7e3(c.rgb);
    return c;
}
void main(in float4 iPos : SV_Position, in float4 iT[16] : TEXCOORD0, in bool iFace : SV_IsFrontFace,
    out float4 oC0 : SV_Target0, out float4 oC1 : SV_Target1, out float4 oC2 : SV_Target2, out float4 oC3 : SV_Target3 PS_DEPTH_PARAM)
{
    // Param gen: pixel position (guest pixels) in xy; zw keep the point sprite coordinate the point
    // geometry shader wrote there (0 for other primitives).
    float4 t[16] = iT;
    if (g_ParamGen)
        t[g_ParamGen - 1] = float4(PARAM_GEN_POS(iPos.xy), iT[g_ParamGen - 1].zw);
    xenos_main(float4(iPos.xy * g_PositionScale, iPos.zw), t, iFace, oC0, oC1, oC2, oC3);
    PS_DEPTH_STORE
    // Exponent bias after the alpha test (xenos_main), before the 7e3 clamp and blending (Xenia).
    oC0 *= g_ColorExpBias.x; oC1 *= g_ColorExpBias.y; oC2 *= g_ColorExpBias.z; oC3 *= g_ColorExpBias.w;
    oC0 = Clamp7e3(oC0, 0); oC1 = Clamp7e3(oC1, 1); oC2 = Clamp7e3(oC2, 2); oC3 = Clamp7e3(oC3, 3);
}
)HLSL";
        }
    }
    r.ok = true;
    return r;
}

std::vector<uint8_t> CompileHlsl(const std::string& hlsl, bool pixel, std::string* error)
{
    return CompileHlsl(hlsl, pixel ? "ps_5_0" : "vs_5_0", error);
}

std::vector<uint8_t> CompileHlsl(const std::string& hlsl, const char* profile, std::string* error)
{
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    static const D3D_SHADER_MACRO kVertexDefines[] = { { "SCDA_VERTEX", "1" }, { nullptr, nullptr } };
    const bool vertex = profile[0] == 'v';
    HRESULT hr = D3DCompile(hlsl.data(), hlsl.size(), "shader.hlsl", vertex ? kVertexDefines : nullptr, nullptr, "main",
        profile, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &errors);
    std::vector<uint8_t> out;
    if (SUCCEEDED(hr) && code)
        out.assign((uint8_t*)code->GetBufferPointer(), (uint8_t*)code->GetBufferPointer() + code->GetBufferSize());
    if (error)
        *error = errors ? std::string((const char*)errors->GetBufferPointer(), errors->GetBufferSize()) : "";
    if (code)
        code->Release();
    if (errors)
        errors->Release();
    return out;
}

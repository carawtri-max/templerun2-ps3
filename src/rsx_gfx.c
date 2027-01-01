#include "tr2.h"
#include "tr_vert_vpo.h"
#include "tr_frag_fpo.h"
#include <rsx/rsx.h>
#include <rsx/gcm_sys.h>
#include <sysutil/video.h>
#include <sysutil/sysutil.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

volatile int g_app_running = 1;
int g_scr_w = 1280, g_scr_h = 720;

static gcmContextData *ctx = NULL;
static void *host_addr = NULL;
static void *fb_buf[2];
static u32 fb_offset[2];
static u32 fb_pitch = 0;
static void *depth_buf = NULL;
static u32 depth_offset = 0, depth_pitch = 0;
static int cur_fb = 0, first_frame = 1;

static rsxVertexProgram *vpo = NULL;
static rsxFragmentProgram *fpo = NULL;
static void *vp_ucode = NULL, *fp_vram = NULL;
static u32 fp_offset = 0;
static rsxProgramConst *c_mvp = NULL, *c_mv = NULL, *c_fog = NULL, *c_fogc = NULL, *c_uv = NULL;

static Mat4 g_vp, g_view, g_ortho;
static const T2Tex *g_bound_tex = NULL;
static const T2Tex *g_bound_lm = NULL;
static T2Tex g_white_tex;

#define HUD_MAX_VERTS 16384
static RsxVert *hud_vb[2];
static u32 hud_voff[2];
static u32 hud_count = 0;
static RsxVert hud_ram[HUD_MAX_VERTS];

static void sysutil_cb(u64 status, u64 param, void *userdata) {
    (void)param; (void)userdata;
    if (status == SYSUTIL_EXIT_GAME) g_app_running = 0;
}

void m4_ident(Mat4 *o) {
    memset(o->m, 0, sizeof o->m);
    o->m[0] = o->m[5] = o->m[10] = o->m[15] = 1.0f;
}

void m4_mul(Mat4 *o, const Mat4 *a, const Mat4 *b) {
    Mat4 r;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            r.m[i * 4 + j] =
                a->m[i * 4 + 0] * b->m[0 * 4 + j] +
                a->m[i * 4 + 1] * b->m[1 * 4 + j] +
                a->m[i * 4 + 2] * b->m[2 * 4 + j] +
                a->m[i * 4 + 3] * b->m[3 * 4 + j];
        }
    }
    *o = r;
}

void m4_persp(Mat4 *o, float fovy_rad, float aspect, float zn, float zf) {
    float f = 1.0f / tanf(fovy_rad * 0.5f);
    memset(o->m, 0, sizeof o->m);
    o->m[0]  = f / aspect;
    o->m[5]  = f;
    o->m[10] = (zf + zn) / (zn - zf);
    o->m[11] = (2.0f * zf * zn) / (zn - zf);
    o->m[14] = -1.0f;
}

void m4_ortho(Mat4 *o, float l, float r, float b, float t, float zn, float zf) {
    memset(o->m, 0, sizeof o->m);
    o->m[0]  = 2.0f / (r - l);
    o->m[3]  = -(r + l) / (r - l);
    o->m[5]  = 2.0f / (t - b);
    o->m[7]  = -(t + b) / (t - b);
    o->m[10] = -2.0f / (zf - zn);
    o->m[11] = -(zf + zn) / (zf - zn);
    o->m[15] = 1.0f;
}

void m4_lookat(Mat4 *o, float ex, float ey, float ez, float cx, float cy, float cz, float ux, float uy, float uz) {
    float fx = cx - ex, fy = cy - ey, fz = cz - ez;
    float fl = sqrtf(fx * fx + fy * fy + fz * fz);
    if (fl > 1e-6f) { fx /= fl; fy /= fl; fz /= fl; }
    float sx = fy * uz - fz * uy, sy = fz * ux - fx * uz, sz = fx * uy - fy * ux;
    float sl = sqrtf(sx * sx + sy * sy + sz * sz);
    if (sl > 1e-6f) { sx /= sl; sy /= sl; sz /= sl; }
    float vx = sy * fz - sz * fy, vy = sz * fx - sx * fz, vz = sx * fy - sy * fx;
    o->m[0]  = sx;  o->m[1]  = sy;  o->m[2]  = sz;  o->m[3]  = -(sx * ex + sy * ey + sz * ez);
    o->m[4]  = vx;  o->m[5]  = vy;  o->m[6]  = vz;  o->m[7]  = -(vx * ex + vy * ey + vz * ez);
    o->m[8]  = -fx; o->m[9]  = -fy; o->m[10] = -fz; o->m[11] =  (fx * ex + fy * ey + fz * ez);
    o->m[12] = 0;   o->m[13] = 0;   o->m[14] = 0;   o->m[15] = 1.0f;
}

void m4_trs(Mat4 *o, float tx, float ty, float tz, float rx, float ry, float rz, float sx, float sy, float sz) {
    float cx = cosf(rx), snx = sinf(rx);
    float cy = cosf(ry), sny = sinf(ry);
    float cz = cosf(rz), snz = sinf(rz);
    float r00 = cy * cz + sny * snx * snz;
    float r01 = -cy * snz + sny * snx * cz;
    float r02 = sny * cx;
    float r10 = cx * snz;
    float r11 = cx * cz;
    float r12 = -snx;
    float r20 = -sny * cz + cy * snx * snz;
    float r21 = sny * snz + cy * snx * cz;
    float r22 = cy * cx;

    o->m[0]  = r00 * sx; o->m[1]  = r01 * sy; o->m[2]  = r02 * sz; o->m[3]  = tx;
    o->m[4]  = r10 * sx; o->m[5]  = r11 * sy; o->m[6]  = r12 * sz; o->m[7]  = ty;
    o->m[8]  = r20 * sx; o->m[9]  = r21 * sy; o->m[10] = r22 * sz; o->m[11] = tz;
    o->m[12] = 0.0f;     o->m[13] = 0.0f;     o->m[14] = 0.0f;     o->m[15] = 1.0f;
}

void gfx_init(void) {
    sysUtilRegisterCallback(0, sysutil_cb, NULL);
    host_addr = memalign(1024 * 1024, 0x100000);
    rsxInit(&ctx, 0x10000, 0x100000, host_addr);

    videoState state;
    videoGetState(0, 0, &state);
    videoResolution res;
    videoGetResolution(state.displayMode.resolution, &res);
    g_scr_w = res.width;
    g_scr_h = res.height;

    videoConfiguration vconfig;
    memset(&vconfig, 0, sizeof vconfig);
    vconfig.resolution = state.displayMode.resolution;
    vconfig.format = VIDEO_BUFFER_FORMAT_XRGB;
    vconfig.pitch = g_scr_w * 4;
    videoConfigure(0, &vconfig, NULL, 0);
    videoGetState(0, 0, &state);
    gcmSetFlipMode(GCM_FLIP_VSYNC);

    fb_pitch = g_scr_w * 4;
    depth_pitch = g_scr_w * 4;
    for (int i = 0; i < 2; i++) {
        fb_buf[i] = rsxMemalign(64, (size_t)fb_pitch * g_scr_h);
        rsxAddressToOffset(fb_buf[i], &fb_offset[i]);
        gcmSetDisplayBuffer(i, fb_offset[i], fb_pitch, g_scr_w, g_scr_h);
        hud_vb[i] = (RsxVert *)rsxMemalign(64, HUD_MAX_VERTS * sizeof(RsxVert));
        rsxAddressToOffset(hud_vb[i], &hud_voff[i]);
    }
    depth_buf = rsxMemalign(64, (size_t)depth_pitch * g_scr_h);
    rsxAddressToOffset(depth_buf, &depth_offset);

    vpo = (rsxVertexProgram *)tr_vert_vpo;
    fpo = (rsxFragmentProgram *)tr_frag_fpo;
    u32 vp_size = 0, fp_size = 0;
    void *fp_ucode = NULL;
    rsxVertexProgramGetUCode(vpo, &vp_ucode, &vp_size);
    rsxFragmentProgramGetUCode(fpo, &fp_ucode, &fp_size);
    fp_vram = rsxMemalign(64, fp_size);
    memcpy(fp_vram, fp_ucode, fp_size);
    __asm__ volatile("eieio" ::: "memory");
    rsxAddressToOffset(fp_vram, &fp_offset);

    c_mvp  = rsxVertexProgramGetConst(vpo, "mvp");
    c_mv   = rsxVertexProgramGetConst(vpo, "mv");
    c_fog  = rsxVertexProgramGetConst(vpo, "fogP");
    c_fogc = rsxVertexProgramGetConst(vpo, "fogC");
    c_uv   = rsxVertexProgramGetConst(vpo, "uvSO");

    g_white_tex.w = 4; g_white_tex.h = 4;
    g_white_tex.vram = (u32 *)rsxMemalign(128, 4 * 4 * 4);
    for (int i = 0; i < 16; i++) g_white_tex.vram[i] = 0xFFFFFFFFu;
    __asm__ volatile("eieio" ::: "memory");
    rsxAddressToOffset(g_white_tex.vram, &g_white_tex.offset);
    g_white_tex.ok = 1;

    m4_ortho(&g_ortho, -1280.0f * 0.06f, 1280.0f * 1.06f, 720.0f * 1.06f, -720.0f * 0.06f, -1.0f, 1.0f);
    m4_ident(&g_vp);
    cur_fb = 0;
    first_frame = 1;
    {
        FILE *lf = fopen("/dev_hdd0/game/TRUN00002/USRDIR/tr2_log.txt", "a");
        if (lf) {
            u32 *fpw = (u32 *)fp_vram;
            fprintf(lf, "gfx: %dx%d fb0=%p(0x%X) vp=%p(%uB) fp=%p(%uB,0x%X) fp0=%08X:%08X mvp=%p mv=%p fogP=%p fogC=%p uv=%p\n",
                g_scr_w, g_scr_h, fb_buf[0], fb_offset[0], vp_ucode, vp_size, fp_vram, fp_size, fp_offset,
                (fpw && fp_size >= 8) ? fpw[0] : 0, (fpw && fp_size >= 8) ? fpw[1] : 0,
                c_mvp, c_mv, c_fog, c_fogc, c_uv);
            fclose(lf);
        }
    }
}

void gfx_term(void) {
    if (ctx) rsxFinish(ctx, 1);
    sysUtilUnregisterCallback(0);
}

void gfx_begin(u32 clear_argb) {
    sysUtilCheckCallback();
    if (!first_frame) {
        int wt = 0;
        while (gcmGetFlipStatus() != 0 && wt++ < 500) {
            sysUtilCheckCallback();
            if (!g_app_running) return;
            usleep(200);
        }
    }
    gcmResetFlipStatus();

    gcmSurface sf;
    memset(&sf, 0, sizeof sf);
    sf.colorFormat = GCM_SURFACE_A8R8G8B8;
    sf.colorTarget = GCM_SURFACE_TARGET_0;
    sf.colorLocation[0] = GCM_LOCATION_RSX;
    sf.colorOffset[0] = fb_offset[cur_fb];
    sf.colorPitch[0] = fb_pitch;
    for (int i = 1; i < 4; i++) {
        sf.colorLocation[i] = GCM_LOCATION_RSX;
        sf.colorPitch[i] = 64;
    }
    sf.depthFormat = GCM_SURFACE_ZETA_Z24S8;
    sf.depthLocation = GCM_LOCATION_RSX;
    sf.depthOffset = depth_offset;
    sf.depthPitch = depth_pitch;
    sf.type = GCM_SURFACE_TYPE_LINEAR;
    sf.antiAlias = GCM_SURFACE_CENTER_1;
    sf.width = g_scr_w;
    sf.height = g_scr_h;
    rsxSetSurface(ctx, &sf);

    f32 scale[4]  = { g_scr_w * 0.5f, -g_scr_h * 0.5f, 0.5f, 0.0f };
    f32 offset[4] = { g_scr_w * 0.5f,  g_scr_h * 0.5f, 0.5f, 0.0f };
    rsxSetViewport(ctx, 0, 0, g_scr_w, g_scr_h, 0.0f, 1.0f, scale, offset);
    rsxSetScissor(ctx, 0, 0, g_scr_w, g_scr_h);

    rsxSetClearDepthStencil(ctx, 0xffffff00);
    rsxSetColorMask(ctx, GCM_COLOR_MASK_R | GCM_COLOR_MASK_G | GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
    rsxSetClearColor(ctx, clear_argb);
    rsxClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A | GCM_CLEAR_Z | GCM_CLEAR_S);

    rsxSetDepthTestEnable(ctx, GCM_TRUE);
    rsxSetDepthFunc(ctx, GCM_LEQUAL);
    rsxSetDepthWriteEnable(ctx, GCM_TRUE);
    rsxSetCullFaceEnable(ctx, GCM_FALSE);
    rsxSetUserClipPlaneControl(ctx, 0, 0, 0, 0, 0, 0);
    rsxSetZMinMaxControl(ctx, GCM_TRUE, GCM_FALSE, GCM_FALSE);
    rsxSetBlendEnable(ctx, GCM_TRUE);
    rsxSetBlendFunc(ctx, GCM_SRC_ALPHA, GCM_ONE_MINUS_SRC_ALPHA, GCM_SRC_ALPHA, GCM_ONE_MINUS_SRC_ALPHA);
    rsxSetBlendEquation(ctx, GCM_FUNC_ADD, GCM_FUNC_ADD);
    rsxSetAlphaTestEnable(ctx, GCM_TRUE);
    rsxSetAlphaFunc(ctx, GCM_GREATER, 0x80);

    rsxLoadVertexProgram(ctx, vpo, vp_ucode);
    rsxLoadFragmentProgramLocation(ctx, fpo, fp_offset, GCM_LOCATION_RSX);

    float uv_id[4] = { 1.0f, 1.0f, 0.0f, 0.0f };
    float fog_p[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float fog_c[4] = { 0.45f, 0.72f, 0.96f, 1.0f };
    Mat4 id; m4_ident(&id);
    if (c_mv)   rsxSetVertexProgramParameter(ctx, vpo, c_mv, id.m);
    if (c_fog)  rsxSetVertexProgramParameter(ctx, vpo, c_fog, fog_p);
    if (c_fogc) rsxSetVertexProgramParameter(ctx, vpo, c_fogc, fog_c);
    if (c_uv)   rsxSetVertexProgramParameter(ctx, vpo, c_uv, uv_id);

    rsxInvalidateTextureCache(ctx, GCM_INVALIDATE_TEXTURE);
    g_bound_tex = NULL;
}

void gfx_end(void) {
    gcmSetFlip(ctx, cur_fb);
    rsxFlushBuffer(ctx);
    gcmSetWaitFlip(ctx);
    cur_fb ^= 1;
    first_frame = 0;
}

void gfx_set_3d(const Mat4 *vp, const Mat4 *view) { g_vp = *vp; g_view = *view; }
void gfx_set_fog(int enable) {
    float fog_p[4] = { 26.0f, 1.0f / 80.0f, enable ? 0.78f : 0.0f, 0.0f };
    float fog_c[4] = { 0.34f, 0.62f, 0.88f, 1.0f };
    if (c_fog)  rsxSetVertexProgramParameter(ctx, vpo, c_fog, fog_p);
    if (c_fogc) rsxSetVertexProgramParameter(ctx, vpo, c_fogc, fog_c);
}

void gfx_set_depth(int test_en, int write_en) {
    rsxSetDepthTestEnable(ctx, test_en ? GCM_TRUE : GCM_FALSE);
    rsxSetDepthWriteEnable(ctx, write_en ? GCM_TRUE : GCM_FALSE);
}

void gfx_bind_tex(const T2Tex *t) {
    if (!t || !t->ok) t = &g_white_tex;
    if (g_bound_tex == t) return;
    g_bound_tex = t;

    gcmTexture tex;
    memset(&tex, 0, sizeof tex);
    tex.format = GCM_TEXTURE_FORMAT_A8R8G8B8 | GCM_TEXTURE_FORMAT_LIN;
    tex.mipmap = 1;
    tex.dimension = GCM_TEXTURE_DIMS_2D;
    tex.cubemap = GCM_FALSE;
    tex.remap =
        (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_B_SHIFT) |
        (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_G_SHIFT) |
        (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_R_SHIFT) |
        (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_A_SHIFT) |
        (GCM_TEXTURE_REMAP_COLOR_B << GCM_TEXTURE_REMAP_COLOR_B_SHIFT) |
        (GCM_TEXTURE_REMAP_COLOR_G << GCM_TEXTURE_REMAP_COLOR_G_SHIFT) |
        (GCM_TEXTURE_REMAP_COLOR_R << GCM_TEXTURE_REMAP_COLOR_R_SHIFT) |
        (GCM_TEXTURE_REMAP_COLOR_A << GCM_TEXTURE_REMAP_COLOR_A_SHIFT);
    tex.width = t->w;
    tex.height = t->h;
    tex.depth = 1;
    tex.location = GCM_LOCATION_RSX;
    tex.pitch = t->w * 4;
    tex.offset = t->offset;

    rsxLoadTexture(ctx, 0, &tex);
    rsxTextureControl(ctx, 0, GCM_TRUE, 0 << 8, 12 << 8, GCM_TEXTURE_MAX_ANISO_4);
    rsxTextureFilter(ctx, 0, 0, GCM_TEXTURE_LINEAR, GCM_TEXTURE_LINEAR, GCM_TEXTURE_CONVOLUTION_QUINCUNX);
    rsxTextureWrapMode(ctx, 0, GCM_TEXTURE_REPEAT, GCM_TEXTURE_REPEAT, GCM_TEXTURE_CLAMP_TO_EDGE, 0, GCM_TEXTURE_ZFUNC_LESS, 0);
}


void gfx_bind_lightmap(const T2Tex *t) {
    if (!t || !t->ok) t = &g_white_tex;
    if (g_bound_lm == t) return;
    g_bound_lm = t;
    gcmTexture tex;
    memset(&tex, 0, sizeof tex);
    tex.format = GCM_TEXTURE_FORMAT_A8R8G8B8 | GCM_TEXTURE_FORMAT_LIN;
    tex.mipmap = 1;
    tex.dimension = GCM_TEXTURE_DIMS_2D;
    tex.cubemap = GCM_FALSE;
    tex.remap =
        (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_B_SHIFT) |
        (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_G_SHIFT) |
        (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_R_SHIFT) |
        (GCM_TEXTURE_REMAP_TYPE_REMAP << GCM_TEXTURE_REMAP_TYPE_A_SHIFT) |
        (GCM_TEXTURE_REMAP_COLOR_B << GCM_TEXTURE_REMAP_COLOR_B_SHIFT) |
        (GCM_TEXTURE_REMAP_COLOR_G << GCM_TEXTURE_REMAP_COLOR_G_SHIFT) |
        (GCM_TEXTURE_REMAP_COLOR_R << GCM_TEXTURE_REMAP_COLOR_R_SHIFT) |
        (GCM_TEXTURE_REMAP_COLOR_A << GCM_TEXTURE_REMAP_COLOR_A_SHIFT);
    tex.width = t->w; tex.height = t->h; tex.depth = 1;
    tex.location = GCM_LOCATION_RSX; tex.pitch = t->w * 4; tex.offset = t->offset;
    rsxLoadTexture(ctx, 1, &tex);
    rsxTextureControl(ctx, 1, GCM_TRUE, 0 << 8, 12 << 8, GCM_TEXTURE_MAX_ANISO_4);
    rsxTextureFilter(ctx, 1, 0, GCM_TEXTURE_LINEAR, GCM_TEXTURE_LINEAR, GCM_TEXTURE_CONVOLUTION_QUINCUNX);
    rsxTextureWrapMode(ctx, 1, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE, 0, GCM_TEXTURE_ZFUNC_LESS, 0);
}

void gfx_draw_mesh(const T2Mesh *m, const Mat4 *model) {
    if (!m || !m->ok || !m->nverts) return;
    Mat4 mvp, mv;
    m4_mul(&mvp, &g_vp, model);
    m4_mul(&mv, &g_view, model);
    if (c_mvp) rsxSetVertexProgramParameter(ctx, vpo, c_mvp, mvp.m);
    if (c_mv)  rsxSetVertexProgramParameter(ctx, vpo, c_mv, mv.m);
    rsxBindVertexArrayAttrib(ctx, 0, 0, m->voff + 0,  sizeof(RsxVert), 3, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(ctx, 3, 0, m->voff + 12, sizeof(RsxVert), 4, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(ctx, 8, 0, m->voff + 28, sizeof(RsxVert), 2, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(ctx, 9, 0, m->voff + 36, sizeof(RsxVert), 2, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxDrawVertexArray(ctx, GCM_TYPE_TRIANGLES, 0, m->nverts);
}

typedef struct __attribute__((packed)) {
    float x, y, z, u, v;
    u8 r, g, b, a;
} DiskVert;

typedef struct __attribute__((packed)) {
    float x, y, z, u, v, u2, v2;
    u8 r, g, b, a;
} DiskVert2;

int mesh_load(T2Mesh *out, const char *rel_path) {
    memset(out, 0, sizeof *out);
    char path[256];
    snprintf(path, sizeof path, "%s/%s", DATA_ROOT, rel_path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    u32 hdr[2];
    if (fread(hdr, 4, 2, f) != 2) { fclose(f); return 0; }
    int is_v2 = (memcmp(&hdr[0], "T2M2", 4) == 0);
    int is_v1 = (memcmp(&hdr[0], "T2MS", 4) == 0);
    if (!is_v1 && !is_v2) { fclose(f); return 0; }
    u32 flags = 0;
    if (is_v2 && fread(&flags, 4, 1, f) != 1) { fclose(f); return 0; }
    float bbox[6];
    if (fread(bbox, 4, 6, f) != 6) { fclose(f); return 0; }
    u32 nv = hdr[1];
    if (!nv || nv > 200000) { fclose(f); return 0; }

    RsxVert *vb = (RsxVert *)rsxMemalign(64, (size_t)nv * sizeof(RsxVert));
    if (!vb) { fclose(f); return 0; }

    if (is_v2) {
        DiskVert2 chunk[512];
        u32 done = 0;
        while (done < nv) {
            u32 n = nv - done; if (n > 512) n = 512;
            if (fread(chunk, sizeof(DiskVert2), n, f) != n) { fclose(f); return 0; }
            for (u32 i = 0; i < n; i++) {
                RsxVert *d = &vb[done + i];
                d->x = chunk[i].x; d->y = chunk[i].y; d->z = chunk[i].z;
                d->r = chunk[i].r * (1.0f / 255.0f);
                d->g = chunk[i].g * (1.0f / 255.0f);
                d->b = chunk[i].b * (1.0f / 255.0f);
                d->a = chunk[i].a * (1.0f / 255.0f);
                d->u = chunk[i].u; d->v = chunk[i].v;
                d->u2 = chunk[i].u2; d->v2 = chunk[i].v2;
            }
            done += n;
        }
        out->has_lm = (flags & 1) ? 1 : 0;
    } else {
        DiskVert chunk[512];
        u32 done = 0;
        while (done < nv) {
            u32 n = nv - done; if (n > 512) n = 512;
            if (fread(chunk, sizeof(DiskVert), n, f) != n) { fclose(f); return 0; }
            for (u32 i = 0; i < n; i++) {
                RsxVert *d = &vb[done + i];
                d->x = chunk[i].x; d->y = chunk[i].y; d->z = chunk[i].z;
                d->r = chunk[i].r * (1.0f / 255.0f);
                d->g = chunk[i].g * (1.0f / 255.0f);
                d->b = chunk[i].b * (1.0f / 255.0f);
                d->a = chunk[i].a * (1.0f / 255.0f);
                d->u = chunk[i].u; d->v = chunk[i].v;
                d->u2 = 0.5f; d->v2 = 0.5f;
            }
            done += n;
        }
    }
    fclose(f);
    __asm__ volatile("eieio" ::: "memory");
    out->vb = vb; out->nverts = nv;
    out->min_x = bbox[0]; out->min_y = bbox[1]; out->min_z = bbox[2];
    out->max_x = bbox[3]; out->max_y = bbox[4]; out->max_z = bbox[5];
    rsxAddressToOffset(vb, &out->voff);
    rsxInvalidateVertexCache(ctx);
    out->ok = 1;
    return 1;
}

int tex_load(T2Tex *out, const char *rel_path) {
    memset(out, 0, sizeof *out);
    char path[256];
    snprintf(path, sizeof path, "%s/%s", DATA_ROOT, rel_path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    u32 hdr[4];
    if (fread(hdr, 4, 4, f) != 4 || memcmp(&hdr[0], "T2TX", 4) != 0) { fclose(f); return 0; }
    u32 w = hdr[1], h = hdr[2];
    if (!w || !h || w > 2048 || h > 2048) { fclose(f); return 0; }
    size_t bytes = (size_t)w * h * 4;
    u32 *vram = (u32 *)rsxMemalign(128, bytes);
    if (!vram) { fclose(f); return 0; }
    u8 *tmp = (u8 *)malloc(65536);
    if (!tmp) { rsxFree(vram); fclose(f); return 0; }
    size_t got = 0;
    u8 *dst = (u8 *)vram;
    while (got < bytes) {
        size_t chunk = bytes - got;
        if (chunk > 65536) chunk = 65536;
        if (fread(tmp, 1, chunk, f) != chunk) { free(tmp); rsxFree(vram); fclose(f); return 0; }
        memcpy(dst + got, tmp, chunk);
        got += chunk;
    }
    free(tmp);
    fclose(f);
    __asm__ volatile("eieio" ::: "memory");
    out->vram = vram;
    out->w = w; out->h = h;
    rsxAddressToOffset(vram, &out->offset);
    out->ok = 1;
    return 1;
}

void gfx_begin_hud(void) {
    hud_count = 0;
    gfx_set_fog(0);
    gfx_set_depth(0, 0);
    gfx_bind_tex(&g_white_tex);
    gfx_bind_lightmap(NULL);
    if (c_mvp) rsxSetVertexProgramParameter(ctx, vpo, c_mvp, g_ortho.m);
}

void gfx_hud_rect(float x, float y, float w, float h, float r, float g, float b, float a) {
    if (hud_count + 6 > HUD_MAX_VERTS) return;
    RsxVert *v = &hud_ram[hud_count];
    v[0] = (RsxVert){ x,     y,     0, r, g, b, a, 0.5f, 0.5f };
    v[1] = (RsxVert){ x + w, y,     0, r, g, b, a, 0.5f, 0.5f };
    v[2] = (RsxVert){ x + w, y + h, 0, r, g, b, a, 0.5f, 0.5f };
    v[3] = v[0];
    v[4] = v[2];
    v[5] = (RsxVert){ x,     y + h, 0, r, g, b, a, 0.5f, 0.5f };
    hud_count += 6;
}

static const u8 FONT5X7[96][5] = {
    [' '-32]={0,0,0,0,0}, ['!'-32]={0,0,95,0,0}, ['%'-32]={35,19,8,100,98},
    ['('-32]={0,28,34,65,0}, [')'-32]={0,65,34,28,0}, ['+'-32]={8,8,62,8,8},
    ['-'-32]={8,8,8,8,8}, ['.'-32]={0,96,96,0,0}, ['/'-32]={32,16,8,4,2},
    ['0'-32]={62,81,73,69,62}, ['1'-32]={0,66,127,64,0}, ['2'-32]={66,97,81,73,70},
    ['3'-32]={33,65,69,75,49}, ['4'-32]={24,20,18,127,16}, ['5'-32]={39,69,69,69,57},
    ['6'-32]={60,74,73,73,48}, ['7'-32]={1,113,9,5,3}, ['8'-32]={54,73,73,73,54},
    ['9'-32]={6,73,73,41,30}, [':'-32]={0,54,54,0,0}, ['|'-32]={0,0,127,0,0},
    ['A'-32]={126,17,17,17,126}, ['B'-32]={127,73,73,73,54}, ['C'-32]={62,65,65,65,34},
    ['D'-32]={127,65,65,34,28}, ['E'-32]={127,73,73,73,65}, ['F'-32]={127,9,9,9,1},
    ['G'-32]={62,65,73,73,122}, ['H'-32]={127,8,8,8,127}, ['I'-32]={0,65,127,65,0},
    ['J'-32]={32,64,65,63,1}, ['K'-32]={127,8,20,34,65}, ['L'-32]={127,64,64,64,64},
    ['M'-32]={127,2,12,2,127}, ['N'-32]={127,4,8,16,127}, ['O'-32]={62,65,65,65,62},
    ['P'-32]={127,9,9,9,6}, ['Q'-32]={62,65,81,33,94}, ['R'-32]={127,9,25,41,70},
    ['S'-32]={70,73,73,73,49}, ['T'-32]={1,1,127,1,1}, ['U'-32]={63,64,64,64,63},
    ['V'-32]={31,32,64,32,31}, ['W'-32]={63,64,56,64,63}, ['X'-32]={99,20,8,20,99},
    ['Y'-32]={7,8,112,8,7}, ['Z'-32]={97,81,73,69,67}
};

void gfx_hud_text(float x, float y, float scale, float r, float g, float b, float a, const char *txt) {
    float cx = x;
    for (; *txt; txt++) {
        char ch = *txt;
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (ch >= 32 && ch < 128) {
            const u8 *cols = FONT5X7[ch - 32];
            for (int col = 0; col < 5; col++) {
                u8 bits = cols[col];
                for (int row = 0; row < 7; row++) {
                    if (bits & (1 << row)) {
                        gfx_hud_rect(cx + col * scale, y + row * scale, scale, scale, r, g, b, a);
                    }
                }
            }
        }
        cx += 6.0f * scale;
    }
}

void gfx_end_hud(void) {
    if (hud_count > 0) {
        volatile u32 *dst = (volatile u32 *)hud_vb[cur_fb];
        const u32 *src = (const u32 *)hud_ram;
        u32 words = hud_count * (u32)(sizeof(RsxVert) / 4);
        for (u32 i = 0; i < words; i++) dst[i] = src[i];
        __asm__ volatile("eieio" ::: "memory");
        rsxInvalidateVertexCache(ctx);
        rsxBindVertexArrayAttrib(ctx, 0, 0, hud_voff[cur_fb] + 0,  sizeof(RsxVert), 3, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
        rsxBindVertexArrayAttrib(ctx, 3, 0, hud_voff[cur_fb] + 12, sizeof(RsxVert), 4, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
        rsxBindVertexArrayAttrib(ctx, 8, 0, hud_voff[cur_fb] + 28, sizeof(RsxVert), 2, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
        rsxBindVertexArrayAttrib(ctx, 9, 0, hud_voff[cur_fb] + 36, sizeof(RsxVert), 2, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
        rsxDrawVertexArray(ctx, GCM_TYPE_TRIANGLES, 0, hud_count);
    }
    gfx_set_depth(1, 1);
}


static void upload_submesh(T2Mesh *out, const RsxVert *src, u32 nv) {
    memset(out, 0, sizeof *out);
    if (!nv) return;
    RsxVert *vb = (RsxVert *)rsxMemalign(64, (size_t)nv * sizeof(RsxVert));
    if (!vb) return;
    volatile u32 *d = (volatile u32 *)vb;
    const u32 *sp = (const u32 *)src;
    u32 words = nv * (u32)(sizeof(RsxVert) / 4);
    for (u32 i = 0; i < words; i++) d[i] = sp[i];
    __asm__ volatile("eieio" ::: "memory");
    out->vb = vb;
    out->nverts = nv;
    rsxAddressToOffset(vb, &out->voff);
    rsxInvalidateVertexCache(ctx);
    out->ok = 1;
}

int char_rig_load(CharRig *rig, const char *rel_path) {
    memset(rig, 0, sizeof *rig);
    char path[256];
    snprintf(path, sizeof path, "%s/%s", DATA_ROOT, rel_path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    u32 hdr[2];
    float bbox[6];
    if (fread(hdr, 4, 2, f) != 2 || memcmp(&hdr[0], "T2MS", 4) != 0) { fclose(f); return 0; }
    if (fread(bbox, 4, 6, f) != 6) { fclose(f); return 0; }
    u32 nv = hdr[1];
    if (!nv || nv > 100000 || (nv % 3) != 0) { fclose(f); return 0; }

    DiskVert *dv = (DiskVert *)malloc((size_t)nv * sizeof(DiskVert));
    if (!dv) { fclose(f); return 0; }
    if (fread(dv, sizeof(DiskVert), nv, f) != nv) { free(dv); fclose(f); return 0; }
    fclose(f);

    float min_y = bbox[1], max_y = bbox[4];
    float H = max_y - min_y;
    if (H < 0.2f) H = 1.2f;
    float hip_y = 0.46f * H;
    float sh_y  = 0.78f * H;
    float sh_x  = 0.13f;
    rig->hip_y = hip_y;
    rig->sh_y  = sh_y;
    rig->sh_x  = sh_x;

    RsxVert *parts[5];
    u32 cnt[5] = {0,0,0,0,0};
    for (int k = 0; k < 5; k++) parts[k] = (RsxVert *)malloc((size_t)nv * sizeof(RsxVert));

    for (u32 i = 0; i < nv; i += 3) {
        float cx = (dv[i].x + dv[i+1].x + dv[i+2].x) * (1.0f / 3.0f);
        float cy = ((dv[i].y + dv[i+1].y + dv[i+2].y) * (1.0f / 3.0f)) - min_y;
        int pid = 0;
        float px = 0.0f, py = 0.0f;
        if (cy < hip_y) {
            if (cx < 0.0f) { pid = 3; px = -0.09f; py = hip_y; }
            else           { pid = 4; px =  0.09f; py = hip_y; }
        } else if (cx < -sh_x && cy < 0.90f * H) {
            pid = 1; px = -sh_x; py = sh_y;
        } else if (cx >  sh_x && cy < 0.90f * H) {
            pid = 2; px =  sh_x; py = sh_y;
        }
        if (!parts[pid]) continue;
        for (int j = 0; j < 3; j++) {
            DiskVert *s0 = &dv[i + j];
            RsxVert *o = &parts[pid][cnt[pid]++];
            o->x = s0->x - px;
            o->y = (s0->y - min_y) - py;
            o->z = s0->z;
            o->r = s0->r * (1.0f / 255.0f);
            o->g = s0->g * (1.0f / 255.0f);
            o->b = s0->b * (1.0f / 255.0f);
            o->a = s0->a * (1.0f / 255.0f);
            o->u = s0->u;
            o->v = s0->v;
        }
    }
    free(dv);

    upload_submesh(&rig->torso, parts[0], cnt[0]);
    upload_submesh(&rig->arm_l, parts[1], cnt[1]);
    upload_submesh(&rig->arm_r, parts[2], cnt[2]);
    upload_submesh(&rig->leg_l, parts[3], cnt[3]);
    upload_submesh(&rig->leg_r, parts[4], cnt[4]);
    for (int k = 0; k < 5; k++) free(parts[k]);
    rig->ok = rig->torso.ok;
    return rig->ok;
}


static T2Mesh g_box_mesh;
void gfx_draw_box(const Mat4 *model) {
    if (!g_box_mesh.ok) {
        static const float P[6][4][3] = {
            {{-0.5f,-0.5f, 0.5f},{ 0.5f,-0.5f, 0.5f},{ 0.5f, 0.5f, 0.5f},{-0.5f, 0.5f, 0.5f}},
            {{ 0.5f,-0.5f,-0.5f},{-0.5f,-0.5f,-0.5f},{-0.5f, 0.5f,-0.5f},{ 0.5f, 0.5f,-0.5f}},
            {{-0.5f, 0.5f, 0.5f},{ 0.5f, 0.5f, 0.5f},{ 0.5f, 0.5f,-0.5f},{-0.5f, 0.5f,-0.5f}},
            {{-0.5f,-0.5f,-0.5f},{ 0.5f,-0.5f,-0.5f},{ 0.5f,-0.5f, 0.5f},{-0.5f,-0.5f, 0.5f}},
            {{ 0.5f,-0.5f, 0.5f},{ 0.5f,-0.5f,-0.5f},{ 0.5f, 0.5f,-0.5f},{ 0.5f, 0.5f, 0.5f}},
            {{-0.5f,-0.5f,-0.5f},{-0.5f,-0.5f, 0.5f},{-0.5f, 0.5f, 0.5f},{-0.5f, 0.5f,-0.5f}}
        };
        static const float L[6] = {0.88f, 0.72f, 1.00f, 0.55f, 0.80f, 0.76f};
        static const float U[4][2] = {{0.05f,0.25f},{0.30f,0.25f},{0.30f,0.05f},{0.05f,0.05f}};
        static const int T[6] = {0,1,2, 0,2,3};
        RsxVert v[36];
        int k = 0;
        for (int f = 0; f < 6; f++) {
            float l = L[f];
            for (int t = 0; t < 6; t++) {
                int c = T[t];
                v[k++] = (RsxVert){P[f][c][0], P[f][c][1], P[f][c][2], l*1.0f, l*0.93f, l*0.80f, 1.0f, U[c][0], U[c][1]};
            }
        }
        upload_submesh(&g_box_mesh, v, 36);
    }
    gfx_draw_mesh(&g_box_mesh, model);
}

int anim_load(T2Anim *out, const char *rel_path) {
    memset(out, 0, sizeof *out);
    char path[256];
    snprintf(path, sizeof path, "%s/%s", DATA_ROOT, rel_path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    u32 hdr[4];
    float dur = 0.5f;
    if (fread(hdr, 4, 4, f) != 4 || memcmp(&hdr[0], "T2VA", 4) != 0) { fclose(f); return 0; }
    if (fread(&dur, 4, 1, f) != 1) { fclose(f); return 0; }
    u32 nf = hdr[1], nt = hdr[2], nu = hdr[3];
    if (!nf || !nt || !nu || nt > 10000 || nu > 8000) { fclose(f); return 0; }
    out->uvs    = (float *)malloc((size_t)nu * 2 * sizeof(float));
    out->tris   = (u16 *)malloc((size_t)nt * 3 * sizeof(u16));
    out->frames = (float *)malloc((size_t)nf * nu * 3 * sizeof(float));
    out->ram_vb = (RsxVert *)malloc((size_t)nt * 3 * sizeof(RsxVert));
    out->vram[0] = (RsxVert *)rsxMemalign(64, (size_t)nt * 3 * sizeof(RsxVert));
    out->vram[1] = (RsxVert *)rsxMemalign(64, (size_t)nt * 3 * sizeof(RsxVert));
    if (!out->uvs || !out->tris || !out->frames || !out->ram_vb || !out->vram[0] || !out->vram[1]) {
        fclose(f); return 0;
    }
    if (fread(out->uvs, 4, (size_t)nu * 2, f) != (size_t)nu * 2 ||
        fread(out->tris, 2, (size_t)nt * 3, f) != (size_t)nt * 3 ||
        fread(out->frames, 4, (size_t)nf * nu * 3, f) != (size_t)nf * nu * 3) {
        fclose(f); return 0;
    }
    fclose(f);
    rsxAddressToOffset(out->vram[0], &out->voff[0]);
    rsxAddressToOffset(out->vram[1], &out->voff[1]);
    out->nframes = nf; out->ntris = nt; out->nuniq = nu;
    out->duration = (dur > 0.05f) ? dur : 0.5f;
    out->ok = 1;
    return 1;
}

void gfx_draw_anim(T2Anim *a, float time_sec, int loop, const Mat4 *model) {
    if (!a || !a->ok || !a->ntris) return;
    float u = time_sec / a->duration;
    if (loop) {
        u = u - floorf(u);
        if (u < 0.0f) u += 1.0f;
    } else {
        if (u < 0.0f) u = 0.0f;
        if (u > 0.999f) u = 0.999f;
    }
    float fpos = u * (float)(a->nframes - 1);
    u32 f0 = (u32)fpos;
    u32 f1 = (f0 + 1 < a->nframes) ? (f0 + 1) : (loop ? 0 : f0);
    float frac = fpos - (float)f0;

    const float *p0 = a->frames + (size_t)f0 * a->nuniq * 3;
    const float *p1 = a->frames + (size_t)f1 * a->nuniq * 3;
    RsxVert *dst = a->ram_vb;
    for (u32 t = 0; t < a->ntris; t++) {
        u16 i0 = a->tris[t * 3 + 0];
        u16 i1 = a->tris[t * 3 + 1];
        u16 i2 = a->tris[t * 3 + 2];
        float v0[3], v1[3], v2[3];
        for (int k = 0; k < 3; k++) {
            v0[k] = p0[i0 * 3 + k] + frac * (p1[i0 * 3 + k] - p0[i0 * 3 + k]);
            v1[k] = p0[i1 * 3 + k] + frac * (p1[i1 * 3 + k] - p0[i1 * 3 + k]);
            v2[k] = p0[i2 * 3 + k] + frac * (p1[i2 * 3 + k] - p0[i2 * 3 + k]);
        }
        float ux = v1[0]-v0[0], uy = v1[1]-v0[1], uz = v1[2]-v0[2];
        float vx = v2[0]-v0[0], vy = v2[1]-v0[1], vz = v2[2]-v0[2];
        float nx = uy*vz - uz*vy, ny = uz*vx - ux*vz, nz = ux*vy - uy*vx;
        float nl = sqrtf(nx*nx + ny*ny + nz*nz);
        float sh = 0.92f;
        if (nl > 1e-5f) {
            float d = (nx*0.35f + ny*0.85f + nz*0.38f) / nl;
            sh = 0.72f + 0.28f * (d > 0.0f ? d : 0.0f);
        }
        u16 ids[3] = { i0, i1, i2 };
        float *vs[3] = { v0, v1, v2 };
        for (int k = 0; k < 3; k++) {
            RsxVert *o = &dst[t * 3 + k];
            o->x = vs[k][0]; o->y = vs[k][1]; o->z = vs[k][2];
            o->r = sh; o->g = sh; o->b = sh; o->a = 1.0f;
            o->u = a->uvs[ids[k] * 2 + 0];
            o->v = a->uvs[ids[k] * 2 + 1];
            o->u2 = 0.5f; o->v2 = 0.5f;
        }
    }
    /* 32-bit aligned copy to double-buffered VRAM (zero PPU alignment faults) */
    u32 nwords = (a->ntris * 3 * sizeof(RsxVert)) / 4;
    const u32 *src32 = (const u32 *)a->ram_vb;
    volatile u32 *dst32 = (volatile u32 *)a->vram[cur_fb];
    for (u32 w = 0; w < nwords; w++) dst32[w] = src32[w];
    __asm__ volatile("eieio" ::: "memory");
    rsxInvalidateVertexCache(ctx);

    gfx_bind_lightmap(NULL);
    Mat4 mvp, mv;
    m4_mul(&mvp, &g_vp, model);
    m4_mul(&mv, &g_view, model);
    if (c_mvp) rsxSetVertexProgramParameter(ctx, vpo, c_mvp, mvp.m);
    if (c_mv)  rsxSetVertexProgramParameter(ctx, vpo, c_mv, mv.m);
    u32 vo = a->voff[cur_fb];
    rsxBindVertexArrayAttrib(ctx, 0, 0, vo + 0,  sizeof(RsxVert), 3, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(ctx, 3, 0, vo + 12, sizeof(RsxVert), 4, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(ctx, 8, 0, vo + 28, sizeof(RsxVert), 2, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(ctx, 9, 0, vo + 36, sizeof(RsxVert), 2, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxDrawVertexArray(ctx, GCM_TYPE_TRIANGLES, 0, a->ntris * 3);
}

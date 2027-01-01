#pragma once
#include <stdint.h>
#include <ppu-types.h>

#define DATA_ROOT "/dev_hdd0/game/TRUN00002/USRDIR/data"

typedef struct {
    float x, y, z;
    float r, g, b, a;
    float u, v;
    float u2, v2;
} RsxVert;

typedef struct {
    RsxVert *vb;
    u32 voff;
    u32 nverts;
    float min_x, min_y, min_z;
    float max_x, max_y, max_z;
    int has_lm;
    int ok;
} T2Mesh;

typedef struct {
    u32 *vram;
    u32 offset;
    u32 w, h;
    int ok;
} T2Tex;

typedef struct {
    int16_t *pcm;
    u32 rate;
    u32 frames;
    int ok;
} T2Snd;

typedef struct {
    float m[16];
} Mat4;

typedef struct {
    int up, down, left, right;
    int cross, circle, triangle, square, start, select, l1, r1;
    int up_p, down_p, left_p, right_p;
    int cross_p, circle_p, triangle_p, square_p, start_p, select_p;
    float lx, ly;
} InputState;

extern volatile int g_app_running;
extern int g_scr_w, g_scr_h;

/* Math */
void m4_ident(Mat4 *o);
void m4_mul(Mat4 *o, const Mat4 *a, const Mat4 *b);
void m4_persp(Mat4 *o, float fovy_rad, float aspect, float zn, float zf);
void m4_ortho(Mat4 *o, float l, float r, float b, float t, float zn, float zf);
void m4_lookat(Mat4 *o, float ex, float ey, float ez, float cx, float cy, float cz, float ux, float uy, float uz);
void m4_trs(Mat4 *o, float tx, float ty, float tz, float rx, float ry, float rz, float sx, float sy, float sz);

/* Graphics */
void gfx_init(void);
void gfx_term(void);
void gfx_begin(u32 clear_argb);
void gfx_end(void);
void gfx_set_3d(const Mat4 *vp, const Mat4 *view);
void gfx_set_fog(int enable);
void gfx_set_depth(int test_en, int write_en);
void gfx_bind_tex(const T2Tex *t);
void gfx_draw_mesh(const T2Mesh *m, const Mat4 *model);
void gfx_draw_box(const Mat4 *model);
void gfx_begin_hud(void);
void gfx_hud_rect(float x, float y, float w, float h, float r, float g, float b, float a);
void gfx_hud_text(float x, float y, float scale, float r, float g, float b, float a, const char *txt);
void gfx_end_hud(void);

int mesh_load(T2Mesh *out, const char *rel_path);
int tex_load(T2Tex *out, const char *rel_path);
typedef struct {
    T2Mesh torso, arm_l, arm_r, leg_l, leg_r;
    float hip_y, sh_y, sh_x;
    int ok;
} CharRig;

int char_rig_load(CharRig *rig, const char *rel_path);

typedef struct {
    u32 nframes, ntris, nuniq;
    float duration;
    float *uvs;
    u16 *tris;
    float *frames;
    RsxVert *vram[2];
    u32 voff[2];
    RsxVert *ram_vb;
    int ok;
} T2Anim;

void gfx_bind_lightmap(const T2Tex *t);
int anim_load(T2Anim *out, const char *rel_path);
void gfx_draw_anim(T2Anim *a, float time_sec, int loop, const Mat4 *model);



/* Input */
void input_init(void);
void input_update(InputState *in);

/* Audio */
void audio_init(void);
void audio_term(void);
int snd_load(T2Snd *out, const char *rel_path);
void audio_play(const T2Snd *s, float vol, float pitch);

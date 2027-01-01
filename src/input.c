#include "tr2.h"
#include <io/pad.h>
#include <string.h>

static padData g_last_pd;
static int g_have_pd = 0;
static int g_prev_l = 0, g_prev_r = 0, g_prev_u = 0, g_prev_d = 0;
static int g_prev_x = 0, g_prev_o = 0, g_prev_t = 0, g_prev_s = 0, g_prev_st = 0, g_prev_sl = 0;

void input_init(void) {
    ioPadInit(7);
    memset(&g_last_pd, 0, sizeof g_last_pd);
    g_have_pd = 0;
}

void input_update(InputState *in) {
    memset(in, 0, sizeof *in);
    padInfo pi;
    memset(&pi, 0, sizeof pi);
    ioPadGetInfo(&pi);
    for (int p = 0; p < 7; p++) {
        if (!pi.status[p]) continue;
        padData pd;
        memset(&pd, 0, sizeof pd);
        if (ioPadGetData(p, &pd) == 0 && pd.len > 0) {
            g_last_pd = pd;
            g_have_pd = 1;
            break;
        }
    }
    if (!g_have_pd) return;

    float lx = ((float)g_last_pd.ANA_L_H - 128.0f) / 128.0f;
    float ly = ((float)g_last_pd.ANA_L_V - 128.0f) / 128.0f;
    if (lx > -0.22f && lx < 0.22f) lx = 0.0f;
    if (ly > -0.22f && ly < 0.22f) ly = 0.0f;
    in->lx = lx;
    in->ly = ly;

    in->up       = g_last_pd.BTN_UP || (ly < -0.55f);
    in->down     = g_last_pd.BTN_DOWN || (ly > 0.55f);
    in->left     = g_last_pd.BTN_LEFT || (lx < -0.55f) || g_last_pd.BTN_L1;
    in->right    = g_last_pd.BTN_RIGHT || (lx > 0.55f) || g_last_pd.BTN_R1;
    in->cross    = g_last_pd.BTN_CROSS;
    in->circle   = g_last_pd.BTN_CIRCLE;
    in->triangle = g_last_pd.BTN_TRIANGLE;
    in->square   = g_last_pd.BTN_SQUARE;
    in->start    = g_last_pd.BTN_START;
    in->select   = g_last_pd.BTN_SELECT;
    in->l1       = g_last_pd.BTN_L1;
    in->r1       = g_last_pd.BTN_R1;

    in->up_p       = in->up && !g_prev_u;
    in->down_p     = in->down && !g_prev_d;
    in->left_p     = in->left && !g_prev_l;
    in->right_p    = in->right && !g_prev_r;
    in->cross_p    = in->cross && !g_prev_x;
    in->circle_p   = in->circle && !g_prev_o;
    in->triangle_p = in->triangle && !g_prev_t;
    in->square_p   = in->square && !g_prev_s;
    in->start_p    = in->start && !g_prev_st;
    in->select_p   = in->select && !g_prev_sl;

    g_prev_u = in->up; g_prev_d = in->down;
    g_prev_l = in->left; g_prev_r = in->right;
    g_prev_x = in->cross; g_prev_o = in->circle;
    g_prev_t = in->triangle; g_prev_s = in->square;
    g_prev_st = in->start; g_prev_sl = in->select;
}

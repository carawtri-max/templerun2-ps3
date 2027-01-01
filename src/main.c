#include "tr2.h"
#include <sys/systime.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265f
#define MAX_SEGS 36
#define MAX_COINS 96

enum { STATE_TITLE = 0, STATE_PLAY, STATE_PAUSE, STATE_DEAD };
enum { OBS_NONE = 0, OBS_GAP, OBS_JUMP, OBS_SLIDE, OBS_STUMBLE, OBS_TURN_L, OBS_TURN_R };
enum { PK_COIN_G = 0, PK_COIN_R, PK_COIN_B, PK_GEM, PK_SHIELD, PK_MAGNET, PK_BOOST };

typedef struct {
    const T2Mesh *mesh;
    float x, y, z;
    float cx, cz;   /* segment start cursor */
    float len;
    int dir;        /* 0:+Z, 1:+X, 2:-Z, 3:-X */
    int obs;
    int turned;
    int has_island;
    float isl_side;
} TrackSeg;

typedef struct {
    int active;
    int kind;
    int seg_idx;
    float x, y, z;
    float lane;
} Pickup;

/* Assets */
static T2Tex tx_machu, tx_sky, tx_guy, tx_scarlett, tx_monkey, tx_idol;
static T2Mesh m_sky, m_open, m_str[5], m_bridge, m_gap_s, m_gap_l;
static T2Mesh m_jump, m_slide, m_stumble, m_turn_l, m_turn_r, m_island;
static CharRig rig_guy, rig_scarlett;
static T2Mesh m_guy, m_scarlett, m_monkey, m_idol;
static T2Mesh m_coin_g, m_coin_r, m_coin_b, m_gem, m_shield, m_magnet, m_boost;

static T2Snd s_step[4], s_turn, s_coin, s_jump, s_land, s_trip, s_slide;
static T2Snd s_roar, s_monkeys, s_bonus, s_shield, s_scream, s_splat, s_click, s_woohoo;

/* World & Game State */
static TrackSeg segs[MAX_SEGS];
static int seg_head = 0, seg_count = 0;
static float gen_x = 0, gen_z = 0;
static int gen_dir = 0;
static int gen_total = 0;
static Pickup pickups[MAX_COINS];

static int g_state = STATE_TITLE;
static int g_char_idx = 0; /* 0 = Guy Dangerous, 1 = Scarlett Fox */
static float g_time = 0.0f;

/* Player */
static int cur_seg = 0;
static float seg_t = 0.0f;       /* distance along current segment */
static float p_lane = 0.0f;      /* -1.1 .. +1.1 */
static float p_lane_tgt = 0.0f;
static float p_y = 0.0f, p_vy = 0.0f;
static int p_on_ground = 1;
static float p_slide_tm = 0.0f;
static float p_speed = 11.0f;
static float p_yaw = 0.0f;
static float cam_yaw = 0.0f;
static float turn_buf_tm = 0.0f;
static int turn_buf_dir = 0;     /* -1 left, +1 right */

static float monkey_dist = 3.2f; /* <1.2 = caught, >7 = far */
static float stumble_tm = 0.0f;
static float shield_tm = 0.0f;
static float magnet_tm = 0.0f;
static float boost_tm = 0.0f;
static float step_tm = 0.0f;
static int step_idx = 0;

static int score = 0, best_score = 0, coins = 0, gems = 2, meter = 0;
static float dist_m = 0.0f;
static char dead_reason[48] = "";

static u32 rng_s = 0x12345678u;
static u32 xrand(void) {
    rng_s ^= rng_s << 13;
    rng_s ^= rng_s >> 17;
    rng_s ^= rng_s << 5;
    return rng_s;
}

static void dir_vec(int d, float *fx, float *fz, float *rx, float *rz) {
    d &= 3;
    if (d == 0)      { *fx =  0; *fz =  1; *rx =  1; *rz =  0; }
    else if (d == 1) { *fx =  1; *fz =  0; *rx =  0; *rz = -1; }
    else if (d == 2) { *fx =  0; *fz = -1; *rx = -1; *rz =  0; }
    else             { *fx = -1; *fz =  0; *rx =  0; *rz =  1; }
}

static float dir_yaw(int d) {
    d &= 3;
    if (d == 0) return 0.0f;
    if (d == 1) return PI * 0.5f;
    if (d == 2) return PI;
    return -PI * 0.5f;
}

static float lerp_angle(float a, float b, float t) {
    float diff = b - a;
    while (diff >  PI) diff -= 2.0f * PI;
    while (diff < -PI) diff += 2.0f * PI;
    return a + diff * t;
}

static void spawn_pickups_on_seg(int sidx) {
    TrackSeg *sg = &segs[sidx];
    if (sg->obs == OBS_TURN_L || sg->obs == OBS_TURN_R || gen_total < 2) return;
    if ((xrand() % 100) < 25) return;

    float fx, fz, rx, rz;
    dir_vec(sg->dir, &fx, &fz, &rx, &rz);
    float lane = ((int)(xrand() % 3) - 1) * 0.95f;
    int count = (sg->len > 14.0f) ? 7 : 4;
    int kind = PK_COIN_G;
    if (dist_m > 300.0f && (xrand() % 4) == 0) kind = PK_COIN_R;
    if (dist_m > 700.0f && (xrand() % 5) == 0) kind = PK_COIN_B;

    int power_roll = xrand() % 28;
    for (int i = 0; i < count; i++) {
        int slot = -1;
        for (int k = 0; k < MAX_COINS; k++) {
            if (!pickups[k].active) { slot = k; break; }
        }
        if (slot < 0) break;
        float t = ((float)i + 0.5f) / (float)count;
        float d = t * sg->len;
        float py = 0.65f;
        if (sg->obs == OBS_GAP || sg->obs == OBS_JUMP) {
            py = 0.7f + sinf(t * PI) * 1.9f;
        }
        int pk = kind;
        if (i == count / 2) {
            if (power_roll == 0) pk = PK_GEM;
            else if (power_roll == 1) pk = PK_SHIELD;
            else if (power_roll == 2) pk = PK_MAGNET;
            else if (power_roll == 3) pk = PK_BOOST;
        }
        pickups[slot].active = 1;
        pickups[slot].kind = pk;
        pickups[slot].seg_idx = sidx;
        pickups[slot].lane = lane;
        pickups[slot].x = sg->cx + fx * d + rx * lane;
        pickups[slot].y = py;
        pickups[slot].z = sg->cz + fz * d + rz * lane;
    }
}

static void push_segment(void) {
    int slot = (seg_head + seg_count) % MAX_SEGS;
    TrackSeg *sg = &segs[slot];
    memset(sg, 0, sizeof *sg);

    const T2Mesh *m = &m_str[0];
    int obs = OBS_NONE;

    if (gen_total == 0) {
        m = &m_str[0];
        obs = OBS_NONE;
    } else if (gen_total < 4) {
        m = (gen_total & 1) ? &m_str[2] : &m_str[0];
        obs = OBS_NONE;
    } else {
        int r = xrand() % 100;
        if (r < 34)      { m = (xrand() & 1) ? &m_str[2] : &m_str[0]; obs = OBS_NONE; }
        else if (r < 44 && m_bridge.ok)  { m = &m_bridge;  obs = OBS_NONE; }
        else if (r < 54 && m_gap_s.ok)   { m = &m_gap_s;   obs = OBS_GAP; }
        else if (r < 62 && m_gap_l.ok)   { m = &m_gap_l;   obs = OBS_GAP; }
        else if (r < 72)                 { m = &m_str[0];  obs = OBS_JUMP; }
        else if (r < 82)                 { m = &m_str[0];  obs = OBS_SLIDE; }
        else if (r < 88)                  { m = &m_str[0];  obs = OBS_JUMP; }
        else if (r < 94 && gen_total >= 6 && gen_dir != 3) { m = NULL; obs = OBS_TURN_L; }
        else if (gen_total >= 6 && gen_dir != 1)           { m = NULL; obs = OBS_TURN_R; }
        else { m = (xrand() & 1) ? &m_str[2] : &m_str[0]; obs = OBS_NONE; }
    }
    static int since_turn = 0;
    if (obs == OBS_TURN_L || obs == OBS_TURN_R) {
        if (since_turn < 4) { m = (xrand() & 1) ? &m_str[2] : &m_str[0]; obs = OBS_NONE; since_turn++; }
        else since_turn = 0;
    } else {
        since_turn++;
    }

    float len = (m && m->ok) ? (m->max_z - m->min_z) : 5.12f;
    if (len < 3.0f) len = 5.12f;
    if (m == &m_open) len = 5.12f;
    if (obs == OBS_TURN_L || obs == OBS_TURN_R) len = 4.0f;

    float fx, fz, rx, rz;
    dir_vec(gen_dir, &fx, &fz, &rx, &rz);

    sg->mesh = m;
    sg->dir = gen_dir;
    sg->obs = obs;
    sg->cx = gen_x;
    sg->cz = gen_z;
    sg->len = len;
    float fy = -0.68f;
    if (m == &m_str[0])      fy = -0.68f;
    else if (m == &m_str[1]) fy = -1.40f;
    else if (m == &m_str[2]) fy = -0.68f;
    else if (m == &m_str[3]) fy = -0.64f;
    else if (m == &m_str[4]) fy = -0.59f;
    else if (m == &m_bridge) fy = -0.08f;
    else if (m == &m_gap_s)  fy = -0.62f;
    else if (m == &m_gap_l)  fy = -0.49f;
    else if (m == &m_jump)   fy = -0.66f;
    else if (m == &m_slide)  fy = -2.41f;
    else if (m == &m_stumble)fy = -1.07f;
    else if (m == &m_turn_l) fy = -0.78f;
    else if (m == &m_turn_r) fy = -0.22f;
    sg->y = fy;
    float off = (m && m->ok) ? ((m == &m_open) ? -27.0f : (-m->min_z)) : 2.0f;
    if (obs == OBS_TURN_L || obs == OBS_TURN_R) off = 2.0f;
    sg->x = gen_x + fx * off;
    sg->z = gen_z + fz * off;
    sg->has_island = ((gen_total % 5) == 3 && m_island.ok);
    sg->isl_side = ((gen_total & 1) ? 1.0f : -1.0f) * (38.0f + (float)(xrand() % 18));

    if (obs == OBS_TURN_L) {
        gen_x += fx * 2.0f; gen_z += fz * 2.0f;
        gen_dir = (gen_dir + 3) & 3;
        dir_vec(gen_dir, &fx, &fz, &rx, &rz);
        gen_x += fx * 2.0f; gen_z += fz * 2.0f;
    } else if (obs == OBS_TURN_R) {
        gen_x += fx * 2.0f; gen_z += fz * 2.0f;
        gen_dir = (gen_dir + 1) & 3;
        dir_vec(gen_dir, &fx, &fz, &rx, &rz);
        gen_x += fx * 2.0f; gen_z += fz * 2.0f;
    } else {
        gen_x += fx * len;
        gen_z += fz * len;
    }

    if (seg_count < MAX_SEGS) seg_count++;
    else seg_head = (seg_head + 1) % MAX_SEGS;

    spawn_pickups_on_seg(slot);
    gen_total++;
}

static void reset_run(void) {
    memset(segs, 0, sizeof segs);
    memset(pickups, 0, sizeof pickups);
    seg_head = 0; seg_count = 0;
    gen_x = 0; gen_z = 0; gen_dir = 0; gen_total = 0;
    rng_s ^= (u32)(g_time * 10000.0f) + 0x9E3779B9u;
    for (int i = 0; i < 28; i++) push_segment();

    cur_seg = 0;
    seg_t = 4.0f;
    p_lane = 0.0f; p_lane_tgt = 0.0f;
    p_y = 0.0f; p_vy = 0.0f; p_on_ground = 1;
    p_slide_tm = 0.0f;
    p_speed = 11.5f;
    p_yaw = 0.0f; cam_yaw = 0.0f;
    turn_buf_tm = 0.0f; turn_buf_dir = 0;
    monkey_dist = 3.0f;
    stumble_tm = 0.0f;
    shield_tm = 0.0f; magnet_tm = 0.0f; boost_tm = 0.0f;
    score = 0; coins = 0; dist_m = 0.0f; meter = 0;
    dead_reason[0] = '\0';
}

static void trigger_death(const char *reason, int scream) {
    if (shield_tm > 0.0f || boost_tm > 0.0f) {
        shield_tm = 0.0f;
        audio_play(&s_shield, 0.9f, 1.0f);
        return;
    }
    snprintf(dead_reason, sizeof dead_reason, "%s", reason);
    if (score > best_score) best_score = score;
    g_state = STATE_DEAD;
    audio_play(scream ? &s_scream : &s_splat, 0.95f, 1.0f);
    audio_play(&s_roar, 0.85f, 0.95f);
}

static void trigger_stumble(void) {
    if (shield_tm > 0.0f || boost_tm > 0.0f) return;
    if (stumble_tm > 0.0f) return;
    audio_play(&s_trip, 0.9f, 1.0f);
    if (monkey_dist < 4.0f) {
        trigger_death("CAUGHT BY DEMON MONKEY", 1);
    } else {
        monkey_dist = 2.6f;
        stumble_tm = 0.65f;
        audio_play(&s_monkeys, 0.85f, 1.0f);
    }
}

static void load_all_assets(void) {
    tex_load(&tx_machu,    "tex/machu_master_a.t2t");
    tex_load(&tx_sky,      "tex/skybox_blue.t2t");
    tex_load(&tx_guy,      "tex/guy_dangerous.t2t");
    tex_load(&tx_scarlett, "tex/scarlett_fox.t2t");
    tex_load(&tx_monkey,   "tex/skull_monkey.t2t");
    tex_load(&tx_idol,     "tex/idol.t2t");

    mesh_load(&m_sky,      "mesh/sky_blue.t2m");
    mesh_load(&m_open,     "mesh/temple_opening_a.t2m");
    mesh_load(&m_str[0],   "mesh/straight_a.t2m");
    mesh_load(&m_str[1],   "mesh/straight_b.t2m");
    mesh_load(&m_str[2],   "mesh/straight_c.t2m");
    mesh_load(&m_str[3],   "mesh/straight_d.t2m");
    mesh_load(&m_str[4],   "mesh/straight_organic_a.t2m");
    mesh_load(&m_bridge,   "mesh/bridge_a.t2m");
    mesh_load(&m_gap_s,    "mesh/gap_small_a.t2m");
    mesh_load(&m_gap_l,    "mesh/gap_large_a.t2m");
    mesh_load(&m_jump,     "mesh/jump_over_a.t2m");
    mesh_load(&m_slide,    "mesh/slide_under_a.t2m");
    mesh_load(&m_stumble,  "mesh/stumble_a.t2m");
    mesh_load(&m_turn_l,   "mesh/turn_left_a.t2m");
    mesh_load(&m_turn_r,   "mesh/turn_right_a.t2m");
    mesh_load(&m_island,   "mesh/floating_island_a.t2m");

    mesh_load(&m_guy,      "mesh/GuyDangerous.t2m");
    char_rig_load(&rig_guy,      "mesh/GuyDangerous.t2m");
    mesh_load(&m_scarlett, "mesh/ScarlettFox.t2m");
    char_rig_load(&rig_scarlett, "mesh/ScarlettFox.t2m");
    mesh_load(&m_monkey,   "mesh/skull_monkey.t2m");
    mesh_load(&m_idol,     "mesh/idol.t2m");

    mesh_load(&m_coin_g,   "mesh/coin_gold.t2m");
    mesh_load(&m_coin_r,   "mesh/coin_red.t2m");
    mesh_load(&m_coin_b,   "mesh/coin_blue.t2m");
    mesh_load(&m_gem,      "mesh/gem_a.t2m");
    mesh_load(&m_shield,   "mesh/shield.t2m");
    mesh_load(&m_magnet,   "mesh/magnet.t2m");
    mesh_load(&m_boost,    "mesh/boost.t2m");

    snd_load(&s_step[0],   "snd/footstepsTemple1.t2s");
    snd_load(&s_step[1],   "snd/footstepsTemple2.t2s");
    snd_load(&s_step[2],   "snd/footstepsTemple3.t2s");
    snd_load(&s_step[3],   "snd/footstepsTemple4.t2s");
    snd_load(&s_turn,      "snd/footstepsTurn.t2s");
    snd_load(&s_coin,      "snd/coin.t2s");
    snd_load(&s_jump,      "snd/gruntJump.t2s");
    snd_load(&s_land,      "snd/gruntJumpLand.t2s");
    snd_load(&s_trip,      "snd/gruntTrip.t2s");
    snd_load(&s_slide,     "snd/slide.t2s");
    snd_load(&s_roar,      "snd/monkeyRoar.t2s");
    snd_load(&s_monkeys,   "snd/monkeys.t2s");
    snd_load(&s_bonus,     "snd/bonusPickup.t2s");
    snd_load(&s_shield,    "snd/shieldPop.t2s");
    snd_load(&s_scream,    "snd/scream.t2s");
    snd_load(&s_splat,     "snd/splat.t2s");
    snd_load(&s_click,     "snd/buttonClick.t2s");
    snd_load(&s_woohoo,    "snd/woohoo.t2s");
}

static double now_sec(void) {
    u64 sec = 0, nsec = 0;
    sysGetCurrentTime(&sec, &nsec);
    return (double)sec + (double)nsec * 1e-9;
}

static void tr2_log(const char *msg) {
    FILE *lf = fopen("/dev_hdd0/game/TRUN00002/USRDIR/tr2_log.txt", "a");
    if (lf) { fprintf(lf, "%s\n", msg); fclose(lf); }
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    { FILE *lf = fopen("/dev_hdd0/game/TRUN00002/USRDIR/tr2_log.txt", "w"); if (lf) { fprintf(lf, "boot start\n"); fclose(lf); } }
    gfx_init();
    tr2_log("1: gfx_init OK");
    gfx_begin(0xFF2878C8);
    gfx_end();
    tr2_log("2: first flip OK");
    input_init();
    tr2_log("3: input_init OK");
    audio_init();
    tr2_log("4: audio_init OK");
    load_all_assets();
    tr2_log("5: assets OK");
    reset_run();
    tr2_log("6: reset_run OK");

    double prev_t = now_sec();
    InputState in;

    while (g_app_running) {
        double cur_t = now_sec();
        float dt = (float)(cur_t - prev_t);
        prev_t = cur_t;
        if (dt < 0.001f) dt = 0.001f;
        if (dt > 0.05f)  dt = 0.05f;
        g_time += dt;

        input_update(&in);

        /* ---- State Update ---- */
        if (g_state == STATE_TITLE) {
            if (in.triangle_p) {
                g_char_idx ^= 1;
                audio_play(&s_click, 0.8f, 1.1f);
            }
            if (in.cross_p || in.start_p) {
                reset_run();
                g_state = STATE_PLAY;
                audio_play(&s_roar, 0.9f, 1.0f);
                audio_play(&s_woohoo, 0.75f, 1.0f);
            }
        } else if (g_state == STATE_PAUSE) {
            if (in.start_p || in.cross_p) {
                g_state = STATE_PLAY;
                audio_play(&s_click, 0.8f, 1.0f);
            } else if (in.circle_p) {
                reset_run();
                g_state = STATE_TITLE;
                audio_play(&s_click, 0.8f, 0.9f);
            }
        } else if (g_state == STATE_DEAD) {
            if (in.triangle_p && gems > 0) {
                gems--;
                shield_tm = 3.5f;
                monkey_dist = 6.5f;
                p_y = 0.0f; p_vy = 0.0f; p_on_ground = 1;
                p_lane = 0.0f; p_lane_tgt = 0.0f;
                g_state = STATE_PLAY;
                audio_play(&s_bonus, 0.95f, 1.15f);
            } else if (in.cross_p || in.start_p) {
                reset_run();
                g_state = STATE_PLAY;
                audio_play(&s_roar, 0.85f, 1.0f);
            } else if (in.circle_p) {
                reset_run();
                g_state = STATE_TITLE;
                audio_play(&s_click, 0.8f, 0.9f);
            }
        } else if (g_state == STATE_PLAY) {
            if (in.start_p) {
                g_state = STATE_PAUSE;
                audio_play(&s_click, 0.8f, 1.0f);
            } else {
                TrackSeg *sg = &segs[cur_seg];
                float spd = p_speed * (boost_tm > 0.0f ? 1.85f : 1.0f);
                p_speed += dt * 0.22f;
                if (p_speed > 25.0f) p_speed = 25.0f;

                if (stumble_tm > 0.0f) stumble_tm -= dt;
                if (shield_tm > 0.0f)  shield_tm -= dt;
                if (magnet_tm > 0.0f)  magnet_tm -= dt;
                if (boost_tm > 0.0f)   boost_tm -= dt;
                if (turn_buf_tm > 0.0f) turn_buf_tm -= dt;

                /* Demon monkey slowly backs off when running cleanly */
                if (monkey_dist < 8.5f) monkey_dist += dt * 0.45f;

                /* Powerup trigger */
                if (in.triangle_p && meter >= 100) {
                    meter = 0;
                    shield_tm = 7.0f;
                    magnet_tm = 7.0f;
                    audio_play(&s_bonus, 0.95f, 1.2f);
                }

                /* Left / Right: lane change + turn buffer */
                if (in.left_p) {
                    turn_buf_dir = -1; turn_buf_tm = 0.40f;
                    if (sg->obs != OBS_TURN_L && sg->obs != OBS_TURN_R) {
                        p_lane_tgt -= 0.95f;
                        if (p_lane_tgt < -1.1f) { p_lane_tgt = -1.05f; trigger_stumble(); }
                    }
                }
                if (in.right_p) {
                    turn_buf_dir = 1; turn_buf_tm = 0.40f;
                    if (sg->obs != OBS_TURN_L && sg->obs != OBS_TURN_R) {
                        p_lane_tgt += 0.95f;
                        if (p_lane_tgt > 1.1f) { p_lane_tgt = 1.05f; trigger_stumble(); }
                    }
                }
                p_lane += (p_lane_tgt - p_lane) * fminf(1.0f, dt * 14.0f);

                /* Jump */
                if ((in.cross_p || in.up_p) && p_on_ground) {
                    p_vy = 11.2f;
                    p_on_ground = 0;
                    p_slide_tm = 0.0f;
                    audio_play(&s_jump, 0.85f, 1.0f);
                }

                /* Slide (including air-cancel!) */
                if (in.circle_p || in.down_p) {
                    if (!p_on_ground) p_vy = -18.0f;
                    p_slide_tm = 0.65f;
                    audio_play(&s_slide, 0.85f, 1.0f);
                }
                if (p_slide_tm > 0.0f) p_slide_tm -= dt;

                /* Vertical physics */
                if (!p_on_ground) {
                    p_y += p_vy * dt;
                    p_vy -= 30.0f * dt;
                    if (p_y <= 0.0f) {
                        p_y = 0.0f; p_vy = 0.0f; p_on_ground = 1;
                        audio_play(&s_land, 0.7f, 1.0f);
                    }
                }

                /* Footsteps */
                if (p_on_ground && p_slide_tm <= 0.0f) {
                    step_tm -= dt * (spd / 11.0f);
                    if (step_tm <= 0.0f) {
                        step_tm = 0.24f;
                        audio_play(&s_step[step_idx & 3], 0.45f, 0.95f + (float)(step_idx & 1) * 0.1f);
                        step_idx++;
                    }
                }

                /* Advance along track */
                float adv = spd * dt;
                seg_t += adv;
                dist_m += adv * 0.65f;
                score += (int)(adv * 3.5f);

                /* Obstacle checks inside current segment */
                float frac = seg_t / sg->len;
                if (sg->obs == OBS_TURN_L && !sg->turned) {
                    if (boost_tm > 0.0f || (turn_buf_tm > 0.0f && turn_buf_dir == -1)) {
                        sg->turned = 1;
                        turn_buf_tm = 0.0f;
                        audio_play(&s_turn, 0.8f, 1.0f);
                    } else if (frac > 0.88f) {
                        trigger_death("MISSED LEFT TURN", 1);
                    }
                } else if (sg->obs == OBS_TURN_R && !sg->turned) {
                    if (boost_tm > 0.0f || (turn_buf_tm > 0.0f && turn_buf_dir == 1)) {
                        sg->turned = 1;
                        turn_buf_tm = 0.0f;
                        audio_play(&s_turn, 0.8f, 1.0f);
                    } else if (frac > 0.88f) {
                        trigger_death("MISSED RIGHT TURN", 1);
                    }
                } else if (sg->obs == OBS_GAP && frac > 0.36f && frac < 0.64f && p_y < 0.45f) {
                    trigger_death("FELL INTO CHASM", 1);
                } else if (sg->obs == OBS_JUMP && frac > 0.42f && frac < 0.58f && p_y < 0.75f) {
                    trigger_death("HIT OBSTACLE", 0);
                } else if (sg->obs == OBS_SLIDE && frac > 0.42f && frac < 0.58f && p_slide_tm <= 0.0f) {
                    trigger_death("HIT OVERHEAD ARCH", 0);
                } else if (sg->obs == OBS_STUMBLE && frac > 0.44f && frac < 0.56f && p_y < 0.35f) {
                    trigger_stumble();
                }

                /* Move to next segment */
                while (seg_t >= segs[cur_seg].len && g_state == STATE_PLAY) {
                    seg_t -= segs[cur_seg].len;
                    cur_seg = (cur_seg + 1) % MAX_SEGS;
                    push_segment();
                }

                /* World position for pickup collection */
                sg = &segs[cur_seg];
                float fx, fz, rx, rz;
                dir_vec(sg->dir, &fx, &fz, &rx, &rz);
                float px = sg->cx + fx * seg_t + rx * p_lane;
                float pz = sg->cz + fz * seg_t + rz * p_lane;

                for (int k = 0; k < MAX_COINS; k++) {
                    if (!pickups[k].active) continue;
                    float dx = pickups[k].x - px;
                    float dy = pickups[k].y - (p_y + 0.65f);
                    float dz = pickups[k].z - pz;
                    float d2 = dx * dx + dy * dy + dz * dz;
                    if (magnet_tm > 0.0f && d2 < 36.0f) {
                        pickups[k].x -= dx * fminf(1.0f, dt * 12.0f);
                        pickups[k].y -= dy * fminf(1.0f, dt * 12.0f);
                        pickups[k].z -= dz * fminf(1.0f, dt * 12.0f);
                    }
                    if (d2 < 1.35f) {
                        pickups[k].active = 0;
                        int pk = pickups[k].kind;
                        if (pk == PK_COIN_G) { coins += 1; score += 25; meter += 4; audio_play(&s_coin, 0.7f, 1.0f); }
                        else if (pk == PK_COIN_R) { coins += 2; score += 50; meter += 6; audio_play(&s_coin, 0.75f, 1.12f); }
                        else if (pk == PK_COIN_B) { coins += 3; score += 75; meter += 8; audio_play(&s_coin, 0.8f, 1.25f); }
                        else if (pk == PK_GEM) { gems += 1; score += 250; audio_play(&s_bonus, 0.9f, 1.3f); }
                        else if (pk == PK_SHIELD) { shield_tm = 8.0f; audio_play(&s_bonus, 0.9f, 1.0f); }
                        else if (pk == PK_MAGNET) { magnet_tm = 8.0f; audio_play(&s_bonus, 0.9f, 1.1f); }
                        else if (pk == PK_BOOST)  { boost_tm  = 4.5f; audio_play(&s_woohoo, 0.9f, 1.1f); }
                        if (meter > 100) meter = 100;
                    }
                }
            }
        }

        /* ---- Camera & Player Transform ---- */
        TrackSeg *psg = &segs[cur_seg];
        float fx, fz, rx, rz;
        dir_vec(psg->dir, &fx, &fz, &rx, &rz);
        float px = psg->cx + fx * seg_t + rx * p_lane;
        float pz = psg->cz + fz * seg_t + rz * p_lane;

        float target_yaw = dir_yaw(psg->dir);
        p_yaw   = lerp_angle(p_yaw, target_yaw, fminf(1.0f, dt * 12.0f));
        cam_yaw = lerp_angle(cam_yaw, target_yaw, fminf(1.0f, dt * 7.0f));

        float cfx = sinf(cam_yaw), cfz = cosf(cam_yaw);
        float cam_x, cam_y, cam_z, look_x, look_y, look_z;

        if (g_state == STATE_TITLE) {
            float ang = g_time * 0.45f;
            cam_x = px + sinf(ang) * 5.2f;
            cam_y = 2.6f;
            cam_z = pz + cosf(ang) * 5.2f;
            look_x = px; look_y = 1.1f; look_z = pz;
        } else {
            cam_x = px - cfx * 4.6f;
            cam_y = 2.75f + p_y * 0.50f;
            cam_z = pz - cfz * 4.6f;
            look_x = px + cfx * 9.0f;
            look_y = 1.15f + p_y * 0.40f;
            look_z = pz + cfz * 9.0f;
        }

        Mat4 proj, view, vp;
        m4_persp(&proj, 58.0f * (PI / 180.0f), (float)g_scr_w / (float)g_scr_h, 0.45f, 420.0f);
        m4_lookat(&view, cam_x, cam_y, cam_z, look_x, look_y, look_z, 0.0f, 1.0f, 0.0f);
        m4_mul(&vp, &proj, &view);

        /* ---- Render Frame ---- */
        static int f1_log = 0;
        if (!f1_log) tr2_log("7: loop gfx_begin");
        gfx_begin(0xFF2472CCu);
        if (!f1_log) tr2_log("7a: after gfx_begin");
        gfx_set_3d(&vp, &view);
        gfx_set_fog(0);

        /* 1. Sky Summit Skybox */
        if (m_sky.ok && tx_sky.ok) {
            gfx_set_depth(0, 0);
            gfx_bind_tex(&tx_sky);
            Mat4 sm;
            m4_trs(&sm, cam_x, cam_y - 10.0f, cam_z, 0.0f, g_time * 0.015f, 0.0f, 18.0f, 18.0f, 18.0f);
            gfx_draw_mesh(&m_sky, &sm);
            gfx_set_depth(1, 1);
        }

        /* 2. Sky Summit Track & Floating Islands */
        gfx_set_fog(1);
        gfx_bind_tex(&tx_machu);
        for (int i = 0; i < seg_count; i++) {
            int idx = (seg_head + i) % MAX_SEGS;
            TrackSeg *sg = &segs[idx];
            float syaw = dir_yaw(sg->dir);
            if (sg->obs == OBS_TURN_L || sg->obs == OBS_TURN_R) {
                Mat4 jm;
                m4_trs(&jm, sg->x, -0.60f, sg->z, 0.0f, syaw, 0.0f, 3.8f, 1.2f, 3.8f);
                gfx_draw_box(&jm);
            } else if (sg->mesh && sg->mesh->ok) {
                Mat4 mm;
                m4_trs(&mm, sg->x, sg->y, sg->z, 0.0f, syaw, 0.0f, 1.0f, 1.0f, 1.0f);
                gfx_draw_mesh(sg->mesh, &mm);
                if (sg->obs != OBS_GAP && sg->mesh != &m_bridge) {
                    float cfx2, cfz2, crx2, crz2;
                    dir_vec(sg->dir, &cfx2, &cfz2, &crx2, &crz2);
                    Mat4 cb;
                    m4_trs(&cb, sg->x - crx2 * 1.85f, 0.12f, sg->z - crz2 * 1.85f, 0.0f, syaw, 0.0f, 0.35f, 0.45f, sg->len);
                    gfx_draw_box(&cb);
                    m4_trs(&cb, sg->x + crx2 * 1.85f, 0.12f, sg->z + crz2 * 1.85f, 0.0f, syaw, 0.0f, 0.35f, 0.45f, sg->len);
                    gfx_draw_box(&cb);
                    if ((idx % 3) == 0) {
                        m4_trs(&cb, sg->x - crx2 * 2.15f, 1.35f, sg->z - crz2 * 2.15f, 0.0f, syaw, 0.0f, 0.55f, 2.7f, 0.55f);
                        gfx_draw_box(&cb);
                        m4_trs(&cb, sg->x + crx2 * 2.15f, 1.35f, sg->z + crz2 * 2.15f, 0.0f, syaw, 0.0f, 0.55f, 2.7f, 0.55f);
                        gfx_draw_box(&cb);
                    }
                }
                if (sg->obs == OBS_JUMP) {
                    Mat4 ob;
                    m4_trs(&ob, sg->x, 0.42f, sg->z, 0.0f, syaw, 0.0f, 3.3f, 0.84f, 0.48f);
                    gfx_draw_box(&ob);
                } else if (sg->obs == OBS_SLIDE) {
                    float sfx, sfz, srx, srz;
                    dir_vec(sg->dir, &sfx, &sfz, &srx, &srz);
                    Mat4 ob;
                    m4_trs(&ob, sg->x, 1.75f, sg->z, 0.0f, syaw, 0.0f, 3.6f, 0.85f, 0.55f);
                    gfx_draw_box(&ob);
                    m4_trs(&ob, sg->x - srx * 1.65f, 1.05f, sg->z - srz * 1.65f, 0.0f, syaw, 0.0f, 0.45f, 2.2f, 0.55f);
                    gfx_draw_box(&ob);
                    m4_trs(&ob, sg->x + srx * 1.65f, 1.05f, sg->z + srz * 1.65f, 0.0f, syaw, 0.0f, 0.45f, 2.2f, 0.55f);
                    gfx_draw_box(&ob);
                }
            }

            if (sg->has_island && m_island.ok) {
                float ifx, ifz, irx, irz;
                dir_vec(sg->dir, &ifx, &ifz, &irx, &irz);
                Mat4 im;
                m4_trs(&im, sg->x + irx * sg->isl_side, -14.0f + sinf(g_time + idx) * 0.5f,
                       sg->z + irz * sg->isl_side, 0.0f, (float)idx, 0.0f, 0.95f, 0.95f, 0.95f);
                gfx_draw_mesh(&m_island, &im);
            }
        }

        /* 3. Temple Idol at Opening Shrine */
        if (m_idol.ok && tx_idol.ok && g_state == STATE_TITLE) {
            gfx_bind_tex(&tx_idol);
            Mat4 im;
            m4_trs(&im, px, 1.9f + sinf(g_time * 2.5f) * 0.15f, pz + 2.4f, 0.0f, g_time * 1.4f, 0.0f, 0.9f, 0.9f, 0.9f);
            gfx_draw_mesh(&m_idol, &im);
        }

        /* 4. Coins, Gems & Powerups */
        gfx_bind_tex(&tx_machu);
        for (int k = 0; k < MAX_COINS; k++) {
            if (!pickups[k].active) continue;
            const T2Mesh *pm = &m_coin_g;
            float sc = 1.35f;
            if (pickups[k].kind == PK_COIN_R) pm = &m_coin_r;
            else if (pickups[k].kind == PK_COIN_B) pm = &m_coin_b;
            else if (pickups[k].kind == PK_GEM)    { pm = &m_gem; sc = 1.15f; }
            else if (pickups[k].kind == PK_SHIELD) { pm = &m_shield; sc = 1.1f; }
            else if (pickups[k].kind == PK_MAGNET) { pm = &m_magnet; sc = 1.1f; }
            else if (pickups[k].kind == PK_BOOST)  { pm = &m_boost;  sc = 1.1f; }
            Mat4 cm;
            m4_trs(&cm, pickups[k].x, pickups[k].y + sinf(g_time * 4.0f + k) * 0.12f,
                   pickups[k].z, 0.0f, g_time * 3.0f + k * 0.4f, 0.0f, sc, sc, sc);
            gfx_draw_mesh(pm, &cm);
        }

        /* 5. Player Character — 5-part 60 FPS Animated Rig (No T-Pose!) */
        const CharRig *crig = (g_char_idx == 0) ? &rig_guy : &rig_scarlett;
        const T2Tex   *ctex = (g_char_idx == 0) ? &tx_guy  : &tx_scarlett;
        if (crig->ok) {
            gfx_bind_tex(ctex);
            float cyc = g_time * (11.5f + p_speed * 0.25f);
            float run_s = (g_state == STATE_PLAY && p_on_ground && p_slide_tm <= 0.0f) ? 1.0f : 0.0f;
            float bob = run_s * fabsf(sinf(cyc)) * 0.10f;
            float leg_a = (p_slide_tm > 0.0f) ? 0.95f : (!p_on_ground ? 0.55f : (run_s * sinf(cyc) * 0.78f));
            float arm_a = (p_slide_tm > 0.0f) ? -0.4f : (!p_on_ground ? -0.7f : (run_s * sinf(cyc) * 0.72f));
            float pitch = (p_slide_tm > 0.0f) ? -1.10f : ((g_state == STATE_PLAY) ? 0.18f : 0.0f);
            float roll  = (p_lane_tgt - p_lane) * -0.40f;
            float y_base = (p_slide_tm > 0.0f) ? (p_y + 0.25f) : (p_y + bob);
            Mat4 base, part, mm;
            m4_trs(&base, px, y_base, pz, pitch, p_yaw + PI, roll, 1.35f, 1.35f, 1.35f);

            gfx_draw_mesh(&crig->torso, &base);
            m4_trs(&part, -0.09f, crig->hip_y, 0.0f,  leg_a, 0.0f, 0.0f, 1,1,1);
            m4_mul(&mm, &base, &part); gfx_draw_mesh(&crig->leg_l, &mm);
            m4_trs(&part,  0.09f, crig->hip_y, 0.0f, -leg_a, 0.0f, 0.0f, 1,1,1);
            m4_mul(&mm, &base, &part); gfx_draw_mesh(&crig->leg_r, &mm);
            m4_trs(&part, -crig->sh_x, crig->sh_y, 0.0f, -arm_a, 0.0f,  0.96f, 1,1,1);
            m4_mul(&mm, &base, &part); gfx_draw_mesh(&crig->arm_l, &mm);
            m4_trs(&part,  crig->sh_x, crig->sh_y, 0.0f,  arm_a, 0.0f, -0.96f, 1,1,1);
            m4_mul(&mm, &base, &part); gfx_draw_mesh(&crig->arm_r, &mm);
        }

        /* 6. Giant Demon Monkey Chase! */
        if (m_monkey.ok && monkey_dist < 8.0f) {
            gfx_bind_tex(&tx_monkey);
            float mx = px - fx * monkey_dist;
            float mz = pz - fz * monkey_dist;
            float mbob = fabsf(sinf(g_time * 11.0f)) * 0.35f;
            Mat4 km;
            float mmd = (monkey_dist < 2.2f) ? 2.2f : monkey_dist;
            mx = px - fx * mmd; mz = pz - fz * mmd;
            m4_trs(&km, mx, 0.80f + mbob, mz, 0.10f, p_yaw + PI, 0.0f, 0.88f, 0.88f, 0.88f);
            gfx_draw_mesh(&m_monkey, &km);
        }

        /* ---- 2D HUD ---- */
        if (!f1_log) tr2_log("7b: after 3D");
        gfx_begin_hud();
        char buf[96];

        if (g_state == STATE_TITLE) {
            gfx_hud_rect(340, 65, 600, 120, 0.05f, 0.08f, 0.14f, 0.78f);
            gfx_hud_text(405, 88, 6.0f, 1.0f, 0.85f, 0.22f, 1.0f, "TEMPLE RUN 2");
            gfx_hud_text(460, 145, 3.0f, 0.75f, 0.92f, 1.0f, 1.0f, "PS3 EDITION  1080P 60FPS");

            gfx_hud_rect(350, 515, 580, 130, 0.05f, 0.08f, 0.14f, 0.78f);
            gfx_hud_text(455, 535, 3.5f, 0.35f, 1.0f, 0.45f, 1.0f, "PRESS X TO RUN!");
            snprintf(buf, sizeof buf, "RUNNER: %s (TRIANGLE)", g_char_idx == 0 ? "GUY DANGEROUS" : "SCARLETT FOX");
            gfx_hud_text(385, 580, 2.5f, 1.0f, 0.95f, 0.75f, 1.0f, buf);
            gfx_hud_text(390, 612, 2.2f, 0.8f, 0.88f, 0.95f, 1.0f, "X:JUMP  O:SLIDE  L/R:TURN  START:PAUSE");
        } else {
            /* Top-right Score / Coins / Gems */
            gfx_hud_rect(940, 22, 315, 118, 0.04f, 0.07f, 0.12f, 0.68f);
            snprintf(buf, sizeof buf, "SCORE %d", score);
            gfx_hud_text(958, 34, 3.2f, 1.0f, 0.95f, 0.35f, 1.0f, buf);
            snprintf(buf, sizeof buf, "DIST  %dM", (int)dist_m);
            gfx_hud_text(958, 66, 2.6f, 0.85f, 0.95f, 1.0f, 1.0f, buf);
            snprintf(buf, sizeof buf, "COINS %d  GEMS %d", coins, gems);
            gfx_hud_text(958, 98, 2.4f, 0.4f, 1.0f, 0.55f, 1.0f, buf);

            /* Top-left Powerup Meter */
            gfx_hud_rect(25, 22, 270, 56, 0.04f, 0.07f, 0.12f, 0.68f);
            gfx_hud_text(38, 30, 2.2f, 0.85f, 0.95f, 1.0f, 1.0f, meter >= 100 ? "POWER READY! (TRI)" : "POWER METER");
            gfx_hud_rect(38, 54, 240, 14, 0.15f, 0.18f, 0.25f, 0.9f);
            gfx_hud_rect(38, 54, 2.4f * (float)meter, 14,
                         meter >= 100 ? 0.25f : 0.95f, meter >= 100 ? 1.0f : 0.78f, 0.2f, 1.0f);

            if (shield_tm > 0.0f) gfx_hud_text(38, 86, 2.4f, 0.3f, 0.9f, 1.0f, 1.0f, "SHIELD ACTIVE");
            if (magnet_tm > 0.0f) gfx_hud_text(38, 112, 2.4f, 1.0f, 0.45f, 0.9f, 1.0f, "MAGNET ACTIVE");
            if (boost_tm > 0.0f)  gfx_hud_text(38, 138, 2.4f, 1.0f, 0.85f, 0.2f, 1.0f, "MEGA BOOST!");
        }

        if (g_state == STATE_PAUSE) {
            gfx_hud_rect(410, 240, 460, 200, 0.04f, 0.06f, 0.12f, 0.86f);
            gfx_hud_text(535, 270, 5.0f, 1.0f, 0.88f, 0.25f, 1.0f, "PAUSED");
            gfx_hud_text(470, 345, 3.0f, 0.4f, 1.0f, 0.5f, 1.0f, "X / START: RESUME");
            gfx_hud_text(470, 388, 3.0f, 1.0f, 0.65f, 0.4f, 1.0f, "O: MAIN MENU");
        } else if (g_state == STATE_DEAD) {
            gfx_hud_rect(340, 195, 600, 285, 0.08f, 0.03f, 0.04f, 0.88f);
            gfx_hud_text(465, 220, 5.0f, 1.0f, 0.35f, 0.3f, 1.0f, "GAME OVER");
            gfx_hud_text(390, 278, 2.8f, 1.0f, 0.82f, 0.55f, 1.0f, dead_reason);
            snprintf(buf, sizeof buf, "SCORE: %d   BEST: %d", score, best_score);
            gfx_hud_text(390, 322, 2.8f, 1.0f, 1.0f, 1.0f, 1.0f, buf);
            gfx_hud_text(415, 376, 3.0f, 0.4f, 1.0f, 0.5f, 1.0f, "X: PLAY AGAIN");
            if (gems > 0) {
                snprintf(buf, sizeof buf, "TRIANGLE: SAVE ME (1 GEM - %d LEFT)", gems);
                gfx_hud_text(370, 418, 2.6f, 0.35f, 0.9f, 1.0f, 1.0f, buf);
            }
        }

        gfx_end_hud();
        if (!f1_log) tr2_log("7c: after hud");
        gfx_end();
        if (!f1_log) { f1_log = 1; tr2_log("8: loop frame1 OK"); }
    }

    audio_term();
    gfx_term();
    return 0;
}

#include <libdragon.h>
#include <math.h>

/* First-person endless road. Ground is drawn with textured triangles:
   grass off the road, sand shoulders, asphalt with the dashed centre line.
   Road segments come from a hash of their index, so the road never ends. */

#define SCREEN_W        320
#define SCREEN_H        240
#define HORIZON         110.0f
#define FOCAL           120.0f
#define CAM_H           1.5f
#define CAM_DIST        4.0f
#define SEG_LEN         4.0f
#define ROAD_W          4.0f    /* road is 8 units wide */
#define SHOULDER_W      3.0f    /* sand strip beyond the road */
#define GRASS_W         16.0f   /* grass reaches this far out */
#define DRAW_SEGS       60
#define MAX_SPEED       1.0f
#define TEXELS_PER_UNIT 4.0f    /* 32x32 texture repeats every 8 world units */

static uint32_t hash_u32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

/* Target heading for a segment: constant over 16-segment blocks. */
static float curve_at(uint32_t seg)
{
    int v = (int)(hash_u32(seg >> 4) % 7) - 3;   /* -3..3 */
    return v * 0.04f;
}

/* Per-frame road data, indexed by segment boundary k (0..DRAW_SEGS). */
static float cen[DRAW_SEGS + 1];  /* road centre, world units */
static float zz[DRAW_SEGS + 1];   /* depth */
static float inv[DRAW_SEGS + 1];  /* 1 / depth */
static float sy[DRAW_SEGS + 1];   /* screen y */
static float tt[DRAW_SEGS + 1];   /* texture t, texels */
static float g_px;                /* player lateral offset */

static float proj_x(int k, float L)
{
    float x = SCREEN_W / 2.0f + (cen[k] + L - g_px) * inv[k] * FOCAL;
    if (x < -3000.0f) x = -3000.0f;
    if (x >  3000.0f) x =  3000.0f;
    return x;
}

/* One ground strip between lateral offsets L0 and L1 on segment k. */
static void band(int k, float L0, float L1)
{
    float s0 = (L0 + ROAD_W) * TEXELS_PER_UNIT;
    float s1 = (L1 + ROAD_W) * TEXELS_PER_UNIT;
    float v0[5] = { proj_x(k, L0),     sy[k],     s0, tt[k],     inv[k]     };
    float v1[5] = { proj_x(k, L1),     sy[k],     s1, tt[k],     inv[k]     };
    float v2[5] = { proj_x(k + 1, L1), sy[k + 1], s1, tt[k + 1], inv[k + 1] };
    float v3[5] = { proj_x(k + 1, L0), sy[k + 1], s0, tt[k + 1], inv[k + 1] };
    rdpq_triangle(&TRIFMT_TEX, v0, v1, v2);
    rdpq_triangle(&TRIFMT_TEX, v0, v2, v3);
}


#define TREE_W      3.0f    /* half-width of a tree billboard, world units */
#define TREE_H      6.0f    /* height of a tree, world units */
#define TREE_OFF    (ROAD_W + SHOULDER_W + 1.5f)

/* Roadside tree placed at boundary k, lateral position L (road-relative).
   Drawn as a textured billboard with alpha cutout. */
static void tree_at(int k, float L)
{
    float xc = proj_x(k, L);
    float hw = TREE_W * inv[k] * FOCAL;
    float top = sy[k] - TREE_H * inv[k] * FOCAL;
    float v0[5] = { xc - hw, sy[k], 0.0f,  32.0f, inv[k] };
    float v1[5] = { xc + hw, sy[k], 32.0f, 32.0f, inv[k] };
    float v2[5] = { xc + hw, top,   32.0f, 0.0f,  inv[k] };
    float v3[5] = { xc - hw, top,   0.0f,  0.0f,  inv[k] };
    rdpq_triangle(&TRIFMT_TEX, v0, v1, v2);
    rdpq_triangle(&TRIFMT_TEX, v0, v2, v3);
}

/* Flat-coloured quad, used for sky, dashboard and HUD. */
static void quad(float x0, float y0, float x1, float y1,
                 float x2, float y2, float x3, float y3,
                 float r, float g, float b)
{
    float a[6] = {x0, y0, r, g, b, 1.0f};
    float c[6] = {x1, y1, r, g, b, 1.0f};
    float d[6] = {x2, y2, r, g, b, 1.0f};
    float e[6] = {x3, y3, r, g, b, 1.0f};
    rdpq_triangle(&TRIFMT_SHADE, a, c, d);
    rdpq_triangle(&TRIFMT_SHADE, a, d, e);
}

int main(void)
{
    debug_init_emulog();
    debug_init_usblog();

    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 3, GAMMA_NONE, FILTERS_RESAMPLE);
    joypad_init();
    rdpq_init();
    dfs_init(DFS_DEFAULT_LOCATION);

    sprite_t *spr_grass = sprite_load("rom:/grass.sprite");
    sprite_t *spr_sand  = sprite_load("rom:/sand.sprite");
    sprite_t *spr_road  = sprite_load("rom:/asphalt.sprite");
    surface_t tex_grass = sprite_get_pixels(spr_grass);
    surface_t tex_sand  = sprite_get_pixels(spr_sand);
    surface_t tex_road  = sprite_get_pixels(spr_road);
    sprite_t *spr_tree  = sprite_load("rom:/tree.sprite");
    surface_t tex_tree  = sprite_get_pixels(spr_tree);

    rdpq_texparms_t tp = { .s.repeats = REPEAT_INFINITE, .t.repeats = REPEAT_INFINITE };

    float pos = 0.0f;   /* distance travelled */
    float speed = 0.0f;
    float px = 0.0f;

    while (1) {
        joypad_poll();
        joypad_inputs_t in = joypad_get_inputs(JOYPAD_PORT_1);

        /* A = gas, B = brake, stick or D-pad = steer. */
        if (in.btn.a) speed += 0.012f;
        if (in.btn.b) speed -= 0.03f;
        speed -= 0.002f;
        if (speed < 0.0f) speed = 0.0f;
        if (speed > MAX_SPEED) speed = MAX_SPEED;

        px += (in.stick_x / 127.0f) * 0.08f * (0.3f + speed);
        if (in.btn.d_left)  px -= 0.04f * (0.3f + speed);
        if (in.btn.d_right) px += 0.04f * (0.3f + speed);

        if (fabsf(px) > ROAD_W) speed *= 0.97f;   /* off-road drag */
        if (px >  ROAD_W * 1.5f) px =  ROAD_W * 1.5f;
        if (px < -ROAD_W * 1.5f) px = -ROAD_W * 1.5f;
        g_px = px;

        pos += speed;

        /* Build the visible road from the segment the car is on. */
        int base = (int)(pos / SEG_LEN);
        float frac = pos / SEG_LEN - base;
        float phase = fmodf(pos * TEXELS_PER_UNIT, 32.0f);

        float heading = 0.0f;
        cen[0] = 0.0f;
        for (int k = 0; k <= DRAW_SEGS; k++) {
            float z = (k - frac) * SEG_LEN + CAM_DIST;
            zz[k] = z < 1.0f ? 1.0f : z;
            inv[k] = 1.0f / zz[k];
            sy[k] = HORIZON + CAM_H * FOCAL * inv[k];
            tt[k] = phase + (k - frac) * SEG_LEN * TEXELS_PER_UNIT;
            if (k > 0) {
                heading += (curve_at((uint32_t)(base + k)) - heading) * 0.1f;
                cen[k] = cen[k - 1] + heading * SEG_LEN;
            }
        }

        surface_t *disp = display_get();
        rdpq_attach_clear(disp, NULL);
        rdpq_set_mode_standard();

        /* Flat parts: sky, ground base colour below the horizon. */
        rdpq_mode_combiner(RDPQ_COMBINER_SHADE);
        quad(0, 0, SCREEN_W, 0, SCREEN_W, HORIZON, 0, HORIZON, 0.45f, 0.7f, 1.0f);
        quad(0, HORIZON, SCREEN_W, HORIZON, SCREEN_W, SCREEN_H, 0, SCREEN_H, 0.1f, 0.4f, 0.1f);

        /* Textured ground. Each band of the screen belongs to exactly one
           segment, so the bands don't overlap and drawing order doesn't matter.
           One texture upload per material per frame. */
        rdpq_mode_combiner(RDPQ_COMBINER_TEX);
        rdpq_mode_filter(FILTER_POINT);

        rdpq_tex_upload(TILE0, &tex_grass, &tp);
        for (int k = 0; k < DRAW_SEGS; k++) {
            band(k, -GRASS_W, -ROAD_W - SHOULDER_W);
            band(k,  ROAD_W + SHOULDER_W, GRASS_W);
        }

        rdpq_tex_upload(TILE0, &tex_sand, &tp);
        for (int k = 0; k < DRAW_SEGS; k++) {
            band(k, -ROAD_W - SHOULDER_W, -ROAD_W);
            band(k,  ROAD_W, ROAD_W + SHOULDER_W);
        }

        rdpq_tex_upload(TILE0, &tex_road, &tp);
        for (int k = 0; k < DRAW_SEGS; k++)
            band(k, -ROAD_W, ROAD_W);

        /* Roadside trees, far to near. Placement comes from the absolute
           segment index, so trees stay put as you drive past them. */
        rdpq_tex_upload(TILE0, &tex_tree, NULL);
        rdpq_mode_alphacompare(1);
        for (int k = DRAW_SEGS - 1; k >= 0; k--) {
            uint32_t h = hash_u32((uint32_t)(base + k) * 7u + 3u) % 4u;
            if (h == 0) tree_at(k, -TREE_OFF);
            else if (h == 1) tree_at(k, TREE_OFF);
        }
        rdpq_mode_alphacompare(0);

        /* First-person dashboard and speed bar. */
        rdpq_mode_combiner(RDPQ_COMBINER_SHADE);
        quad(0, 200, SCREEN_W, 200, SCREEN_W, SCREEN_H, 0, SCREEN_H, 0.12f, 0.1f, 0.1f);
        float bar = 100.0f * speed / MAX_SPEED;
        quad(10, 10, 10 + bar, 10, 10 + bar, 18, 10, 18, 1.0f, 0.9f, 0.1f);

        rdpq_detach_show();
    }
}

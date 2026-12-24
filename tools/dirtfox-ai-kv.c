// dirtfox-ai-opus.c - closed-loop, video-only AI racer for Namco System 2 "Dirt Fox" on MiSTer.
//
// Input : the core's upright 224x288 picture, read from the screen_rotate triple buffer in DDR3.
// Output: a virtual keyboard on /dev/uinput. No game RAM is read.
//
// Every video frame (60 Hz):
//   1. PERCEIVE  exact-palette classification into a 4 px grid, then a clearance field
//                (distance to the nearest wall/kerb/grass), rivals, HUD digits and arrows.
//   2. PLAN      roll the measured vehicle model (wheel slew, steering lag, yaw gain) forward for
//                a fan of two-phase steering plans and score them on that clearance field.
//   3. ACT       servo the core's simulated wheel to the best plan's first-phase position.
//
// Facts measured on the hardware (not assumptions):
//   * KEY_RIGHT turns the car right (the world rotates counter-clockwise). No inversion.
//   * The core turns the d-pad into a wheel that slews 8/127 a frame and self-centres at 8 a frame.
//   * The car is drawn at a fixed point (111,222), always pointing up; the world rotates around it.
//   * 1 km/h = 0.0315 px/frame; full lock yaws ~2.3 deg/frame, ~4 frames after the wheel moves.
//   * Turn arrows light 1-2 s BEFORE the bend: they say which way, the road geometry says when.
//   * The attract demo shows the full race HUD, but its field size reads "/0"; a real race is "/1"+.

#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/uinput.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define FB_W 224
#define FB_H 288
#define FB_PHYS 0x24000000u
#define FB_STEP 0x00800000u
#define FPS 60.606 // the board's refresh

#define CELL 4
#define GW (FB_W / CELL)
#define GH (FB_H / CELL)
#define CAR_X 111.0f
#define CAR_Y 222.0f
#define DEG (float)(M_PI / 180.0)

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s) { (void)s; g_stop = 1; }

static double cpu_sec(void) { struct timespec c; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c); return c.tv_sec + c.tv_nsec * 1e-9; }
static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// ------------------------------------------------------------------ policy (tunable numbers)
typedef struct {
    double px_per_kmh;      // px/frame per km/h
    double yaw_base, yaw_slope; // deg/frame at full lock = base + slope * km/h
    double slide_tar, slide_dirt, slide_water, slide_ice; // frames by which the direction of travel lags the nose
    double steer_lag;       // frames from wheel to visible yaw
    double hit_clear;       // clearance (px) at which the car touches a wall
    double want_clear;      // clearance (px) beyond which a wall no longer matters
    double w_progress, w_clear, w_steer, w_change, w_tail, w_arrow, w_course, w_scrub, w_rival;
    double rival_x, rival_fade, rival_trust, rival_brake, rival_bend; // contact half-width, px of margin beyond it, frames a prediction is good for, frames ahead at which to consider braking
    double w_slow, w_hit;   // speed given up (1 = its cost in way), running into something solid
    double course_hit;      // the least course cost of a plan that ends in contact: it does not follow the course either
    double wet_scrub;       // speed lost in water costs this much more: it takes that much longer to get back
    double scrub_cap;       // the most that can cost: less than running into something
    double w_back;          // turning back on the course
    double course_ahead, course_dead, course_slope, course_travel; // the course term: px looked ahead, free deg, deg to full cost, 0 = nose .. 1 = travel
    double lift_frames;     // lift the throttle when the best plan hits within this many frames
    double brake_frames;    // ... and brake within this many
    double slip_brake;      // how much earlier in water: 0 = the same, 1 = twice
    double shift_low_mid_kmh, shift_mid_top_kmh, downshift_top_mid_kmh, downshift_mid_low_kmh;
    double stage2_kmh;      // stage 2 bends tighter than the view ahead allows at full speed
    double uturn_kmh;       // brake down to this before a wrong-way turnaround
} Policy;

static Policy P = {
    .px_per_kmh = 0.0315, .yaw_base = 0.10, .yaw_slope = 0.0243, .steer_lag = 4, .slide_tar = 3, .slide_dirt = 12, .slide_water = 20, .slide_ice = 25,
    .hit_clear = 10, .want_clear = 30,
    .w_progress = 10, .w_clear = 9, .w_steer = 0.15, .w_change = 0.15, .w_tail = 2.0, .w_arrow = 1.2, .w_course = 2.77, .w_scrub = 0.012, .w_rival = 5, .rival_x = 23, .rival_fade = 16, .rival_trust = 50, .rival_brake = 45, .rival_bend = 0, .w_slow = 0.3, .w_hit = 4.8,
    .course_ahead = 330, .course_dead = 20, .course_slope = 85, .course_travel = 1.35, .course_hit = 1, .w_back = 6, .wet_scrub = 1.3, .scrub_cap = 99,
    .lift_frames = 10, .brake_frames = 5, .slip_brake = 0.7,
    .shift_low_mid_kmh = 110, .shift_mid_top_kmh = 168, .downshift_top_mid_kmh = 125, .downshift_mid_low_kmh = 60,
    .stage2_kmh = 400, .uturn_kmh = 80,
};

// Accepts JSON or key=value lines; keys of older policies are ignored.
static void policy_load(const char *path) {
#define K(n) { #n, &P.n }
    static const struct { const char *k; double *v; } keys[] = {
        K(px_per_kmh), K(yaw_base), K(yaw_slope), K(steer_lag), K(hit_clear), K(want_clear), K(w_progress), K(w_clear),
        K(slide_tar), K(slide_dirt), K(slide_water), K(slide_ice), K(w_steer), K(w_change), K(w_tail), K(w_arrow), K(w_course), K(course_ahead), K(course_dead), K(course_slope), K(course_travel), K(course_hit), K(w_back), K(wet_scrub), K(scrub_cap), K(w_scrub), K(w_rival), K(rival_x), K(rival_fade), K(rival_trust), K(rival_brake), K(rival_bend), K(w_slow), K(w_hit), K(lift_frames), K(brake_frames), K(slip_brake),
        { "opus_shift_low_mid_kmh", &P.shift_low_mid_kmh }, { "opus_shift_mid_top_kmh", &P.shift_mid_top_kmh },
        { "opus_downshift_top_mid_kmh", &P.downshift_top_mid_kmh }, { "opus_downshift_mid_low_kmh", &P.downshift_mid_low_kmh },
        K(stage2_kmh), K(uturn_kmh),
    };
#undef K
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[256], k[64];
    double v;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, " %*[{\", ]%63[a-z0-9_]%*[\"=: ]%lf", k, &v) != 2 &&
            sscanf(line, " %63[a-z0-9_]%*[\"=: ]%lf", k, &v) != 2) continue;
        for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
            if (!strcmp(k, keys[i].k)) *keys[i].v = v;
    }
    fclose(f);
}

// ------------------------------------------------------------------ virtual keyboard
static int kv_cab = 0;
enum { K_LEFT, K_RIGHT, K_ACCEL, K_BRAKE, K_UP, K_DOWN, K_COIN, K_COUNT };
static const int KEYCODE[K_COUNT] = {
    KEY_LEFT, KEY_RIGHT, KEY_LEFTCTRL, KEY_LEFTALT, KEY_SPACE, KEY_LEFTSHIFT, KEY_5
};
static int kb_fd = -1;
static bool kb_state[K_COUNT];

static FILE *kv_keys = NULL;
static void kb_set(int k, bool down) {
    if (kb_state[k] == down) return;
    kb_state[k] = down;
    if (kv_keys) { fprintf(kv_keys, "%d %d %d\n", kv_cab, k, down ? 1 : 0); fflush(kv_keys); }
    if (kb_fd < 0) return;
    struct input_event e[2];
    memset(e, 0, sizeof e);
    e[0].type = EV_KEY; e[0].code = KEYCODE[k]; e[0].value = down;
    e[1].type = EV_SYN; e[1].code = SYN_REPORT;
    if (write(kb_fd, e, sizeof e) < 0) perror("uinput write");
}
static void kb_release_all(void) { for (int k = 0; k < K_COUNT; k++) kb_set(k, false); }

static int kb_open(int profile) {
    const char *kp = getenv("KV_KEYPIPE");
    if (kp) { kv_keys = fopen(kp, "w"); if (!kv_keys) { perror(kp); return -1; } return 0; }
    kb_fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (kb_fd < 0) { perror("open /dev/uinput"); return -1; }
    ioctl(kb_fd, UI_SET_EVBIT, EV_KEY);
    ioctl(kb_fd, UI_SET_EVBIT, EV_SYN);
    for (int k = 0; k < K_COUNT; k++) ioctl(kb_fd, UI_SET_KEYBIT, KEYCODE[k]);
    ioctl(kb_fd, UI_SET_KEYBIT, KEY_Z); // MiSTer wants letters before it calls a device a keyboard
    struct uinput_user_dev u;
    memset(&u, 0, sizeof u);
    snprintf(u.name, sizeof u.name, "DirtFox-AI-P%d", profile);
    u.id.bustype = BUS_USB; u.id.vendor = 0x1234; u.id.product = 0xDF02; u.id.version = 3;
    if (write(kb_fd, &u, sizeof u) < 0 || ioctl(kb_fd, UI_DEV_CREATE) < 0) { perror("uinput create"); return -1; }
    return 0;
}
static void kb_close(void) {
    if (kb_fd < 0) return;
    kb_release_all();
    usleep(50000);
    ioctl(kb_fd, UI_DEV_DESTROY);
    close(kb_fd);
    kb_fd = -1;
}

// ------------------------------------------------------------------ framebuffer
static const uint32_t *fb_buf[3];
static uint32_t frame[FB_H][FB_W]; // 0x00BBGGRR

/* KV260 port: frames come from kv_feeder via /dev/shm/dfkv_fb<cab> (u32 seq, u32 pad, px[288][224]). */
static int kv_cab_unused = 0;
static int fb_open(void) {
    char p[64]; snprintf(p, sizeof p, "/dev/shm/dfkv_fb%d", kv_cab);
    int fd = open(p, O_RDONLY);
    if (fd < 0) { perror(p); return -1; }
    void *m = mmap(NULL, 8 + sizeof frame, PROT_READ, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) { perror("mmap shm"); return -1; }
    close(fd);
    for (int i = 0; i < 3; i++) fb_buf[i] = (const uint32_t *)((const uint8_t *)m + 8);
    return 0;
}

// ------------------------------------------------------------------ frame clock and wheel servo
// A small real-time thread watches the three buffers. The rotator fills each one from its right
// column to its left one, so a changed left edge marks a complete picture and the start of
// vertical blank, which is when the core samples the d-pad and moves its simulated wheel by 8.
// Setting the keys right after that edge makes every key state last a whole number of wheel steps,
// so the wheel is known exactly, and the planner always gets the newest complete picture.
#define LAG_MAX 12
static struct {
    pthread_mutex_t mx;
    pthread_cond_t cv;
    unsigned seq;            // frames since start
    int buf;                 // newest complete buffer
    bool still;              // no change seen: ticking on the wall clock
    double t;                // when it completed
    float target;            // wanted wheel, -127..127
    float wheel, hist[LAG_MAX]; // the core's wheel now and over the last frames ([0] = newest)
    float integ;             // error left over by the 8-unit steps, worked off by the next ones
    float brake;             // the brake pedal, 0..1
    int air;                 // frames left of a jump: the wheels are off the ground
    float kmh, heading;      // speed (from the planner) and integrated heading, deg
} ck = { .mx = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

static float wheel_step(float w, float target, float n) {
    float d = target - w;
    return fabsf(d) <= 8 * n ? target : w + (d > 0 ? 8 * n : -8 * n);
}
static float yaw_at_lock(float kmh) { return (float)(P.yaw_base + P.yaw_slope * kmh); }

// The brake is a pedal too, which its key moves down and up again: measured, the full 3.1 km/h a
// frame is reached after some 16 frames, and it goes on braking for as long after the release.
#define BRAKE_RAMP 16.0f

static void servo_tick(void) {
    ck.wheel = wheel_step(ck.wheel, kb_state[K_LEFT] ? -127 : kb_state[K_RIGHT] ? 127 : 0, 1);
    memmove(ck.hist + 1, ck.hist, sizeof ck.hist - sizeof *ck.hist);
    ck.hist[0] = ck.wheel;
    ck.brake = clampf(ck.brake + (kb_state[K_BRAKE] ? 1 : -1) / BRAKE_RAMP, 0, 1);
    if (ck.air > 0) ck.air--;
    else ck.heading += ck.hist[(int)P.steer_lag] / 127 * yaw_at_lock(ck.kmh);
    ck.integ = clampf(0.8f * ck.integ + ck.target - ck.wheel, -24, 24);
    // the key whose next step leaves the least error
    float best = 1e9f;
    int key = 0;
    for (int k = 0; k <= 2; k++) { // release first: on a tie, press nothing
        float w = wheel_step(ck.wheel, k == 1 ? -127 : k == 2 ? 127 : 0, 1);
        float e = fabsf(0.8f * ck.integ + ck.target - w);
        if (e < best - 0.01f) { best = e; key = k; }
    }
    kb_set(K_LEFT, key == 1);
    kb_set(K_RIGHT, key == 2);
}

static void *clock_thread(void *arg) {
    (void)arg;
    uint32_t edge[3] = {0};
    double last = now_sec();
    while (!g_stop) {
        int pick = -1;
        for (int i = 0; i < 3; i++) {
            uint32_t h = 2166136261u;
            for (int y = 2; y < FB_H; y += 5)
                for (int x = 0; x < 2; x++) h = (h ^ fb_buf[i][y * FB_W + x]) * 16777619u;
            if (h != edge[i]) { edge[i] = h; pick = i; }
        }
        double t = now_sec();
        if (pick >= 0 && t - last < 0.5 / FPS) pick = -1; // the rest of an edge caught half written
        if (pick < 0 && t - last < 1.6 / FPS) { usleep(700); continue; }
        int n = (int)((t - last) * FPS + 0.5); // frames whose edge happened to look the same
        if (n < 1) n = 1;
        if (n > 6) n = 6;
        last = pick >= 0 ? t : last + n / FPS;
        pthread_mutex_lock(&ck.mx);
        for (int i = 0; i < n; i++) servo_tick();
        ck.seq += n;
        ck.still = pick < 0;
        if (pick >= 0) ck.buf = pick;
        ck.t = t;
        pthread_cond_signal(&ck.cv);
        pthread_mutex_unlock(&ck.mx);
    }
    pthread_mutex_lock(&ck.mx);
    pthread_cond_signal(&ck.cv);
    pthread_mutex_unlock(&ck.mx);
    return NULL;
}

static pthread_t clock_tid;
static void pin(pthread_t th, int cpu) {
#ifdef __arm__
    cpu_set_t c;
    CPU_ZERO(&c); CPU_SET(cpu, &c);
    pthread_setaffinity_np(th, sizeof c, &c);
#else
    (void)th; (void)cpu;
#endif
}

// MiSTer's own process never leaves core 1. The planner gets core 0; the clock needs little and shares.
static void clock_start(void) {
    pthread_create(&clock_tid, NULL, clock_thread, NULL);
    pin(clock_tid, 1);
    pin(pthread_self(), 0);
    setpriority(PRIO_PROCESS, 0, -10);
    struct sched_param sp = { .sched_priority = 20 };
    pthread_setschedparam(clock_tid, SCHED_FIFO, &sp);
}

// The buffers are mapped uncached: 128-byte bursts read them 6x faster than memcpy's words.
static void burst_copy(void *d, const void *s, size_t n) {
#ifdef __arm__
    for (; n >= 128; n -= 128)
        __asm__ volatile("vldmia %1!, {d0-d15}\n vstmia %0!, {d0-d15}\n" : "+r"(d), "+r"(s) :: "memory",
            "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7", "d8", "d9", "d10", "d11", "d12", "d13", "d14", "d15");
#endif
    memcpy(d, s, n);
}

// Waits for the next picture and copies it; returns the number of frames since the last call.
static int fb_wait(bool *fresh) {
    static unsigned seen = 0;
    pthread_mutex_lock(&ck.mx);
    while (ck.seq == seen && !g_stop) pthread_cond_wait(&ck.cv, &ck.mx);
    int n = (int)(ck.seq - seen), b = ck.buf;
    seen = ck.seq;
    *fresh = !ck.still;
    pthread_mutex_unlock(&ck.mx);
    burst_copy(frame, fb_buf[b], sizeof frame);
    return n;
}

// ------------------------------------------------------------------ palette
// What the surfaces do, measured: ruts, gravel and grass cost next to nothing, water halves the
// acceleration and doubles the cost of cornering, boulders, hedges, trees and walls stop the car.
enum { C_OFF, C_ROAD, C_NEUTRAL, C_RIVAL, C_WATER, C_RAMP, C_ROCK, C_SHINGLE, C_FOAM, C_RUT, C_GRASS, C_TAR, C_ICE, C_SNOW, C_STRAW, C_PLANK, C_MAX };
static uint8_t lut[32768];
static uint8_t kind[FB_H][FB_W]; // the class of every pixel of this frame

static inline int pal(uint32_t p) { return ((p >> 3) & 31) << 10 | ((p >> 11) & 31) << 5 | ((p >> 19) & 31); }
static void lut_set(const uint8_t (*c)[3], int n, int cls) {
    for (int i = 0; i < n; i++) lut[(c[i][0] >> 3) << 10 | (c[i][1] >> 3) << 5 | (c[i][2] >> 3)] = cls;
}
#define LUT(cls, ...) do { static const uint8_t c_[][3] = { __VA_ARGS__ }; lut_set(c_, sizeof c_ / 3, cls); } while (0)

static void classify(void) {
    for (int y = 0; y < FB_H; y++)
        for (int x = 0; x < FB_W; x++) kind[y][x] = lut[pal(frame[y][x])];
}

static void lut_init(void) {
    LUT(C_TAR, {72,72,72}, {64,68,72}, {64,68,64});
    LUT(C_ROAD, {128,100,56}, {128,104,56}, {128,96,56}, {128,96,48});
    LUT(C_RAMP, {120,88,32}, {120,92,32}, {112,84,24}, {136,108,56}, {136,112,56}, {152,120,72}, {128,104,48}, {144,116,64}, {144,116,56});
    LUT(C_ICE, {144,152,152}, {152,164,176}, {136,140,120}, {128,128,96}, {112,120,120}, {112,136,152}, {112,104,80},
               {168,188,224}, {176,192,224}, {184,204,224}, {152,180,200}, {136,164,184}, {168,184,216}, {168,188,208}, {144,172,192}, {176,196,216});
    // Paint, HUD text and outlines, the overhead gantry, tyre marks: seen over any surface
    LUT(C_NEUTRAL, {248,252,248}, {184,252,248}, {48,80,96}, {88,92,40}, {248,252,120}, {72,84,24},
                   {200,232,200}, {40,0,0}, {32,36,32}, {112,184,248}, {128,132,128}, {184,184,136},
                   {168,172,168}, {48,60,48}, {248,168,0}, {248,152,32}, {208,140,24}, {168,68,0},
                   {144,156,160}, {56,0,0}, {0,88,80}, {176,184,184}, {248,8,0}, {176,24,24}, {8,72,200},
                   {40,104,232}, {80,140,248}, {56,116,248}, {24,88,216}, {56,56,56}, {96,96,96},
                   {48,48,40}, {96,68,24}, {96,68,32}, {96,64,24}, {88,60,16},
                   {136,108,64}, {136,104,64}, {144,116,72}, {144,120,80}, {152,124,80}, {160,132,88}, {168,136,88}, {184,144,96}, // dust
                   {160,128,104}, {160,128,112}, {152,120,104},
                   {208,208,208}, {112,116,112}, {160,160,160},                                    // the painted SS-2 banner
                   {168,64,24}, {216,56,0}, {224,88,48}, {232,104,72}, {240,144,136}, {120,64,40}, {112,0,0}, {72,16,0}, // ramp lip
                   {248,72,0}, {192,208,0}, {216,228,24}, {240,88,24}, {144,140,24});                 // "EXTENDED!"
    LUT(C_RIVAL, {136,12,216}, {168,56,248}, {112,20,168}, {96,24,136}, {192,116,248}, {152,0,248}, {144,4,232}, {224,176,248}, {72,24,96});
    // Boulders and the shingle of the shore share these; only shingle is speckled with C_SHINGLE.
    LUT(C_ROCK, {88,64,64}, {64,64,32}, {48,32,32}, {88,88,88}, {152,144,136}, {48,48,48}, {96,96,104}, {24,24,24});
    LUT(C_SHINGLE, {88,80,64}, {120,104,96}, {112,104,88}, {136,128,104});
    LUT(C_FOAM, {40,40,48}, {104,112,112}, {64,80,88}, {56,56,64}, {136,128,144}); // the water's edge; also in the boulders
    LUT(C_RUT, {120,96,48}, {112,88,48}, {96,72,40}, {96,64,40}, {104,72,48}, {104,80,48}, {96,72,48}, {88,64,40}, {112,96,56});
    LUT(C_GRASS, {48,68,0}, {64,80,0}, {72,92,0}, {80,100,0}, {96,112,0});
    LUT(C_WATER, {24,128,200}, {0,92,168}, {48,160,224}, {64,164,224},
                 {0,72,88}, {0,56,80}, {0,80,96}, {0,96,104}, {40,96,104}, {72,160,192}, {56,120,136}, {64,144,168}, {80,168,200}, {88,192,232},
                 {24,112,176}, {96,160,208}, {72,144,200}, {48,128,184}, {144,192,216}, {176,224,240}, {56,128,152}, // spray
                 {24,112,176}, {96,160,208}, {72,144,200}, {48,128,184}, {144,192,216}, {176,224,240}, {56,128,152}); // spray
    // Stage 5: the humps across the road, and the banks beside it, are of the same straw.
    LUT(C_STRAW, {104,88,0}, {112,96,0}, {88,64,8}, {96,72,0}, {120,108,0}, {80,52,8}, {128,120,40}, {136,132,88}, {120,120,0});
    LUT(C_STRAW, {88,72,16}, {104,80,24}, {128,104,80}, {80,56,16}, {72,48,8}); // mounds of earth, stages 2 and 5
    LUT(C_GRASS, {64,100,0}, {80,116,0}, {80,120,0}, {48,84,0}, {24,92,0}, {40,120,0}, {24,88,0}, {40,124,0}, {32,108,0}, {48,140,0}, {32,112,0}, {56,144,0});
    LUT(C_PLANK, {104,88,40}, {112,104,72}, {104,80,32}, {96,80,24}, {96,72,24}, {112,72,40}, {40,24,0}); // the bridges of stage 5
    // For the colours not named above. Stage 4: powder thrown up by the wheels, the snow beside the road, ice.
    for (int i = 0; i < 32768; i++) {
        int r = (i >> 10) * 8 + 4, g = (i >> 5 & 31) * 8 + 4, b = (i & 31) * 8 + 4;
        if (!lut[i] && r >= 60 && r < 128 && abs(r - 16 - g) <= 8 && abs(r - 64 - b) <= 8) lut[i] = C_STRAW; // more shades of the mounds
        if (lut[i] || g < r || b < g || g - r > 24) continue;
        if (r >= 196 && b - r >= 32) lut[i] = C_SNOW;
        else if (r >= 156 && b - r >= 40) lut[i] = C_ICE;
        else if (r >= 148 && b - r >= 8) lut[i] = C_NEUTRAL;
    }
}

// ------------------------------------------------------------------ HUD
static inline void rgb(int x, int y, int *r, int *g, int *b) {
    uint32_t p = frame[y][x];
    *r = p & 255; *g = (p >> 8) & 255; *b = (p >> 16) & 255;
}
static bool hud_px(int x, int y) {
    int r, g, b;
    rgb(x, y, &r, &g, &b);
    return (g >= 230 && b >= 225 && r >= 160 && r <= 210) || (r >= 240 && g >= 56 && g <= 64 && b >= 36 && b <= 44); // cyan, or red under 10 s
}

// The game's 9x14 digit font, one row per number, bit 8 = left column.
static const uint16_t FONT[10][14] = {
    {0x07C,0x082,0x101,0x101,0x101,0x101,0x101,0x101,0x101,0x101,0x101,0x101,0x082,0x07C},
    {0x010,0x030,0x050,0x010,0x010,0x010,0x010,0x010,0x010,0x010,0x010,0x010,0x010,0x07C},
    {0x07C,0x082,0x101,0x101,0x001,0x002,0x004,0x018,0x020,0x040,0x080,0x100,0x101,0x1FF},
    {0x07C,0x082,0x101,0x001,0x001,0x002,0x01C,0x002,0x001,0x001,0x001,0x101,0x082,0x07C},
    {0x008,0x018,0x028,0x028,0x048,0x048,0x088,0x108,0x108,0x008,0x1FF,0x008,0x008,0x03E},
    {0x1FE,0x100,0x100,0x100,0x100,0x17C,0x182,0x101,0x001,0x001,0x001,0x101,0x082,0x07C},
    {0x07C,0x082,0x101,0x100,0x100,0x17C,0x182,0x101,0x101,0x101,0x101,0x101,0x082,0x07C},
    {0x1FF,0x101,0x101,0x102,0x002,0x004,0x004,0x008,0x008,0x010,0x010,0x010,0x010,0x010},
    {0x07C,0x082,0x101,0x101,0x101,0x082,0x07C,0x082,0x101,0x101,0x101,0x101,0x082,0x07C},
    {0x07C,0x082,0x101,0x101,0x101,0x101,0x083,0x07D,0x001,0x001,0x001,0x101,0x082,0x07C},
};
static int hud_digit(int x0, int y0) {
    uint16_t row[14];
    for (int y = 0; y < 14; y++) {
        row[y] = 0;
        for (int x = 0; x < 9; x++) row[y] = row[y] << 1 | hud_px(x0 + x, y0 + y);
    }
    int best = -1, cost = 7; // up to 6 wrong pixels
    for (int d = 0; d < 10; d++) {
        int c = 0;
        for (int y = 0; y < 14; y++) c += __builtin_popcount(row[y] ^ FONT[d][y]);
        if (c < cost) { cost = c; best = d; }
    }
    return best;
}
static int hud_speed(void) {
    int a = hud_digit(148, 265), b = hud_digit(164, 265), c = hud_digit(180, 265);
    return a < 0 || b < 0 || c < 0 || a > 2 ? -1 : a * 100 + b * 10 + c;
}
static int hud_remain(void) {
    int m = hud_digit(20, 17), a = hud_digit(52, 17), b = hud_digit(68, 17);
    return m < 0 || a < 0 || b < 0 || a > 5 ? -1 : m * 60 + a * 10 + b;
}
static int hud_field(void) { return hud_digit(132, 33); } // the N of "1/N": 0 in the attract demo

// The lit SHIFT box: 0 LOW, 1 MID, 2 TOP, -1 no race HUD.
static int hud_gear(void) {
    static const int y0[3] = {210, 225, 241};
    int lit[3] = {0}, dark = 0;
    for (int g = 0; g < 3; g++)
        for (int y = y0[g]; y < y0[g] + 11; y++)
            for (int x = 185; x <= 208; x++) {
                int r, gr, b;
                rgb(x, y, &r, &gr, &b);
                if (r > 165 && gr > 75 && b < 85) lit[g]++;
                else if (r > 30 && r < 165 && gr < 45 && b < 45) dark++;
            }
    int best = 0;
    for (int g = 1; g < 3; g++) if (lit[g] > lit[best]) best = g;
    return lit[best] > 25 && dark > 80 ? best : -1;
}

// The red arrow sign. A bent arrow's shaft is at the bottom, on the side opposite its head;
// the wrong-way arrow is symmetric with its head at the bottom.
enum { ARROW_NONE = 0, ARROW_LEFT = -1, ARROW_RIGHT = 1, ARROW_DOWN = 2, ARROW_BENDS = 3 }; // BENDS: an S, first one way and then the other
static int hud_arrow(void) {
    int n = 0, x0 = FB_W, x1 = -1, y0 = FB_H, y1 = -1;
    static uint8_t m[72][64];
    for (int y = 0; y < 72; y++)
        for (int x = 0; x < 64; x++) {
            int r, g, b;
            rgb(x + 12, y + 40, &r, &g, &b);
            bool on = r >= 240 && g < 24 && b < 16;
            m[y][x] = on;
            if (on) {
                n++;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
        }
    if (n < 300 || n > 1400 || y1 - y0 < 30 || x1 - x0 < 12) return ARROW_NONE;
    // The shaft of a single turn is straight, that of an S wanders: follow it up from the bottom.
    float c0 = -1, c = 0, lo = 99, hi = 0;
    for (int y = y1 - 2; y > y1 - 2 - (y1 - y0) * 45 / 100; y--) {
        float best = 99, bc = c;
        for (int x = x0; x <= x1; x++) {
            if (!m[y][x]) continue;
            int e = x;
            while (e < x1 && m[y][e + 1]) e++;
            float mid = 0.5f * (x + e), d = c0 < 0 ? (float)(x - e) : fabsf(mid - c); // the first time: the widest
            if (d < best) { best = d; bc = mid; }
            x = e;
        }
        c = c0 = bc;
        if (c < lo) lo = c;
        if (c > hi) hi = c;
    }
    if (hi - lo > 4) return ARROW_BENDS;
    long sx = 0, cnt = 0, top = 0, bot = 0;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++)
            if (m[y][x]) {
                if (y > y1 - 14 && y <= y1 - 2) { sx += x; cnt++; }
                if (2 * y < y0 + y1) top++; else bot++;
            }
    if (!cnt) return ARROW_NONE;
    float off = (float)sx / cnt - 0.5f * (x0 + x1);
    if (off < -3.5f) return ARROW_RIGHT;
    if (off > 3.5f) return ARROW_LEFT;
    return bot > top ? ARROW_DOWN : ARROW_NONE;
}

// Progress of the MAP's moving red dot from START (0) to SS2 (1), or -1.
static double hud_map(void) {
    int n = 0, sx = 0, sy = 0;
    for (int y = 24; y <= 96; y++) // between the fixed SS2 and START marks
        for (int x = 160; x <= 201; x++) {
            int r, g, b;
            rgb(x, y, &r, &g, &b);
            if (r >= 224 && g < 60 && b < 60) { n++; sx += x; sy += y; }
        }
    if (n < 3 || n > 40) return -1;
    // the route only ever goes right and up, so the taxicab distance is the distance along it
    return clampf(((float)sx / n - 164 + 96 - (float)sy / n) / 108, 0, 1);
}

static bool screen_is_black(void) {
    int k = 0;
    for (int y = 10; y < 140; y += 4)
        for (int x = 10; x < 214; x += 4) k += (frame[y][x] & 0xE0E0E0) == 0;
    return k > 1250; // of 1683
}

// ------------------------------------------------------------------ road grid and clearance
static uint8_t grid[GH][GW];   // 1 = drivable
enum { WET = 1, SOFT = 2, LIP = 4, STRAW = 8, MOUND = 16 };
static uint8_t surf[GH][GW];   // WET: water; SOFT: off the road, but only grass; LIP: a jump ramp;
                               // STRAW: a hump or a bank
static float clear_[GH][GW];   // distance to the nearest obstacle, px
static bool water_ok = false;  // the ford of stage 2; the sea and shore of stage 1 are not a road

#define PATH_N 14
#define PATH_DT 4
typedef struct { float x, y, vx, vy; int age, lost; float px[PATH_N], py[PATH_N]; } Rival; // v: px/frame over the ground, p: where it will be, every PATH_DT frames
static Rival rivals[8];
static int n_rivals = 0;

// Where the picture hides the ground: the SHIFT boxes, our car with the dust it throws up right
// behind it, and the rivals with their shadows.
static bool hidden(int x, int y) {
    for (int i = 0; i < n_rivals; i++)
        if (fabsf(x - rivals[i].x) < 15 && fabsf(y - rivals[i].y) < 20) return true;
#ifdef SIM
    return false;
#endif
    return (x >= 183 && x < 212 && y >= 206 && y < 256) || (x >= 98 && x < 125 && y >= 204 && y < 264);
}


// The car travels where it was heading a moment ago: on dirt and grass it slides for about 11
// frames before it follows its nose, in water for 20, on tarmac for 3 (measured by optical flow).
static float slide = 3;
static float slip = 0;                // direction of travel relative to the nose, deg

static void measure_clearance(void) {
    // Two-pass chamfer distance transform; the edge of the screen is not a wall.
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            float d = surf[y][x] & MOUND ? 12 : grid[y][x] ? 200 : surf[y][x] & SOFT ? 4 : 0; // a wheel on the grass does no harm, and a mound can be crossed
            if (x) d = fminf(d, clear_[y][x - 1] + 4);
            if (y) {
                d = fminf(d, clear_[y - 1][x] + 4);
                if (x) d = fminf(d, clear_[y - 1][x - 1] + 5.6f);
                if (x < GW - 1) d = fminf(d, clear_[y - 1][x + 1] + 5.6f);
            }
            clear_[y][x] = d;
        }
    for (int y = GH - 1; y >= 0; y--)
        for (int x = GW - 1; x >= 0; x--) {
            float d = clear_[y][x];
            if (x < GW - 1) d = fminf(d, clear_[y][x + 1] + 4);
            if (y < GH - 1) {
                d = fminf(d, clear_[y + 1][x] + 4);
                if (x) d = fminf(d, clear_[y + 1][x - 1] + 5.6f);
                if (x < GW - 1) d = fminf(d, clear_[y + 1][x + 1] + 5.6f);
            }
            clear_[y][x] = d;
        }
}

// Going left, right, up and down from a patch of straw: does it end at the road on three sides?
static bool is_mound(int y, int x) {
    static const int D[4][2] = { {0,-1}, {0,1}, {-1,0}, {1,0} };
    int road = 0;
    for (int k = 0; k < 4; k++) {
        int j = y, i = x, n = 0;
        while (n < 14 && j >= 0 && i >= 0 && j < GH && i < GW && surf[j][i] & STRAW) j += D[k][0], i += D[k][1], n++;
        road += n < 14 && j >= 0 && i >= 0 && j < GH && i < GW && grid[j][i] == 1;
    }
    return road >= 3;
}

// Planks in view: a bridge, and the water next to it is deep. Where there is none, water is a ford.
static bool bridge = false;
static void find_bridge(void) {
    static int seen = 0;
    int n = 0;
    for (int y = 60; y < FB_H; y += 2)
        for (int x = 0; x < FB_W; x += 2) n += kind[y][x] == C_PLANK;
    seen = n > 300 ? 60 : seen - (seen > 0); // and for a second after it has gone
    bridge = seen > 0;
}

typedef uint8_t Tally __attribute__((vector_size(16))); // pixels per class; a cell has 16
_Static_assert(C_MAX <= 16, "a tally has 16 counts");

// A bank of boulders has gravel in its gaps, and looks open there; a real way through is wider.
// Closes the gaps of up to 2 * JOIN cells between boulders, where the ground is stones.
#define JOIN 3
static void spread(uint8_t m[GH][GW], int keep) { // a cell turns `keep` if any within JOIN is
    static uint8_t t[GH][GW];
    memset(t, !keep, sizeof t);
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++)
            if (m[y][x] == keep) for (int i = x > JOIN ? x - JOIN : 0; i <= x + JOIN && i < GW; i++) t[y][i] = keep;
    memset(m, !keep, sizeof t);
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++)
            if (t[y][x] == keep) for (int j = y > JOIN ? y - JOIN : 0; j <= y + JOIN && j < GH; j++) m[j][x] = keep;
}
static void join_boulders(uint8_t boulder[GH][GW], uint8_t rock[GH][GW], uint8_t shingle[GH][GW]) {
    static uint8_t m[GH][GW];
    memset(m, 0, sizeof m);
    for (int y = 1; y < GH - 1; y++)
        for (int x = 1; x < GW - 1; x++) {
            if (!boulder[y][x]) continue;
            int n = 0; // not the odd dark patch in the gravel
            for (int j = -1; j <= 1; j++)
                for (int i = -1; i <= 1; i++) n += boulder[y + j][x + i];
            m[y][x] = n >= 5;
        }
    spread(m, 1);
    spread(m, 0);
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++)
            if (m[y][x] && rock[y][x] + shingle[y][x] >= 4) grid[y][x] = 0, surf[y][x] = 0;
}

static void build_grid(void) {
    static Tally one[16];
    if (!one[0][0]) for (int i = 0; i < 16; i++) one[i][i] = 1;
    find_bridge();
    bool ford = water_ok && !bridge;
    int straw = 0, tar = 0, dirt = 0, water = 0, ice = 0;
    enum { UNK = 2 };
    static uint8_t rock[GH][GW], shingle[GH][GW], plank[GH][GW];
    for (int gy = 0; gy < GH; gy++)
        for (int gx = 0; gx < GW; gx++) {
            Tally sum = {0};
            if (!hidden(gx * CELL + 2, gy * CELL + 2))
                for (int y = gy * CELL; y < gy * CELL + CELL; y++) {
                    const uint8_t *r = &kind[y][gx * CELL];
                    for (int x = 0; x < CELL; x++) sum += one[r[x]];
                }
            uint8_t n[16];
            memcpy(n, &sum, sizeof n);
            if (gy * CELL > 100) tar += n[C_TAR], dirt += n[C_ROAD] + n[C_STRAW] + n[C_RUT] + n[C_GRASS], water += n[C_WATER], ice += n[C_ICE];
            int road = n[C_ROAD] + n[C_TAR] + n[C_ICE] + n[C_RAMP] + n[C_STRAW], loose = n[C_WATER] + n[C_FOAM] + n[C_SHINGLE] + n[C_RUT];
            int soft = n[C_GRASS] + n[C_SNOW], off = n[C_OFF] + soft;
            loose += n[C_ROCK];
            rock[gy][gx] = n[C_ROCK]; shingle[gy][gx] = n[C_SHINGLE]; plank[gy][gx] = n[C_PLANK];
            if (ford) road += loose; else off += loose;
            surf[gy][gx] = (n[C_WATER] > 7 ? WET : 0) | (soft >= off - 4 ? SOFT : 0) | (n[C_RAMP] > 9 ? LIP : 0) | (n[C_STRAW] > 7 ? STRAW : 0);
            straw += n[C_STRAW] > 7;
            grid[gy][gx] = road + off < 4 ? UNK : road >= off;
        }
    if (bridge) // the gaps between the planks show the water: judged over 3x3 cells
        for (int y = 1; y < GH - 1; y++)
            for (int x = 1; x < GW - 1; x++) {
                int p = 0;
                for (int j = -1; j <= 1; j++)
                    for (int i = -1; i <= 1; i++) p += plank[y + j][x + i];
                if (p >= 36) grid[y][x] = 1, rock[y][x] = 0, surf[y][x] = 0;
            }
    int all = tar + dirt + water + ice;
    if (all > 400) slide += 0.3f * ((P.slide_tar * tar + P.slide_dirt * dirt + P.slide_water * water + P.slide_ice * ice) / all - slide);
    static uint8_t boulder[GH][GW];
    int boulders = 0;
    memset(boulder, 0, sizeof boulder);
    for (int y = 1; y < GH - 1; y++) // boulders: judged over 3x3 cells, for the texture to show
        for (int x = 1; x < GW - 1; x++) {
            if (rock[y][x] < 4) continue;
            int r = 0, s = 0;
            for (int j = -1; j <= 1; j++)
                for (int i = -1; i <= 1; i++) r += rock[y + j][x + i], s += shingle[y + j][x + i];
            if (s * 9 < (r + s) * 2) grid[y][x] = 0, surf[y][x] = 0, boulder[y][x] = 1, boulders++;
        }
    if (boulders > 20) join_boulders(boulder, rock, shingle);
    // Cells hidden by paint or HUD take the side of their known neighbours.
    for (int pass = 0; pass < 6; pass++) {
        static uint8_t nx[GH][GW];
        memcpy(nx, grid, sizeof grid);
        for (int y = 0; y < GH; y++)
            for (int x = 0; x < GW; x++) {
                if (grid[y][x] != UNK) continue;
                int road = 0, off = 0;
                for (int j = -1; j <= 1; j++)
                    for (int i = -1; i <= 1; i++) {
                        int yy = y + j, xx = x + i;
                        if (yy < 0 || yy >= GH || xx < 0 || xx >= GW) continue;
                        road += grid[yy][xx] == 1;
                        off += grid[yy][xx] == 0;
                    }
                if (road + off) nx[y][x] = road >= off;
            }
        memcpy(grid, nx, sizeof grid);
    }
    measure_clearance();
    if (!straw) return;
    // Straw or earth is a hump if it is as wide as a road, a mound if the road goes on around it,
    // else a bank. The car drives over humps and mounds.
    static uint8_t wide[GH][GW], bank[GH][GW];
    memset(wide, 0, sizeof wide);
    memset(bank, 0, sizeof bank);
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            if (clear_[y][x] < 18) continue;
            for (int j = y > 4 ? y - 4 : 0; j <= y + 4 && j < GH; j++)
                for (int i = x > 4 ? x - 4 : 0; i <= x + 4 && i < GW; i++) wide[j][i] = 1;
        }
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++)
            if (surf[y][x] & STRAW && !wide[y][x]) bank[y][x] = is_mound(y, x) ? 2 : 1;
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++)
            if (bank[y][x] == 1) grid[y][x] = 0;
            else if (bank[y][x]) grid[y][x] = 1, surf[y][x] |= MOUND;
    measure_clearance();
}

// How much of the ground right in front of the car is a jump ramp, 0..1.
static float ramp_ahead(void) {
    int c = 0;
    for (int y = 176; y < 200; y++)
        for (int x = 92; x < 132; x++) c += kind[y][x] == C_RAMP;
    return c / (24 * 40.0f);
}

static inline bool on_screen(float x, float y) { return x >= 3 && x < FB_W - 3 && y >= 3 && y < FB_H - 3; }
static float clearance(float x, float y) { // bilinear
    float fx = clampf(x / CELL - 0.5f, 0, GW - 1.01f), fy = clampf(y / CELL - 0.5f, 0, GH - 1.01f);
    int ix = (int)fx, iy = (int)fy;
    fx -= ix; fy -= iy;
    return (clear_[iy][ix] * (1 - fx) + clear_[iy][ix + 1] * fx) * (1 - fy) +
           (clear_[iy + 1][ix] * (1 - fx) + clear_[iy + 1][ix + 1] * fx) * fy;
}
// Is there anything but grass to run into within a car's half width?
static bool hard_near(float x, float y) {
    for (int gy = (int)(y - 11) / CELL; gy <= (int)(y + 11) / CELL; gy++)
        for (int gx = (int)(x - 11) / CELL; gx <= (int)(x + 11) / CELL; gx++)
            if (gx >= 0 && gy >= 0 && gx < GW && gy < GH && !grid[gy][gx] && !(surf[gy][gx] & SOFT)) return true;
    return false;
}
// Free distance (px) from a point along a heading (radians, 0 = up, + = right).
static float free_ray(float x, float y, float th, float maxd) {
    float sx = sinf(th) * 6, sy = -cosf(th) * 6, d = 0;
    while (d < maxd && on_screen(x, y)) {
        if (clearance(x, y) < P.hit_clear) return d;
        x += sx; y += sy; d += 6;
    }
    return maxd; // off the screen: unknown, so assume open
}

// ------------------------------------------------------------------ how far the picture turned
// The wheel says how far the car should have turned; a rock or a rival turns it too. This finds
// the turn (deg, + = right) that carries the last picture into this one, looking around `model`,
// for a car that moved `px` in the direction of `slip`. `sure`: how much better it fits, 0..1.
#define SH (FB_H / 2)
#define SW (FB_W / 2)
static uint8_t seen[2][SH][SW]; // half size and blurred: single pixels do not survive a turn
static int seen_now = 0;
static float turn_misfit(const short (*pt)[2], int n, float deg, float px) { // pt: half pixels from the car
    const uint8_t (*a)[SW] = seen[!seen_now], (*b)[SW] = seen[seen_now];
    const int cx = (int)CAR_X / 2, cy = (int)CAR_Y / 2;
    const float c = cosf(deg * DEG), s = sinf(deg * DEG), mx = cx + 0.5f * px * sinf(slip * DEG), my = cy - 0.5f * px * cosf(slip * DEG);
    const int ic = (int)(c * 1024), is = (int)(s * 1024), ix = (int)(mx * 1024) + 512, iy = (int)(my * 1024) + 512;
    int sum = 0, k = 0;
    for (int i = 0; i < n; i++) {
        int x = (ix + ic * pt[i][0] - is * pt[i][1]) >> 10, y = (iy + is * pt[i][0] + ic * pt[i][1]) >> 10;
        if (x < 2 || y < 24 || x >= SW - 2 || y >= SH - 2) continue;
        sum += abs(b[cy + pt[i][1]][cx + pt[i][0]] - a[y][x]); k++;
    }
    return k > n / 3 ? (float)sum / k : 1e9f;
}
static float seen_turn(float model, float px, int range, float *sure) {
    static short pt[1200][2];
    static int n = 0;
    if (!n)
        for (int y = 62; y < 280; y += 6)
            for (int x = 8; x < 216; x += 6) // where the ground shows: not the HUD, not the car and its dust
                if (!(x > 146 && y < 112) && !(x < 64 && y < 130) && !(x > 178 && y > 192) && !(x > 110 && y > 236) && !(abs(x - (int)CAR_X) < 18 && y > 196))
                    pt[n][0] = (x - (int)CAR_X) / 2, pt[n++][1] = (y - (int)CAR_Y) / 2;
    seen_now = !seen_now;
    static uint16_t half[SH][SW];
    for (int y = 22; y < SH; y++) {
        const uint32_t *p = frame[2 * y], *q = frame[2 * y + 1];
        for (int x = 0; x < SW; x++) half[y][x] = (p[2 * x] >> 8 & 255) + (q[2 * x + 1] >> 8 & 255);
    }
    for (int y = 23; y < SH; y++)
        for (int x = 1; x < SW; x++) seen[seen_now][y][x] = (half[y][x] + half[y][x - 1] + half[y - 1][x] + half[y - 1][x - 1]) >> 3;
    float m0 = turn_misfit(pt, n, model, px), best = m0, d = model;
    for (float step = 1; step > 0.2f; step *= 0.5f) {
        float from = d;
        for (int r = step == 1 ? range : 1, k = -r; k <= r; k++) {
            float m = k ? turn_misfit(pt, n, from + k * step, px) : best;
            if (m < best) best = m, d = from + k * step;
        }
    }
    *sure = m0 < 1e8f && m0 > 0 ? 1 - best / m0 : 0;
    return d;
}

// ------------------------------------------------------------------ rivals
static void track_rivals(float ego_v, float yaw_deg) {
    classify();
    static uint8_t cnt[GH][GW];
    memset(cnt, 0, sizeof cnt);
    for (int y = 48; y < FB_H; y++)
        for (int x = 0; x < FB_W; x++)
            if (kind[y][x] == C_RIVAL) cnt[y / CELL][x / CELL]++;
    struct { float x, y; } det[8];
    int nd = 0;
    for (int y = 12; y < GH && nd < 8; y++)
        for (int x = 0; x < GW && nd < 8; x++) {
            if (!cnt[y][x]) continue;
            // gather a car-sized window (5 x 8 cells) below and around the first hit
            int s = 0;
            float sx = 0, sy = 0;
            for (int j = y; j < y + 8 && j < GH; j++)
                for (int i = x - 3; i <= x + 3; i++)
                    if (i >= 0 && i < GW && cnt[j][i]) {
                        s += cnt[j][i];
                        sx += cnt[j][i] * (i * CELL + 2.0f);
                        sy += cnt[j][i] * (j * CELL + 2.0f);
                        cnt[j][i] = 0;
                    }
            if (s < 60) continue;
            // the crowd wears the same purple: a rival has road around it
            int cx = (int)(sx / s), cy = (int)(sy / s), road = 0, all = 0;
            for (int j = cy - 22; j <= cy + 22; j += 2)
                for (int i = cx - 18; i <= cx + 18; i += 2) {
                    if (i < 0 || j < 0 || i >= FB_W || j >= FB_H) continue;
                    all++;
                    int c = kind[j][i];
                    road += c == C_ROAD || c == C_TAR || c == C_ICE || c == C_RAMP || (water_ok && (c == C_WATER || c == C_FOAM || c == C_SHINGLE || c == C_RUT));
                }
            if (road * 5 > all) { det[nd].x = sx / s; det[nd].y = sy / s; nd++; }
        }
    float a = -yaw_deg * DEG; // the world turns against the car
    bool used[8] = {false};
    int keep = 0;
    for (int i = 0; i < n_rivals; i++) {
        Rival r = rivals[i];
        // where it would be now if it stood still, then moved by its own velocity
        float dx = r.x - CAR_X, dy = r.y - CAR_Y;
        float bx = CAR_X + dx - a * dy - ego_v * sinf(slip * DEG), by = CAR_Y + dy + a * dx + ego_v * cosf(slip * DEG);
        float vx = r.vx - a * r.vy;
        r.vy += a * r.vx; r.vx = vx;
        float px = bx + r.vx, py = by + r.vy, bd = 22;
        int bi = -1;
        for (int k = 0; k < nd; k++) {
            float d = hypotf(det[k].x - px, det[k].y - py);
            if (!used[k] && d < bd) { bd = d; bi = k; }
        }
        if (bi >= 0) {
            used[bi] = true;
            float g = r.age < 6 ? 0.4f : 0.15f;
            r.vx += g * (det[bi].x - bx - r.vx);
            r.vy += g * (det[bi].y - by - r.vy);
            r.x = det[bi].x; r.y = det[bi].y; r.age++; r.lost = 0;
        } else { r.x = px; r.y = py; r.lost++; }
        if (r.lost < 8) rivals[keep++] = r;
    }
    n_rivals = keep;
    for (int k = 0; k < nd && n_rivals < 8; k++)
        if (!used[k]) rivals[n_rivals++] = (Rival){ .x = det[k].x, .y = det[k].y, .vy = -ego_v };
}

static float route_bend(float ahead, float further);

// Rivals follow the road: their velocity turns the way the course does where they are.
static void predict_rivals(void) {
    for (int i = 0; i < n_rivals; i++) {
        Rival *r = &rivals[i];
        float x = r->x, y = r->y, v = hypotf(r->vx, r->vy), ahead = CAR_Y - y;
        for (int k = 0; k < PATH_N; k++) {
            r->px[k] = x; r->py[k] = y;
            float b = (float)P.rival_bend * route_bend(ahead, v * (k + 0.5f) * PATH_DT) * DEG, c = cosf(b), s = sinf(b);
            x += (r->vx * c - r->vy * s) * PATH_DT;
            y += (r->vx * s + r->vy * c) * PATH_DT;
        }
    }
}

// 0 = clear, 1 = contact (more = deeper), in between = close.
static float rival_risk(float x, float y, float t) {
    float risk = 0;
    for (int i = 0; i < n_rivals; i++) {
        const Rival *r = &rivals[i];
        float f = clampf(t / PATH_DT, 0, PATH_N - 1.01f);
        int k = (int)f;
        f -= k;
        float dx = fabsf(r->px[k] + f * (r->px[k + 1] - r->px[k]) - x), dy = fabsf(r->py[k] + f * (r->py[k + 1] - r->py[k]) - y);
        const float rx = P.rival_x + P.rival_fade;
        if (dx >= rx || dy >= 46) continue;
        float ex = clampf((rx - dx) / (float)P.rival_fade, 0, 1.3f), ey = clampf((46 - dy) / 15, 0, 1.3f); // contact inside rival_x x 31
        if (ex * ey > risk) risk = ex * ey;
    }
    return risk;
}

// ------------------------------------------------------------------ vehicle model and planner
static float wheel = 0;               // snapshot of the clock thread's state for this frame
static float wheel_hist[LAG_MAX];
static float brake_now = 0;           // how far the brake pedal is down, 0..1
static float yaw_now = 0;             // deg/frame the car is showing now
static float yaw_lock = 2.3f;         // deg/frame at full lock at this speed
// Measured: at full lock 14 km/h a frame at 200 km/h on dirt, 8 on tarmac, 18 in water.
static float scrub_at(float kmh) {
    float f = clampf((slide - 3) / 9, 0, 1);
    return (8 + 6 * f + 0.5f * fmaxf(slide - 12, 0)) / (127 * 127) * powf(kmh / 200.0f, 1.5f);
}
#define FLIGHT 66                      // frames a jump lasts, whatever the speed
static int air = 0;                   // frames left of the jump under way: no steering, no brakes
static float scrub_gain = 0;          // km/h lost per frame per (wheel unit)^2 at this speed

enum { GAS, LIFT, BRAKE, STOP };       // pedals of a plan; BRAKE: in the first phase only, STOP: throughout
typedef struct {
    float score, w1, w2, d1;
    int pedal;
    float free_px;    // distance travelled before contact
    bool hit, soft;   // soft: it is only grass
    bool back;        // it turns back on the course
    float min_clear, end_deg;
    float rival_frames; // frames until it would touch a rival
} Plan;

#define DS 6.0f
#define HORIZON 38 // steps: 228 px, the whole view ahead

// What the planner knows besides the picture.
typedef struct {
    int arrow;        // lit turn arrow
    float course;     // which way the course has been going, deg relative to the car
    float trust;      // 0..1: how much that says about the road ahead
} Hint;

// One simulated car. The wheel seen by the yaw is delayed by the steering lag: first the
// wheel positions already on their way (wheel_hist), then w1, then w2 from frame `sw` on.
typedef struct {
    float v, v0;      // px/frame
    float brake;      // the pedal, 0..1
    float x, y, sn, cs, th, slip, t, // sn, cs: of the direction of travel, th: of the nose
          frames, wd, pen, scrub, risk, risk_sum, min_clear, rival_frames;
    int i, f, land;   // land: the frame at which the wheels touch the ground again
    bool lip, off, hit, soft, done;
} Sim;

static void sim_init(Sim *s, float v) {
    *s = (Sim){ .v = v, .v0 = v, .brake = brake_now, .x = CAR_X, .y = CAR_Y, .sn = sinf(slip * DEG), .cs = cosf(slip * DEG), .slip = slip * DEG, .wd = wheel_hist[(int)P.steer_lag], .min_clear = 200, .rival_frames = 999, .land = air };
    s->off = clearance(CAR_X, CAR_Y) < P.hit_clear + 1; // starting on a verge or a wall: first get off it
}

// Runs until step `to`, or until frame `sw` + lag, where the plan's second phase begins to show.
static void sim_run(Sim *s, float target, int pedal, int to, int sw, float (*trace)[2]) {
    const int lag = (int)P.steer_lag;
    const float k = yaw_lock * DEG / 127, hold = 1 - 1 / slide;
    while (s->i < to && !s->done && s->f < sw + lag) {
        const float n = DS / s->v;
        s->brake = clampf(s->brake + (pedal >= BRAKE ? n : -n) / BRAKE_RAMP, 0, 1);
        if (s->f >= s->land && s->v > 1.6f) s->v -= n * (float)P.px_per_kmh * (3.1f * s->brake + (pedal == LIFT ? 0.8f : 0));
        s->frames += n;
        float dth = 0, slip0 = s->slip, wet = on_screen(s->x, s->y) && surf[(int)s->y / CELL][(int)s->x / CELL] & WET ? (float)P.wet_scrub : 1;
        while (s->frames >= 1) {
            s->frames -= 1;
            s->wd = s->f < lag ? wheel_hist[lag - 1 - s->f] : wheel_step(s->wd, target, 1);
            s->f++;
            if (s->f <= s->land) continue;
            dth += s->wd * k;
            s->slip = (s->slip - s->wd * k) * hold;
            s->scrub += s->wd * s->wd * wet;
        }
        s->th += dth;
        dth += s->slip - slip0;
        float c2 = 1 - 0.5f * dth * dth, sn = s->sn * c2 + s->cs * dth, cs = s->cs * c2 - s->sn * dth;
        s->sn = sn; s->cs = cs;
        float x = s->x += DS * sn, y = s->y -= DS * cs;
        s->t += n;
        int i = s->i++;
        if (trace) { trace[i][0] = x; trace[i][1] = y; }
        if (!on_screen(x, y)) { s->done = true; break; }
        bool lip = surf[(int)y / CELL][(int)x / CELL] & LIP;
        if (s->lip && !lip && s->f >= s->land) s->land = s->f + FLIGHT; // off the end of a ramp
        s->lip = lip;
        float c = clearance(x, y);
        // The car is 16 x 26 px and slides with its nose turned in: a circle at each end and in the middle.
        float ns = (sn - cs * s->slip) * 9, nc = (cs + sn * s->slip) * 9;
        if (i > 1) c = fminf(c, clearance(x + ns, y - nc));
        c = fminf(c, clearance(x - ns, y + nc));
        if (s->f < s->land) continue; // flying over it
        if (c < s->min_clear) s->min_clear = c;
        if (c < P.hit_clear) {
            if (!s->off || i * DS > 90) {
                s->hit = s->done = true;
                s->soft = !hard_near(x, y) && !hard_near(x + ns, y - nc) && !hard_near(x - ns, y + nc);
                break;
            }
        } else if (c > P.hit_clear + 1) s->off = false;
        float q = clampf((P.want_clear - c) / P.want_clear, 0, 1);
        s->pen += q * q;
        float r = rival_risk(x, y, s->t);
        if (r > 0.85f && s->rival_frames > s->t) s->rival_frames = s->t;
        r *= clampf(1.1f - s->t / (float)P.rival_trust, 0.15f, 1); // rivals follow the road, not a straight line: trust only the near future
        s->risk_sum += r;
        if (r > s->risk) s->risk = r;
    }
}

static Plan sim_score(const Sim *s, float w1, float w2, float d1, const Hint *h, float last_w1) {
    Plan p = { .w1 = w1, .w2 = w2, .d1 = d1, .hit = s->hit, .soft = s->soft, .min_clear = s->min_clear, .rival_frames = s->rival_frames };
    int steps = s->i ? s->i : 1;
    p.free_px = p.hit ? steps * DS : HORIZON * DS;
    p.end_deg = s->th / DEG;
    float tail = p.hit ? 0 : on_screen(s->x, s->y) ? free_ray(s->x, s->y, s->th, 120) / 120 : 1;
    // leaving by the bottom or behind is not progress
    float ahead = clampf((CAR_Y - s->y) / 120, -1, 1) * 0.15f;
    p.score = P.w_progress * (p.free_px / (HORIZON * DS) + ahead) - P.w_clear * s->pen / steps + P.w_tail * tail
            - P.w_rival * (0.7f * s->risk + 2 * s->risk_sum / steps) - P.w_steer * (fabsf(w1) + 0.5f * fabsf(w2)) - P.w_change * fabsf(w1 - last_w1);
    p.score -= fminf(P.w_scrub * s->scrub * scrub_gain, P.scrub_cap); // km/h lost to cornering
    float d0 = fmaxf(204 - s->v0 / (float)P.px_per_kmh, 0), d1v = fmaxf(204 - s->v / (float)P.px_per_kmh, 0);
    p.score -= P.w_slow * 0.00115f * (d1v * d1v - d0 * d0); // the way lost until top speed is back
    if (p.hit && !p.soft) p.score -= P.w_hit;
    if (h->arrow == ARROW_LEFT || h->arrow == ARROW_RIGHT)
        p.score += P.w_arrow * clampf(h->arrow * p.end_deg / 45, -1.5f, 1);
    // The road can bend, but without a sign it does not turn back on itself.
    float dev = fabsf(remainderf(p.end_deg + (float)P.course_travel * s->slip / DEG - h->course, 360));
    float astray = clampf((dev - P.course_dead) / P.course_slope, 0, 1.8f);
    if (p.hit) astray = fmaxf(astray, P.course_hit);
    p.score -= P.w_course * h->trust * astray;
    if (h->trust > 0.5f && dev > 95 && dev > fabsf(h->course) + 20) { // and not because the car points that way already
        p.back = true;
        p.score -= P.w_back * h->trust * clampf((dev - 95) / 25, 0, 1);
    }
    return p;
}

// What the foot does in the first and in the second phase of a plan.
static int foot(int pedal, int phase) { return pedal == BRAKE && phase ? GAS : pedal; }

static Plan rollout(const Plan *p, float v, const Hint *h, float last_w1, float (*trace)[2]) {
    Sim s;
    sim_init(&s, v);
    sim_run(&s, p->w1 * 127, foot(p->pedal, 0), HORIZON, (int)(p->d1 / v), trace);
    sim_run(&s, p->w2 * 127, foot(p->pedal, 1), HORIZON, 9999, trace);
    Plan r = sim_score(&s, p->w1, p->w2, p->d1, h, last_w1);
    r.pedal = p->pedal;
    return r;
}

static void plan_grid(Plan *best, int pedal, const float *W, int nw, float v, const Hint *h, float last_w1) {
    static const float D1[] = { 42, 108 };
    for (int a = 0; a < nw; a++) {
        Sim s;
        sim_init(&s, v);
        for (int d = 0; d < 2; d++) { // the plans with the same first phase share its simulation
            sim_run(&s, W[a] * 127, foot(pedal, 0), HORIZON, (int)(D1[d] / v), NULL);
            for (int b = 0; b < nw; b++) {
                Sim q = s;
                sim_run(&q, W[b] * 127, foot(pedal, 1), HORIZON, 9999, NULL);
                Plan p = sim_score(&q, W[a], W[b], D1[d], h, last_w1);
                p.pedal = pedal;
                if (p.score > best->score) *best = p;
                if (s.done) break; // over before the second phase
            }
        }
    }
}

static Plan plan_drive(float v, const Hint *h, float last_w1) {
    predict_rivals();
    static const float W[] = { -1, -0.7f, -0.45f, -0.25f, -0.1f, 0, 0.1f, 0.25f, 0.45f, 0.7f, 1 };
    static const float C[] = { -1, -0.6f, -0.25f, 0, 0.25f, 0.6f, 1 };
    Plan best = { .score = -1e9f };
    plan_grid(&best, GAS, W, sizeof W / sizeof *W, v, h, last_w1);
    if (!air && v > 70 * P.px_per_kmh && ((best.hit && !best.soft) || (best.back && P.w_back > 0) || best.rival_frames < P.rival_brake || best.min_clear < P.hit_clear + 2)) // trouble: would slowing down help?
        for (int k = LIFT; k <= STOP; k++) plan_grid(&best, k, C, sizeof C / sizeof *C, v, h, last_w1);
    for (float dw = 0.08f; dw > 0.03f; dw *= 0.5f) // refine the part that is acted on
        for (int s = -1; s <= 1; s += 2) {
            Plan q = best;
            q.w1 = clampf(best.w1 + s * dw, -1, 1);
            q = rollout(&q, v, h, last_w1, NULL);
            if (q.score > best.score) best = q;
        }
    return best;
}

// ------------------------------------------------------------------ the MAP in the HUD
// It draws the stage's route to scale (1 map pixel = 128 px of road) with the start's direction
// up, and a pulsing red dot for the car. The route line has a colour of its own, so it can be
// lifted off the picture, put in order from start to goal, and asked which way the course goes
// beyond the edge of the view.
#define MX 150
#define MY 14
#define MW 72
#define MH 94
#define MAP_SCALE 128.0f
#define ROUTE_MAX 512
static struct {
    uint16_t line[MH][MW], red[MH][MW]; // pictures in which the pixel was route / red
    int samples, tries;
    int n;                              // route points, start to goal; 0 = not known yet
    float x[ROUTE_MAX], y[ROUTE_MAX], th[ROUTE_MAX]; // one every map pixel of length; th: heading, deg
    float pos;                          // where the car is along it
    float bias;                         // running mean of how far the car heads off the route
    float off, var;                     // map heading - integrated heading, and its variance, deg^2
    float miss;                         // how far the dot is from pos, smoothed
} map;

static void map_reset(void) { float o = map.off, v = map.var; memset(&map, 0, sizeof map); map.off = o; map.var = v; }

static void map_knocked(void) { map.var = fmaxf(map.var, 12 * 12); } // rivals and rocks turn the car; most of that is seen in the picture

static void map_sample(void) {
    if (map.samples >= 600) return;
    map.samples++;
    for (int y = 0; y < MH; y++)
        for (int x = 0; x < MW; x++) {
            uint32_t p = frame[y + MY][x + MX];
            map.line[y][x] += (p & 0xF8FCF8) == 0xC8E8C8;
            map.red[y][x] += (p & 255) >= 224 && ((p >> 8) & 255) < 100 && ((p >> 16) & 255) < 100;
        }
}

// Path lengths (1/10 px) over the route pixels from one of them; returns the farthest.
static int map_flood(const uint8_t *m, int from, int *d) {
    static int q[MW * MH * 8];
    int h = 0, t = 0, far = from;
    for (int i = 0; i < MW * MH; i++) d[i] = 1 << 29;
    d[from] = 0; q[t++] = from;
    while (h < t) {
        int i = q[h++], x = i % MW, y = i / MW;
        if (d[i] > d[far]) far = i;
        for (int b = -1; b <= 1; b++)
            for (int a = -1; a <= 1; a++) {
                int xx = x + a, yy = y + b, j = yy * MW + xx, c = d[i] + (a && b ? 14 : 10);
                if (xx < 0 || yy < 0 || xx >= MW || yy >= MH || !m[j] || c >= d[j] || t >= MW * MH * 8) continue;
                d[j] = c; q[t++] = j;
            }
    }
    return far;
}

static void map_build(void) {
    static uint8_t m[MW * MH], seen[MW * MH];
    static int d[MW * MH];
    int need = map.samples / 8 < 4 ? 4 : map.samples / 8 > 12 ? 12 : map.samples / 8;
    for (int i = 0; i < MW * MH; i++) m[i] = map.line[i / MW][i % MW] >= need, seen[i] = 0;
    int best = -1, size = 0;
    for (int i = 0; i < MW * MH; i++) {
        if (!m[i] || seen[i]) continue;
        map_flood(m, i, d);
        int c = 0;
        for (int j = 0; j < MW * MH; j++) if (d[j] < 1 << 29) { seen[j] = 1; c++; }
        if (c > size) { size = c; best = i; }
    }
    if (size < 60) return;
    int a = map_flood(m, best, d), b = map_flood(m, a, d); // the two ends
    if (map.n) { // the end already known as the start stays it
        float da = hypotf(a % MW - map.x[0], a / MW - map.y[0]), db = hypotf(b % MW - map.x[0], b / MW - map.y[0]);
        if (db < da) { int c = a; a = b; b = c; }
    } else { // the dot sits at the start: more red there than the end's own tick
        long ra = 0, rb = 0;
        for (int y = 0; y < MH; y++)
            for (int x = 0; x < MW; x++) {
                if (hypotf(x - a % MW, y - a / MW) < 7) ra += map.red[y][x];
                if (hypotf(x - b % MW, y - b / MW) < 7) rb += map.red[y][x];
            }
        if (rb > ra) { int c = a; a = b; b = c; }
    }
    map_flood(m, a, d);
    static float sx[ROUTE_MAX], sy[ROUTE_MAX], sn[ROUTE_MAX];
    memset(sx, 0, sizeof sx); memset(sy, 0, sizeof sy); memset(sn, 0, sizeof sn);
    int n = 0;
    for (int i = 0; i < MW * MH; i++) {
        int k = (d[i] + 5) / 10;
        if (!m[i] || k >= ROUTE_MAX) continue;
        sx[k] += i % MW; sy[k] += i / MW; sn[k]++;
        if (k >= n) n = k + 1;
    }
    int w = 0;
    for (int k = 0; k < n; k++) if (sn[k]) { sx[w] = sx[k] / sn[k]; sy[w] = sy[k] / sn[k]; w++; }
    n = w;
    for (int pass = 0; pass < 3; pass++) { // smooth out the pixel steps
        float px = sx[0], py = sy[0];
        for (int k = 1; k < n - 1; k++) {
            float cx = sx[k], cy = sy[k];
            sx[k] = 0.25f * px + 0.5f * cx + 0.25f * sx[k + 1];
            sy[k] = 0.25f * py + 0.5f * cy + 0.25f * sy[k + 1];
            px = cx; py = cy;
        }
    }
    // resample to one point a pixel of length
    int o = 0;
    float len = 0;
    for (int k = 0; k + 1 < n; k++) {
        float l = hypotf(sx[k + 1] - sx[k], sy[k + 1] - sy[k]);
        while (o < ROUTE_MAX && o < len + l) {
            float f = l > 0 ? (o - len) / l : 0;
            map.x[o] = sx[k] + f * (sx[k + 1] - sx[k]); map.y[o] = sy[k] + f * (sy[k + 1] - sy[k]);
            o++;
        }
        len += l;
    }
    if (o < 20) return;
    map.n = o;
    for (int k = 0; k < o; k++) {
        int i = k > 1 ? k - 1 : 0, j = i + 2 < o ? i + 2 : o - 1;
        if (j - i < 2) i = j - 2;
        map.th[k] = atan2f(map.x[j] - map.x[i], map.y[i] - map.y[j]) / DEG;
    }
}

// The route's heading (deg) at a distance along it; past the goal it goes straight on.
static float map_heading(float s) {
    s = clampf(s, 0, map.n - 1.01f);
    int k = (int)s;
    return map.th[k] + (s - k) * remainderf(map.th[k + 1] - map.th[k], 360);
}

// How far the course turns (deg) between a point `ahead` px in front of the car and one further on.
static float route_bend(float ahead, float further) {
    if (!map.n || map.miss >= 4) return 0;
    float s = map.pos + ahead / MAP_SCALE;
    return remainderf(map_heading(s + further / MAP_SCALE) - map_heading(s), 360);
}

// Every picture: move along the route by the distance driven, and let the dot correct it.
static void map_track(float px, float heading) {
    map_sample();
    if (map.samples >= 12 && map.samples % 40 == 12) map_build();
    if (!map.n) return;
    float th = heading + map.off, dev = remainderf(map_heading(map.pos) - th, 360);
    map.pos = clampf(map.pos + px * cosf(dev * DEG) / MAP_SCALE, 0, map.n - 1);
    float sx = 0, sy = 0;
    int c = 0;
    for (int k = (int)fmaxf(map.pos - 7, 0); k < map.n && k <= map.pos + 7; k += 2)
        for (int y = (int)map.y[k] - 2; y <= (int)map.y[k] + 3; y++)
            for (int x = (int)map.x[k] - 2; x <= (int)map.x[k] + 3; x++) {
                if (x < 0 || y < 0 || x >= MW || y >= MH || map.red[y][x] * 10 > map.samples * 6) continue; // the fixed ticks
                uint32_t p = frame[y + MY][x + MX];
                if ((p & 255) >= 224 && ((p >> 8) & 255) < 100 && ((p >> 16) & 255) < 100) { sx += x; sy += y; c++; }
            }
    if (c) {
        sx /= c; sy /= c;
        float bd = 1e9f, bk = map.pos;
        for (int k = 0; k < map.n; k++) {
            if (fabsf(k - map.pos) > 8) continue;
            float d = hypotf(map.x[k] - sx, map.y[k] - sy);
            if (d < bd) { bd = d; bk = k; }
        }
        map.pos += 0.06f * (bk - map.pos);
        map.miss += 0.02f * (bd - map.miss);
    } else if (px > 2) map.miss += 0.005f * (8 - map.miss);
    // The integrated heading drifts by a few percent of the angle turned, and a knock can turn the car
    // by any angle; on the average the car goes where the road goes, give or take 30 deg a screen half.
    map.var += 0.02f * fabsf(yaw_now) + 0.002f * px;
    // Always off to the same side: not the car's line but the heading is wrong.
    // Unless it is so far off that the car has been turned round.
    if (fabsf(dev) < 90) map.bias += clampf(px / 700, 0, 0.1f) * (dev - map.bias);
    if (fabsf(map.bias) > 25) map.var = fmaxf(map.var, fminf(map.bias * map.bias, 35 * 35));
    if (px > 1 && fabsf(dev) < fminf(40 + 2 * sqrtf(map.var), 95)) {
        float k = map.var / (map.var + 30 * 30 * MAP_SCALE / px);
        map.off += k * dev;
        map.var *= 1 - k;
    }
}

// ------------------------------------------------------------------ course memory
// The mean direction travelled over the last few hundred pixels. In the wide farm lanes and other
// open ground the view alone does not say where the road goes on; the way it has been going does.
// A turn arrow suspends it until the turn has been made. Used until the MAP has been read.
static struct { float c, s; int turn; float turn_from, turn_px; } course;

static void course_reset(float heading) {
    course.c = cosf(heading * DEG); course.s = sinf(heading * DEG);
    course.turn = 0;
}
static Hint course_now; // the latest result
static Hint course_update(int arrow, float heading, float px) {
    float k = clampf(px / 300, 0, 1);
    course.c += k * (cosf(heading * DEG) - course.c);
    course.s += k * (sinf(heading * DEG) - course.s);
    if (arrow == ARROW_LEFT || arrow == ARROW_RIGHT) {
        if (course.turn != arrow) course.turn_from = heading;
        course.turn = arrow; course.turn_px = 0;
    } else if (course.turn) {
        course.turn_px += px;
        if (course.turn * (heading - course.turn_from) > 40 || course.turn_px > 600) course_reset(heading);
    }
    Hint h = { .arrow = arrow, .course = remainderf(atan2f(course.s, course.c) / DEG - heading, 360) };
    if (map.n && map.miss < 4) { // the MAP knows better
        h.course = remainderf(map_heading(map.pos + (float)P.course_ahead / MAP_SCALE) - heading - map.off, 360);
        h.trust = clampf(1.25f - sqrtf(map.var) / 40, 0.2f, 1);
        return course_now = h;
    }
    h.trust = course.turn ? 0 : clampf(1.6f * hypotf(course.c, course.s) - 0.6f, 0, 1); // low while the heading varies
    return course_now = h;
}

// The most open heading within +-150 deg, preferring small turns: used when nosed into a wall,
// so a ray may start inside the obstacle and pays for the blocked stretch.
static float escape_heading(int arrow) {
    float best = -1e9f, bh = 0;
    for (int d = -150; d <= 150; d += 10) {
        float th = d * DEG, x = CAR_X, y = CAR_Y, skip = 0;
        while (skip < 60 && on_screen(x, y) && clearance(x, y) < P.hit_clear) {
            x += 6 * sinf(th); y -= 6 * cosf(th); skip += 6;
        }
        float s = (skip < 60 ? free_ray(x, y, th, 160) : 0) - 2 * skip - 0.45f * abs(d);
        if (map.n && map.miss < 4 && course_now.trust > 0.6f) s -= 0.6f * fabsf(remainderf(d - course_now.course, 360)); // the MAP knows better
        else if (arrow == ARROW_LEFT || arrow == ARROW_RIGHT) s += 0.3f * arrow * d;
        if (s > best) { best = s; bh = d; }
    }
    return bh;
}

// Off the road: the heading to the nearest piece of it, or false if none is in view.
static bool rejoin_heading(const Hint *hint, float *h) {
    float best = 1e9f;
    for (int gy = 0; gy < GH; gy++)
        for (int gx = 0; gx < GW; gx++) {
            if (clear_[gy][gx] < 14) continue;
            float dx = gx * CELL + 2 - CAR_X, dy = CAR_Y - (gy * CELL + 2), a = atan2f(dx, dy) / DEG;
            float c = hypotf(dx, dy) + 0.8f * fabsf(a) + 1.2f * hint->trust * fabsf(remainderf(a - hint->course, 360));
            if (c < best) { best = c; *h = a; }
        }
    return best < 1e9f;
}

// ------------------------------------------------------------------ acting on the plan
static float last_w1 = 0;
static float road_dir = 0;            // where the road was last seen, in the frame of `heading`

// Wheel, throttle and brake for normal driving.
static float drive(const Plan *p, float kmh, float heading, int arrow, bool off_road, bool *gas, bool *brake) {
    float target, v = fmaxf(kmh * (float)P.px_per_kmh, 1.6f);
    target = p->w1 * 127;
    if (off_road && p->hit) { // no plan gets back within its reach: head for the last road seen
        float h = remainderf(road_dir - heading, 360);
        target = clampf(h * 4, -127, 127);
    } else if (p->hit && p->free_px < 40) { // no plan avoids contact: aim at the open side
        float h = escape_heading(arrow);
        target = clampf(h * 5, -127, 127);
    }
    last_w1 = p->w1;
    *gas = p->pedal == GAS;
    *brake = p->pedal == BRAKE || p->pedal == STOP;
    float frames_left = p->free_px / v;
    if (off_road && p->hit) {
        *gas = true;
    } else if (p->hit && kmh > 70) {
        float k = (p->soft ? 0.5f : 1) * (1 + P.slip_brake * fmaxf(slide - 12, 0) / 8); // in water it takes longer to turn away
        *gas = *gas && frames_left > P.lift_frames * k;
        *brake |= frames_left < P.brake_frames * k;
    }
    return target;
}

// ------------------------------------------------------------------ actuators
static double shift_end = 0, shift_ok = 0;
static void shift_request(int dir, double t) {
    if (t < shift_ok) return;
    kb_set(dir > 0 ? K_UP : K_DOWN, true);
    shift_end = t + 0.07;
    shift_ok = t + 0.35;
}
static void shift_service(double t) {
    if (t >= shift_end) { kb_set(K_UP, false); kb_set(K_DOWN, false); }
}

// ------------------------------------------------------------------ debugging: dump and replay
#define REC_HDR 8 // time, keys, wheel, state, frame number, km/h, heading, dt
static void dump_frame(FILE *f, const float h[REC_HDR]) {
    static uint16_t o[FB_H][FB_W];
    for (int y = 0; y < FB_H; y++)
        for (int x = 0; x < FB_W; x++) {
            uint32_t p = frame[y][x];
            o[y][x] = (p & 0xf8) << 8 | ((p >> 5) & 0x7e0) | ((p >> 19) & 31);
        }
    fwrite(h, sizeof *h, REC_HDR, f);
    fwrite(o, sizeof o, 1, f);
}

static void replay(const char *path, const char *out, float t0, float t1, int every) {
    FILE *f = fopen(path, "rb");
    float h[REC_HDR];
    static uint16_t o[FB_H][FB_W];
    float last = 0, lastf = 0, lasth = 0;
    int rem0 = -1;
    float new_map = 0;
    int n = 0, kmh = 150, rem = -1;
    water_ok = t0 > 40; // a replay that starts late starts past the first goal
    while (f && fread(h, sizeof h, 1, f) == 1 && fread(o, sizeof o, 1, f) == 1) {
        if (h[0] < t0 || h[0] > t1 || n++ % every) continue;
        for (int y = 0; y < FB_H; y++)
            for (int x = 0; x < FB_W; x++) {
                uint32_t p = o[y][x];
                frame[y][x] = (p >> 11) << 3 | ((p >> 5) & 63) << 10 | (p & 31) << 19;
            }
        // RGB565 loses the low bits of the exact HUD colours; the thresholds allow for it
        wheel = h[2];
        for (int i = 0; i < LAG_MAX; i++) wheel_hist[i] = wheel;
        int s = hud_speed();
        if (s >= 0) kmh = s;
        int rm = hud_remain();
        if (rem >= 0 && rm > rem + 5) water_ok = true;
        if (rm >= 0) rem = rm;
        float v = fmaxf(kmh * P.px_per_kmh, 1.6f);
        yaw_lock = yaw_at_lock(kmh);
        scrub_gain = scrub_at(kmh);
        float df = clampf(h[4] - lastf, 0, 60);
        slip = (slip - (n > 1 ? h[6] - lasth : 0)) * powf(1 - 1 / slide, df);
        float turn = n > 1 ? h[6] - lasth : 0, sure, saw = seen_turn(turn, v * df, 9, &sure);
        lasth = h[6];
        n_rivals = 0;
        track_rivals(v, 0);
        build_grid();
        int arrow = hud_arrow();
        double c0 = now_sec();
        if (new_map > 0 && h[0] > new_map) { map_reset(); new_map = 0; }
        map_track(v * (h[4] - lastf > 0 && h[4] - lastf < 60 ? h[4] - lastf : 1), h[6]);
        lastf = h[4];
        if (rm >= 0 && rem0 >= 0 && rm > rem0 + 5) new_map = h[0] + 0.5f;
        if (rm >= 0) rem0 = rm;
        Hint hint = course_update(arrow, h[6], v * every);
        Plan p = plan_drive(v, &hint, last);
        double c1 = now_sec();
        last = p.w1;
        printf("%.2f kmh=%d rem=%d gear=%d field=%d arrow=%d map=%.2f riv=%d w1=%+.2f w2=%+.2f d1=%.0f free=%.0f hit=%d clr=%.0f end=%+.0f score=%.2f %.2fms black=%d course=%+.0f*%.1f map %d/%.1f off=%+.0f miss=%.1f bias=%+.0f turn=%+.1f saw=%+.1f sure=%.2f\n",
               h[0], s, hud_remain(), hud_gear(), hud_field(), arrow, hud_map(), n_rivals, p.w1, p.w2, p.d1, p.free_px,
               p.hit, p.min_clear, p.end_deg, p.score, (c1 - c0) * 1e3, screen_is_black(), hint.course, hint.trust, map.n, map.pos, map.off, sqrtf(map.var), map.bias, turn, saw, sure);
        if (!out) continue;
        float tr[HORIZON][2];
        memset(tr, 0, sizeof tr);
        rollout(&p, v, &hint, last, tr);
        static uint8_t im[FB_H][FB_W][3];
        for (int y = 0; y < FB_H; y++)
            for (int x = 0; x < FB_W; x++) {
                int r, g, b;
                rgb(x, y, &r, &g, &b);
                if (!grid[y / CELL][x / CELL]) { r = (r + 255) / 2; g /= 2; b /= 2; }
                im[y][x][0] = r; im[y][x][1] = g; im[y][x][2] = b;
            }
        for (int i = 0; i < HORIZON; i++)
            for (int j = -1; j <= 1; j++)
                for (int k = -1; k <= 1; k++) {
                    int xx = (int)tr[i][0] + k, yy = (int)tr[i][1] + j;
                    if (tr[i][1] > 1 && xx > 0 && yy > 0 && xx < FB_W && yy < FB_H) { im[yy][xx][0] = 0; im[yy][xx][1] = 255; im[yy][xx][2] = 0; }
                }
        for (int i = 0; i < n_rivals; i++)
            for (int j = -14; j <= 14; j++)
                for (int k = -9; k <= 9; k++) {
                    int xx = (int)rivals[i].x + k, yy = (int)rivals[i].y + j;
                    if ((abs(j) == 14 || abs(k) == 9) && xx >= 0 && yy >= 0 && xx < FB_W && yy < FB_H) { im[yy][xx][0] = 255; im[yy][xx][1] = 255; im[yy][xx][2] = 0; }
                }
        char name[256];
        snprintf(name, sizeof name, "%s_%06.2f.ppm", out, h[0]);
        FILE *q = fopen(name, "wb");
        if (q) { fprintf(q, "P6 %d %d 255\n", FB_W, FB_H); fwrite(im, sizeof im, 1, q); fclose(q); }
    }
    if (f) fclose(f);
}

#ifdef SIM
#include "p2/sim.h"
#endif

// ------------------------------------------------------------------ main
typedef enum { S_LOBBY, S_COUNTDOWN, S_DRIVE, S_UTURN, S_ESCAPE } State;

int main(int argc, char **argv) {
    int duration = 75, profile = 1, coin_delay_ms = 500, dump_every = 6, dump_goals = 0, rp_every = 1;
    bool wait_idle = false, auto_coin = true, stop_on_end = false, invert = false;
    const char *log_path = NULL, *policy = NULL, *summary = NULL, *dump_path = NULL, *rp_path = NULL, *rp_out = NULL;
    float rp0 = 0, rp1 = 1e9f;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--cab") && v) kv_cab = atoi(v), i++;
        else if (!strcmp(a, "--no-coin")) auto_coin = false;
        else if (!strcmp(a, "--wait-idle")) wait_idle = true, auto_coin = false; // return once no race is up
        else if (!strcmp(a, "--stop-on-race-end")) stop_on_end = true;
        else if (!strcmp(a, "--steer-invert")) invert = true;      // only for a core wired the other way
        else if (!strcmp(a, "--no-steer-invert")) invert = false;
        else if (!v) continue;
        else if (!strcmp(a, "--duration")) duration = atoi(v), i++;
        else if (!strcmp(a, "--profile")) profile = atoi(v), i++;
        else if (!strcmp(a, "--coin-delay-ms")) coin_delay_ms = atoi(v), i++;
        else if (!strcmp(a, "--log")) log_path = v, i++;
        else if (!strcmp(a, "--policy")) policy = v, i++;
        else if (!strcmp(a, "--summary-out")) summary = v, i++;
        else if (!strcmp(a, "--dump")) dump_path = v, i++;
        else if (!strcmp(a, "--dump-every")) dump_every = atoi(v), i++;
        else if (!strcmp(a, "--dump-goals")) dump_goals = atoi(v), i++;
        else if (!strcmp(a, "--replay")) rp_path = v, i++;
        else if (!strcmp(a, "--replay-out")) rp_out = v, i++;
        else if (!strcmp(a, "--replay-from")) rp0 = atof(v), i++;
        else if (!strcmp(a, "--replay-to")) rp1 = atof(v), i++;
        else if (!strcmp(a, "--replay-every")) rp_every = atoi(v), i++;
    }
    lut_init();
    if (policy) policy_load(policy);
#ifdef SIM
    return sim_main(rp_path, rp_out, rp0, (int)rp1, rp_every);
#endif
    if (rp_path) { replay(rp_path, rp_out, rp0, rp1, rp_every); return 0; }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    if (fb_open() < 0 || kb_open(profile) < 0) return 1;
    clock_start();
    FILE *lg = log_path ? fopen(log_path, "w") : NULL;
    if (!lg) lg = stderr;
    FILE *dump = dump_path ? fopen(dump_path, "wb") : NULL;
    if (dump) fcntl(fileno(dump), F_SETPIPE_SZ, 1 << 20); // streamed over the network: do not stall on it
    static const char *GEAR[] = { "LOW", "MID", "TOP" };
#define LOG(...) do { fprintf(lg, "[%6.2f] ", t - t0); fprintf(lg, __VA_ARGS__); fputc('\n', lg); fflush(lg); } while (0)

    double t = now_sec(), t0 = t;
    fprintf(lg, "[dirtfox-ai-opus] profile=%d duration=%ds policy=%s\n", profile, duration, policy ? policy : "built-in");
    usleep(1200000 + (useconds_t)coin_delay_ms * 1000); // MiSTer needs a second to adopt the keyboard
    t0 = now_sec();

    State st = S_LOBBY;
    Hint hint_last = { 0 };
    bool raced = false;
    int coins = 0, live_n = 0, hud_frames = 0, nohud = 0;
    double busy_t = t0 - 0.5, coin_t = -100, end_t = 0;

    int kmh = 0, kmh_cand = -1, rem = -1, rem_cand = -1, rem_n = 0, min_rem = 999;
    double kmh_t = 0;
    int arrow = 0;
    double arrow_t = -10, down_since = -1, down_t = -10, uturn_t = 0, uturn_ok = 0;
    float uturn_dir = 1, turned = 0, heading = 0;
    float escape_dir = 1, escape_from = 0;
    double escape_hold = 0;
    double slow_since = -1, escape_t = 0, escape_flip = 0, go_t = 0, race_t0 = 0, last_t = t0;
    int gear = 0;

    double dist = 0, kmh_sum = 0, stuck_s = 0, max_map = 0, map_t = t0, race_s = 0, goal_t = -1, map_new_t = -1;
    long kmh_n = 0, frames = 0, late = 0;
    int peak = 0, hits = 0, cps = 0, uturns = 0, passed = 0, prev_kmh = 0;
    bool on_ramp = false;
    double hit_t = -10, brake_t = -10, kmh_hist_t = 0, knock_t = -10;
    float head_last = 0, unseen = 0; // turned by something else than the wheel, not yet in `heading`
    bool goal = false, timeover = false;

    while (!g_stop) {
        bool fresh;
        int nf = fb_wait(&fresh);
        t = now_sec();
        if (t - t0 >= duration) break;
        double dt = t - last_t, c0 = cpu_sec();
        if (nf > 6) nf = 6;
        if (nf > 1) late++;
        last_t = t;
        frames++;
        pthread_mutex_lock(&ck.mx);
        wheel = ck.wheel;
        memcpy(wheel_hist, ck.hist, sizeof wheel_hist);
        heading = ck.heading;
        air = ck.air;
        brake_now = ck.brake;
        ck.kmh = kmh;
        pthread_mutex_unlock(&ck.mx);
        yaw_lock = yaw_at_lock(kmh);
        scrub_gain = scrub_at(kmh);
        yaw_now = air ? 0 : wheel_hist[(int)P.steer_lag] / 127 * yaw_lock;
        for (int i = nf - 1; i >= 0 && !air; i--) {
            int j = (int)P.steer_lag + i;
            slip = (slip - wheel_hist[j < LAG_MAX ? j : LAG_MAX - 1] / 127 * yaw_lock) * (1 - 1 / slide);
        }
        shift_service(t);
        {
            bool loose = kmh < 60 || t - knock_t < 1.5; // only then can it be turned much
            float sure, model = heading - head_last, saw = seen_turn(model, kmh * (float)P.px_per_kmh * nf, loose ? 8 : 2, &sure);
            unseen = fabsf(model) > 30 || air ? 0 : unseen * powf(0.97f, nf) + saw - model;
            if (st > S_COUNTDOWN && fabsf(unseen) > 5 && loose) {
                pthread_mutex_lock(&ck.mx);
                ck.heading += unseen;
                pthread_mutex_unlock(&ck.mx);
                heading += unseen;
                LOG("KNOCKED ROUND %+.0f -> heading %+.0f kmh=%d", unseen, heading, kmh);
                unseen = 0;
            }
            head_last = heading;
        }

        int g = hud_gear();
        hud_frames = g >= 0 ? hud_frames + 1 : 0;
        nohud = g >= 0 ? 0 : nohud + 1;

        // ---------------------------------------------------------- lobby: get a credit into a race
        if (st == S_LOBBY) {
            // A race that is up is joined at once, whoever paid for it. The attract demo shows field 0,
            // a finished race 0 s.
            int field = hud_field();
            bool race = hud_frames > 0 && field >= 1 && field <= 8 && hud_remain() > 0;
            live_n = race ? live_n + 1 : 0;
            bool live = live_n > 10;
            if (race || screen_is_black()) busy_t = t; // a race is up or about to be: no coin
            if (wait_idle && ((screen_is_black() && t - t0 > 0.5) || (hud_frames > 30 && field == 0) || t - t0 > 100)) break;
            if (wait_idle) continue;
            if (live) {
                st = S_COUNTDOWN;
                raced = true;
                race_t0 = map_t = t; go_t = 0;
                rem = rem_cand = -1; kmh = 0; kmh_t = t; ck.heading = 0; map.off = map.var = 0; map_reset(); last_w1 = 0; n_rivals = 0;
                slow_since = -1; arrow = 0; uturn_ok = t;
                LOG("RACE HUD up: gear=%s field=%d", GEAR[g], field);
            } else if (auto_coin && !raced && coins < 5 && t - coin_t > 9 && t - busy_t > 1) {
                LOG("coin #%d", ++coins);
                kb_set(K_COIN, true); usleep(120000); kb_set(K_COIN, false);
                coin_t = now_sec();
            } else if (stop_on_end && raced && t - end_t > 2) break;
            if (dump && raced && cps >= dump_goals && frames % dump_every == 0) dump_frame(dump, (float[REC_HDR]){ t - t0, 0, 0, st });
            continue;
        }
        if (nohud > 30) {
            LOG("RACE END dist=%.0fm remain=%d goal=%d", dist, rem, goal);
            if (rem >= 0 && rem <= 1) timeover = true;
            kb_release_all();
            ck.target = 0;
            st = S_LOBBY; live_n = 0; end_t = t; hud_frames = 0;
            continue;
        }

        // ---------------------------------------------------------- perceive
        if (g >= 0) gear = g;
        int s = hud_speed();
        if (s >= 0 && (abs(s - kmh) < 45 || s == kmh_cand || t - kmh_t > 0.25)) { kmh = s; kmh_t = t; }
        kmh_cand = s;
        int rm = hud_remain();
        if (rm >= 0) {
            rem_n = rm == rem_cand ? rem_n + 1 : 1;
            rem_cand = rm;
            if (rem_n == 6 && rm != rem) {
                if (rem >= 0 && rm >= rem + 5 && t - race_t0 > 15) {
                    cps++;
                    goal = true;
                    if (goal_t < 0) goal_t = t - t0;
                    water_ok = true;
                    map_new_t = t - t0;
                    LOG("*** GOAL %d CLEARED: remain %d -> %d, %.1fs after GO, dist=%.0fm ***", cps, rem, rm, t - go_t, dist);
                }
                rem = rm;
                if (rem < min_rem) min_rem = rem;
            }
        }
        double mp = hud_map();
        if (mp > max_map && mp < max_map + 0.03 + 0.05 * (t - map_t)) { max_map = mp; map_t = t; } // it cannot jump

        int a = hud_arrow();
        if (a == ARROW_LEFT || a == ARROW_RIGHT) {
            if (arrow != a) LOG("ARROW %s kmh=%d heading=%+.0f", a < 0 ? "LEFT" : "RIGHT", kmh, heading);
            arrow = a;
            arrow_t = t;
        } else if (t - arrow_t > 0.7) arrow = 0; // the signs flash; hold through the dark phase
        if (a == ARROW_DOWN) {
            if (t - down_t > 0.7) down_since = t;
            down_t = t;
        }

        float v_true = kmh * (float)P.px_per_kmh, v = fmaxf(v_true, 1.6f);
        if (goal_t >= 0 && t - t0 - map_new_t > 0.4 && map_new_t > 0) { map_reset(); map_new_t = -1; } // the next stage's map is up
        map_track(v_true * nf, heading);
        if (map.miss > 5) { LOG("MAP lost: read again"); map_reset(); }
        track_rivals(v_true, yaw_now * nf);
        build_grid();
        float ramp = ramp_ahead();
        if (ramp > 0.6f) on_ramp = true;
        else if (on_ramp && ramp < 0.2f) {
            on_ramp = false;
            if (kmh > 80) {
                pthread_mutex_lock(&ck.mx);
                air = ck.air = FLIGHT;
                pthread_mutex_unlock(&ck.mx);
                LOG("JUMP at %d km/h", kmh);
            }
        }

        // ---------------------------------------------------------- decide
        float target = 0;
        bool gas = true, brake = false;
        Plan p = { 0 };
        Hint hint = { 0 };
        bool time_up = rem == 0;

        if (st == S_COUNTDOWN) {
            if (kmh > 0) {
                st = S_DRIVE;
                go_t = t;
                course_reset(heading);
                LOG("GO map=%d", map.n);
            }
        } else {
            race_s = t - go_t;
            if (kmh < 14 && !time_up) { if (slow_since < 0) slow_since = t; } else slow_since = -1;
            bool stuck = slow_since > 0 && t - slow_since > 0.45 && race_s > 1.5;

            if (st == S_DRIVE && a == ARROW_DOWN && t - down_since > 0.3 && t > uturn_ok && race_s > 3 && !time_up) {
                st = S_UTURN;
                uturn_t = t; turned = 0; uturns++;
                float l = 0, r = 0;
                for (int d = 30; d <= 150; d += 20) {
                    l += free_ray(CAR_X, CAR_Y, -d * DEG, 140);
                    r += free_ray(CAR_X, CAR_Y, d * DEG, 140);
                }
                uturn_dir = r >= l ? 1 : -1;
                if (hint_last.trust > 0.9f && fabsf(hint_last.course) < 150) uturn_dir = hint_last.course > 0 ? 1 : -1;
                LOG("WRONG WAY -> turnaround %s (room L=%.0f R=%.0f) kmh=%d", uturn_dir > 0 ? "RIGHT" : "LEFT", l, r, kmh);
            }
            if (st == S_DRIVE && stuck) {
                st = S_ESCAPE;
                escape_t = escape_flip = t;
                LOG("ESCAPE heading %+.0f kmh=%d", escape_heading(arrow), kmh);
            }

            hint = hint_last = course_update(arrow, heading, v_true * nf);
            p = plan_drive(v, &hint, last_w1);
            bool off_road = clearance(CAR_X, CAR_Y) < P.hit_clear;
            float rj = 0;
            if (off_road && rejoin_heading(&hint, &rj)) road_dir = heading + rj;
            else if (!off_road) road_dir = heading;
            if (st == S_UTURN) {
                turned += fabsf(yaw_now) * nf;
                map_knocked();
                bool gone = t - down_t > 0.5;
                if (turned > 165 || (gone && turned > 60 && p.free_px > 150) || t - uturn_t > 3.5) {
                    LOG("turnaround done: %.0f deg in %.1fs kmh=%d", turned, t - uturn_t, kmh);
                    st = S_DRIVE;
                    course_reset(heading);
                    uturn_ok = t + 3.0;
                }
                target = uturn_dir * 127;
                gas = kmh < P.uturn_kmh;
                brake = kmh > P.uturn_kmh + 15;
            } else if (st == S_ESCAPE) {
                float h = escape_heading(arrow);
                bool fresh_try = t - escape_t < 0.05;
                // Full lock pivots the car along the wall, until the way out is ahead. Wedged with the way
                // out ahead already: turn to the open side. If a side does not free it, try the other.
                if (fresh_try) {
                    escape_from = heading;
                    escape_dir = fabsf(h) > 15 ? (h > 0 ? 1 : -1) : clearance(CAR_X + 14, CAR_Y - 8) > clearance(CAR_X - 14, CAR_Y - 8) ? 1 : -1;
                } else if (t > escape_hold && fabsf(h) > 30 && h * escape_dir < 0) escape_dir = -escape_dir;
                if (t - escape_flip > 1.6) { escape_dir = -escape_dir; escape_flip = t; escape_hold = t + 0.8; }
                bool ahead = fabsf(h) < 15 && (kmh > 20 || fabsf(heading - escape_from) > 12);
                target = ahead && t > escape_hold ? h * 4 : escape_dir * 127;
                if (kmh > 35 || t - escape_t > 5) {
                    LOG("escaped after %.1fs kmh=%d", t - escape_t, kmh);
                    st = S_DRIVE;
                    slow_since = -1;
                }
            } else {
                target = drive(&p, kmh, heading, arrow, off_road, &gas, &brake);
            }
        }

        if (goal && kmh > P.stage2_kmh) gas = false;
        if (air) gas = true, brake = false; // braking in the air only locks the wheels for the landing

        // ---------------------------------------------------------- act
        if (invert) target = -target;
        ck.target = target; // a float store is atomic
        kb_set(K_ACCEL, gas && !brake);
        kb_set(K_BRAKE, brake);
        if (brake) brake_t = t;
        if (st != S_COUNTDOWN) {
            int dir = 0;
            if (gear == 0 && kmh >= P.shift_low_mid_kmh) dir = 1;
            else if (gear == 1 && kmh >= P.shift_mid_top_kmh) dir = 1;
            else if (gear == 2 && kmh < P.downshift_top_mid_kmh) dir = -1;
            else if (gear == 1 && kmh < P.downshift_mid_low_kmh) dir = -1;
            if (dir && t >= shift_ok) {
                LOG("SHIFT %s from %s kmh=%d", dir > 0 ? "UP" : "DOWN", GEAR[gear], kmh);
                shift_request(dir, t);
            }

            // telemetry
            dist += kmh / 3.6 * dt;
            kmh_sum += kmh * dt; kmh_n++;
            if (kmh > peak) peak = kmh;
            if (kmh < 14 && !time_up) stuck_s += dt;
            if (t - kmh_hist_t > 0.12) { // a contact is a drop no brake can make, next to something solid (not the river's drag)
                bool near = clearance(CAR_X, CAR_Y) < 45;
                for (int i = 0; i < n_rivals; i++) near |= hypotf(rivals[i].x - CAR_X, rivals[i].y - CAR_Y) < 60;
                int most = t - brake_t > 0.3 ? 24 : 38; // the brakes take 3 km/h a frame
                if (prev_kmh - kmh > most) map_knocked(), knock_t = t;
                if (prev_kmh - kmh > most + 4 && near && !time_up && t - hit_t > 0.8) {
                    hits++;
                    map_knocked();
                    hit_t = t;
                    LOG("CONTACT %d -> %d km/h (clear=%.0f rivals=%d)", prev_kmh, kmh, clearance(CAR_X, CAR_Y), n_rivals);
                }
                prev_kmh = kmh;
                kmh_hist_t = t;
            }
            for (int i = 0; i < n_rivals; i++) // counted once, as it drops behind
                if (rivals[i].age > 5 && rivals[i].y > CAR_Y + 34 && rivals[i].age < 100000) { passed++; rivals[i].age = 100000; }
        }
        if (dump && cps >= dump_goals && frames % dump_every == 0)
            dump_frame(dump, (float[REC_HDR]){ t - t0, kb_state[K_LEFT] | kb_state[K_RIGHT] << 1 | kb_state[K_ACCEL] << 2 | kb_state[K_BRAKE] << 3,
                                               wheel, st, ck.seq, kmh, heading, dt });
        if (frames % 12 == 0)
            LOG("%s %s kmh=%d(%d) rem=%d arr=%d map=%.2f head=%+.0f slip=%+.0f/%.0f wheel=%+.0f->%+.0f plan=%+.2f/%+.2f@%.0f free=%.0f%s clr=%.0f riv=%d course=%+.0f*%.1f map=%d/%.1f%+.0f~%.0f%s%s dt=%.0fms work=%.0fms cpu=%.0fms%s",
                (const char *[]){ "LOBBY", "WAIT", "DRIVE", "UTURN", "ESCAPE" }[st], GEAR[gear], kmh, s, rem, arrow, max_map,
                heading, slip, slide, wheel, target, p.w1, p.w2, p.d1, p.free_px, p.hit ? "!" : "", clearance(CAR_X, CAR_Y), n_rivals, hint.course, hint.trust, map.n, map.pos, map.off, sqrtf(map.var),
                gas ? "" : " LIFT", brake ? " BRAKE" : "", dt * 1e3, (now_sec() - t) * 1e3, (cpu_sec() - c0) * 1e3, fresh ? "" : " still");
        if (frames % 6 == 0 && n_rivals && st != S_COUNTDOWN) {
            fprintf(lg, "         rivals");
            for (int i = 0; i < n_rivals; i++) // position relative to the car, and its ground speed
                fprintf(lg, " (%+.0f,%+.0f %+.1f,%.0fkmh%s)", rivals[i].x - CAR_X, CAR_Y - rivals[i].y, rivals[i].vx,
                        -rivals[i].vy / P.px_per_kmh, rivals[i].lost ? " lost" : "");
            fputc('\n', lg);
        }
    }
    g_stop = 1;
    pthread_join(clock_tid, NULL);
    kb_close();
    if (dump) fclose(dump);

    double avg = race_s > 0 ? kmh_sum / race_s : 0;
    fprintf(lg, "[done] race=%.1fs dist=%.0fm avg=%.1f peak=%d stuck=%.1fs hits=%d goals=%d goal=%d wrong_way=%d frames=%ld late=%ld\n",
            race_s, dist, avg, peak, stuck_s, hits, cps, goal, uturns, frames, late);
    if (lg != stderr) fclose(lg);
    FILE *f = summary ? fopen(summary, "w") : NULL;
    if (f) {
        fprintf(f, "{\n  \"duration_s\": %.2f,\n  \"distance_m\": %.1f,\n  \"avg_kmh\": %.2f,\n  \"peak_kmh\": %d,\n"
                   "  \"stuck_s\": %.2f,\n  \"wall_hits\": %d,\n  \"checkpoints_crossed\": %d,\n  \"goal_reached\": %s,\n"
                   "  \"goal_time_s\": %.2f,\n  \"wrong_way_events\": %d,\n  \"time_over\": %s,\n"
                   "  \"rivals_passed\": %d,\n  \"stage_reached\": %d,\n  \"max_map_progress\": %.3f,\n  \"min_remain_s\": %d\n}\n",
                race_s, dist, avg, peak, stuck_s, hits, cps, goal ? "true" : "false", goal_t, uturns,
                timeover ? "true" : "false", passed, 1 + cps, max_map, min_rem < 999 ? min_rem : -1);
        fclose(f);
    }
    (void)kmh_n;
    return 0;
}

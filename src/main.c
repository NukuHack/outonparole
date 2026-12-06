#include "game.h"
#include "rlgl.h"
#include "save.h"
#include "jobs.h"
#include "combat.h"
#include "ped.h"
#include "multi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void game_icon(void);
int mode = MODE_PLAY;
bool audio_offline;
float game_s;
uint64_t ticks;

static uint32_t rng = 0x9e3779b9;
static float mode_s;
static const char *checkpoint_path;
static const char *display_config;
static int window_w, window_h;
static uint32_t checkpoint_seed;
static int recovery_cash;
bool continue_available, hud_visible = true;

void display_toggle(void)
{
    if (!IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE) && !IsWindowMaximized()) {
        window_w = GetScreenWidth();
        window_h = GetScreenHeight();
    }
    ToggleBorderlessWindowed();
    if (display_config) settings_write(display_config, window_w, window_h,
                                       IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE));
}

uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

float frand(float a, float b) { return a + (b - a) * (rnd() >> 8) * (1.0f / 16777216.0f); }

// scripted input: "<seconds> <cmd> [args]" per line, for tests and footage
typedef struct { float t; char cmd[16]; char arg[48]; float x, y, v[7]; } Cue;
static Cue *cues;
static int ncues, next_cue;
static Input script_in;
static float script_look_x, script_look_y;
static uint16_t script_tap;

static const char *btn_names[] = { "fire", "aim", "jump", "sprint", "enter", "reload", "next", "prev",
                                   "horn", "map", "pause", "cam", "radio", "crouch", "headlights", "garage" };

static uint16_t btn_bit(const char *name)
{
    for (int i = 0; i < 16; i++)
        if (!strcmp(name, btn_names[i])) return 1 << i;
    fprintf(stderr, "script: unknown button %s\n", name);
    return 0;
}

static void load_script(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "can't open %s\n", path); exit(1); }
    char line[128];
    cues = calloc(4096, sizeof *cues);
    if (!cues) { fclose(f); fprintf(stderr, "can't allocate script cues\n"); exit(1); }
    while (fgets(line, sizeof line, f) && ncues < 4096) {
        Cue c = {0};
        if (line[0] == '#' || sscanf(line, "%f %15s", &c.t, c.cmd) < 2) continue;
        sscanf(line, "%*f %*s %47s", c.arg);
        sscanf(line, "%*f %*s %f %f", &c.x, &c.y);
        sscanf(line, "%*f %*s %f %f %f %f %f %f %f", &c.v[0], &c.v[1], &c.v[2], &c.v[3], &c.v[4], &c.v[5], &c.v[6]);
        cues[ncues++] = c;
    }
    fclose(f);
}

static const char *shot_dir = "runs";
static int shot_w, shot_h;
static bool want_shot;
static char shot_name[64];

// script time keeps running while paused, game_s doesn't
static float script_s;

static bool script_step(Input *in)
{
    script_tap = 0;
    while (next_cue < ncues && cues[next_cue].t <= script_s + 1e-4f) {
        Cue *c = &cues[next_cue++];
        if (!strcmp(c->cmd, "move")) { script_in.mx = c->x; script_in.my = c->y; }
        else if (!strcmp(c->cmd, "look")) { script_look_x = c->x; script_look_y = c->y; }
        else if (!strcmp(c->cmd, "hold")) script_in.held |= btn_bit(c->arg);
        else if (!strcmp(c->cmd, "release")) script_in.held &= ~btn_bit(c->arg);
        else if (!strcmp(c->cmd, "tap")) script_tap |= btn_bit(c->arg);
        else if (!strcmp(c->cmd, "hours")) day_hours = c->x;
        else if (!strcmp(c->cmd, "hud")) hud_visible = c->x != 0;
        else if (!strcmp(c->cmd, "shot")) { want_shot = true; snprintf(shot_name, sizeof shot_name, "%s", c->arg); }
        else if (!strcmp(c->cmd, "teleport")) { peds[PLAYER].pos = (Vector3){ c->x, 0, c->y }; }
        else if (!strncmp(c->cmd, "drone", 5)) drone_cmd(c->cmd, c->v);
        else if (!strcmp(c->cmd, "end")) return false;
    }
    *in = script_in;
    in->lx = script_look_x * DT;
    in->ly = script_look_y * DT;
    in->held |= script_tap;
    in->hit = script_tap;
    script_s += DT;
    return true;
}

static uint16_t last_held;
static int mouse_settle;

static Input read_input(float frame_dt)
{
    Input in = {0};
    if (IsKeyDown(KEY_D)) in.mx += 1;
    if (IsKeyDown(KEY_A)) in.mx -= 1;
    if (IsKeyDown(KEY_W)) in.my += 1;
    if (IsKeyDown(KEY_S)) in.my -= 1;
    // the first frames after the cursor is captured report one big jump, which spun the camera
    Vector2 md = mouse_settle > 0 ? (Vector2){0} : GetMouseDelta();
    if (mouse_settle > 0) mouse_settle--;
    in.lx = md.x * 0.0025f;
    in.ly = md.y * 0.0025f;

    uint16_t h = 0;
    if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) h |= BTN_FIRE;
    if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) h |= BTN_AIM;
    if (IsKeyDown(KEY_SPACE)) h |= BTN_JUMP;
    if (IsKeyDown(KEY_LEFT_SHIFT)) h |= BTN_SPRINT;
    if (IsKeyDown(KEY_F) || IsKeyDown(KEY_ENTER)) h |= BTN_ENTER;
    if (IsKeyDown(KEY_R)) h |= BTN_RELOAD;
    bool driving = peds[PLAYER].car >= 0;
    float wheel = GetMouseWheelMove();
    if (!driving && (IsKeyDown(KEY_E) || wheel < 0)) h |= BTN_NEXT;
    if (!driving && (IsKeyDown(KEY_Q) || wheel > 0)) h |= BTN_PREV;
    if (driving && IsKeyDown(KEY_E)) h |= BTN_HORN;
    if (driving && IsKeyDown(KEY_H)) h |= BTN_HEADLIGHT;
    if (IsKeyDown(KEY_G)) h |= BTN_GARAGE;
    if (garage_open()) {
        if (IsKeyDown(KEY_DOWN) || wheel < 0) h |= BTN_NEXT;
        if (IsKeyDown(KEY_UP) || wheel > 0) h |= BTN_PREV;
    }
    if (IsKeyDown(KEY_M)) h |= BTN_MAP;
    if (IsKeyDown(KEY_ESCAPE) || IsKeyDown(KEY_P)) h |= BTN_PAUSE;
    if (IsKeyDown(KEY_V)) h |= BTN_CAM;
    if (IsKeyDown(KEY_TAB)) h |= BTN_RADIO;
    if (IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_C)) h |= BTN_CROUCH;

    if (IsGamepadAvailable(0)) {
        float sx = GetGamepadAxisMovement(0, GAMEPAD_AXIS_LEFT_X), sy = GetGamepadAxisMovement(0, GAMEPAD_AXIS_LEFT_Y);
        if (fabsf(sx) > 0.15f) in.mx = sx;
        if (fabsf(sy) > 0.15f) in.my = -sy;
        float rx = GetGamepadAxisMovement(0, GAMEPAD_AXIS_RIGHT_X), ry = GetGamepadAxisMovement(0, GAMEPAD_AXIS_RIGHT_Y);
        if (fabsf(rx) > 0.12f) in.lx += rx * 3.0f * frame_dt;
        if (fabsf(ry) > 0.12f) in.ly += ry * 2.0f * frame_dt;
        float rt = (GetGamepadAxisMovement(0, GAMEPAD_AXIS_RIGHT_TRIGGER) + 1) * 0.5f;
        float lt = (GetGamepadAxisMovement(0, GAMEPAD_AXIS_LEFT_TRIGGER) + 1) * 0.5f;
        if (peds[PLAYER].car >= 0) { if (rt > 0.05f || lt > 0.05f) in.my = rt - lt; }
        else {
            if (rt > 0.5f) h |= BTN_FIRE;
            if (lt > 0.5f) h |= BTN_AIM;
        }
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) h |= BTN_JUMP;
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_RIGHT_FACE_UP)) h |= BTN_ENTER;
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_RIGHT_FACE_LEFT)) h |= BTN_RELOAD;
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT)) h |= BTN_SPRINT;
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_RIGHT_TRIGGER_1)) h |= BTN_NEXT;
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_LEFT_TRIGGER_1)) h |= BTN_PREV;
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_LEFT_THUMB)) h |= BTN_HORN;
        if (driving && IsGamepadButtonDown(0, GAMEPAD_BUTTON_RIGHT_FACE_LEFT)) h |= BTN_HEADLIGHT;
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_LEFT_FACE_UP)) h |= garage_open() ? BTN_PREV : BTN_GARAGE;
        if (garage_open() && IsGamepadButtonDown(0, GAMEPAD_BUTTON_LEFT_FACE_DOWN)) h |= BTN_NEXT;
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_MIDDLE_LEFT)) h |= BTN_MAP;
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_MIDDLE_RIGHT)) h |= BTN_PAUSE;
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_RIGHT_THUMB)) h |= BTN_CAM;
        if (IsGamepadButtonDown(0, GAMEPAD_BUTTON_LEFT_FACE_RIGHT))
            h |= garage_open() ? BTN_GARAGE : BTN_RADIO;
    }
    in.held = h;
    in.hit = h & ~last_held;
    last_held = h;
    return in;
}

void respawn(Vector3 at)
{
    uint32_t gear[W_COUNT - 1];
    if (peds[PLAYER].used) gear_snapshot(gear);
    else memset(gear, 0, sizeof gear);
    ped_reset_player(at);
    gear_restore(gear, W_FIST);
    cam_yaw = peds[PLAYER].yaw;
    weapon_stow();
    cops_reset();
    mode = MODE_PLAY;
    mode_s = 0;
}

void cheat_apply(const char *code)
{
    static int spawned;
    static float spawn_s = -10;
    Ped *p = &peds[PLAYER];
    Car *c = p->car >= 0 ? &cars[p->car] : NULL;
    int model = !strcmp(code, "PICKUP") ? CAR_PICKUP : !strcmp(code, "SEDAN") ? CAR_SEDAN :
                !strcmp(code, "CAR") ? CAR_COMPACT : -1;
    if (model >= 0 && !c && spawned < 4 && game_s >= spawn_s + 4) {
        Vector3 d = {sinf(p->yaw), 0, cosf(p->yaw)};
        Vector3 at = Vector3Add(p->pos, Vector3Scale(d, 5));
        int lane = nearest_lane(at, 18);
        if (lane >= 0) {
            Lane *l = &lanes[lane];
            Vector3 f = Vector3Normalize(Vector3Subtract(l->b, l->a));
            float along = Clamp(Vector3DotProduct(Vector3Subtract(at, l->a), f), 0, l->len);
            at = Vector3Add(l->a, Vector3Scale(f, along));
            float yaw = atan2f(f.x, f.z);
            if (Vector3DistanceSqr(at, p->pos) > 9 && car_parking_clear(at, yaw, model) &&
                car_spawn(model, at, yaw, AI_PARKED) >= 0) {
                spawned++; spawn_s = game_s;
            }
        }
    } else if (c && !car_submerged(c) && !strcmp(code, "REPAIR")) c->health = 1000;
    else if (c && !car_submerged(c) && !strcmp(code, "UPRIGHT")) {
        Vector3 f = car_fwd(c);
        c->rot = QuaternionFromAxisAngle((Vector3){0, 1, 0}, atan2f(f.x, f.z));
        c->pos.y = fmaxf(c->pos.y, ground_y(c->pos.x, c->pos.z) + 0.5f);
        c->vel = c->angvel = (Vector3){0};
    } else if (!strcmp(code, "DAY")) day_hours = day_hours < 20 && day_hours >= 6 ? 23 : 13;
    else if (!strcmp(code, "NOON")) day_hours = 12;
    else if (!strcmp(code, "SUNSET")) day_hours = 18.8f;
    else if (c && c->model < CAR_COP && !strcmp(code, "PAINT"))
        c->paint = (Color){70 + rnd()%156, 70 + rnd()%156, 70 + rnd()%156, 255};
    else if (!strcmp(code, "HUD")) hud_visible = !hud_visible;
}

static void tick(const Input *in)
{
    if (mode == MODE_PAUSE) {
        if (in->hit & BTN_PAUSE) mode = MODE_PLAY;
        return;
    }
    if (mode == MODE_PLAY && (in->hit & BTN_PAUSE)) { mode = MODE_PAUSE; return; }

    world_tick(DT);
    const Input *active = garage_tick(in) ? &(Input){0} : in;
    peds_tick(active, DT);
    cars_tick(DT);
    combat_tick(active, DT);
    jobs_tick(active, DT);
    missions_tick(active, DT);
    hud_navigation_tick();
    cops_tick(DT);
    fx_tick(DT);
    camera_update(active, DT);
    audio_tick(DT);

    if (mode == MODE_DEAD || mode == MODE_BUSTED) {
        if (mode_s == 0) {
            int fee = mode == MODE_DEAD ? 500 : 250;
            recovery_cash = cash > fee ? cash - fee : 0;
            if (checkpoint_path && save_incident(checkpoint_path, checkpoint_seed, mode, recovery_cash))
                continue_available = true;
        }
        mode_s += DT;
        if (mode_s > 4.5f) {
            cash = recovery_cash;
            respawn(mode == MODE_DEAD ? hospital_pos : police_pos);
        }
    } else mode_s = 0;

    game_s += DT;
    ticks++;
}

// pipes raw frames to ffmpeg, writes the mixer's output alongside, muxes at the end
typedef struct { FILE *video, *audio; char path[256], wav[256]; int w, h, fps; long samples; } Recorder;

static void wav_header(FILE *f, long samples)
{
    int32_t data = (int32_t)(samples * 4), riff = data + 36, fmt = 16, rate = 44100, byterate = rate * 4;
    int16_t pcm = 1, ch = 2, align = 4, bits = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&fmt, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f);
    fwrite(&byterate, 4, 1, f); fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
}

static void rec_open(Recorder *r, const char *path, int w, int h, int fps)
{
    char cmd[512];
    snprintf(r->path, sizeof r->path, "%s", path);
    snprintf(r->wav, sizeof r->wav, "%s.wav", path);
    r->w = w; r->h = h; r->fps = fps;
    snprintf(cmd, sizeof cmd, "ffmpeg -y -loglevel error -f rawvideo -pix_fmt rgba -s %dx%d -r %d -i - "
             "-vf vflip -c:v libx264 -preset medium -crf 16 -pix_fmt yuv420p '%s.noaudio.mp4'", w, h, fps, path);
    r->video = popen(cmd, "w");
    r->audio = fopen(r->wav, "wb");
    wav_header(r->audio, 0);
}

static void rec_frame(Recorder *r, unsigned int tex)
{
    unsigned char *px = rlReadTexturePixels(tex, r->w, r->h, RL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    fwrite(px, 4, (size_t)r->w * r->h, r->video);
    RL_FREE(px);

    static float buf[44100 * 2];
    long want = (long)(44100.0 * (r->samples / 44100.0 + 1.0 / r->fps) + 0.5) - r->samples;
    audio_render(buf, (int)want);
    static int16_t pcm[44100 * 2];
    for (long i = 0; i < want * 2; i++) pcm[i] = (int16_t)(Clamp(buf[i], -1, 1) * 32767);
    fwrite(pcm, 2, want * 2, r->audio);
    r->samples += want;
}

static void rec_close(Recorder *r)
{
    pclose(r->video);
    wav_header(r->audio, r->samples);
    fclose(r->audio);
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "ffmpeg -y -loglevel error -i '%s.noaudio.mp4' -i '%s' -c:v copy -c:a aac -b:a 192k "
             "-shortest '%s' && rm '%s.noaudio.mp4' '%s'", r->path, r->wav, r->path, r->path, r->wav);
    if (system(cmd) != 0) fprintf(stderr, "mux failed for %s\n", r->path);
}

static void save_shot(RenderTexture2D rt)
{
    Image img = LoadImageFromTexture(rt.texture);
    ImageFlipVertical(&img);
    char path[256];
    snprintf(path, sizeof path, "%s/%s.png", shot_dir, shot_name);
    ExportImage(img, path);
    UnloadImage(img);
    printf("shot %s at %.2f s\n", path, game_s);
}

static bool show_loading;

bool hud_loading(const char *stage, int completed)
{
    if (!show_loading) return false;
    static double last_draw;
    static int last_stage = -1;
    double now = GetTime();
    if (last_stage == completed && now - last_draw < 1.0 / 30) return true;
    last_stage = completed;
    last_draw = now;
    int w = GetScreenWidth(), h = GetScreenHeight();
    int title = (int)Clamp(h / 13, 19, 68), font = (int)Clamp(h / 37, 11, 24);
    int x = w / 10, y = h * 2 / 3, width = w * 2 / 5;
    Color amber = {255, 163, 68, 255};
    BeginDrawing();
    ClearBackground((Color){15, 19, 32, 255});
    DrawText("OUT ON PAROLE", x, y - title - font, title, (Color){240, 236, 223, 255});
    DrawRectangle(x, y, width, 3, (Color){70, 75, 91, 255});
    DrawRectangle(x, y, width * completed / 8, 3, amber);
    DrawText(stage, x, y + font, font, amber);
    EndDrawing();
    if (WindowShouldClose()) { CloseWindow(); exit(0); }
    return true;
}

int main(int argc, char **argv)
{
    uint32_t seed = 1;
    const char *script = NULL, *replay = NULL, *record = NULL, *save_inputs = NULL;
    const char *progress = NULL, *join = NULL, *relay = NULL;
    bool host = false, mute = false;
    float seconds = 0, hours = 17.5f;
    int w = 1600, h = 900;
    bool fast = false, hidden = false, start_play = false, explicit_size = false;
    int preset = -1;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
        if (!strcmp(a, "--seed")) { seed = (uint32_t)atoi(v); i++; }
        else if (!strcmp(a, "--script")) { script = v; i++; }
        else if (!strcmp(a, "--replay")) { replay = v; i++; }
        else if (!strcmp(a, "--save-inputs")) { save_inputs = v; i++; }
        else if (!strcmp(a, "--save-file") && *v) { progress = v; i++; }
        else if (!strcmp(a, "--record")) { record = v; i++; }
        else if (!strcmp(a, "--seconds")) { seconds = (float)atof(v); i++; }
        else if (!strcmp(a, "--size")) {
            if (sscanf(v, "%dx%d", &w, &h) != 2 || w < 1 || h < 1 || w > 7680 || h > 4320) return 1;
            explicit_size = true;
            i++;
        }
        else if (!strcmp(a, "--hours")) { hours = (float)atof(v); i++; }
        else if (!strcmp(a, "--shots")) { shot_dir = v; i++; }
        else if (!strcmp(a, "--debug")) { debug_parse(v); i++; }
        else if (!strcmp(a, "--fast")) fast = true;
        else if (!strcmp(a, "--hidden")) hidden = true;
        else if (!strcmp(a, "--play")) start_play = true;
        else if (!strcmp(a, "--host")) host = true;
        else if (!strcmp(a, "--join") && *v) { join = !strcmp(v, "lan") ? "" : v; i++; }
        else if (!strcmp(a, "--mute")) mute = true;
        else if (!strcmp(a, "--host-relay") && *v) { host = true; relay = v; i++; }
        else if (!strcmp(a, "--join-relay") && *v) { join = relay = v; i++; }
        else if (!strcmp(a, "--net-port")) {
            char *end;
            long port = strtol(v, &end, 10);
            if (*end || port < 1024 || port > 65535) return 1;
            multi_port = (int)port;
            i++;
        }
        else if (!strcmp(a, "--quality")) { preset = (int)Clamp(atoi(v), 0, 2); i++; }
        else { fprintf(stderr, "unknown option %s\n", a); return 1; }
    }
    bool offscreen = record || script || replay;
    bool net_cli = host || join;
    if ((host && join) || (net_cli && offscreen)) return 1;
    char progress_path[640];
    const char *config = !offscreen && !hidden && save_path_default(progress_path, sizeof progress_path) ? progress_path : NULL;
    if (config && seed == 1 && !progress) progress = progress_path;
    const char *solo_progress = progress;
    char online_path[680];
    const char *online_progress = NULL;
    if (solo_progress) {
        int n = snprintf(online_path, sizeof online_path, "%s.online", solo_progress);
        if (n > 0 && n < (int)sizeof online_path) online_progress = online_path;
    }
    checkpoint_path = progress;
    checkpoint_seed = seed;
    int saved_w = w, saved_h = h;
    bool fullscreen = false;
    bool have_settings = config && settings_load(config, true, &saved_w, &saved_h, &fullscreen);
    if (!explicit_size) { w = saved_w; h = saved_h; }
    window_w = w;
    window_h = h;
    display_config = config;
    if (preset >= 0) render_quality = preset;
    int pending_outcome = 0, pending_balance = 0;
    continue_available = progress && (save_exists(progress, seed) ||
                                       save_recovery(progress, seed, &pending_outcome, &pending_balance));
    shot_w = w; shot_h = h;
    audio_offline = offscreen || mute;

    unsigned flags = FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT;
    if (!fast && !record) flags |= FLAG_VSYNC_HINT;
    if (hidden) flags |= FLAG_WINDOW_HIDDEN;
    SetConfigFlags(flags);
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(offscreen ? 960 : w, offscreen ? 540 : h, "Out on Parole");
    if (!IsWindowReady()) return 1;
    show_loading = !offscreen && !hidden;
    SetExitKey(KEY_NULL);
    hud_loading("Loading models", 0);
    game_icon();
    SetWindowMinSize(480, 270);
    if (fullscreen) ToggleBorderlessWindowed();

    rng = seed * 2654435761u + 1;
    assets_load();
    hud_loading("Preparing renderer", 1);
    render_init();
    audio_set_paused(!offscreen);
    audio_init();
    world_build(seed);
    hud_loading("Preparing City Map", 7);
    garage_init(progress, seed);
    if (!offscreen) hud_prepare();
    hud_loading("Starting traffic", 8);
    show_loading = false;
    day_hours = hours >= 0 && hours < 24 ? hours : 17.5f;
    respawn(police_pos);
    for (int i = 0; i < 40; i++) tick(&(Input){0}); // let traffic and people spread out
    game_s = 0;
    ticks = 0;
    uint32_t initial_gear[W_COUNT - 1];
    gear_snapshot(initial_gear);
    int initial_weapon = peds[PLAYER].weapon;

    FILE *inputs = NULL;
    if (replay) {
        inputs = fopen(replay, "rb");
        if (!inputs) { fprintf(stderr, "can't open %s\n", replay); return 1; }
    } else if (!script) {
        // every live session is kept next to the game, so it can be replayed and filmed later
        char path[512];
        if (!save_inputs) {
            const char *dir = TextFormat("%ssessions", GetApplicationDirectory());
            MakeDirectory(dir);
            time_t now = time(NULL);
            char stamp[32];
            strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", localtime(&now));
            snprintf(path, sizeof path, "%s/%s.inp", dir, stamp);
            save_inputs = path;
        }
        inputs = fopen(save_inputs, "wb");
    }
    if (script) load_script(script);
    if (script && save_inputs) inputs = fopen(save_inputs, "wb");   // turns a script into a replay, for testing

    Recorder rec = {0};
    RenderTexture2D rt = {0};
    if (offscreen) rt = LoadRenderTexture(shot_w, shot_h);
    if (record) rec_open(&rec, record, shot_w, shot_h, TICK_HZ);

    float acc = 0;
    Input pending = {0};
    int paused_from = MODE_PLAY;
    bool captured = false, logged_pause = false;
    uint16_t blocked = 0;
    double settings_check = GetTime();
    if (!offscreen && !start_play && !(hidden && seconds > 0)) mode = MODE_TITLE;
    hud_menu_reset();
    if (net_cli) {
        if (!(relay ? multi_open_relay(relay, host, seed) : multi_open(join, seed))) { fprintf(stderr, "%s\n", ng_message()); CloseWindow(); return 1; }
        mode = MODE_TITLE;
    }
    double net_begin = GetTime();
    while (!WindowShouldClose()) {
        if (offscreen) {
            Input in = {0};
            if (script && !script_step(&in)) break;
            if (script && inputs) fwrite(&in, sizeof in, 1, inputs);
            if (replay && fread(&in, sizeof in, 1, inputs) != 1) break;
            tick(&in);
            if (seconds > 0 && game_s >= seconds) break;

            if (record || want_shot) {
                BeginTextureMode(rt);
                render_frame(shot_w, shot_h);
                debug_draw();
                hud_draw(shot_w, shot_h);
                EndTextureMode();
                if (record) rec_frame(&rec, rt.texture.id);
                if (want_shot) { save_shot(rt); want_shot = false; }
            }
            if (!fast || ticks % 30 == 0) {   // keep the window alive, show progress
                BeginDrawing();
                ClearBackground(BLACK);
                if (rt.id) DrawTexturePro(rt.texture, (Rectangle){ 0, 0, shot_w, -shot_h },
                                          (Rectangle){ 0, 0, GetScreenWidth(), GetScreenHeight() }, (Vector2){0}, 0, WHITE);
                DrawText(TextFormat("%.1f s", game_s), 10, 10, 20, YELLOW);
                EndDrawing();
            }
            continue;
        }

        int width = GetScreenWidth(), height = GetScreenHeight();
        multi_frame();
        if (multi_playing && ng_status() == NG_ERROR) {
            char failure[96];
            snprintf(failure, sizeof failure, "%s", ng_message());
            if (net_cli) { fprintf(stderr, "%s\n", failure); break; }
            multi_close();
            progress = checkpoint_path = solo_progress;
            garage_init(progress, seed);
            continue_available = progress && (save_exists(progress, seed) ||
                                 save_recovery(progress, seed, &pending_outcome, &pending_balance));
            mode = MODE_TITLE;
            hud_menu_reset();
            hud_multiplayer_return(failure);
        }
        if (net_cli && !multi_playing && (ng_status() == NG_ERROR || GetTime() - net_begin > 25)) {
            fprintf(stderr, "%s\n", ng_message());
            break;
        }
        bool focused = hidden || IsWindowFocused();
        bool menu = mode == MODE_PAUSE || mode == MODE_TITLE;
        float frame_dt = fminf(GetFrameTime(), 0.1f);
        if (menu) {
            int action = focused ? hud_menu_update(width, height, seed) : MENU_NONE;
            if (net_cli && !multi_playing && multi_ready()) action = MENU_ONLINE;
            if (action == MENU_QUIT) break;
            if (action == MENU_SAVE) {
                if (progress && paused_from == MODE_PLAY && save_write(progress, seed)) {
                    continue_available = true;
                    hud_msg("Game saved", 3);
                } else hud_msg("Save unavailable", 3);
            } else if (action == MENU_NEW || action == MENU_CONTINUE || action == MENU_ONLINE) {
                bool online = action == MENU_ONLINE;
                if (online) multi_enter();
                progress = checkpoint_path = online ? online_progress : solo_progress;
                garage_init(progress, seed);
                Vector3 start = police_pos;
                if (online) {
                    Vector3 at = Vector3Add(start, (Vector3){3 * (ng_slot() % 4), 0, 3 * (ng_slot() / 4)});
                    if (!world_push(&at, .45f, 1.75f)) start = at;
                }
                respawn(start);
                cash = 0;
                day_hours = hours >= 0 && hours < 24 ? hours : 17.5f;
                missions_restore(0);
                jobs_reset();
                save_new_session();
                hud_navigation_reset();
                gear_restore(initial_gear, initial_weapon);
                if ((action == MENU_CONTINUE || online) && progress) {
                    int old_cam = camera_distance_mode, old_vol = audio_volume;
                    save_load(progress, seed);
                    if (have_settings) {
                        camera_distance_mode = old_cam;
                        audio_volume = old_vol;
                    }
                    if (save_recovery(progress, seed, &pending_outcome, &pending_balance)) {
                        cash = pending_balance;
                        respawn(pending_outcome == MODE_DEAD ? hospital_pos : police_pos);
                    }
                }
                camera_update(&(Input){0}, DT);
                if (online) { continue_available = false; multi_vehicle(); }
                if (logged_pause && inputs) fwrite(&(Input){ .hit = BTN_PAUSE }, sizeof pending, 1, inputs);
                logged_pause = false;
                hud_menu_reset();
            } else if (action == MENU_PLAY) {
                mode = paused_from;
                if (logged_pause && inputs) fwrite(&(Input){ .hit = BTN_PAUSE }, sizeof pending, 1, inputs);
                logged_pause = false;
                hud_menu_reset();
            } else if (action == MENU_TITLE) {
                if (multi_playing) {
                    multi_close();
                    progress = checkpoint_path = solo_progress;
                    garage_init(progress, seed);
                    continue_available = progress && (save_exists(progress, seed) ||
                                         save_recovery(progress, seed, &pending_outcome, &pending_balance));
                }
                mode = MODE_TITLE;
                hud_menu_reset();
            }
        } else {
            Input now = focused ? read_input(frame_dt) : (Input){0};
            if (!captured) {
                blocked = now.held & (BTN_FIRE | BTN_AIM | BTN_ENTER | BTN_JUMP | BTN_PAUSE);
                now.lx = now.ly = 0;
            }
            blocked &= now.held;
            now.hit &= ~blocked;
            now.held &= ~blocked;
            if (focused && mode == MODE_PLAY && IsKeyPressed(KEY_F3)) multi_vehicle();
            bool cheat = focused && mode == MODE_PLAY && IsKeyPressed(KEY_F2);
            if (!focused || cheat || (now.hit & BTN_PAUSE)) {
                paused_from = mode;
                mode = MODE_PAUSE;
                hud_menu_reset();
                if (cheat) hud_cheat_open();
                logged_pause = paused_from == MODE_PLAY;
                if (logged_pause && inputs) fwrite(&(Input){ .hit = BTN_PAUSE }, sizeof pending, 1, inputs);
            } else {
                // Preserve one-shot inputs until the fixed simulation tick consumes them.
                pending.mx = now.mx; pending.my = now.my; pending.held = now.held;
                pending.lx += now.lx; pending.ly += now.ly; pending.hit |= now.hit;
                acc += frame_dt;
                while (acc >= DT) {
                    if (inputs) fwrite(&pending, sizeof pending, 1, inputs);
                    tick(&pending);
                    pending.lx = pending.ly = 0;
                    pending.hit = 0;
                    acc -= DT;
                }
            }
        }
        if (multi_playing && mode == MODE_PAUSE) {
            acc += frame_dt;
            while (acc >= DT) {
                mode = paused_from;
                tick(&(Input){0});
                paused_from = mode;
                mode = MODE_PAUSE;
                acc -= DT;
            }
        }
        bool want_capture = focused && mode != MODE_PAUSE && mode != MODE_TITLE;
        if (captured != want_capture) {
            captured = want_capture;
            if (captured) { DisableCursor(); mouse_settle = 3; }
            else EnableCursor();
            audio_set_paused(!captured);
            pending = (Input){0};
            acc = 0;
        }
        if (menu && want_capture)
            blocked = read_input(0).held & (BTN_FIRE | BTN_AIM | BTN_ENTER | BTN_JUMP | BTN_PAUSE);
        audio_service();
        if (seconds > 0 && game_s >= seconds) break;
        if (focused && IsKeyPressed(KEY_F11)) display_toggle();
        fullscreen = IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
        if (!fullscreen && !IsWindowMaximized() && !IsWindowMinimized()) {
            window_w = GetScreenWidth();
            window_h = GetScreenHeight();
        }
        if (config && GetTime() >= settings_check) {
            settings_write(config, window_w, window_h, fullscreen);
            settings_check = GetTime() + 0.65;
        }

        BeginDrawing();
        if (IsWindowMinimized() || GetScreenWidth() < 1 || GetScreenHeight() < 1) {
            // Nothing is visible: do not render (a zero-sized window used to rebuild every render target and feed
            // NaN into the projection) and do not spin, since swapping a minimized window need not wait for vsync.
            // EndDrawing still polls events and times the frame, so the simulation clock stays right.
            WaitTime(1.0 / 60.0);
        } else {
            render_frame(GetScreenWidth(), GetScreenHeight());
            debug_draw();
            hud_draw(GetScreenWidth(), GetScreenHeight());
        }
        EndDrawing();
    }

    multi_close();
    if (record) rec_close(&rec);
    if (inputs) fclose(inputs);
    if (config) settings_write(config, window_w, window_h, fullscreen);
    free(cues);
    audio_close();
    if (rt.id) UnloadRenderTexture(rt);
    CloseWindow();
    return 0;
}

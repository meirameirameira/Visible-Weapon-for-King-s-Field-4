/* The weapon in hand drawn when no attack is under way.

   The game keeps the held weapon's and the arm's models loaded, and Player_DrawArm draws them while
   PlayerState.item_action_step is not 0. Here Player_DrawArm is hooked: with no attack under way the models are posed
   at rest (a frame of the weapon's own swing, moved and turned: RestPose), item_action_step is set for the length of
   the game's own drawing, and then all of it is put back as it was. So the attack, its hits, and the enemies (who
   read item_action_step to dodge) never see the mod. As an attack starts and ends, the drawn pose is blended between
   the rest and the game's own.

   The adjusting mode (weapon_edit_*) holds the world, shows any weapon, and changes and saves its RestPose. */
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "core/game.h"
#include "model/model.h"
#include "player/player.h"
#include "weapon.h"

#define WEAPONS 63 /* weapon_defs' rows with a weapon: 1 to 62 */
#define MODELS 128 /* poses by the model file's number, less MODEL_FIRST */
#define MODEL_FIRST 1000
#define PARTS_MAX 32
#define RADIANS 0.017453292f
#define HOLD_BITS (0x01 | 0x04 | 0x08 | 0x10 | 0x40) /* update_hold_flags: player, entities, objects, items, scripts */

#define RAISE_VBLANKS 20.0f
#define LOWERED_BY 90.0f

typedef struct { float m[4][4]; } Matrix; /* the game's: row vectors, the translation in row 3 */

static const HlApi *api;
static HlMod *self;

/* the game's, by name */
static PlayerState *player;
static GameStatus *status;
static ModelInstance *held;
static float *held_offsets;
static float (*world_view)[4];
static int *loaded_weapon, *loaded_gauntlet;
static int (*cinematic_flying)(void);
static GameDefinition *names;
static int (*file_locked)(void);
static unsigned long long (*vblank_count)(void);
static void (*motion_select)(ModelInstance *, int);
static void (*motion_step)(void *);
static void (*load_arm_models)(void);
static void (*wait_for_send)(void);

static void (*original_draw)(void);
static void (*original_load)(void);
static void (*original_set_up)(ModelInstance *, char **, char **);

static const PlayerItemDef *weapon_defs;
static ModelInstance *arm; /* the arm's model (static in the game: seen as it is set up) */
static int loading;
static int models_queued; /* the frame drawn but not yet sent reads the models' memory (draw_arm) */

static RestPose poses[MODELS], defaults[MODELS];
static int unsaved;

/* ---- Matrices ---------------------------------------------------------------------------------------------------- */
static Matrix unit(void) {
    Matrix r = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}};
    return r;
}

/* `first`, then `then` */
static Matrix chain(Matrix first, Matrix then) {
    Matrix r;
    int i, j;

    for (i = 0; i < 4; i++) {
        for (j = 0; j < 4; j++) {
            r.m[i][j] = first.m[i][0] * then.m[0][j] + first.m[i][1] * then.m[1][j] + first.m[i][2] * then.m[2][j] +
                        first.m[i][3] * then.m[3][j];
        }
    }
    return r;
}

static Matrix moved(float x, float y, float z) {
    Matrix r = unit();
    r.m[3][0] = x, r.m[3][1] = y, r.m[3][2] = z;
    return r;
}

static Matrix turned(int axis, float angle) {
    Matrix r = unit();
    float c = cosf(angle), s = sinf(angle);
    int a = (axis + 1) % 3, b = (axis + 2) % 3;

    r.m[a][a] = c, r.m[a][b] = s;
    r.m[b][a] = -s, r.m[b][b] = c;
    return r;
}

/* the inverse of a turn and a move */
static Matrix undone(const float (*v)[4]) {
    Matrix r = unit();
    int i, j;

    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            r.m[i][j] = v[j][i];
        }
    }
    for (j = 0; j < 3; j++) {
        r.m[3][j] = -(v[3][0] * v[j][0] + v[3][1] * v[j][1] + v[3][2] * v[j][2]);
    }
    return r;
}

/* ---- A pose of the parts ----------------------------------------------------------------------------------------- */
typedef struct {
    float position[3], rotation[3], scale[3];
} PartPose;

static void read_parts(PartPose *out, const ModelInstance *model, int count) {
    int i;

    for (i = 0; i < count; i++) {
        const ModelPart *p = &model->parts[i];

        memcpy(out[i].position, p->position, sizeof(out[i].position));
        out[i].rotation[0] = p->rotation_x, out[i].rotation[1] = p->rotation_y, out[i].rotation[2] = p->rotation_z;
        memcpy(out[i].scale, p->scale, sizeof(out[i].scale));
    }
}

/* The parts of the weapon's swing at a frame, worked out by the game's own code; the model is left as it was */
static void swing_frame(PartPose *out, int count, float frame) {
    static ModelPart kept_parts[PARTS_MAX];
    ModelChannel *channel = MODEL_CHANNEL(held), kept = *channel;

    memcpy(kept_parts, held->parts, count * sizeof(ModelPart));
    motion_select(held, 0);
    channel->blend_left = 0;
    channel->frame = (s16)frame;
    channel->frame_fixed = (s32)(frame * 256.0f);
    motion_step(held);
    read_parts(out, held, count);
    memcpy(held->parts, kept_parts, count * sizeof(ModelPart));
    *channel = kept;
}

static float mix(float a, float b, float t) {
    return a + (b - a) * t;
}

/* The parts' matrices of a pose (ModelMatrix_BuildPartLocal's and Model_MultiplyChildMatrices' order) */
static void pose_matrices(Matrix *out, const PartPose *pose, const ModelInstance *model, int count) {
    int i;

    for (i = 0; i < count; i++) {
        const PartPose *p = &pose[i];
        Matrix m = unit();

        m.m[0][0] = p->scale[0], m.m[1][1] = p->scale[1], m.m[2][2] = p->scale[2];
        m = chain(m, turned(0, p->rotation[0]));
        m = chain(m, turned(2, p->rotation[2]));
        m = chain(m, turned(1, p->rotation[1]));
        out[i] = chain(m, moved(p->position[0], p->position[1], p->position[2]));
    }
    for (i = 0; i < count; i++) {
        const ModelPart *child;

        for (child = model->parts[i].child; child != NULL; child = child->sibling) {
            int c = (int)(child - model->parts);

            if (c >= 0 && c < count) {
                out[c] = chain(out[c], out[i]);
            }
        }
    }
}

/* ---- The poses kept ---------------------------------------------------------------------------------------------- */
static int model_of(int weapon) {
    return weapon > 0 && weapon < WEAPONS ? names[weapon].model_file_number : 0;
}

static RestPose *pose_of(int weapon) {
    int at = model_of(weapon) - MODEL_FIRST;

    return &poses[at > 0 && at < MODELS ? at : 0];
}

static int last_frame(void) {
    ModelChannel *channel = MODEL_CHANNEL(held);

    return channel->limit == 0 ? 0 : ((MotionData *)((char *)channel->tables[0] - offsetof(MotionData, parts)))->frame_count;
}

/* item_nam.prm's names: each character two bytes, its ASCII less 0x20 in the first, 0xFFFF at the end */
static void name_of(int weapon, char *out, size_t size) {
    const u8 *text = (const u8 *)&names[weapon];
    size_t i;

    for (i = 0; i + 1 < size && i < 24 && text[i * 2] != 0xFF; i++) {
        out[i] = (char)(text[i * 2] + 0x20);
    }
    out[i] = 0;
}

static int read_poses(const char *path, RestPose *into) {
    FILE *f = fopen(path, "r");
    char line[256];
    int count = 0;

    if (f == NULL) {
        return 0;
    }
    while (fgets(line, sizeof(line), f) != NULL) {
        RestPose p;
        int model;

        if (sscanf(line, "%d %f %f %f %f %f %f %f", &model, &p.frame, &p.x, &p.y, &p.z, &p.pitch, &p.yaw, &p.roll) == 8 &&
            model > MODEL_FIRST && model < MODEL_FIRST + MODELS) {
            into[model - MODEL_FIRST] = p;
            count++;
        }
    }
    fclose(f);
    return count;
}

/* Only what differs from the mod's own poses: written whole to a second file, then put in its place */
static void write_poses(void) {
    char path[1024], next[1040];
    FILE *f;
    int i, w, ok;

    snprintf(path, sizeof(path), "%s/poses.txt", api->data_folder(self));
    snprintf(next, sizeof(next), "%s.new", path);
    f = fopen(next, "w");
    if (f == NULL) {
        api->log(self, "could not write %s", next);
        return;
    }
    fprintf(f, "# model  frame  x y z  pitch yaw roll\n");
    for (i = 1; i < MODELS; i++) {
        const RestPose *p = &poses[i];

        if (memcmp(p, &defaults[i], sizeof(*p)) == 0) {
            continue;
        }
        fprintf(f, "%d  %.2f  %.2f %.2f %.2f  %.2f %.2f %.2f  #", MODEL_FIRST + i, p->frame, p->x, p->y, p->z, p->pitch,
                p->yaw, p->roll);
        for (w = 1; w < WEAPONS; w++) {
            if (model_of(w) == MODEL_FIRST + i) {
                char name[64];

                name_of(w, name, sizeof(name));
                fprintf(f, " %s;", name);
            }
        }
        fprintf(f, "\n");
    }
    ok = !ferror(f);
    ok = fclose(f) == 0 && ok;
    if (ok) {
        remove(path);
        ok = rename(next, path) == 0;
    }
    if (ok) {
        unsaved = 0;
        api->log(self, "poses saved to %s", path);
    } else {
        api->log(self, "could not save %s", path);
    }
}

static void read_all_poses(void) {
    static int done;
    char path[1024];
    int own, players;

    if (done) {
        return;
    }
    done = 1;
    snprintf(path, sizeof(path), "%s/poses_default.txt", api->mod_folder(self));
    own = read_poses(path, defaults);
    memcpy(poses, defaults, sizeof(poses));
    snprintf(path, sizeof(path), "%s/poses.txt", api->data_folder(self));
    players = read_poses(path, poses);
    api->log(self, "%d poses, %d adjusted by the player", own, players);
}

/* ---- The adjusting mode ------------------------------------------------------------------------------------------ */
static int edit_wanted;                 /* (atomic) the page is open */
static int held_keys[EDIT_HELD_COUNT];  /* (atomic) */
static int presses[EDIT_PRESS_COUNT];   /* (atomic) */
static int drag[5];                     /* (atomic) hundredths: move x, y, turn x, y, wheel */
static int view_lock;                   /* (atomic) */
static EditView view;

static int editing, edit_weapon, hold_set;
static RestPose copied;
static int have_copied;

void weapon_edit_open(int open) {
    int i;

    for (i = 0; i < EDIT_HELD_COUNT; i++) {
        __atomic_store_n(&held_keys[i], 0, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&edit_wanted, open, __ATOMIC_RELEASE);
}

void weapon_edit_held(EditHeld what, int down) {
    __atomic_store_n(&held_keys[what], down, __ATOMIC_RELEASE);
}

void weapon_edit_press(EditPress what) {
    __atomic_fetch_add(&presses[what], 1, __ATOMIC_ACQ_REL);
}

void weapon_edit_drag(float move_x, float move_y, float turn_x, float turn_y, float wheel) {
    const float by[5] = {move_x, move_y, turn_x, turn_y, wheel};
    int i;

    for (i = 0; i < 5; i++) {
        __atomic_fetch_add(&drag[i], (int)lroundf(by[i] * 100.0f), __ATOMIC_ACQ_REL);
    }
}

static void lock_view(void) {
    while (__atomic_exchange_n(&view_lock, 1, __ATOMIC_ACQUIRE)) {
    }
}

static void unlock_view(void) {
    __atomic_store_n(&view_lock, 0, __ATOMIC_RELEASE);
}

void weapon_edit_view(EditView *out) {
    lock_view();
    *out = view;
    unlock_view();
}

static float axis(EditHeld less, EditHeld more) {
    return (float)(__atomic_load_n(&held_keys[more], __ATOMIC_ACQUIRE) - __atomic_load_n(&held_keys[less], __ATOMIC_ACQUIRE));
}

static int pressed(EditPress what) {
    return __atomic_exchange_n(&presses[what], 0, __ATOMIC_ACQ_REL);
}

static float dragged(int which) {
    return (float)__atomic_exchange_n(&drag[which], 0, __ATOMIC_ACQ_REL) / 100.0f;
}

static float clamped(float v, float low, float high) {
    return v < low ? low : v > high ? high : v;
}

static float angle_kept(float degrees) {
    return remainderf(degrees, 360.0f);
}

static void edit_pose(float vblanks) {
    RestPose *p = pose_of(edit_weapon), before = *p;
    float speed = vblanks / 60.0f;
    int last = last_frame();

    if (__atomic_load_n(&held_keys[EDIT_FAST], __ATOMIC_ACQUIRE)) {
        speed *= 3.0f;
    }
    if (__atomic_load_n(&held_keys[EDIT_FINE], __ATOMIC_ACQUIRE)) {
        speed *= 0.2f;
    }
    p->x += axis(EDIT_LEFT, EDIT_RIGHT) * 30.0f * speed + dragged(0);
    p->y += axis(EDIT_UP, EDIT_DOWN) * 30.0f * speed + dragged(1);
    p->z += axis(EDIT_NEAR, EDIT_FAR) * 30.0f * speed + dragged(4);
    p->pitch = angle_kept(p->pitch + axis(EDIT_PITCH_DOWN, EDIT_PITCH_UP) * 45.0f * speed + dragged(3));
    p->yaw = angle_kept(p->yaw + axis(EDIT_YAW_LEFT, EDIT_YAW_RIGHT) * 45.0f * speed + dragged(2));
    p->roll = angle_kept(p->roll + axis(EDIT_ROLL_LEFT, EDIT_ROLL_RIGHT) * 45.0f * speed);
    p->frame += axis(EDIT_FRAME_BACK, EDIT_FRAME_ON) * 6.0f * speed;
    p->x = clamped(p->x, -300.0f, 300.0f);
    p->y = clamped(p->y, -300.0f, 300.0f);
    p->z = clamped(p->z, -300.0f, 300.0f);
    p->frame = clamped(p->frame, 0.0f, last > 1 ? (float)(last - 1) : 0.0f);
    if (pressed(EDIT_RESET)) {
        *p = defaults[p - poses];
    }
    if (pressed(EDIT_COPY)) {
        copied = *p;
        have_copied = 1;
    }
    if (pressed(EDIT_PASTE) && have_copied) {
        *p = copied;
        p->frame = clamped(p->frame, 0.0f, last > 1 ? (float)(last - 1) : 0.0f);
    }
    if (memcmp(&before, p, sizeof(before)) != 0) {
        unsaved = 1;
    }
}

static float eased(float t) {
    return t * t * (3.0f - 2.0f * t);
}

/* ---- The closed hand ---------------------------------------------------------------------------------------------- */
/* The gloves' hands are one rigid part each, their fingers half open: no bone closes them. So their vertices are turned
   about the fingers' two joints once, in the file's copy in memory, around where a weapon's grip goes. Every glove is
   made on the same hand: the joints are at the same places. Only the vertices' places decide, so shared ones stay so. */
#define FIST_MARK 0x54534946u /* in the model file's unused bytes at 0x0C: this copy is closed */
#define KNUCKLES (8.0f * RADIANS)
#define MIDDLES (78.0f * RADIANS)

static float smooth_step(float from, float to, float v) {
    return eased(clamped((v - from) / (to - from), 0.0f, 1.0f));
}

static void turn_xy(float *x, float *y, float centre_x, float centre_y, float angle) {
    float c = cosf(angle), s = sinf(angle), dx = *x - centre_x, dy = *y - centre_y;

    *x = centre_x + dx * c + dy * s;
    *y = centre_y - dx * s + dy * c;
}

/* where the fingers' middle joints are, by finger: z runs from the first finger to the little one */
static float middle_joint(float z) {
    static const float at[4] = {-5.0f, 0.0f, 4.5f, 9.0f}, y[4] = {19.0f, 19.6f, 18.2f, 16.7f};
    int i;

    for (i = 1; i < 4; i++) {
        if (z <= at[i]) {
            return mix(y[i - 1], y[i], clamped((z - at[i - 1]) / (at[i] - at[i - 1]), 0.0f, 1.0f));
        }
    }
    return y[3];
}

static void close_vertex(float *position, float *normal, float side) {
    float x = position[0] * side, y = position[1], z = position[2], nx = normal[0] * side, ny = normal[1];
    float knuckle = 12.4f - fmaxf(0.0f, z - 4.0f) * 0.3f, middle = middle_joint(z), a, b;

    if (z < -5.3f && x > 1.0f && x > (y - 10.0f) * 0.75f) {
        return; /* the thumb */
    }
    a = KNUCKLES * smooth_step(knuckle - 1.5f, knuckle + 1.5f, y);
    b = MIDDLES * smooth_step(-1.5f, 1.5f, (x + 0.8f) * 0.69f + (y - middle) * 0.73f);
    turn_xy(&x, &y, -0.8f, middle, b);
    turn_xy(&x, &y, -2.5f, knuckle, a);
    turn_xy(&nx, &ny, 0.0f, 0.0f, a + b);
    position[0] = x * side, position[1] = y;
    normal[0] = nx * side, normal[1] = ny;
}

static u32 *fist_mark(void) {
    return (u32 *)((char *)arm->file + 0x0C);
}

static void close_hands(void) {
    static const struct {
        int part;
        float side;
    } hands[2] = {{3, 1.0f}, {8, -1.0f}};
    char *file = (char *)arm->file;
    int h, i, k;

    for (h = 0; h < 2; h++) {
        const ModelFilePart *part = &arm->file->parts[hands[h].part];
        char *block = file + part->data_offset;

        if (hands[h].part >= arm->file->part_count) {
            continue;
        }
        for (i = 0; i < part->data_count; i++) {
            int count = *(u32 *)(block + 0x90) & 0x7FFF; /* the strip's GIF tag; its vertices, 4 quadwords each, at 0xB0 */
            int length = (*(u16 *)block + 1) * 16;

            for (k = 0; k < count && 0xB0 + (k + 1) * 64 <= length; k++) {
                float *v = (float *)(block + 0xB0 + k * 64);

                if (*(u16 *)&v[11] == 0) { /* (else it goes with the forearm: the wrist's edge) */
                    close_vertex(v, v + 4, hands[h].side);
                }
            }
            block += length;
        }
    }
    *fist_mark() = FIST_MARK;
}

/* A hand from a state saved without the mod is closed here, and one loaded anew as it is loaded */
static void keep_hands_closed(void) {
    if (arm != NULL && arm->file != NULL && api->setting(self, "enabled") && *fist_mark() != FIST_MARK) {
        close_hands();
    }
}

/* Whether the models may be loaded now (game/hands.c's files_busy, in short: no file or map being read) */
static int may_load(void) {
    return player->item_action_step == 0 && !file_locked() && !status->bit14;
}

/* The models loaded again. The frame just sent draws from the same memory: it is waited for first */
static void load_again(void) {
    wait_for_send();
    load_arm_models();
}

static void hold_world(int hold) {
    if (hold && !(hold_set & 0x100)) {
        hold_set = (HOLD_BITS & ~status->update_hold_flags) | 0x100;
        status->update_hold_flags |= hold_set & HOLD_BITS;
    } else if (!hold && (hold_set & 0x100)) {
        status->update_hold_flags &= ~(hold_set & HOLD_BITS);
        hold_set = 0;
    }
}

static unsigned long long last_frame_at; /* (atomic) the last vblank the game ran a frame in */

/* (the menus' thread) the player is in the game, with control */
int weapon_in_play(void) {
    return status->player_control != 0 && vblank_count() - __atomic_load_n(&last_frame_at, __ATOMIC_ACQUIRE) < 30;
}

static int on_shutdown(HlMod *mod, HlEvent event, void *data, void *user) {
    (void)mod, (void)event, (void)data, (void)user;
    if (unsaved) {
        write_poses();
    }
    return 0;
}

/* KF4_VISIBLE_WEAPON_TEST=WEAPON:VBLANKS (testing, for --dump-frames): the adjusting mode with no page, from that weapon,
   to the next model each so many vblanks */
static void test_show(unsigned long long now) {
    static int read, first, each;
    static unsigned long long next;
    const char *test;

    if (!read) {
        read = 1;
        test = getenv("KF4_VISIBLE_WEAPON_TEST");
        if (test == NULL || sscanf(test, "%d:%d", &first, &each) != 2) {
            each = 0;
        }
    }
    if (each <= 0) {
        return;
    }
    if (!editing) {
        weapon_edit_open(1);
    } else if (next == 0) {
        edit_weapon = first;
        next = now + each;
    } else if (now >= next) {
        weapon_edit_press(EDIT_NEXT_WEAPON);
        next += each;
    }
}

static int on_frame(HlMod *mod, HlEvent event, void *data, void *user) {
    static unsigned long long last;
    unsigned long long now = vblank_count();
    float vblanks = clamped((float)(now - last), 0.0f, 6.0f);
    int wanted = __atomic_load_n(&edit_wanted, __ATOMIC_ACQUIRE);
    int step, i;

    (void)mod, (void)event, (void)data, (void)user;
    last = now;
    __atomic_store_n(&last_frame_at, now, __ATOMIC_RELEASE);
    models_queued = 0; /* (that frame has been sent: load_again waits for it) */
    test_show(now);
    if (wanted && !editing && may_load()) {
        editing = 1;
        edit_weapon = player->weapon > 0 && player->weapon < WEAPONS ? player->weapon : 1;
        for (i = 0; i < EDIT_PRESS_COUNT; i++) {
            pressed(i);
        }
        for (i = 0; i < 5; i++) {
            dragged(i);
        }
        hold_world(1);
    } else if (!wanted && editing) {
        if (unsaved) {
            write_poses();
        }
        editing = 0;
        hold_world(0);
    }
    if (editing) {
        step = pressed(EDIT_NEXT_WEAPON) - pressed(EDIT_PREVIOUS_WEAPON);
        if (step != 0) {
            if (unsaved) {
                write_poses();
            }
            /* (to the next model: weapons that share one share its pose) */
            {
                int from = model_of(edit_weapon);

                do {
                    edit_weapon = (edit_weapon - 1 + (step > 0 ? 1 : WEAPONS - 2)) % (WEAPONS - 1) + 1;
                } while (model_of(edit_weapon) == from);
            }
        }
        if (*loaded_weapon == edit_weapon) {
            edit_pose(vblanks);
        }
        lock_view();
        view.weapon = edit_weapon;
        view.model = model_of(edit_weapon);
        view.last_frame = last_frame();
        view.pose = *pose_of(edit_weapon);
        view.changed = memcmp(pose_of(edit_weapon), &defaults[pose_of(edit_weapon) - poses], sizeof(RestPose)) != 0;
        view.copied = have_copied;
        name_of(edit_weapon, view.name, sizeof(view.name));
        unlock_view();
    }
    /* a state loaded before the game set the arm up: set up again, so that its model is known */
    if (arm == NULL && *loaded_weapon >= 0 && may_load()) {
        *loaded_gauntlet = -1;
        load_again();
    }
    /* turned off: the glove as the game has it */
    if (arm != NULL && arm->file != NULL && !api->setting(self, "enabled") && *fist_mark() == FIST_MARK && may_load()) {
        *loaded_gauntlet = -1;
        load_again();
    }
    /* the weapon the mode shows loaded, or the player's own back, and what load_models put off */
    if ((*loaded_weapon != (editing ? edit_weapon : player->weapon) ||
         *loaded_gauntlet != player->equipment[EQUIP_GAUNTLET]) && may_load()) {
        load_again();
    }
    return 0;
}

/* ---- The game's functions ---------------------------------------------------------------------------------------- */
static void set_up_skinned(ModelInstance *model, char **file, char **memory) {
    if (loading && model != held) {
        arm = model;
    }
    original_set_up(model, file, memory);
    if (loading && model == arm) {
        keep_hands_closed();
    }
}

/* The adjusting mode's weapon loaded in place of the player's.

   The game loads after drawing a frame and before sending it (a swap on the hands' key, a menu's request). With no
   attack under way its own frame has no weapon in it, but the mod's has: the models loaded then would be written over
   what that frame is about to draw, and VU1 would run garbage. So the load is put off to the next frame's start
   (on_frame), once the frame has been sent. Not with no models loaded (HeldWeapon_Init): nothing drawn is waiting */
static void load_models(void) {
    u8 weapon = player->weapon;

    if (models_queued && *loaded_weapon >= 0) {
        return;
    }
    models_queued = 0;
    if (editing) {
        player->weapon = (u8)edit_weapon;
    }
    loading = 1;
    original_load();
    loading = 0;
    player->weapon = weapon;
}

static float toward(float v, float to, float by) {
    return v < to ? fminf(v + by, to) : fmaxf(v - by, to);
}

/* how the weapon moves as the player walks, in view units */
static void walk(float vblanks, float *x, float *y) {
    static float last_x, last_z, phase, amount;
    static const float sizes[] = {0.0f, 1.0f, 2.2f};
    int choice = api->setting(self, "sway");
    float dx = player->position.x - last_x, dz = player->position.z - last_z;
    float distance = sqrtf(dx * dx + dz * dz), size = sizes[choice >= 0 && choice < 3 ? choice : 1];

    last_x = player->position.x, last_z = player->position.z;
    if (distance > 200.0f) {
        distance = 0.0f; /* (moved elsewhere at once) */
    }
    if (vblanks > 0.0f) {
        amount = toward(amount, clamped(distance / vblanks / 6.0f, 0.0f, 1.0f), vblanks * 0.05f);
        phase = fmodf(phase + distance * 0.022f, 6.2831853f);
    }
    *x = sinf(phase) * amount * size * 1.6f;
    *y = (1.0f - cosf(phase * 2.0f)) * 0.5f * amount * size * 1.4f;
}

/* ---- The left arm ------------------------------------------------------------------------------------------------- */
#define LEFT_ARM 6 /* the gloves' left arm: parts 6, 7 and 8 */
#define LEFT_ARM_PARTS 3

/* Where the weapon's motion has the left arm. The Bastard, Battle and Dwarven Swords' motions have a part less before it
   than all others, so the game gives their left hand the wrong bones, and it is drawn torn */
static int left_arm_of_motion(void) {
    return held->parts[1].sibling == &held->parts[LEFT_ARM - 1] ? LEFT_ARM - 1 : LEFT_ARM;
}

static int one_handed(int weapon) {
    return weapon_defs[weapon].action_handler_index == 0;
}

/* An attack, drawn by the game: nothing of the rest's pose is in it. Only a torn left hand gets its own bones */
static void draw_attack(void) {
    static ModelPart kept[LEFT_ARM_PARTS];
    int i, from;

    if (arm == NULL || arm->parts == NULL || held->parts == NULL || arm->part_count < LEFT_ARM + LEFT_ARM_PARTS ||
        held->part_count < LEFT_ARM + LEFT_ARM_PARTS - 1 || left_arm_of_motion() == LEFT_ARM) {
        original_draw();
        return;
    }
    from = left_arm_of_motion();
    memcpy(kept, &arm->parts[LEFT_ARM], sizeof(kept));
    for (i = 0; i < LEFT_ARM_PARTS; i++) {
        memcpy(arm->parts[LEFT_ARM + i].matrix, held->parts[from + i].matrix, sizeof(Matrix));
        memcpy(arm->parts[LEFT_ARM + i].scale, held->parts[from + i].scale, sizeof(held->parts[0].scale));
    }
    original_draw();
    memcpy(&arm->parts[LEFT_ARM], kept, sizeof(kept));
}

static void draw_arm(void) {
    static ModelPart kept_held[PARTS_MAX], kept_arm[PARTS_MAX];
    static PartPose rest_parts[PARTS_MAX];
    static Matrix matrices[PARTS_MAX];
    static unsigned long long last;
    static float raised = 0.0f;
    static int shown_weapon = -1, rest_weapon = -1;
    static float rest_frame;
    static Vector4 kept_rotation[2];
    unsigned long long now = vblank_count();
    float vblanks = clamped((float)(now - last), 0.0f, 8.0f);
    int weapon = *loaded_weapon, attacking = player->item_action_step != 0 && !editing;
    int count, i, visible;
    float sway_x, sway_y, pivot[3];
    const RestPose *p;
    Matrix kept_model[2], base, adjust, model;
    u8 step = player->item_action_step, held_weapon = player->weapon;

    last = now;
    keep_hands_closed();
    walk(vblanks, &sway_x, &sway_y);
    if (weapon != shown_weapon) {
        shown_weapon = weapon;
        raised = 0.0f;
    }
    visible = editing || (api->setting(self, "enabled") && weapon > 0 && weapon < WEAPONS && player->weapon == weapon &&
                          status->player_control != 0 && player->death_timer == 0 &&
                          !((player->status_bits >> 36) & 1) /* on a ladder */);
    if (attacking) {
        raised = 0.0f; /* (after it, the weapon comes up into its rest from below) */
    } else {
        raised = editing ? 1.0f : toward(raised, visible ? 1.0f : 0.0f, vblanks / RAISE_VBLANKS);
    }

    count = held->part_count;
    if (attacking && api->setting(self, "enabled")) {
        draw_attack();
        return;
    }
    if ((!editing && !api->setting(self, "enabled")) || status->camera_mode != 0 || cinematic_flying() || weapon <= 0 || weapon >= WEAPONS ||
        raised <= 0.0f || arm == NULL || arm->parts == NULL || held->parts == NULL ||
        count <= 0 || count > PARTS_MAX || arm->part_count > PARTS_MAX || !MODEL_UNK100_BITS(held)->has_motion ||
        (weapon != player->weapon && !editing)) {
        original_draw();
        return;
    }

    p = pose_of(weapon);
    if (rest_weapon != weapon || rest_frame != p->frame) {
        rest_weapon = weapon;
        rest_frame = p->frame;
        swing_frame(rest_parts, count, clamped(p->frame, 0.0f, fmaxf((float)last_frame() - 1.0f, 0.0f)));
    }

    /* the model in the eye's space as the game places it (Player_UpdateArmModels) */
    base = chain(turned(1, 3.1415927f), moved(held_offsets[0], held_offsets[1], held_offsets[2]));

    /* the hand: the weapon's point 0, where its grip ends, in the rest's pose */
    pose_matrices(matrices, rest_parts, held, count);
    {
        const BoneAnchor *a = &held->bone_anchors[0];
        Matrix at = moved(a->offset[0], a->offset[1], a->offset[2]);

        at = chain(chain(at, a->bone < count ? matrices[a->bone] : unit()), base);
        memcpy(pivot, at.m[3], sizeof(pivot));
    }
    adjust = moved(-pivot[0], -pivot[1], -pivot[2]);
    adjust = chain(adjust, turned(2, p->roll * RADIANS));
    adjust = chain(adjust, turned(0, p->pitch * RADIANS));
    adjust = chain(adjust, turned(1, p->yaw * RADIANS));
    adjust = chain(adjust, moved(pivot[0] + p->x + (editing ? 0.0f : sway_x),
                                 pivot[1] + p->y + (editing ? 0.0f : sway_y) + (1.0f - eased(raised)) * LOWERED_BY,
                                 pivot[2] + p->z));
    model = chain(chain(base, adjust), undone(world_view));

    /* drawn by the game with those, then everything back */
    memcpy(kept_held, held->parts, count * sizeof(ModelPart));
    memcpy(kept_arm, arm->parts, arm->part_count * sizeof(ModelPart));
    memcpy(&kept_model[0], held->model_matrix, sizeof(Matrix));
    memcpy(&kept_model[1], arm->model_matrix, sizeof(Matrix));
    kept_rotation[0] = held->rotation, kept_rotation[1] = arm->rotation;
    for (i = 0; i < count; i++) {
        memcpy(held->parts[i].matrix, &matrices[i], sizeof(Matrix));
        memcpy(held->parts[i].scale, rest_parts[i].scale, sizeof(rest_parts[i].scale));
        if (i < arm->part_count) {
            memcpy(arm->parts[i].matrix, &matrices[i], sizeof(Matrix));
            memcpy(arm->parts[i].scale, rest_parts[i].scale, sizeof(rest_parts[i].scale));
        }
    }
    for (i = 0; i < LEFT_ARM_PARTS && LEFT_ARM + i < arm->part_count; i++) {
        ModelPart *part = &arm->parts[LEFT_ARM + i];
        int from = left_arm_of_motion() + i;

        if (one_handed(weapon) || from >= count) {
            memset(part->scale, 0, 3 * sizeof(part->scale[0])); /* (a part of no size is not drawn) */
        } else {
            memcpy(part->matrix, &matrices[from], sizeof(Matrix));
            memcpy(part->scale, rest_parts[from].scale, sizeof(rest_parts[from].scale));
        }
    }
    memcpy(held->model_matrix, &model, sizeof(Matrix));
    memcpy(arm->model_matrix, &model, sizeof(Matrix));
    memcpy(&held->rotation, &player->rotation, sizeof(held->rotation));
    memcpy(&arm->rotation, &player->rotation, sizeof(arm->rotation));
    player->item_action_step = 1;
    player->weapon = (u8)weapon;
    models_queued = 1;
    original_draw();
    player->item_action_step = step;
    player->weapon = held_weapon;
    held->rotation = kept_rotation[0], arm->rotation = kept_rotation[1];
    memcpy(held->model_matrix, &kept_model[0], sizeof(Matrix));
    memcpy(arm->model_matrix, &kept_model[1], sizeof(Matrix));
    memcpy(held->parts, kept_held, count * sizeof(ModelPart));
    memcpy(arm->parts, kept_arm, arm->part_count * sizeof(ModelPart));
}

/* ---- Start ------------------------------------------------------------------------------------------------------- */
static int missing;

static void *find(const char *name) {
    void *found = api->symbol(name);

    if (found == NULL) {
        api->log(self, "%s was not found", name);
        missing = 1;
    }
    return found;
}

int weapon_init(const HlApi *given, HlMod *mod) {
    void **names_at;

    api = given;
    self = mod;
    player = find("player_state");
    status = find("game_status");
    held = find("held_item_model");
    held_offsets = find("held_item_offsets");
    world_view = find("world_view_matrix");
    loaded_weapon = find("loaded_held_weapon");
    loaded_gauntlet = find("loaded_arm_gauntlet");
    names_at = find("weapon_name_defs");
    weapon_defs = find("weapon_defs");
    file_locked = find("File_IsLocked");
    vblank_count = find("port_vblank_count");
    motion_select = find("ModelMotion_Select");
    motion_step = find("ModelMotion_Step");
    load_arm_models = find("Player_LoadArmModels");
    wait_for_send = find("Packet_WaitForSend");
    cinematic_flying = find("port_cinematic_flying");
    if (missing) {
        return 0;
    }
    names = *names_at; /* (a pointer the game never changes) */
    if (!api->hook(mod, "Model_SetUpSkinned", (void *)set_up_skinned, (void **)&original_set_up) ||
        !api->hook(mod, "Player_LoadArmModels", (void *)load_models, (void **)&original_load) ||
        !api->hook(mod, "Player_DrawArm", (void *)draw_arm, (void **)&original_draw)) {
        api->log(mod, "the game's functions could not be hooked: the weapon shows only in attacks");
        return 0;
    }
    read_all_poses();
    api->on(mod, HL_EVENT_FRAME, on_frame, NULL);
    api->on(mod, HL_EVENT_SHUTDOWN, on_shutdown, NULL);
    return 1;
}

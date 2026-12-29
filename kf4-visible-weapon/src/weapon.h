/* Visible Weapon: what the game's side (weapon.c) and the menus' side (plugin.cpp) share */
#pragma once
#include "holyland_mod.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Where a weapon rests: a frame of its swing held still, moved (view units: x right, y down, z away) and turned about
   the hand (degrees). One for each model: weapons that share a model share it. */
typedef struct {
    float frame, x, y, z, pitch, yaw, roll;
} RestPose;

typedef enum {
    EDIT_LEFT, EDIT_RIGHT, EDIT_UP, EDIT_DOWN, EDIT_NEAR, EDIT_FAR,
    EDIT_PITCH_UP, EDIT_PITCH_DOWN, EDIT_YAW_LEFT, EDIT_YAW_RIGHT, EDIT_ROLL_LEFT, EDIT_ROLL_RIGHT,
    EDIT_FRAME_BACK, EDIT_FRAME_ON, EDIT_FAST, EDIT_FINE, EDIT_HELD_COUNT
} EditHeld;

typedef enum { EDIT_NEXT_WEAPON, EDIT_PREVIOUS_WEAPON, EDIT_RESET, EDIT_COPY, EDIT_PASTE, EDIT_PRESS_COUNT } EditPress;

typedef struct {
    int weapon, model, last_frame, changed, copied;
    char name[64];
    RestPose pose;
} EditView;

int weapon_init(const HlApi *api, HlMod *mod);

/* The adjusting page's (any thread) */
void weapon_edit_open(int open);
void weapon_edit_held(EditHeld what, int down);
void weapon_edit_press(EditPress what);
void weapon_edit_drag(float move_x, float move_y, float turn_x, float turn_y, float wheel);
void weapon_edit_view(EditView *out);

#ifdef __cplusplus
}
#endif

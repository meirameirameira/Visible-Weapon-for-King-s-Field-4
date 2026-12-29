// Visible Weapon: the adjusting page, and what Holyland calls. The page is a small panel over the (held) world; its
// keys and the mouse move the weapon through weapon.c, which changes and saves the pose on the game's thread.
#include <RmlUi/Core.h>
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "weapon.h"

extern "C" int weapon_in_play(void);

namespace {

const HlApi *api;
HlMod *self;
std::thread::id ui_thread;
Rml::ElementDocument *document;
bool failed, open_now;
std::string shown_text;

const char *const page = R"(<rml><head><link type="text/rcss" href="kf4.rcss"/><style>
body { background-color: transparent; }
#vw { position: absolute; left: 24dp; bottom: 24dp; width: 400dp; padding: 14dp 18dp; background-color: #0a0c10d8;
      border: 1dp #5a6474; font-size: 15dp; line-height: 21dp; color: #dde3ec; }
#vw .name { display: block; font-size: 23dp; line-height: 30dp; color: #a8c4e8; }
#vw .line { display: block; }
#vw .numbers { display: block; color: #a8c4e8; margin-bottom: 6dp; }
#vw .k { display: inline-block; width: 150dp; color: #a8c4e8; }
#vw.small .help { display: none; }
#vw .help { display: block; }
#vw .foot { display: block; color: #8790a0; margin-top: 6dp; }
</style></head><body><div id="vw"><div id="vw-now"></div><div class="help">
<div class="line"><span class="k">W A S D</span>move on the screen</div>
<div class="line"><span class="k">Q / E</span>nearer / farther</div>
<div class="line"><span class="k">Arrows</span>turn</div>
<div class="line"><span class="k">Z / X</span>roll</div>
<div class="line"><span class="k">1 / 2</span>change the arm's pose</div>
<div class="line"><span class="k">Shift / Ctrl</span>fast / fine</div>
<div class="line"><span class="k">Mouse</span>left moves, right turns</div>
<div class="line"><span class="k">Mouse wheel</span>distance</div>
<div class="line"><span class="k">N / B</span>next / previous weapon</div>
<div class="line"><span class="k">C / V</span>copy / paste the position</div>
<div class="line"><span class="k">Backspace</span>back to the default</div></div>
<div class="foot">H hides the help. Esc saves and closes.</div></div></body></rml>)";

SDL_Scancode adjust_key() {
    static const SDL_Scancode keys[] = {SDL_SCANCODE_F7, SDL_SCANCODE_F6, SDL_SCANCODE_F9, SDL_SCANCODE_F10,
                                        SDL_SCANCODE_INSERT};
    int choice = api->setting(self, "adjust_key");
    return keys[choice >= 0 && choice < int(SDL_arraysize(keys)) ? choice : 0];
}

bool load() {
    if (document == nullptr && !failed) {
        auto *context = static_cast<Rml::Context *>(api->ui_context());
        if (context == nullptr) {
            return false;
        }
        document = context->LoadDocumentFromMemory(page, "visible-weapon.rml");
        failed = document == nullptr;
        if (failed) {
            api->log(self, "the adjusting page did not load");
        }
    }
    return document != nullptr;
}

void set_open(bool open) {
    if (open == open_now || (open && (!load() || !api->ui_set_open(self, 1)))) {
        return;
    }
    open_now = open;
    weapon_edit_open(open);
    if (open) {
        shown_text.clear();
        document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    } else {
        document->Hide();
        api->ui_set_open(self, 0);
    }
}

void write_page() {
    EditView v;
    weapon_edit_view(&v);
    std::string text;
    if (v.weapon == 0) {
        text = "<span class=\"name\">Waiting...</span>";
    } else {
        std::string name;
        for (const char *c = v.name; *c != 0; c++) {
            name += *c == '<' ? "&lt;" : *c == '&' ? "&amp;" : std::string(1, *c);
        }
        char line[320];
        std::snprintf(line, sizeof(line),
                      "<span class=\"name\">%s</span><span class=\"line\">Model %d%s</span><span class=\"numbers\">"
                      "X %.1f   Y %.1f   Z %.1f<br/>Turn %.0f / %.0f / %.0f   Pose %.1f of %d</span>",
                      name.c_str(), v.model, v.changed ? " (adjusted)" : "", v.pose.x, v.pose.y, v.pose.z, v.pose.pitch,
                      v.pose.yaw, v.pose.roll, v.pose.frame, v.last_frame > 0 ? v.last_frame - 1 : 0);
        text = line;
    }
    if (text != shown_text) {
        shown_text = text;
        if (Rml::Element *now = document->GetElementById("vw-now")) {
            now->SetInnerRML(text);
        }
    }
}

bool held_key(SDL_Scancode key, bool down) {
    static const struct { SDL_Scancode key; EditHeld what; } keys[] = {
        {SDL_SCANCODE_A, EDIT_LEFT},           {SDL_SCANCODE_D, EDIT_RIGHT},         {SDL_SCANCODE_W, EDIT_UP},
        {SDL_SCANCODE_S, EDIT_DOWN},           {SDL_SCANCODE_Q, EDIT_NEAR},          {SDL_SCANCODE_E, EDIT_FAR},
        {SDL_SCANCODE_UP, EDIT_PITCH_UP},      {SDL_SCANCODE_DOWN, EDIT_PITCH_DOWN}, {SDL_SCANCODE_LEFT, EDIT_YAW_LEFT},
        {SDL_SCANCODE_RIGHT, EDIT_YAW_RIGHT},  {SDL_SCANCODE_Z, EDIT_ROLL_LEFT},     {SDL_SCANCODE_X, EDIT_ROLL_RIGHT},
        {SDL_SCANCODE_1, EDIT_FRAME_BACK},     {SDL_SCANCODE_2, EDIT_FRAME_ON},      {SDL_SCANCODE_LSHIFT, EDIT_FAST},
        {SDL_SCANCODE_RSHIFT, EDIT_FAST},      {SDL_SCANCODE_LCTRL, EDIT_FINE},      {SDL_SCANCODE_RCTRL, EDIT_FINE}};
    for (const auto &k : keys) {
        if (k.key == key) {
            weapon_edit_held(k.what, down);
            return true;
        }
    }
    return false;
}

void pressed_key(SDL_Scancode key) {
    if (key == SDL_SCANCODE_ESCAPE || key == adjust_key()) {
        set_open(false);
        return;
    }
    switch (key) {
    case SDL_SCANCODE_N: weapon_edit_press(EDIT_NEXT_WEAPON); break;
    case SDL_SCANCODE_B: weapon_edit_press(EDIT_PREVIOUS_WEAPON); break;
    case SDL_SCANCODE_C: weapon_edit_press(EDIT_COPY); break;
    case SDL_SCANCODE_V: weapon_edit_press(EDIT_PASTE); break;
    case SDL_SCANCODE_BACKSPACE: weapon_edit_press(EDIT_RESET); break;
    case SDL_SCANCODE_H:
        if (Rml::Element *box = document->GetElementById("vw")) {
            box->SetClass("small", !box->IsClassSet("small"));
        }
        break;
    default: break;
    }
}

int on_input(const SDL_Event &e) {
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
        if (!held_key(e.key.scancode, true) && !e.key.repeat) {
            pressed_key(e.key.scancode);
        }
        return 1;
    case SDL_EVENT_KEY_UP:
        held_key(e.key.scancode, false);
        return 1;
    case SDL_EVENT_MOUSE_MOTION:
        if (e.motion.state & SDL_BUTTON_LMASK) {
            weapon_edit_drag(e.motion.xrel * 0.08f, e.motion.yrel * 0.08f, 0, 0, 0);
        } else if (e.motion.state & SDL_BUTTON_RMASK) {
            weapon_edit_drag(0, 0, e.motion.xrel * 0.2f, -e.motion.yrel * 0.2f, 0);
        }
        return 1;
    case SDL_EVENT_MOUSE_WHEEL:
        weapon_edit_drag(0, 0, 0, 0, e.wheel.y * 2.0f);
        return 1;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) {
            set_open(false);
        }
        return 1;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        return 1;
    default:
        return 0;
    }
}

// KF4_VISIBLE_WEAPON_PAGE="D N D Escape" (testing): the page opened, and those keys pressed, 12 polls each
void test_page() {
    static const char *keys = std::getenv("KF4_VISIBLE_WEAPON_PAGE");
    static int polls;
    if (keys == nullptr || !weapon_in_play()) {
        return;
    }
    if (polls++ == 30) {
        set_open(true);
    }
    if (polls < 60 || (polls % 12 != 0 && polls % 12 != 8)) {
        return;
    }
    std::string name(keys, std::strcspn(keys, " "));
    if (name.empty()) {
        return;
    }
    SDL_Event e{};
    e.type = polls % 12 == 0 ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.scancode = SDL_GetScancodeFromName(name.c_str());
    e.key.down = polls % 12 == 0;
    SDL_PushEvent(&e);
    if (!e.key.down) {
        keys += name.size() + (keys[name.size()] == ' ');
    }
}

// The adjusting key, read from the keyboard's state: Holyland's keys for mods are only 16, and may all be taken
void on_poll(bool menu_open) {
    test_page();
    static bool was_down = true;
    const bool *keys = SDL_GetKeyboardState(nullptr);
    bool down = keys != nullptr && keys[adjust_key()];
    if (down && !was_down && !menu_open && !open_now && weapon_in_play()) {
        set_open(true);
    }
    was_down = down;
}

int on_event(HlMod *, HlEvent event, void *data, void *) {
    if (std::this_thread::get_id() != ui_thread) {
        return 0;
    }
    switch (event) {
    case HL_EVENT_UI_POLL:
        on_poll(static_cast<HlUiPoll *>(data)->menu_open != 0);
        return 0;
    case HL_EVENT_UI_INPUT:
        return open_now ? on_input(*static_cast<const SDL_Event *>(data)) : 0;
    case HL_EVENT_UI_BEFORE:
        if (open_now) {
            write_page();
        }
        return 0;
    default:
        return 0;
    }
}

} // namespace

extern "C" HL_EXPORT int hl_mod_init(const HlApi *given, HlMod *mod) {
    if (given->major != HL_API_MAJOR || given->size < sizeof(HlApi)) {
        return 0;
    }
    api = given;
    self = mod;
    ui_thread = std::this_thread::get_id();
    if (!weapon_init(given, mod)) {
        return 0;
    }
    for (HlEvent event : {HL_EVENT_UI_POLL, HL_EVENT_UI_INPUT, HL_EVENT_UI_BEFORE}) {
        api->on(mod, event, on_event, nullptr);
    }
    return HL_API_MAJOR;
}

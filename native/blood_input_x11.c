// Linux backend for X11: XTest to send, XInput 2 raw events to listen, XGrabKey for hotkeys.
//
// Wayland deliberately keeps programs from doing this, and X11 calls there would reach only some
// windows, so a Wayland session reports UNSUPPORTED rather than half-working.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <X11/XF86keysym.h>
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xinerama.h>
#include <X11/extensions/scrnsaver.h>
#include <X11/keysym.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "blood_input.h"

// ---- Keys -------------------------------------------------------------------------------------

static const struct { uint16_t code; KeySym sym; } key_table[] = {
    {0x0D, XK_Return}, {0x1B, XK_Escape}, {0x09, XK_Tab}, {0x20, XK_space}, {0x08, XK_BackSpace},
    {0x2E, XK_Delete}, {0x2D, XK_Insert}, {0x24, XK_Home}, {0x23, XK_End}, {0x21, XK_Page_Up},
    {0x22, XK_Page_Down}, {0x25, XK_Left}, {0x26, XK_Up}, {0x27, XK_Right}, {0x28, XK_Down},
    {0xA0, XK_Shift_L}, {0xA1, XK_Shift_R}, {0xA2, XK_Control_L}, {0xA3, XK_Control_R},
    {0xA4, XK_Alt_L}, {0xA5, XK_Alt_R}, {0xA5, XK_ISO_Level3_Shift}, {0x5B, XK_Super_L}, {0x5C, XK_Super_R},
    // These three mean either side, and are only ever sent.
    {0x10, XK_Shift_L}, {0x11, XK_Control_L}, {0x12, XK_Alt_L},
    {0x5D, XK_Menu}, {0x14, XK_Caps_Lock}, {0x90, XK_Num_Lock}, {0x91, XK_Scroll_Lock},
    {0x2C, XK_Print}, {0x13, XK_Pause},
    {0x60, XK_KP_Insert}, {0x61, XK_KP_End}, {0x62, XK_KP_Down}, {0x63, XK_KP_Next}, {0x64, XK_KP_Left},
    {0x65, XK_KP_Begin}, {0x66, XK_KP_Right}, {0x67, XK_KP_Home}, {0x68, XK_KP_Up}, {0x69, XK_KP_Prior},
    {0x6A, XK_KP_Multiply}, {0x6B, XK_KP_Add}, {0x6D, XK_KP_Subtract}, {0x6E, XK_KP_Delete},
    {0x6F, XK_KP_Divide}, {0x10D, XK_KP_Enter},
    {0xBA, XK_semicolon}, {0xBB, XK_equal}, {0xBC, XK_comma}, {0xBD, XK_minus}, {0xBE, XK_period},
    {0xBF, XK_slash}, {0xC0, XK_grave}, {0xDB, XK_bracketleft}, {0xDC, XK_backslash},
    {0xDD, XK_bracketright}, {0xDE, XK_apostrophe},
    {0xAD, XF86XK_AudioMute}, {0xAE, XF86XK_AudioLowerVolume}, {0xAF, XF86XK_AudioRaiseVolume},
    {0xB0, XF86XK_AudioNext}, {0xB1, XF86XK_AudioPrev}, {0xB2, XF86XK_AudioStop}, {0xB3, XF86XK_AudioPlay},
};
#define KEY_TABLE_LEN (sizeof key_table / sizeof *key_table)

static KeySym sym_from_code(uint32_t code) {
    if (code >= 'A' && code <= 'Z') return XK_a + (code - 'A');
    if (code >= '0' && code <= '9') return XK_0 + (code - '0');
    if (code >= 0x70 && code <= 0x87) return XK_F1 + (code - 0x70);
    for (size_t i = 0; i < KEY_TABLE_LEN; i++) {
        if (key_table[i].code == code) return key_table[i].sym;
    }
    return NoSymbol;
}

static uint32_t code_from_sym(KeySym sym) {
    if (sym >= XK_a && sym <= XK_z) return 'A' + (uint32_t)(sym - XK_a);
    if (sym >= XK_0 && sym <= XK_9) return '0' + (uint32_t)(sym - XK_0);
    if (sym >= XK_F1 && sym <= XK_F24) return 0x70 + (uint32_t)(sym - XK_F1);
    for (size_t i = 0; i < KEY_TABLE_LEN; i++) {
        if (key_table[i].sym == sym) return key_table[i].code;
    }
    return 0;
}

// ---- Connections ------------------------------------------------------------------------------

static _Thread_local bool x_failed; // set by note_error on the thread whose call failed

// Windows can vanish between two calls. Xlib's own handler would end the whole program for that.
static int note_error(Display *display, XErrorEvent *event) {
    (void)display;
    (void)event;
    x_failed = true;
    return 0;
}

static void watch_errors(void) { XSetErrorHandler(note_error); }

static Display *open_display(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    const char *wayland = getenv("WAYLAND_DISPLAY");
    if (wayland != NULL && *wayland != '\0') return NULL;
    pthread_once(&once, watch_errors);
    return XOpenDisplay(NULL);
}

static pthread_mutex_t send_lock = PTHREAD_MUTEX_INITIALIZER; // guards the sending connection
static Display *send_display;

// Keys no keyboard has, lent to characters the layout can't type.
#define SPARE_CAP 64
typedef struct Spare { KeyCode key; KeySym sym; } Spare;
static Spare spares[SPARE_CAP];
static int spare_count, spares_used;

static int wheel_rest_x, wheel_rest_y;

// Locks the sending connection. Every success must be followed by `sending_done`.
static int32_t sending(void) {
    pthread_mutex_lock(&send_lock);
    if (send_display == NULL) {
        int a, b, c, d;
        send_display = open_display();
        if (send_display != NULL && !XTestQueryExtension(send_display, &a, &b, &c, &d)) {
            XCloseDisplay(send_display);
            send_display = NULL;
        }
    }
    if (send_display != NULL) return BLOOD_INPUT_OK;
    pthread_mutex_unlock(&send_lock);
    return BLOOD_INPUT_UNSUPPORTED;
}

static int32_t sending_done(int32_t status) {
    XSync(send_display, False);
    pthread_mutex_unlock(&send_lock);
    return status;
}

// ---- Sending ----------------------------------------------------------------------------------

int32_t blood_input_key(uint32_t code, uint32_t down) {
    KeySym sym = sym_from_code(code);
    if (sym == NoSymbol) return BLOOD_INPUT_INVALID;
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    KeyCode key = XKeysymToKeycode(send_display, sym);
    if (key == 0 && code == 0xA5) key = XKeysymToKeycode(send_display, XK_ISO_Level3_Shift);
    // This keyboard layout may simply have no such key.
    if (key == 0) return sending_done(BLOOD_INPUT_INVALID);
    XTestFakeKeyEvent(send_display, key, down != 0, CurrentTime);
    return sending_done(BLOOD_INPUT_OK);
}

// Reads one character and moves `at` past it. Returns UINT32_MAX for invalid UTF-8.
static uint32_t next_char(const uint8_t *text, size_t len, size_t *at) {
    uint8_t first = text[(*at)++];
    if (first < 0x80) return first;
    int more = first >= 0xF0 && first <= 0xF4 ? 3 : first >= 0xE0 && first < 0xF0 ? 2 : first >= 0xC2 && first < 0xE0 ? 1 : 0;
    if (more == 0 || (size_t)more > len - *at) return UINT32_MAX;
    uint32_t value = first & (0x3Fu >> more);
    for (int i = 0; i < more; i++) {
        uint8_t byte = text[(*at)++];
        if ((byte & 0xC0) != 0x80) return UINT32_MAX;
        value = value << 6 | (byte & 0x3Fu);
    }
    static const uint32_t least[4] = {0, 0x80, 0x800, 0x10000};
    if (value < least[more] || value > 0x10FFFF || (value >= 0xD800 && value < 0xE000)) return UINT32_MAX;
    return value;
}

// Finds the keys no keyboard has. There are usually dozens.
static void find_spares(void) {
    int low, high, width;
    XDisplayKeycodes(send_display, &low, &high);
    KeySym *map = XGetKeyboardMapping(send_display, (KeyCode)low, high - low + 1, &width);
    spare_count = 0;
    for (int key = high; map != NULL && key >= low && spare_count < SPARE_CAP; key--) {
        bool empty = true;
        for (int i = 0; i < width; i++) empty = empty && map[(key - low) * width + i] == NoSymbol;
        if (empty) spares[spare_count++] = (Spare){(KeyCode)key, NoSymbol};
    }
    if (map != NULL) XFree(map);
}

static void press_and_release(KeyCode key) {
    XTestFakeKeyEvent(send_display, key, True, CurrentTime);
    XTestFakeKeyEvent(send_display, key, False, CurrentTime);
}

static void set_spare(Spare *spare, KeySym sym) {
    KeySym both[2] = {sym, sym};
    spare->sym = sym;
    XChangeKeyboardMapping(send_display, spare->key, 2, both, 1);
}

// Programs learn of changed keys separately from key presses, so give them time to catch up.
static void let_programs_catch_up(void) {
    XSync(send_display, False);
    usleep(60000);
}

static KeySym sym_for(uint32_t c) {
    if (c == '\n') return XK_Return;
    if (c == '\t') return XK_Tab;
    if (c < 0x20 || (c >= 0x7F && c < 0xA0)) return NoSymbol;
    return c <= 0xFF ? c : 0x01000000 | c;
}

// The layout's own key for a character, plain or with Shift. 0 if it has none.
static KeyCode own_key(KeySym sym, bool *shift) {
    KeyCode key = XKeysymToKeycode(send_display, sym);
    XkbStateRec state;
    XkbGetState(send_display, XkbUseCoreKbd, &state);
    for (unsigned level = 0; key != 0 && level < 2; level++) {
        if (XkbKeycodeToKeysym(send_display, key, state.group, (int)level) != sym) continue;
        KeySym lower, upper;
        XConvertCase(sym, &lower, &upper);
        *shift = level == 1;
        if ((state.mods & LockMask) != 0 && lower != upper) *shift = !*shift;
        return key;
    }
    return 0;
}

static KeyCode lent_key(KeySym sym) {
    for (int i = 0; i < spares_used; i++) {
        if (spares[i].sym == sym) return spares[i].key;
    }
    return 0;
}

static void return_keys(void) {
    if (spares_used == 0) return;
    let_programs_catch_up();
    for (int i = 0; i < spares_used; i++) set_spare(&spares[i], NoSymbol);
    XSync(send_display, False);
    spares_used = 0;
}

// Lends spare keys to the characters from `at` on that the layout lacks. Stops when none are left,
// and returns where, so a text with very many is typed in parts.
static size_t lend_keys(const uint8_t *text, size_t len, size_t at) {
    bool shift;
    find_spares();
    while (at < len) {
        size_t before = at;
        KeySym sym = sym_for(next_char(text, len, &at));
        if (sym == NoSymbol || own_key(sym, &shift) != 0 || lent_key(sym) != 0) continue;
        if (spares_used == spare_count) {
            at = before;
            break;
        }
        set_spare(&spares[spares_used++], sym);
    }
    if (spares_used > 0) let_programs_catch_up();
    return at;
}

static int32_t type_char(uint32_t c) {
    KeySym sym = sym_for(c);
    if (sym == NoSymbol) return BLOOD_INPUT_INVALID;
    bool shift = false;
    KeyCode key = lent_key(sym);
    if (key == 0) key = own_key(sym, &shift);
    if (key == 0) return BLOOD_INPUT_BLOCKED;
    KeyCode shift_key = XKeysymToKeycode(send_display, XK_Shift_L);
    if (shift) XTestFakeKeyEvent(send_display, shift_key, True, CurrentTime);
    press_and_release(key);
    if (shift) XTestFakeKeyEvent(send_display, shift_key, False, CurrentTime);
    return BLOOD_INPUT_OK;
}

int32_t blood_input_text(const uint8_t *text, size_t len) {
    if (len == 0) return BLOOD_INPUT_OK;
    if (text == NULL || len > 1u << 20) return BLOOD_INPUT_INVALID;
    for (size_t at = 0; at < len;) {
        if (next_char(text, len, &at) == UINT32_MAX) return BLOOD_INPUT_INVALID;
    }
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    for (size_t at = 0; at < len && status == BLOOD_INPUT_OK;) {
        size_t end = lend_keys(text, len, at);
        if (end == at) status = BLOOD_INPUT_BLOCKED; // this keyboard has no spare keys at all
        while (at < end && status == BLOOD_INPUT_OK) {
            uint32_t c = next_char(text, len, &at);
            if (c == '\r') {
                if (at < len && text[at] == '\n') continue;
                c = '\n';
            }
            status = type_char(c);
        }
        return_keys();
    }
    return sending_done(status);
}

int32_t blood_input_screen(BloodInputRect *out) {
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    int screen = DefaultScreen(send_display);
    out->x = out->y = 0;
    out->width = DisplayWidth(send_display, screen);
    out->height = DisplayHeight(send_display, screen);
    return sending_done(BLOOD_INPUT_OK);
}

static void pointer_at(Display *display, int *x, int *y) {
    Window root, child;
    int inner_x, inner_y;
    unsigned mask;
    *x = *y = 0;
    XQueryPointer(display, DefaultRootWindow(display), &root, &child, x, y, &inner_x, &inner_y, &mask);
}

static int clamp(int64_t value, int size) {
    return value < 0 ? 0 : value > size - 1 ? size - 1 : (int)value;
}

static void move_pointer(int64_t x, int64_t y) {
    int screen = DefaultScreen(send_display);
    XTestFakeMotionEvent(send_display, screen, clamp(x, DisplayWidth(send_display, screen)),
        clamp(y, DisplayHeight(send_display, screen)), CurrentTime);
}

int32_t blood_input_mouse_move_to(int32_t x, int32_t y) {
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    move_pointer(x, y);
    return sending_done(BLOOD_INPUT_OK);
}

int32_t blood_input_mouse_move_by(int32_t dx, int32_t dy) {
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    int x, y;
    pointer_at(send_display, &x, &y);
    move_pointer((int64_t)x + dx, (int64_t)y + dy);
    return sending_done(BLOOD_INPUT_OK);
}

int32_t blood_input_mouse_button(uint32_t button, uint32_t down) {
    static const unsigned buttons[5] = {1, 3, 2, 8, 9};
    if (button < 1 || button > 5) return BLOOD_INPUT_INVALID;
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    XTestFakeButtonEvent(send_display, buttons[button - 1], down != 0, CurrentTime);
    return sending_done(BLOOD_INPUT_OK);
}

// X11 wheels only turn in whole notches, so smaller amounts add up until they make one.
static void turn_wheel(int32_t delta, int *rest, unsigned forward, unsigned back) {
    *rest += delta;
    while (*rest >= 120 || *rest <= -120) {
        unsigned button = *rest > 0 ? forward : back;
        XTestFakeButtonEvent(send_display, button, True, CurrentTime);
        XTestFakeButtonEvent(send_display, button, False, CurrentTime);
        *rest += *rest > 0 ? -120 : 120;
    }
}

int32_t blood_input_mouse_scroll(int32_t delta_x, int32_t delta_y) {
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    turn_wheel(delta_y, &wheel_rest_y, 4, 5);
    turn_wheel(delta_x, &wheel_rest_x, 7, 6);
    return sending_done(BLOOD_INPUT_OK);
}

int32_t blood_input_mouse_position(BloodInputRect *out) {
    memset(out, 0, sizeof *out);
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    pointer_at(send_display, &out->x, &out->y);
    return sending_done(BLOOD_INPUT_OK);
}

int32_t blood_input_key_is_down(uint32_t code) {
    if (sym_from_code(code) == NoSymbol) return BLOOD_INPUT_INVALID;
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    char keys[32];
    XQueryKeymap(send_display, keys);
    // Shift, Control and Alt without a side mean either one.
    uint32_t other = code == 0x10 ? 0xA1 : code == 0x11 ? 0xA3 : code == 0x12 ? 0xA5 : code;
    int32_t down = 0;
    for (int i = 0; i < 2; i++) {
        KeyCode key = XKeysymToKeycode(send_display, sym_from_code(i == 0 ? code : other));
        if (key != 0 && (keys[key / 8] & (1 << (key % 8))) != 0) down = 1;
    }
    return sending_done(down);
}

// ---- Threads ----------------------------------------------------------------------------------

typedef struct Watcher {
    pthread_mutex_t life;     // held while starting or stopping
    pthread_t thread;
    bool started;
    int wake[2];              // a pipe carrying WAKE_STOP or WAKE_LOOK to the thread
    pthread_mutex_t lock;     // guards `running` and the queue
    pthread_cond_t ready;
    bool running;
} Watcher;

static Watcher listener = {PTHREAD_MUTEX_INITIALIZER, 0, false, {-1, -1}, PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false};
static Watcher hotkeys = {PTHREAD_MUTEX_INITIALIZER, 0, false, {-1, -1}, PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false};

static struct timespec deadline_after(uint32_t timeout_ms) {
    struct timespec at;
    clock_gettime(CLOCK_MONOTONIC, &at);
    at.tv_sec += timeout_ms / 1000;
    at.tv_nsec += (long)(timeout_ms % 1000) * 1000000;
    if (at.tv_nsec >= 1000000000) {
        at.tv_sec++;
        at.tv_nsec -= 1000000000;
    }
    return at;
}

// Waits for `ready`. False once the deadline passes; UINT32_MAX waits forever.
static bool wait_ready(Watcher *watcher, uint32_t timeout_ms, const struct timespec *deadline) {
    if (timeout_ms == UINT32_MAX) {
        pthread_cond_wait(&watcher->ready, &watcher->lock);
        return true;
    }
    return pthread_cond_clockwait(&watcher->ready, &watcher->lock, CLOCK_MONOTONIC, deadline) != ETIMEDOUT;
}

static void set_running(Watcher *watcher, bool on) {
    pthread_mutex_lock(&watcher->lock);
    watcher->running = on;
    pthread_cond_broadcast(&watcher->ready);
    pthread_mutex_unlock(&watcher->lock);
}

// Call with `life` held.
static int32_t start_watcher(Watcher *watcher, void *(*run)(void *), Display *display) {
    if (pipe(watcher->wake) != 0) return errno;
    set_running(watcher, true);
    int error = pthread_create(&watcher->thread, NULL, run, display);
    if (error != 0) {
        set_running(watcher, false);
        close(watcher->wake[0]);
        close(watcher->wake[1]);
        return error;
    }
    watcher->started = true;
    return BLOOD_INPUT_OK;
}

#define WAKE_STOP 0
#define WAKE_LOOK 1

static void wake_watcher(Watcher *watcher, char why) {
    while (write(watcher->wake[1], &why, 1) < 0 && errno == EINTR) {
    }
}

// Call with `life` held.
static int32_t stop_watcher(Watcher *watcher) {
    if (!watcher->started) return BLOOD_INPUT_NOT_RUNNING;
    wake_watcher(watcher, WAKE_STOP);
    pthread_join(watcher->thread, NULL);
    close(watcher->wake[0]);
    close(watcher->wake[1]);
    watcher->started = false;
    set_running(watcher, false);
    return BLOOD_INPUT_OK;
}

// Waits until there may be X events to handle. False when it's time to stop.
static bool wait_for_x(Watcher *watcher, Display *display) {
    struct pollfd files[2] = {{ConnectionNumber(display), POLLIN, 0}, {watcher->wake[0], POLLIN, 0}};
    while (poll(files, 2, -1) < 0) {
        if (errno != EINTR) return false;
    }
    if ((files[0].revents & (POLLERR | POLLHUP)) != 0) return false;
    char byte = 0;
    return files[1].revents == 0 || (read(watcher->wake[0], &byte, 1) == 1 && byte == WAKE_LOOK);
}

// ---- Listening --------------------------------------------------------------------------------

#define EVENT_CAP 4096u

static BloodInputEvent events[EVENT_CAP]; // guarded by listener.lock
static uint32_t event_head, event_count;
static uint64_t event_dropped;
static int xi_opcode;                     // the three below are set before the thread starts
static int xtest_keyboard, xtest_pointer;

static void push_event(const BloodInputEvent *event) {
    pthread_mutex_lock(&listener.lock);
    BloodInputEvent *tail = event_count > 0 ? &events[(event_head + event_count - 1) % EVENT_CAP] : NULL;
    if (event->kind == BLOOD_INPUT_MOVE && event_count > EVENT_CAP / 2
        && tail->kind == BLOOD_INPUT_MOVE && tail->flags == event->flags) {
        // A slow reader loses intermediate positions first, never keys or clicks.
        *tail = *event;
    } else if (event_count == EVENT_CAP) {
        event_dropped++;
    } else {
        events[(event_head + event_count++) % EVENT_CAP] = *event;
        pthread_cond_signal(&listener.ready);
    }
    pthread_mutex_unlock(&listener.lock);
}

// What a key press types, or 0. Shortcuts type nothing.
static uint32_t typed_character(Display *display, int key) {
    XkbStateRec state;
    XkbGetState(display, XkbUseCoreKbd, &state);
    if ((state.mods & (ControlMask | Mod1Mask | Mod4Mask)) != 0) return 0;
    XKeyEvent press = {.type = KeyPress, .display = display, .keycode = (unsigned)key};
    press.state = XkbBuildCoreState(state.mods, state.group);
    char buffer[16];
    KeySym sym = NoSymbol;
    XLookupString(&press, buffer, sizeof buffer, &sym, NULL);
    if ((sym >= 0x20 && sym < 0x7F) || (sym >= 0xA0 && sym <= 0xFF)) return (uint32_t)sym;
    if (sym >= 0x01000100 && sym <= 0x0110FFFF) return (uint32_t)(sym - 0x01000000);
    if (sym >= XK_KP_0 && sym <= XK_KP_9) return '0' + (uint32_t)(sym - XK_KP_0);
    return sym == XK_EuroSign ? 0x20AC : 0;
}

static void handle_raw(Display *display, int type, const XIRawEvent *raw, bool *held) {
    BloodInputEvent event = {0};
    event.time_ms = (uint32_t)raw->time;
    if (raw->sourceid == xtest_keyboard || raw->sourceid == xtest_pointer) event.flags = BLOOD_INPUT_FLAG_INJECTED;
    if (type == XI_RawKeyPress || type == XI_RawKeyRelease) {
        if (raw->detail < 0 || raw->detail > 255) return;
        bool down = type == XI_RawKeyPress;
        event.kind = down ? BLOOD_INPUT_KEY_DOWN : BLOOD_INPUT_KEY_UP;
        event.code = code_from_sym(XkbKeycodeToKeysym(display, (KeyCode)raw->detail, 0, 0));
        if (down) event.character = typed_character(display, raw->detail);
        if (event.code == 0 && event.character == 0) return; // a key with no name here
        if (down && held[raw->detail]) event.flags |= BLOOD_INPUT_FLAG_REPEAT;
        held[raw->detail] = down;
        push_event(&event);
        return;
    }
    pointer_at(display, &event.x, &event.y);
    if (type == XI_RawMotion) {
        event.kind = BLOOD_INPUT_MOVE;
    } else if (raw->detail >= 4 && raw->detail <= 7) {
        if (type == XI_RawButtonRelease) return;
        event.kind = raw->detail <= 5 ? BLOOD_INPUT_WHEEL : BLOOD_INPUT_HWHEEL;
        event.delta = raw->detail == 4 || raw->detail == 7 ? 120 : -120;
    } else {
        event.code = raw->detail == 1 ? 1 : raw->detail == 3 ? 2 : raw->detail == 2 ? 3 : raw->detail == 8 ? 4 : raw->detail == 9 ? 5 : 0;
        if (event.code == 0) return;
        event.kind = type == XI_RawButtonPress ? BLOOD_INPUT_BUTTON_DOWN : BLOOD_INPUT_BUTTON_UP;
    }
    push_event(&event);
}

static void *listen_main(void *param) {
    Display *display = param;
    bool held[256] = {false};
    do {
        while (XPending(display) > 0) {
            XEvent event;
            XNextEvent(display, &event);
            if (event.type == MappingNotify) {
                XRefreshKeyboardMapping(&event.xmapping);
            } else if (event.xcookie.type == GenericEvent && event.xcookie.extension == xi_opcode
                && XGetEventData(display, &event.xcookie)) {
                handle_raw(display, event.xcookie.evtype, event.xcookie.data, held);
                XFreeEventData(display, &event.xcookie);
            }
        }
    } while (wait_for_x(&listener, display));
    XCloseDisplay(display);
    set_running(&listener, false);
    return NULL;
}

static int32_t select_raw(Display *display, uint32_t watch) {
    int event_base, error_base, major = 2, minor = 1;
    if (!XQueryExtension(display, "XInputExtension", &xi_opcode, &event_base, &error_base)
        || XIQueryVersion(display, &major, &minor) != Success) return BLOOD_INPUT_UNSUPPORTED;
    // Programs' input arrives from these two devices, which is how `injected` is known.
    int count;
    XIDeviceInfo *devices = XIQueryDevice(display, XIAllDevices, &count);
    xtest_keyboard = xtest_pointer = -1;
    for (int i = 0; devices != NULL && i < count; i++) {
        if (strstr(devices[i].name, "XTEST") == NULL) continue;
        if (devices[i].use == XISlaveKeyboard) xtest_keyboard = devices[i].deviceid;
        if (devices[i].use == XISlavePointer) xtest_pointer = devices[i].deviceid;
    }
    if (devices != NULL) XIFreeDeviceInfo(devices);
    unsigned char bits[XIMaskLen(XI_LASTEVENT)] = {0};
    XIEventMask mask = {XIAllMasterDevices, sizeof bits, bits};
    if (watch & BLOOD_INPUT_WATCH_KEYBOARD) {
        XISetMask(bits, XI_RawKeyPress);
        XISetMask(bits, XI_RawKeyRelease);
    }
    if (watch & BLOOD_INPUT_WATCH_MOUSE) {
        XISetMask(bits, XI_RawMotion);
        XISetMask(bits, XI_RawButtonPress);
        XISetMask(bits, XI_RawButtonRelease);
    }
    XISelectEvents(display, DefaultRootWindow(display), &mask, 1);
    XSync(display, False);
    return BLOOD_INPUT_OK;
}

int32_t blood_input_listen_start(uint32_t watch) {
    if (watch == 0 || watch > (BLOOD_INPUT_WATCH_KEYBOARD | BLOOD_INPUT_WATCH_MOUSE)) return BLOOD_INPUT_INVALID;
    pthread_mutex_lock(&listener.life);
    int32_t status = BLOOD_INPUT_ALREADY_RUNNING;
    if (!listener.started) {
        Display *display = open_display();
        status = display == NULL ? BLOOD_INPUT_UNSUPPORTED : select_raw(display, watch);
        if (status == BLOOD_INPUT_OK) {
            pthread_mutex_lock(&listener.lock);
            event_head = event_count = 0;
            event_dropped = 0;
            pthread_mutex_unlock(&listener.lock);
            status = start_watcher(&listener, listen_main, display);
        }
        if (status != BLOOD_INPUT_OK && display != NULL) XCloseDisplay(display);
    }
    pthread_mutex_unlock(&listener.life);
    return status;
}

int32_t blood_input_listen_next(BloodInputEvent *out, uint32_t timeout_ms) {
    struct timespec deadline = deadline_after(timeout_ms);
    int32_t status = BLOOD_INPUT_OK;
    memset(out, 0, sizeof *out);
    pthread_mutex_lock(&listener.lock);
    while (listener.running && event_count == 0) {
        if (!wait_ready(&listener, timeout_ms, &deadline)) break;
    }
    if (event_count > 0) {
        *out = events[event_head];
        event_head = (event_head + 1) % EVENT_CAP;
        event_count--;
    } else {
        status = listener.running ? BLOOD_INPUT_TIMEOUT : BLOOD_INPUT_NOT_RUNNING;
    }
    pthread_mutex_unlock(&listener.lock);
    return status;
}

int32_t blood_input_listen_stop(void) {
    pthread_mutex_lock(&listener.life);
    int32_t status = stop_watcher(&listener);
    // Don't leave what the user typed sitting in memory.
    pthread_mutex_lock(&listener.lock);
    explicit_bzero(events, sizeof events);
    event_head = event_count = 0;
    pthread_mutex_unlock(&listener.lock);
    pthread_mutex_unlock(&listener.life);
    return status;
}

uint64_t blood_input_listen_dropped(void) {
    pthread_mutex_lock(&listener.lock);
    uint64_t dropped = event_dropped;
    pthread_mutex_unlock(&listener.lock);
    return dropped;
}

// ---- Hotkeys ----------------------------------------------------------------------------------

#define HOTKEY_CAP 256u

typedef struct Grab { uint32_t id; unsigned modifiers; KeyCode key; bool held; } Grab;

static Display *hotkey_display;           // used only with hotkey_x held
static pthread_mutex_t hotkey_x = PTHREAD_MUTEX_INITIALIZER;
static Grab grabs[HOTKEY_CAP];            // guarded by hotkey_x
static uint32_t grab_count;
static uint32_t fired[HOTKEY_CAP];        // guarded by hotkeys.lock
static uint32_t fired_head, fired_count;

// X matches modifiers exactly, so claim the key with every mix of Caps Lock and Num Lock too.
static bool grab(const Grab *item, bool on) {
    static const unsigned locks[4] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
    Window root = DefaultRootWindow(hotkey_display);
    XSync(hotkey_display, False);
    x_failed = false;
    for (int i = 0; i < 4; i++) {
        if (on) XGrabKey(hotkey_display, item->key, item->modifiers | locks[i], root, False, GrabModeAsync, GrabModeAsync);
        else XUngrabKey(hotkey_display, item->key, item->modifiers | locks[i], root);
    }
    XSync(hotkey_display, False);
    return !x_failed;
}

static void *hotkey_main(void *param) {
    Display *display = param;
    do {
        pthread_mutex_lock(&hotkey_x);
        while (XPending(display) > 0) {
            XEvent event;
            XNextEvent(display, &event);
            if (event.type == MappingNotify) XRefreshKeyboardMapping(&event.xmapping);
            if (event.type != KeyPress && event.type != KeyRelease) continue;
            unsigned modifiers = event.xkey.state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
            for (uint32_t i = 0; i < grab_count; i++) {
                if (grabs[i].key != event.xkey.keycode) continue;
                if (event.type == KeyRelease) {
                    grabs[i].held = false; // the modifiers may already be up
                } else if (grabs[i].modifiers == modifiers && !grabs[i].held) {
                    grabs[i].held = true;
                    pthread_mutex_lock(&hotkeys.lock);
                    if (fired_count < HOTKEY_CAP) fired[(fired_head + fired_count++) % HOTKEY_CAP] = grabs[i].id;
                    pthread_cond_signal(&hotkeys.ready);
                    pthread_mutex_unlock(&hotkeys.lock);
                }
            }
        }
        pthread_mutex_unlock(&hotkey_x);
    } while (wait_for_x(&hotkeys, display));
    set_running(&hotkeys, false);
    return NULL;
}

int32_t blood_input_hotkey_add(uint32_t id, uint32_t modifiers, uint32_t code) {
    KeySym sym = sym_from_code(code);
    if (id == 0 || id > 0xBFFF || modifiers > 15 || code > 0xFF || sym == NoSymbol) return BLOOD_INPUT_INVALID;
    pthread_mutex_lock(&hotkeys.life);
    int32_t status = BLOOD_INPUT_OK;
    if (!hotkeys.started) {
        hotkey_display = open_display();
        if (hotkey_display == NULL) {
            status = BLOOD_INPUT_UNSUPPORTED;
        } else {
            // Holding a key then sends repeated presses without releases between them.
            XkbSetDetectableAutoRepeat(hotkey_display, True, NULL);
            grab_count = fired_head = fired_count = 0;
            status = start_watcher(&hotkeys, hotkey_main, hotkey_display);
            if (status != BLOOD_INPUT_OK) XCloseDisplay(hotkey_display);
        }
    }
    if (status == BLOOD_INPUT_OK) {
        pthread_mutex_lock(&hotkey_x);
        Grab item = {id, 0, XKeysymToKeycode(hotkey_display, sym), false};
        if (modifiers & 1) item.modifiers |= Mod1Mask;
        if (modifiers & 2) item.modifiers |= ControlMask;
        if (modifiers & 4) item.modifiers |= ShiftMask;
        if (modifiers & 8) item.modifiers |= Mod4Mask;
        if (item.key == 0) status = BLOOD_INPUT_INVALID;
        else if (grab_count == HOTKEY_CAP) status = BLOOD_INPUT_NO_MEMORY;
        // X lets one program grab the same keys twice, so check that here.
        for (uint32_t i = 0; i < grab_count; i++) {
            if (grabs[i].key == item.key && grabs[i].modifiers == item.modifiers) status = BLOOD_INPUT_HOTKEY_TAKEN;
        }
        if (status == BLOOD_INPUT_OK) {
            if (grab(&item, true)) {
                grabs[grab_count++] = item;
            } else {
                grab(&item, false);
                status = BLOOD_INPUT_HOTKEY_TAKEN;
            }
        }
        pthread_mutex_unlock(&hotkey_x);
        // `grab` may have read a key press meant for the thread, which polling alone won't notice.
        wake_watcher(&hotkeys, WAKE_LOOK);
    }
    pthread_mutex_unlock(&hotkeys.life);
    return status;
}

int32_t blood_input_hotkey_remove(uint32_t id) {
    pthread_mutex_lock(&hotkeys.life);
    int32_t status = hotkeys.started ? BLOOD_INPUT_INVALID : BLOOD_INPUT_NOT_RUNNING;
    if (hotkeys.started) {
        pthread_mutex_lock(&hotkey_x);
        for (uint32_t i = 0; i < grab_count; i++) {
            if (grabs[i].id != id) continue;
            grab(&grabs[i], false);
            grabs[i] = grabs[--grab_count];
            status = BLOOD_INPUT_OK;
            break;
        }
        pthread_mutex_unlock(&hotkey_x);
        wake_watcher(&hotkeys, WAKE_LOOK);
    }
    pthread_mutex_unlock(&hotkeys.life);
    return status;
}

int32_t blood_input_hotkey_next(uint32_t *id, uint32_t timeout_ms) {
    struct timespec deadline = deadline_after(timeout_ms);
    int32_t status = BLOOD_INPUT_OK;
    *id = 0;
    pthread_mutex_lock(&hotkeys.lock);
    while (hotkeys.running && fired_count == 0) {
        if (!wait_ready(&hotkeys, timeout_ms, &deadline)) break;
    }
    if (fired_count > 0) {
        *id = fired[fired_head];
        fired_head = (fired_head + 1) % HOTKEY_CAP;
        fired_count--;
    } else {
        status = hotkeys.running ? BLOOD_INPUT_TIMEOUT : BLOOD_INPUT_NOT_RUNNING;
    }
    pthread_mutex_unlock(&hotkeys.lock);
    return status;
}

int32_t blood_input_hotkey_stop(void) {
    pthread_mutex_lock(&hotkeys.life);
    int32_t status = stop_watcher(&hotkeys);
    if (status == BLOOD_INPUT_OK) {
        XCloseDisplay(hotkey_display); // X drops this connection's hotkeys
        hotkey_display = NULL;
        pthread_mutex_lock(&hotkeys.lock);
        fired_head = fired_count = 0;
        pthread_mutex_unlock(&hotkeys.lock);
    }
    pthread_mutex_unlock(&hotkeys.life);
    return status;
}

// ---- Remapping --------------------------------------------------------------------------------

// X11 has no safe way to change one key for every program and undo it if this one crashes.
int32_t blood_input_remap_set(uint32_t from, uint32_t to) { (void)from; (void)to; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_remap_remove(uint32_t from) { (void)from; return BLOOD_INPUT_UNSUPPORTED; }
int32_t blood_input_remap_stop(void) { return BLOOD_INPUT_UNSUPPORTED; }

// ---- Clipboard --------------------------------------------------------------------------------

// X11 has no clipboard of its own: the program that copied answers each paste. This thread does
// that, so text written here is gone once the program ends unless a clipboard manager kept it.
static Watcher clipboard = {PTHREAD_MUTEX_INITIALIZER, 0, false, {-1, -1}, PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false};
static Display *clip_display;             // used only with clip_x held
static pthread_mutex_t clip_x = PTHREAD_MUTEX_INITIALIZER;
static Window clip_window;                // set before the thread starts
static uint8_t *clip_text;                // guarded by clipboard.lock
static size_t clip_len;

static void answer_paste(Display *display, const XSelectionRequestEvent *request) {
    Atom utf8 = XInternAtom(display, "UTF8_STRING", False);
    Atom plain = XInternAtom(display, "text/plain;charset=utf-8", False);
    Atom targets = XInternAtom(display, "TARGETS", False);
    Atom property = request->property != None ? request->property : request->target;
    XEvent reply = {0};
    reply.xselection.type = SelectionNotify;
    reply.xselection.requestor = request->requestor;
    reply.xselection.selection = request->selection;
    reply.xselection.target = request->target;
    reply.xselection.time = request->time;
    if (request->target == targets) {
        Atom offered[3] = {targets, utf8, plain};
        XChangeProperty(display, request->requestor, property, XA_ATOM, 32, PropModeReplace, (unsigned char *)offered, 3);
        reply.xselection.property = property;
    } else if (request->target == utf8 || request->target == plain) {
        pthread_mutex_lock(&clipboard.lock);
        const unsigned char *text = clip_text != NULL ? clip_text : (const unsigned char *)"";
        XChangeProperty(display, request->requestor, property, request->target, 8, PropModeReplace, text, (int)clip_len);
        pthread_mutex_unlock(&clipboard.lock);
        reply.xselection.property = property;
    }
    XSendEvent(display, request->requestor, False, 0, &reply);
    XFlush(display);
}

static void *clipboard_main(void *param) {
    Display *display = param;
    do {
        pthread_mutex_lock(&clip_x);
        while (XPending(display) > 0) {
            XEvent event;
            XNextEvent(display, &event);
            if (event.type == SelectionRequest) answer_paste(display, &event.xselectionrequest);
        }
        pthread_mutex_unlock(&clip_x);
    } while (wait_for_x(&clipboard, display));
    XCloseDisplay(display);
    set_running(&clipboard, false);
    return NULL;
}

int32_t blood_input_clipboard_write(const uint8_t *text, size_t len) {
    if (len > 1u << 20 || (len > 0 && memchr(text, 0, len) != NULL)) return BLOOD_INPUT_INVALID;
    uint8_t *copy = malloc(len + 1);
    if (copy == NULL) return BLOOD_INPUT_NO_MEMORY;
    if (len > 0) memcpy(copy, text, len);
    pthread_mutex_lock(&clipboard.life);
    int32_t status = BLOOD_INPUT_OK;
    if (!clipboard.started) {
        Display *display = open_display();
        if (display == NULL) {
            status = BLOOD_INPUT_UNSUPPORTED;
        } else {
            clip_window = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, 1, 1, 0, 0, 0);
            XSync(display, False);
            clip_display = display;
            status = start_watcher(&clipboard, clipboard_main, display);
            if (status != BLOOD_INPUT_OK) XCloseDisplay(display);
        }
    }
    if (status == BLOOD_INPUT_OK) {
        pthread_mutex_lock(&clipboard.lock);
        uint8_t *old = clip_text;
        clip_text = copy;
        clip_len = len;
        copy = old;
        pthread_mutex_unlock(&clipboard.lock);
        // X asks the connection that claims the clipboard, so it must be the thread's.
        pthread_mutex_lock(&clip_x);
        Atom selection = XInternAtom(clip_display, "CLIPBOARD", False);
        XSetSelectionOwner(clip_display, selection, clip_window, CurrentTime);
        if (XGetSelectionOwner(clip_display, selection) != clip_window) status = BLOOD_INPUT_BLOCKED;
        pthread_mutex_unlock(&clip_x);
        wake_watcher(&clipboard, WAKE_LOOK); // these calls may have read a request meant for it
    }
    pthread_mutex_unlock(&clipboard.life);
    free(copy);
    return status;
}

// Waits up to a second for one kind of event on a private connection.
static bool wait_x_event(Display *display, int type, XEvent *event) {
    struct timespec end = deadline_after(1000), now;
    for (;;) {
        if (XCheckTypedEvent(display, type, event)) return true;
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (now.tv_sec > end.tv_sec || (now.tv_sec == end.tv_sec && now.tv_nsec >= end.tv_nsec)) return false;
        struct pollfd file = {ConnectionNumber(display), POLLIN, 0};
        poll(&file, 1, 20);
    }
}

// Appends a property's bytes to `text` and deletes it. Returns how many were added, or -1.
static long take_property(Display *display, Window window, Atom property, Atom *type, uint8_t **text, size_t *len) {
    int format;
    unsigned long count, left;
    unsigned char *data = NULL;
    if (XGetWindowProperty(display, window, property, 0, 1L << 28, True, AnyPropertyType, type, &format, &count, &left, &data) != Success) return -1;
    long added = format == 8 ? (long)count : 0;
    if (added > 0) {
        uint8_t *grown = realloc(*text, *len + count);
        if (grown == NULL) {
            added = -1;
        } else {
            memcpy(grown + *len, data, count);
            *text = grown;
            *len += count;
        }
    }
    if (data != NULL) XFree(data);
    return added;
}

int32_t blood_input_clipboard_read(uint8_t *out, size_t cap, uint64_t *len) {
    *len = 0;
    Display *display = open_display();
    if (display == NULL) return BLOOD_INPUT_UNSUPPORTED;
    Window window = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, 1, 1, 0, 0, 0);
    XSelectInput(display, window, PropertyChangeMask);
    Atom property = XInternAtom(display, "BLOOD_INPUT", False);
    XConvertSelection(display, XInternAtom(display, "CLIPBOARD", False), XInternAtom(display, "UTF8_STRING", False), property, window, CurrentTime);
    XEvent event;
    uint8_t *text = NULL;
    size_t total = 0;
    int32_t status = BLOOD_INPUT_NOTHING;
    if (wait_x_event(display, SelectionNotify, &event) && event.xselection.property != None) {
        Atom type = None;
        XSync(display, True); // forget the notice that the property was just set
        long added = take_property(display, window, property, &type, &text, &total);
        status = added >= 0 ? BLOOD_INPUT_OK : BLOOD_INPUT_NO_MEMORY;
        // Long text comes in pieces: deleting the property asks for the next, and an empty one ends it.
        if (type == XInternAtom(display, "INCR", False)) {
            for (bool more = true; more && status == BLOOD_INPUT_OK;) {
                if (!wait_x_event(display, PropertyNotify, &event)) {
                    status = BLOOD_INPUT_BLOCKED;
                } else if (event.xproperty.atom == property && event.xproperty.state == PropertyNewValue) {
                    added = take_property(display, window, property, &type, &text, &total);
                    if (added < 0) status = BLOOD_INPUT_NO_MEMORY;
                    more = added > 0;
                }
            }
        }
    }
    if (status == BLOOD_INPUT_OK) {
        *len = total;
        if (total > 0 && total <= cap) memcpy(out, text, total);
    }
    free(text);
    XCloseDisplay(display);
    return status;
}

// ---- Desktop ----------------------------------------------------------------------------------

// Reads a list of 32-bit values, which Xlib hands over as longs. Free it with XFree.
static unsigned long *read_longs(Window window, const char *name, unsigned long *count) {
    Atom type;
    int format;
    unsigned long left;
    unsigned char *data = NULL;
    *count = 0;
    if (XGetWindowProperty(send_display, window, XInternAtom(send_display, name, False), 0, 65536, False,
            AnyPropertyType, &type, &format, count, &left, &data) != Success) return NULL;
    if (format == 32 && *count > 0) return (unsigned long *)data;
    if (data != NULL) XFree(data);
    *count = 0;
    return NULL;
}

static Window active_window(void) {
    unsigned long count;
    unsigned long *found = read_longs(DefaultRootWindow(send_display), "_NET_ACTIVE_WINDOW", &count);
    Window window = found != NULL ? (Window)found[0] : None;
    if (found != NULL) XFree(found);
    return window;
}

static bool window_exists(Window window) {
    XWindowAttributes attributes;
    x_failed = false;
    return XGetWindowAttributes(send_display, window, &attributes) != 0 && !x_failed;
}

int32_t blood_input_window_active(uint64_t *id) {
    *id = 0;
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    *id = active_window();
    return sending_done(*id != 0 ? BLOOD_INPUT_OK : BLOOD_INPUT_NOTHING);
}

int32_t blood_input_window_list(uint64_t *ids, size_t cap, uint64_t *count) {
    *count = 0;
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    unsigned long found;
    unsigned long *windows = read_longs(DefaultRootWindow(send_display), "_NET_CLIENT_LIST_STACKING", &found);
    if (windows != NULL) {
        // X lists them back to front.
        for (unsigned long i = 0; i < found && i < cap; i++) ids[i] = windows[found - 1 - i];
        *count = found;
        XFree(windows);
    }
    return sending_done(BLOOD_INPUT_OK);
}

// The frame a window manager draws around a window: left, right, top, bottom.
static void frame_of(Window window, int frame[4]) {
    unsigned long count;
    unsigned long *found = read_longs(window, "_NET_FRAME_EXTENTS", &count);
    for (int i = 0; i < 4; i++) frame[i] = found != NULL && count >= 4 ? (int)found[i] : 0;
    if (found != NULL) XFree(found);
}

// Where a window is, with its title bar and frame.
static bool window_area(Window window, BloodInputRect *out) {
    XWindowAttributes attributes;
    Window child;
    int x = 0, y = 0, frame[4];
    x_failed = false;
    if (XGetWindowAttributes(send_display, window, &attributes) == 0
        || !XTranslateCoordinates(send_display, window, DefaultRootWindow(send_display), 0, 0, &x, &y, &child)
        || x_failed) return false;
    frame_of(window, frame);
    *out = (BloodInputRect){x - frame[0], y - frame[2], attributes.width + frame[0] + frame[1], attributes.height + frame[2] + frame[3]};
    return true;
}

int32_t blood_input_window_area(uint64_t id, BloodInputRect *out) {
    memset(out, 0, sizeof *out);
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    return sending_done(window_area((Window)id, out) ? BLOOD_INPUT_OK : BLOOD_INPUT_NOTHING);
}

static void give_text(const char *text, size_t size, uint8_t *out, size_t cap, uint64_t *len) {
    *len = size;
    if (size > 0 && size <= cap) memcpy(out, text, size);
}

int32_t blood_input_window_title(uint64_t id, uint8_t *out, size_t cap, uint64_t *len) {
    *len = 0;
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    if (!window_exists((Window)id)) return sending_done(BLOOD_INPUT_NOTHING);
    Atom type;
    int format;
    unsigned long count = 0, left;
    unsigned char *title = NULL;
    XGetWindowProperty(send_display, (Window)id, XInternAtom(send_display, "_NET_WM_NAME", False), 0, 1024, False,
        AnyPropertyType, &type, &format, &count, &left, &title);
    char *name = NULL;
    if (title != NULL && format == 8 && count > 0) {
        give_text((const char *)title, count, out, cap, len);
    } else if (XFetchName(send_display, (Window)id, &name) != 0 && name != NULL) {
        give_text(name, strlen(name), out, cap, len);
    }
    if (title != NULL) XFree(title);
    if (name != NULL) XFree(name);
    return sending_done(BLOOD_INPUT_OK);
}

int32_t blood_input_window_program(uint64_t id, uint8_t *out, size_t cap, uint64_t *len) {
    *len = 0;
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    if (!window_exists((Window)id)) return sending_done(BLOOD_INPUT_NOTHING);
    unsigned long count;
    unsigned long *pid = read_longs((Window)id, "_NET_WM_PID", &count);
    if (pid != NULL) {
        char link[64], path[4096];
        snprintf(link, sizeof link, "/proc/%lu/exe", pid[0]);
        ssize_t size = readlink(link, path, sizeof path);
        ssize_t start = size;
        while (start > 0 && path[start - 1] != '/') start--;
        // Another user's program can't be read: leave its name empty.
        if (size > 0) give_text(path + start, (size_t)(size - start), out, cap, len);
        XFree(pid);
    }
    return sending_done(BLOOD_INPUT_OK);
}

// Window managers, not X itself, decide what happens to windows. They take requests as messages.
static void ask_manager(Window window, const char *request, long a, long b, long c, long d) {
    XEvent event = {0};
    event.xclient.type = ClientMessage;
    event.xclient.window = window;
    event.xclient.message_type = XInternAtom(send_display, request, False);
    event.xclient.format = 32;
    event.xclient.data.l[0] = a;
    event.xclient.data.l[1] = b;
    event.xclient.data.l[2] = c;
    event.xclient.data.l[3] = d;
    XSendEvent(send_display, DefaultRootWindow(send_display), False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
    XSync(send_display, False);
}

static void set_maximized(Window window, bool on) {
    ask_manager(window, "_NET_WM_STATE", on, (long)XInternAtom(send_display, "_NET_WM_STATE_MAXIMIZED_VERT", False),
        (long)XInternAtom(send_display, "_NET_WM_STATE_MAXIMIZED_HORZ", False), 2);
}

int32_t blood_input_window_place(uint64_t id, int32_t x, int32_t y, int32_t width, int32_t height) {
    if (width <= 0 || height <= 0 || width > 32767 || height > 32767 || x < -32768 || x > 32767 || y < -32768 || y > 32767) return BLOOD_INPUT_INVALID;
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    if (!window_exists((Window)id)) return sending_done(BLOOD_INPUT_NOTHING);
    set_maximized((Window)id, false);
    XMapWindow(send_display, (Window)id); // brings back a minimized window
    for (int i = 0; i < 25; i++) {
        BloodInputRect at;
        int frame[4];
        if (!window_area((Window)id, &at)) return sending_done(BLOOD_INPUT_NOTHING);
        if (at.x == x && at.y == y && at.width == width && at.height == height) break;
        frame_of((Window)id, frame);
        int inner_width = width - frame[0] - frame[1], inner_height = height - frame[2] - frame[3];
        XMoveResizeWindow(send_display, (Window)id, x, y, (unsigned)(inner_width > 1 ? inner_width : 1), (unsigned)(inner_height > 1 ? inner_height : 1));
        XSync(send_display, False);
        usleep(20000);
    }
    return sending_done(BLOOD_INPUT_OK);
}

int32_t blood_input_window_minimize(uint64_t id) {
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    if (!window_exists((Window)id)) return sending_done(BLOOD_INPUT_NOTHING);
    return sending_done(XIconifyWindow(send_display, (Window)id, DefaultScreen(send_display)) ? BLOOD_INPUT_OK : BLOOD_INPUT_BLOCKED);
}

int32_t blood_input_window_maximize(uint64_t id) {
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    if (!window_exists((Window)id)) return sending_done(BLOOD_INPUT_NOTHING);
    XMapWindow(send_display, (Window)id);
    set_maximized((Window)id, true);
    return sending_done(BLOOD_INPUT_OK);
}

int32_t blood_input_window_close(uint64_t id) {
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    if (!window_exists((Window)id)) return sending_done(BLOOD_INPUT_NOTHING);
    ask_manager((Window)id, "_NET_CLOSE_WINDOW", CurrentTime, 2, 0, 0);
    return sending_done(BLOOD_INPUT_OK);
}

int32_t blood_input_window_focus(uint64_t id) {
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    if (!window_exists((Window)id)) return sending_done(BLOOD_INPUT_NOTHING);
    ask_manager((Window)id, "_NET_ACTIVE_WINDOW", 2, 0, 0, 0); // 2: asked for by the user, not the window
    for (int i = 0; i < 50; i++) {
        if (active_window() == (Window)id) return sending_done(BLOOD_INPUT_OK);
        usleep(10000);
    }
    return sending_done(BLOOD_INPUT_BLOCKED);
}

int32_t blood_input_pixel(int32_t x, int32_t y, uint32_t *rgb) {
    *rgb = 0;
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    int screen = DefaultScreen(send_display);
    if (x < 0 || y < 0 || x >= DisplayWidth(send_display, screen) || y >= DisplayHeight(send_display, screen)) {
        return sending_done(BLOOD_INPUT_INVALID);
    }
    XImage *image = XGetImage(send_display, DefaultRootWindow(send_display), x, y, 1, 1, AllPlanes, ZPixmap);
    if (image == NULL) return sending_done(BLOOD_INPUT_BLOCKED);
    XColor color = {.pixel = XGetPixel(image, 0, 0)};
    XDestroyImage(image);
    XQueryColor(send_display, DefaultColormap(send_display, screen), &color);
    *rgb = (uint32_t)(color.red >> 8) << 16 | (uint32_t)(color.green >> 8) << 8 | color.blue >> 8;
    return sending_done(BLOOD_INPUT_OK);
}

int32_t blood_input_idle(uint64_t *ms) {
    *ms = 0;
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    int event_base, error_base;
    XScreenSaverInfo info;
    if (!XScreenSaverQueryExtension(send_display, &event_base, &error_base)
        || !XScreenSaverQueryInfo(send_display, DefaultRootWindow(send_display), &info)) return sending_done(BLOOD_INPUT_UNSUPPORTED);
    *ms = info.idle;
    return sending_done(BLOOD_INPUT_OK);
}

int32_t blood_input_monitors(BloodInputRect *areas, size_t cap, uint64_t *count) {
    *count = 0;
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    int found = 0;
    XineramaScreenInfo *screens = XineramaIsActive(send_display) ? XineramaQueryScreens(send_display, &found) : NULL;
    for (int i = 0; i < found && (size_t)i < cap / 2; i++) {
        areas[i * 2] = (BloodInputRect){screens[i].x_org, screens[i].y_org, screens[i].width, screens[i].height};
    }
    if (screens != NULL) XFree(screens);
    if (found == 0) {
        int screen = DefaultScreen(send_display);
        if (cap >= 2) areas[0] = (BloodInputRect){0, 0, DisplayWidth(send_display, screen), DisplayHeight(send_display, screen)};
        found = 1;
    }
    // X gives one free area around every monitor together; keep the part on each.
    unsigned long longs;
    unsigned long *work = read_longs(DefaultRootWindow(send_display), "_NET_WORKAREA", &longs);
    for (int i = 0; i < found && (size_t)i < cap / 2; i++) {
        BloodInputRect area = areas[i * 2], usable = area;
        if (work != NULL && longs >= 4) {
            int left = area.x > (int)work[0] ? area.x : (int)work[0];
            int top = area.y > (int)work[1] ? area.y : (int)work[1];
            int right = area.x + area.width < (int)(work[0] + work[2]) ? area.x + area.width : (int)(work[0] + work[2]);
            int bottom = area.y + area.height < (int)(work[1] + work[3]) ? area.y + area.height : (int)(work[1] + work[3]);
            if (right > left && bottom > top) usable = (BloodInputRect){left, top, right - left, bottom - top};
        }
        areas[i * 2 + 1] = usable;
    }
    if (work != NULL) XFree(work);
    *count = (uint64_t)found;
    return sending_done(BLOOD_INPUT_OK);
}

// How many places a color mask starts from the right.
static int shift_of(unsigned long mask) {
    int shift = 0;
    while (mask != 0 && (mask & 1) == 0) {
        mask >>= 1;
        shift++;
    }
    return shift;
}

int32_t blood_input_capture(int32_t x, int32_t y, int32_t width, int32_t height, uint8_t *out, size_t len) {
    int32_t status = sending();
    if (status != BLOOD_INPUT_OK) return status;
    int screen = DefaultScreen(send_display);
    if (x < 0 || y < 0 || width <= 0 || height <= 0 || (int64_t)x + width > DisplayWidth(send_display, screen)
        || (int64_t)y + height > DisplayHeight(send_display, screen) || len != (size_t)width * (size_t)height * 4) {
        return sending_done(BLOOD_INPUT_INVALID);
    }
    XImage *image = XGetImage(send_display, DefaultRootWindow(send_display), x, y, (unsigned)width, (unsigned)height, AllPlanes, ZPixmap);
    if (image == NULL) return sending_done(BLOOD_INPUT_BLOCKED);
    unsigned long masks[3] = {image->red_mask, image->green_mask, image->blue_mask};
    if (masks[0] == 0) {
        XDestroyImage(image);
        return sending_done(BLOOD_INPUT_UNSUPPORTED); // an old screen with a color table
    }
    for (int row = 0; row < height; row++) {
        for (int column = 0; column < width; column++) {
            unsigned long pixel = XGetPixel(image, column, row);
            for (int i = 0; i < 3; i++) {
                int shift = shift_of(masks[i]);
                *out++ = (uint8_t)(((pixel & masks[i]) >> shift) * 255 / (masks[i] >> shift));
            }
            *out++ = 255;
        }
    }
    XDestroyImage(image);
    return sending_done(BLOOD_INPUT_OK);
}

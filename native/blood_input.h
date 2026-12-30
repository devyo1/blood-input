// C ABI between the `input` Blood package and the operating system.
#ifndef BLOOD_INPUT_H
#define BLOOD_INPUT_H

#include <stddef.h>
#include <stdint.h>

// Status codes. A positive value is a Win32 error code.
enum {
    BLOOD_INPUT_OK = 0,
    BLOOD_INPUT_UNSUPPORTED = -1,
    BLOOD_INPUT_INVALID = -2,
    BLOOD_INPUT_ALREADY_RUNNING = -3,
    BLOOD_INPUT_NOT_RUNNING = -4,
    BLOOD_INPUT_TIMEOUT = -5,
    BLOOD_INPUT_BLOCKED = -6,
    BLOOD_INPUT_HOTKEY_TAKEN = -7,
    BLOOD_INPUT_NO_MEMORY = -8,
};

// A key code is a Windows virtual-key code; this bit marks the numeric keypad's Enter.
#define BLOOD_INPUT_KEY_EXTENDED 0x100u

enum {
    BLOOD_INPUT_KEY_DOWN = 1,
    BLOOD_INPUT_KEY_UP = 2,
    BLOOD_INPUT_MOVE = 3,
    BLOOD_INPUT_BUTTON_DOWN = 4,
    BLOOD_INPUT_BUTTON_UP = 5,
    BLOOD_INPUT_WHEEL = 6,
    BLOOD_INPUT_HWHEEL = 7,
};

#define BLOOD_INPUT_FLAG_INJECTED 1u
#define BLOOD_INPUT_FLAG_REPEAT 2u

#define BLOOD_INPUT_WATCH_KEYBOARD 1u
#define BLOOD_INPUT_WATCH_MOUSE 2u

typedef struct BloodInputEvent {
    uint32_t kind;
    uint32_t code;
    int32_t x;
    int32_t y;
    int32_t delta;
    uint32_t flags;
    uint32_t time_ms;
} BloodInputEvent;

typedef struct BloodInputRect {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
} BloodInputRect;

int32_t blood_input_key(uint32_t code, uint32_t down);
int32_t blood_input_text(const uint8_t *text, size_t len);
int32_t blood_input_mouse_move_to(int32_t x, int32_t y);
int32_t blood_input_mouse_move_by(int32_t dx, int32_t dy);
int32_t blood_input_mouse_button(uint32_t button, uint32_t down);
int32_t blood_input_mouse_scroll(int32_t delta_x, int32_t delta_y);
int32_t blood_input_mouse_position(BloodInputRect *out);
int32_t blood_input_screen(BloodInputRect *out);

// 1 if the key is down, 0 if not.
int32_t blood_input_key_is_down(uint32_t code);
int32_t blood_input_listen_start(uint32_t watch);
int32_t blood_input_listen_next(BloodInputEvent *out, uint32_t timeout_ms);
int32_t blood_input_listen_stop(void);
uint64_t blood_input_listen_dropped(void);

int32_t blood_input_hotkey_add(uint32_t id, uint32_t modifiers, uint32_t code);
int32_t blood_input_hotkey_remove(uint32_t id);
int32_t blood_input_hotkey_next(uint32_t *id, uint32_t timeout_ms);
int32_t blood_input_hotkey_stop(void);

// While any rule is set, physical presses of `from` become `to`, or nothing when `to` is 0.
int32_t blood_input_remap_set(uint32_t from, uint32_t to);
int32_t blood_input_remap_remove(uint32_t from);
int32_t blood_input_remap_stop(void);

#endif

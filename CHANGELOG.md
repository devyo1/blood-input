# Changelog

## 0.4.0

- Linux support on X11, except for `Remapper`.
- `send("ctrl+shift+t")` presses a shortcut written as text, and `Hotkey.name` writes one.
- `Sequence` recognizes shortcuts in a row, like `ctrl+k ctrl+c`, and double taps.
- `Clipboard` reads and writes text. `paste_text` inserts long text fast, and `copy_selection` returns what the user selected.
- `Desktop` finds, moves, resizes, minimizes, maximizes and closes windows, brings them to the front, takes screenshots, reads pixels, lists monitors and tells how long the user has been away.
- `find_picture` and `wait_for_picture` find a button or icon on the screen.
- `Expander` turns abbreviations into text as they're typed.
- `Event.character` and `Event.text` give the character a key press types.
- `wait_for_release` waits until the user lets go of a hotkey before you type.
- `Key.either_side` compares modifiers without caring which side was pressed.
- `AGENTS.md`, a guide to the package for coding agents.

## 0.2.0

- `Remapper` turns one key into another, or blocks it, in every program (Windows).

## 0.1.0

- Send: keys, chords, text in any language, pointer moves, clicks, drags and scrolling.
- Watch: a `Listener` for keyboard and mouse events, and system-wide `Hotkeys`.
- Record input, save it as text and replay it at any speed.
- `input.Fake` replaces all of it in tests.
- Works on Windows 10 and 11.

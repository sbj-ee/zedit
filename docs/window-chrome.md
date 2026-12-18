# Window chrome: what zedit can and can't theme

zedit is a Dear ImGui application that opens a plain GLFW window. Two
different things make up what you see around the text, and only one of them
belongs to zedit.

## Drawn by zedit (themable)

Everything inside the window's drawing area is drawn by zedit, so it follows
the theme and can be changed from `init.lua` with `zedit.set_color()`:

| Key            | What it colors                                                        | Default   |
|----------------|-----------------------------------------------------------------------|-----------|
| `menu_bar`     | menu bar background (File / Edit / View / Tools / Help)               | `#244030` |
| `border`       | editor frame, popup/dialog borders, the rule under the menu bar and above the status line | `#3d8f63` |
| `focus_border` | border of the focused pane when the window is split                   | `#668fe6` |
| `inactive_border` | border of the other panes when the window is split                 | `#2a3f34` |
| `status_bar`   | status line background                                                | `#1e3428` |
| `vi_badge`     | "VI" badge on the status line, shown when vi keybindings are on       | `#2a5a40` |
| `mode_normal`  | NORMAL mode badge                                                     | `#3d8f63` |
| `mode_insert`  | INSERT mode badge                                                     | `#d4a017` |
| `mode_visual`  | VISUAL mode badge                                                     | `#668fe6` |
| `mode_visual_line` | VISUAL LINE mode badge                                            | `#5b6fbf` |
| `mode_command` | COMMAND mode badge (the `:` line)                                     | `#8a6cbf` |
| `mode_search`  | SEARCH mode badge (the `/` line)                                      | `#c4843a` |
| `mode_selection` | SELECTION badge in gedit style, while a selection is active         | `#668fe6` |
| `diff_add`       | added line wash in two-file diff (also right side of a substitution) | `#3c8246` |
| `diff_delete`    | removed line wash in two-file diff (also left side of a substitution) | `#963c3c` |
| `diff_filler`    | empty alignment filler row in two-file diff                         | `#15201a` |

The editor background is near-black (about `#0f0f0f`), and the defaults are a
muted green family chosen to stand out from it without competing with the
text. zedit has a single built-in (dark) theme, so there is no light-theme
variant to keep in sync. For a neutral look, try:

```lua
zedit.set_color("menu_bar", "#2a2a2e")
zedit.set_color("border", "#5a5a64")
zedit.set_color("status_bar", "#222226")
```

These keys are read once at startup, like the other colors.

## Drawn by the desktop (not themable from zedit)

The title bar (the strip with the window title and the close/minimize/maximize
buttons) is not part of zedit's drawing area. zedit asks GLFW for a normal
decorated window and GLFW has no API for coloring it.

- **Linux, X11 session (or XWayland):** the window manager draws the title bar
  (server-side decorations); on GNOME that is mutter, using your desktop theme.
  Change it with the system appearance (GNOME Settings, Tweaks, or a shell/GTK
  theme), not from zedit.
- **Linux, Wayland session (GNOME):** GNOME's compositor does not draw title
  bars for Wayland apps, so the application side has to. GLFW 3.4 does this
  with `libdecor` when it is installed (the plugin it loads, for example the
  cairo one, picks the colors), and with a small plain built-in fallback
  otherwise. Either way those colors are not exposed to zedit, so it can't
  tint them. They follow whatever the libdecor plugin or GLFW decides.
- **macOS:** the title bar is the native `NSWindow` title bar and follows the
  system appearance (Light/Dark). GLFW doesn't expose its color. Tinting it
  would need a small Objective-C++ shim that calls Cocoa directly
  (`titlebarAppearsTransparent` plus a window background color); zedit does
  not do that today.

The only way to fully control the title bar's look from inside the app would
be to turn off window decorations (`GLFW_DECORATED`) and draw a custom title
bar in ImGui. That also means reimplementing dragging, resizing, snapping and
the window buttons on every platform, so zedit doesn't do it.

<img src="assets/logo/zedit-128.png" alt="zedit logo" width="96" height="96" align="left">

# zedit

A modal, vim-like text editor written in C++20, built on Dear ImGui + GLFW + OpenGL.
Targets Linux and macOS. The binary is `ze` — short to type, like `vi`. Think
gedit's approachable GUI chrome (menus, mouse support, a file browser) layered
over neovim's modal, keyboard-driven editing power.

![zedit editing a C file with syntax highlighting](docs/screenshot.png)

## Features

- Modal editing: Normal/Insert/Visual/Visual Line/Command-line/Search modes,
  motions (`hjkl`, `w`/`b`/`e`, `0`/`$`, `%` bracket matching, `G`/`gg`/`:N`
  line jumps), operators (`d`/`y`/`c`) composable with counts and motions,
  registers (named and unnamed), undo/redo, dot-repeat, auto-indent
- Multiple buffers and windows (`:e`, `:bn`/`:bp`, `:sp`/`:vsp`, Ctrl-W),
  and side-by-side two-file diff (`ze -d a b`, `Tools > Compare With...`,
  `:diff`/`:diffsplit`/`:diffthis`/`:diffupdate`/`:diffoff`) with alignment
  fillers, synchronized scrolling (`:diffsync`), and hunk navigation
  (`]c`/`[c` in Vi Mode; `Alt+Down`/`Alt+Up`, or `Option+Down`/`Option+Up`
  on macOS, with Vi Mode off)
- Syntax highlighting via tree-sitter (C++, Python, Markdown), a line-numbers
  gutter, matching-bracket highlight, and optional word wrap and whitespace
  visualization (View menu)
- LSP client (clangd): live diagnostics, go-to-definition (`gd`), hover (`K`)
- Lua-based configuration: `~/.config/zedit/init.lua` sets options, colors,
  and keymaps via a small `zedit.*` API; `:lua <code>` runs Lua live as a
  scripting hook
- GUI-editor shortcuts alongside the modal keybindings: Ctrl-A (select all),
  Ctrl-C (copy), Ctrl-P or Ctrl-V (paste), Ctrl-S (save) — all work mid-Insert too
- System clipboard integration: yanks and cuts land on the desktop clipboard,
  and text copied in other apps is what the next unnamed paste inserts
  (like vim's `clipboard=unnamedplus`; named registers stay local). Paste
  always inserts plain text: copies that carry only HTML or RTF (some
  Electron/Chromium and Mac apps) are converted to plain text, on macOS and
  on Linux (X11 and Wayland). On Wayland this uses `wl-paste` from
  [wl-clipboard](https://github.com/bugaevc/wl-clipboard) when installed
  (the `.deb` recommends it); without it, Wayland pastes plain text only
- Menu bar (File/Edit/View/Tools/Help): a directory-tree file browser and
  recent-files list for Open, Find and Replace, Tools > Sort Lines
- Mouse-wheel scrolling, click-to-position, status bar (mode, cursor
  position, word count, file path)
- A backstop max file size (256 MB) against accidentally opening something
  never meant to fit in memory whole


## Crash recovery

Unsaved edits to named files are periodically written to a hidden swap file
under the platform cache directory (not next to the project file). On reopen,
zedit offers to recover or discard. See [docs/crash-recovery.md](docs/crash-recovery.md).

## Status

Core roadmap (M0–M7) complete: scaffolding, editing/motions/operators,
undo/registers/Visual mode, search/buffers, syntax highlighting, splits/diff,
LSP, and the Lua config system. Actively growing from there.

## Installing

**Linux (.deb):** download `zedit-<version>-Linux-amd64.deb` from the latest release at
[github.com/sbj-ee/zedit/releases/latest](https://github.com/sbj-ee/zedit/releases/latest)
and install it with apt (which pulls in its dependencies):

```sh
sudo apt install ./zedit-*-Linux-amd64.deb
```

**macOS (.dmg, Apple Silicon only):** download `zedit-<version>-Darwin.dmg` from the latest
release at
[github.com/sbj-ee/zedit/releases/latest](https://github.com/sbj-ee/zedit/releases/latest),
open it, and drag `ze.app` to Applications.

Starting with 1.13.3, the DMG and `ze.app` are signed with an Apple Developer ID
certificate and notarized by Apple, with the notarization tickets stapled, so
the app opens normally.

Releases before 1.13.3, local builds, and CI artifacts are not notarized. If you
use one of those and Gatekeeper shows *"ze is damaged and can’t be opened. You
should move it to the Trash."*, that is the quarantine flag, not a corrupt
binary. Clear it, then open normally:

```sh
xattr -cr /Applications/ze.app
```

(Only needed once per install/update.) Right-click → Open sometimes works for
older Gatekeeper prompts, but the “damaged” dialog needs `xattr` as above.

## Updates

zedit can update itself. **Help → Check for Updates** looks at the latest GitHub release and,
if it is newer, offers **Install**, **Release Page**, **Skip This Version** or **Later**. zedit
also checks quietly at startup, at most once a day (switch that off with **Help → Check for
Updates at Startup**). It needs `curl`, which every supported system has.

**Nothing unverified is installed.** A release publishes `SHA256SUMS` and a minisign signature
for it, `SHA256SUMS.minisig`. zedit verifies that signature against the release key built into
the app *before* it downloads the package, then checks the package's SHA-256 against the signed
sums. The signature's trusted comment must name the release being installed
(`zedit <tag> SHA256SUMS`), so a genuine but older signed `SHA256SUMS` can't be passed off as a
newer release. A release without a signature (or with a bad one) is never installed: zedit says so
and points you at the release page.

- **Linux (.deb):** the verified package is copied to a private folder, checked again, and
  installed with `pkexec apt install`: the system's own password prompt, no terminal `sudo`.
  This only runs for the packaged install at `/usr/bin/ze`; a build from source is never
  replaced. If you dismiss the prompt or apt fails, the verified package is kept and zedit
  shows the `sudo apt install <path>` command to run yourself. After a successful install zedit
  offers to restart (disabled while a buffer has unsaved changes) and reopens the current file.
- **macOS (.dmg):** the verified disk image is mounted privately, read-only. zedit checks that
  `ze.app` has its bundle identifier, is the offered version (newer than the installed one), and
  has a valid code signature. It copies the app next to the installed one, swaps the two, and
  offers to restart. If the install location isn't writable, zedit is running from a disk image
  or a translocated copy, or anything goes wrong, the verified disk image opens instead: quit
  zedit and drag `ze.app` to Applications.

Releases before 1.8.1 are unsigned and cannot be updated in-app: install 1.8.1 or later once
by hand (`docs/RELEASING.md` shows how to verify it with `minisign`), and updates after that are
checked in the app. Releases are signed with zedit's own minisign key, ID `DBC46B23C3AF0EF3`. Signing keys, secrets and the release process are in
[docs/RELEASING.md](docs/RELEASING.md); the change history is in [CHANGELOG.md](CHANGELOG.md).

## Building

Requires CMake 3.21+, a C++20 compiler, and Ninja (recommended). `curl` is needed at run time
for the update check. Dependencies (GLFW, Dear ImGui, tree-sitter, Lua, …) are fetched by CMake.

On Debian/Ubuntu, install the build dependencies with:

```sh
sudo apt install cmake ninja-build g++ pkg-config git curl \
  libgl1-mesa-dev libx11-dev libxcursor-dev libxinerama-dev libxrandr-dev libxi-dev \
  libwayland-dev libxkbcommon-dev
```

`clangd` is optional (C/C++ LSP features). On macOS, the Xcode command line tools plus
`brew install cmake ninja` are enough.

```sh
cmake -B build -G Ninja
cmake --build build
./build/frontend_imgui/ze [file]
```

## Testing

```sh
cmake --build build --target zedit_tests
ctest --test-dir build --output-on-failure
```

Tests that need a real `clangd` are skipped when it isn't on `PATH` (CI sets
`ZEDIT_REQUIRE_CLANGD=1` to make that a failure). For a sanitizer build, configure with
`-DZEDIT_SANITIZE=ON` (AddressSanitizer + UndefinedBehaviorSanitizer). CI also builds with
`-DZEDIT_WERROR=ON`, which makes warnings in zedit's own code errors.

Tests tagged `[real-clipboard]` overwrite the desktop clipboard, so they are
skipped unless `ZEDIT_TEST_REAL_CLIPBOARD=1`. On Linux the `[x11]` ones need
`$DISPLAY` and `xclip` (e.g. under `xvfb-run -a`); the `[wayland]` ones need
`$WAYLAND_DISPLAY` from a wlr-data-control compositor (e.g. headless sway, as
CI does) and `wl-paste`.

## Version bumps

**One place only:** the `VERSION` argument of `project()` in the top-level
`CMakeLists.txt` (currently `1.13.4`). Configure regenerates
`version.hpp` for the About dialog / update checker; CPack and the macOS
bundle already read `PROJECT_VERSION`. Do not hand-edit a version header.

```cmake
project(zedit VERSION 1.7.1 LANGUAGES CXX C)  # example bump
```

Add a matching `## x.y.z (unreleased)` heading at the top of `CHANGELOG.md` and update the
"currently" version above; `scripts/check-version.sh` (run by CI) fails if the three disagree.
Before tagging, date the heading (`## x.y.z — YYYY-MM-DD`); the release workflow runs
`scripts/check-version.sh --tag vx.y.z`, which also requires the tag to match and the heading to
be dated. Then rebuild, run tests, tag, and re-cpack.

## Packaging

Builds a `.deb` on Linux, and (from an actual macOS machine — CPack's
DragNDrop generator shells out to `hdiutil`, which doesn't exist on Linux) a
`.dmg` on macOS, via CPack. The macOS build defaults to Apple Silicon only
(`CMAKE_OSX_ARCHITECTURES=arm64`, set in `CMakeLists.txt`):

```sh
cmake -B build -G Ninja
cmake --build build
cd build && cpack
```

The Linux package installs `ze`, its `.desktop` entry, and its icon to the
usual `/usr/{bin,share}` locations — see "Linux desktop integration" below
for the manual-install equivalent when just building from source.

### Apple Developer ID signing (maintainers)

The release workflow requires all six secrets below, stored as repository secrets
under **Settings > Secrets and variables > Actions > Repository secrets**. Add
them before pushing the next release tag. If any one is missing, the macOS job
fails with an error naming the missing secrets, and nothing is published. A
signing, notarization, stapling, or Gatekeeper check failure also fails the
release. Pull request and branch CI need none of these secrets and build an
ad-hoc signed DMG.

| Secret | Format |
| --- | --- |
| `MACOS_CERT_P12_BASE64` | Base64 of a Developer ID Application certificate and its private key, exported as a `.p12` file |
| `MACOS_CERT_PASSWORD` | The password chosen when exporting that `.p12` file |
| `APPLE_TEAM_ID` | The 10-character Apple Developer Team ID |
| `ASC_KEY_ID` | The App Store Connect API key ID |
| `ASC_ISSUER_ID` | The App Store Connect issuer ID (a UUID) |
| `ASC_KEY_P8_BASE64` | Base64 of the downloaded `AuthKey_XXXX.p8` file |

To create them:

1. In the Apple Developer account, create a **Developer ID Application**
   certificate if you do not already have one, and install it in the login
   keychain.
2. In Keychain Access, open **login**, select **My Certificates**, expand the
   Developer ID Application certificate so its private key is included, and
   export it as a `.p12` file with a password. That password is
   `MACOS_CERT_PASSWORD`.
3. Encode the `.p12` file and copy the result:

   ```sh
   base64 -i cert.p12 | pbcopy
   ```

   Save it as `MACOS_CERT_P12_BASE64`.
4. The Team ID is shown under Membership details in the Apple Developer
   account. Save it as `APPLE_TEAM_ID`.
5. In App Store Connect, open **Users and Access > Integrations > App Store
   Connect API**, and create a key with the **Developer** role. Download the
   `AuthKey_XXXX.p8` file. Apple lets you download it only once. The key ID is
   `ASC_KEY_ID`, and the issuer ID on that page is `ASC_ISSUER_ID`.
6. Encode the `.p8` file and save it as `ASC_KEY_P8_BASE64`:

   ```sh
   base64 -i AuthKey_XXXX.p8 | pbcopy
   ```

The workflow imports the certificate into a temporary keychain, signs any bundled
libraries and frameworks and then `ze.app`, inside-out, with the hardened runtime
and no additional entitlements. It notarizes and staples the app and the DMG, and
checks the result with `stapler` and `spctl` before publishing. It always deletes
the temporary keychain and the decoded key files at the end. Checksums are
computed on the final DMG. The minisign signature on `SHA256SUMS` is unchanged and
still uses the protected `release` environment (see
[docs/RELEASING.md](docs/RELEASING.md)).

## Linux desktop integration (optional, source builds only)

The running app embeds its own icon (window/taskbar), but whether a taskbar
or dock actually *shows* it varies by desktop environment -- some (notably
GNOME Shell) look it up via a `.desktop` file rather than reading it live off
the window. The `.deb` package (above) installs this automatically; building
from source without packaging, install it by hand:

```sh
cp assets/linux/zedit.desktop ~/.local/share/applications/
mkdir -p ~/.local/share/icons/hicolor/128x128/apps
cp assets/logo/zedit-128.png ~/.local/share/icons/hicolor/128x128/apps/zedit.png
```

## Configuration

Drop a `~/.config/zedit/init.lua` (or set `$ZEDIT_CONFIG` to a path) to
customize options, colors, and keymaps. Lua runs in a **sandbox** (no
`os`/`io`/`require`/`loadfile` — config scripts cannot shell out):

```lua
zedit.set_option("tabstop", 2)
zedit.set_color("comment", "#6a9955")
zedit.map("n", "Q", "dd")  -- non-recursive remap, like :noremap
```

### Window chrome colors

The menu bar, the editor frame and the status line have their own theme
colors, so they stay visible against the near-black editor background. Set
them like any other color (defaults shown):

```lua
zedit.set_color("menu_bar", "#244030")      -- menu bar background
zedit.set_color("border", "#3d8f63")        -- editor frame, popup/dialog borders, rule under the menu bar
zedit.set_color("focus_border", "#668fe6")  -- focused pane's border when the window is split
zedit.set_color("inactive_border", "#2a3f34")  -- the other panes' borders when split
zedit.set_color("status_bar", "#1e3428")    -- status line background
zedit.set_color("vi_badge", "#2a5a40")      -- "VI" badge on the status line (vi keybindings)
zedit.set_color("mode_normal", "#3d8f63")   -- NORMAL mode badge
zedit.set_color("mode_insert", "#d4a017")   -- INSERT mode badge
zedit.set_color("mode_visual", "#668fe6")   -- VISUAL mode badge
zedit.set_color("mode_visual_line", "#5b6fbf")  -- VISUAL LINE mode badge
zedit.set_color("mode_command", "#8a6cbf")  -- COMMAND mode badge
zedit.set_color("mode_search", "#c4843a")   -- SEARCH mode badge
zedit.set_color("mode_selection", "#668fe6") -- SELECTION badge (gedit style only)
zedit.set_color("diff_add", "#3c8246")       -- added line wash in two-file diff
zedit.set_color("diff_delete", "#963c3c")    -- removed line wash in two-file diff
zedit.set_color("diff_filler", "#15201a")    -- empty alignment filler row in two-file diff
```

In vi keybindings (the default; View > Vi Mode), the status line starts with a
"VI" badge and a color-coded mode badge (NORMAL, INSERT, VISUAL, VISUAL LINE,
COMMAND, or SEARCH). zedit has no Replace mode. In gedit style (Vi Mode
unchecked) there is no VI badge and no permanent mode label -- a "SELECTION"
badge appears only while a selection is active, matching the existing design
of not advertising an INSERT state to someone who turned modes off.

The title bar is drawn by your desktop, not by zedit, so these colors don't
change it. See [docs/window-chrome.md](docs/window-chrome.md).

## Project layout

- `core/` — the editing engine (buffer, cursor, modal state machine, motions,
  operators, undo, file I/O, syntax highlighting, LSP client, Lua config,
  word wrap). No GUI dependencies; independently testable.
- `frontend_imgui/` — the Dear ImGui/GLFW/OpenGL desktop frontend (menu bar,
  file browser, find/replace dialog, text view, status bar).
- `tests/` — Catch2 unit and integration tests for `core/`.
- `assets/logo/` — the app logo (SVG source + rasterized PNGs/icns), also
  embedded into the binary at build time as the window icon.
- `assets/linux/` — the `.desktop` entry for Linux desktop integration.
- `cmake/Packaging.cmake` — the `.deb`/`.dmg` CPack configuration.
- `third_party/stb/` — vendored pinned `stb_image.h` (window icon decode).

## License

MIT — see [LICENSE](LICENSE).

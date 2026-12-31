# Seatwave roadmap

The first goal is to make it easy to find, move and recover windows without
losing track of the current task. Each experiment should work with a mouse,
a keyboard and independent Seatwave seats. New window management modes are opt-in
under **Settings → Window modes**.

## Priorities

| Priority | Feature | Effort | UX impact | Status |
| --- | --- | --- | --- | --- |
| 1 | [Interactive overview](#1-interactive-overview) | Medium | Very high | Complete |
| 2 | [Magnetic snapping and grouping](#2-magnetic-snapping-and-grouping) | Medium | Very high | Implemented |
| 3 | [Scrollable window management](#3-scrollable-window-management) | High | Very high | Implemented |
| 4 | [Unified quick settings](#4-unified-quick-settings) | Medium | High | Implemented |
| 5 | [Spatial animations](#5-spatial-animations) | High | Very high | Implemented |
| 6 | [Unified command palette](#6-unified-command-palette) | Medium | High | Implemented |
| 7 | [Window history and undo](#7-window-history-and-undo) | Medium | High | Implemented |
| 8 | [Saved activities](#8-saved-activities) | High | High | Implemented |
| 9 | [Independent seat viewports](#9-independent-seat-viewports) | Very high | Exceptional | Prototype |

Effort and impact are relative estimates. The order is the recommended
implementation sequence. Check off individual behaviors as they are verified.

## 1. Interactive overview

Use **Meta+W** to manage windows without repeatedly switching workspaces.

- [x] Show live previews, window titles, minimized state and workspace numbers.
- [x] Search open windows, navigate by keyboard and focus a result.
- [x] Minimize, restore, maximize and close from a preview.
- [x] Drag a preview to a workspace, including one on another display.
- [x] Enlarge a preview without resizing the application.
- [x] Reorder workspaces and create a workspace by dropping a window on a new destination. Respect fixed workspace counts and Canvas mode.
- [x] Include installed apps in search using the Apps menu ranking shared with the command palette.
- [x] Animate visible windows from and to their desktop positions. Fade other results in place.

**Check** that closing a window mid-drag cancels the gesture, the originating
seat retains control and another seat on a different display can keep typing.

## 2. Magnetic snapping and grouping

- [x] Preview edge alignment and consistent gaps when floating windows approach each other.
- [x] Let users group two or more aligned windows, move them together and resize a shared border.
- [x] Support group minimize and restore, magnetic snapping while paused and a configurable snap distance.

**Check** that separating a group preserves window sizes and that two seats
cannot start conflicting moves on the same group.

## 3. Scrollable window management

- [x] Add **Scroll** alongside Standard, Canvas and Mosaic. Open windows beside the focused one in a horizontal strip.
- [x] Preserve useful window widths, expose adjacent windows and scroll just enough to reveal focus.
- [x] Support horizontal navigation with keys and gestures, vertical workspace changes and drag reordering.
- [x] Split columns into resizable rows, each with its own window tabs.
- [x] Restore the previous layout when leaving Scroll.

**Check** narrow and wide displays, mixed-scale monitors, fullscreen return,
and removing the focused window at either end of the strip.

## 4. Unified quick settings

- [x] Add a configurable panel entry for sound, microphone, brightness, night light, Wi-Fi and Bluetooth.
- [x] Include power profiles, charge status, notification controls, capture tools and a window mode selector.
- [x] Link each section to detailed settings and explain unavailable controls.

**Check** that the panel opens on the clicked output, stays clear of every
bar and updates when hardware or the active power source changes.

## 5. Spatial animations

- [x] Animate minimize and restore toward the task button, launcher and pin launches from the pointer, window swaps and layout changes.
- [x] Follow swipe progress, settle canceled gestures and add momentum to Canvas navigation.
- [x] Respect the global animation toggle and speed. Offer individual effect controls.

**Check** that input interrupts animations immediately and disabling motion
reaches the same final geometry and focus.

## 6. Unified command palette

- [x] Search apps, open windows, settings and actions with fuzzy matching and recent selections.
- [x] Add calculator, file and saved activity searches with clear result types.
- [x] Offer a configurable shortcut and keep each seat’s search independent.

**Check** that typing never executes a command and that actions affecting the
whole session clearly identify their effect before confirmation.

## 7. Window history and undo

- [x] Record completed moves, resizes, snaps, workspace transfers and group changes per seat.
- [x] Add a configurable undo shortcut and a layout checkpoint before a display disconnects.
- [x] Offer relaunch for closed apps that support it. Explain what state can be restored.

**Check** that undo skips closed windows and respects later edits by another seat.

## 8. Saved activities

- [x] Save named sets of applications, window positions, groups, workspaces, display arrangements and panel visibility.
- [x] Preview changes and reuse matching open windows when switching activities.
- [x] Map missing displays to available ones and provide a way to undo the switch.

**Check** restoring a laptop activity after docking and undocking, with
missing applications and multiple windows of the same app.

## 9. Independent seat viewports

- [x] Investigate which camera and input operations River can isolate per seat.
- [x] Prototype independent Canvas navigation on separate displays, then assess shared-display views.
- [x] Explore window handoff, following another seat and opt-in shared groups.

**Check** that pointer coordinates, keyboard focus, previews and locking
remain correct for every seat. Document compositor limitations before
offering this as a mode.

River exposes per-seat keyboard focus and pointer warping. Window positions
and clipping belong to a shared scene, so seats sharing a display still
share its viewport. The [Canvas prototype](README.md#independent-canvas-navigation-on-separate-displays)
supports one claimed display per seat, opt-in window transfers and linked
panning across displays. Independent views on one screen remain open research.

## Canvas navigation

- [x] Show live window captures on the map with icons as a fallback.
- [x] Keep the dragged window under the pointer while the canvas pans.
- [x] Allow manual overlap. Fill nearby gaps and grow in all directions without moving existing windows.
- [ ] Ask Isaac Freund about per-window transforms and input mapping in River. [Email draft](docs/river-window-scaling.eml)
- [x] Offer stepped Canvas desktop zoom using temporary output scaling.
- [ ] **On hold** Independent per-window scaling awaits protocol guidance.

## Verification

Nested River checks covered palette search, undo, switching back to a
saved workspace, relaunching a missing terminal and independent Canvas
navigation on two outputs. Automated tests cover separate seat searches,
undo conflicts, handoff, linked panning and display fallback. Physical
docking and simultaneous use with two hardware keyboards remain to be tested.

Nested River checks covered paired movement, resizing, pause, restore,
Scroll navigation, reordering, fullscreen and closing the focused client.
Quick Settings opened on the clicked output in a two-display session.
Automated tests cover independent seat grabs, gesture cancellation, animation
interruption and missing hardware. Physical touchpad feel, mixed-DPI displays,
night light and hardware toggles still need a device check.

Run `make check`, exercise changed interactions in a nested River session,
and update the [desktop guide](README.md) and screenshots for visible changes.
Test with two seats for input changes and two outputs for layout changes.

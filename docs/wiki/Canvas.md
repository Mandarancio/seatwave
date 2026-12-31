# Infinite Canvas

Choose **Settings → Window modes → Canvas**. Each display has one continuous desktop. Workspaces and edge tiling are suspended. New windows grow outward around the focused window, and you can overlap them by hand.

[Watch Canvas navigation and grouping](https://mandarancio.github.io/seatwave/media/features/canvas-actions.mp4) · [Watch the full Canvas demo](https://mandarancio.github.io/seatwave/media/features/canvas.mp4)

## Move around

- Swipe with three fingers in any direction or drag empty wallpaper. **Settings → Touchpad** also offers four fingers or Off.
- Press **Meta+Arrow** to focus a neighbor. The view pans to reveal its frame with up to 32 pixels of padding. **Meta+Ctrl+Arrow** pans half a screen.
- Drag a title bar toward an edge. The window stays under your pointer as the desktop moves. Release to bring the frame into view.
- Set snapping to 5 or 10 pixels or turn off **Show grid and snap windows** for free placement.

## Two kinds of zoom

| Goal | Use |
| --- | --- |
| See more or less of the working desktop | **Meta+minus** or **Meta+=**. **Meta+0** resets. |
| Inspect the layout without changing display scale | **Meta+Z**, then scroll or pinch on the map. **0** fits all windows. |

Desktop zoom uses `wlr-randr` to change the focused display’s scale from 75% to 150% of its starting value. Everyone on that display sees the change. Reset before editing display settings. Leaving Canvas restores the original scale.

If you saved keybindings before zoom was added, press **Meta+P** and search for `zoom` or [add the new bindings](https://github.com/Mandarancio/seatwave#experimental-canvas).

![Window previews on the Canvas map](https://raw.githubusercontent.com/Mandarancio/seatwave/main/screenshots/canvas.png)

On the map, drag a preview to move the actual window, click to focus, or press **G** to spread windows into a grid. **Esc** closes the map and keeps your edits.

## Resize and organize

Bring facing edges together and press **Meta+G** to link windows. A tab stack can join a group. Drag a border to move nearby windows along with the edge while keeping gaps intact.

**Meta+M** expands a window to fill the usable screen. Pan away or focus another window and the expanded window stays on the canvas. Press **Meta+M** on it again to restore its size.

[Handbook](Home.md) · [Window modes](Window-modes.md)

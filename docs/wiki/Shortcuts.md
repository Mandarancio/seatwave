# Shortcut reference

**Meta** is the Super or Windows key. Window actions use your seat’s focus.

| Shortcut | Action |
| --- | --- |
| Meta+A | Open or close Apps |
| Meta+P | Search the command palette |
| Meta+W | Search windows across workspaces and displays |
| Alt+Tab / Alt+Shift+Tab | Cycle through windows on this workspace |
| Meta+Arrow | Focus a neighboring window |
| Meta+T | Toggle tiling in Standard, or join or leave a split in Scroll |
| Meta+Shift+Left / Right / Down | Tile left, right or across the bottom in Standard |
| Meta+M / Meta+F | Toggle maximize / fullscreen |
| Meta+Shift+Q | Ask the focused window to close |
| Meta+G / Meta+Shift+G | Group or ungroup / pause or resume a group |
| Meta+Ctrl+G | Stack with a nearby window or detach the current tab |
| Meta+Tab / Meta+Shift+Tab | Switch tabs |
| Meta+Ctrl+Z | Undo a layout change |
| Meta+1…9 / Meta+Shift+1…9 | Select a workspace / move the focused window there |
| Meta+Ctrl+D / Meta+Shift+D | Show the desktop / bring windows back |
| Print / Shift+Print | Capture the desktop / a region |
| Meta+Z | Open the Canvas map |
| Meta+= / Meta+minus / Meta+0 | Zoom the Canvas desktop in / out / reset |

## Make your own bindings

Open **Settings → Edit config**. To add a lock shortcut, add the following line if the key is free.

```ini
Meta+Escape = exec seatwave-lock
```

Save with **Ctrl+S**. Bindings reload for all seats. Invalid or duplicate shortcuts leave the working bindings in place. Custom configurations replace the built-in list. **Load defaults** lets you review the current defaults before saving.

## Save a layout

Arrange the windows, press **Meta+P**, enter `save Design` and confirm. Later, search for `Design` and choose **Restore activity Design**. Review the apps to launch before confirming. Activities restore layout for everyone. Save documents separately.

[Handbook](Home.md) · [Canvas](Canvas.md) · [Complete binding guide](https://github.com/Mandarancio/seatwave#edit-config)

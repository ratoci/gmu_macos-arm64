# idleubutton

Port of GMEM's `idleubutton` UI object to the current Max SDK (universal arm64 + x86_64). The original is unchanged in `original/idleubutton/`.

## What the object does

A button (transparent by default) for building interfaces on top of other objects. Outlets, left to right: bang on mouse up, bang on mouse down, mouse position while dragging (list), inside/outside state (int), mouse position while hovering (list, with `idletrack 1`). Attributes: `hilite`, `toggle`, `idletrack`, `drawborder`, `color`, `bordercolor`, `hilitecolor`. See `help/idleubutton.maxhelp`.

## Changes

- Source converted from Latin-1 to UTF-8; `ext_main`; attribute fields declared with the types the attribute macros expect; assist registered once; `snprintf_zero`; the hit test uses `jbox_get_rect_for_view`; CMake project.
- No functional change intended. Not covered by a stub test (UI object): check it in Max.

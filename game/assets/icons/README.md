# Icons

What the game ships: 256x256 PNGs with a clear 4 px margin, copied to `<build>/icons`.

| Files | Shows | Made by |
|---|---|---|
| `medal_*`, `disc_*` | Whole medals; the disc alone, for rows of text | Cut from `sources/` by `cmake -P tools/ui_icons.cmake` |
| `arrow_back`, `lock` | The way back in the menu; a locked marble | Drawn by the same script |
| `timer` | The stopwatch beside the running clock | The `icon` command, below |
| `flag_checkpoint`, `flag_finish` | Beside the splits | The `icon` command |
| `flag_checkpoint_taken` | A checkpoint once taken | `flag_checkpoint` with its cloth coloured green, by `tools/ui_icons.cmake` |
| `menu_*` | Before the main menu's entries | The `icon` command |
| `marble_*` | The designed marbles | `tools/marble_pictures.cmake` |

The `icon` command is in DevNotes (`_shared/game-icons`): it runs FLUX 3 Image Klein locally, in one style of maple, walnut and
brass. The same description, shape and take give the same picture again:

| File | Description | Shape | Take |
|---|---|---|---|
| `timer` | a stopwatch: a round maple dial with a thick walnut rim, only four bold hour marks, one thick brass hand and a brass crown button on top | - | 3 |
| `flag_checkpoint` | a checkpoint flag: a solid triangular pennant pointing right, carved from wood painted bright red with a thin walnut edge, on a vertical walnut pole at the left with a brass ball on top | - | 3 |
| `flag_finish` | a checkered finish flag: a gently waving wooden flag with large black and pale maple checks, four columns by three rows, with a thin walnut edge, on a vertical walnut pole at the left with a brass ball on top | - | 3 |
| `menu_resume` | a play symbol: a solid right-pointing triangle with rounded corners and a smaller brass triangle inlaid in the middle | - | 3 |
| `menu_restart` | an open circular arrow with a polished brass arrowhead | restart | 1 |
| `menu_courses` | a winding course track, one smooth S-shaped maple channel with walnut side rails and a small polished brass ball resting at its lower right end | courses | 3 |
| `menu_marbles` | one large round wooden ball of maple with a bold curved walnut stripe swirling across it and a thin brass line beside the stripe, like a marble carved from wood | - | 1 |
| `menu_controls` | a game controller with two rounded grips, a dark walnut directional cross on the left and two round brass buttons on the right | - | 1 |
| `menu_settings` | a settings gear: a wheel with exactly eight wide chunky teeth and a large round open hole in the center lined with a brass ring | - | 3 |
| `menu_quit` | a door panel in maple with a walnut frame, and a separate polished brass arrow leaving it to the right, meaning quit | quit | 2 |

`menu_courses` is that picture (`sources/courses_track.png`) with the game's own `marble_2` laid over its ball by `tools/ui_icons.cmake`.

The medals in `sources/` were made with Google's generative AI (as their embedded C2PA metadata says).

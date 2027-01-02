# Icons

What the game ships: 256x256 PNGs with a clear 4 px margin, copied to `<build>/icons`.

| Files | Shows | Made by |
|---|---|---|
| `medal_*`, `disc_*` | Whole medals; the disc alone, for rows of text | The same model, one medal turned into the others, below |
| `arrow_back`, `lock` | The way back in the menu; a locked marble | Drawn by `cmake -P tools/ui_icons.cmake` |
| `timer` | The stopwatch beside the running clock | The `gfx taw` command, below |
| `flag_checkpoint`, `flag_finish` | Beside the splits | The `gfx taw` command |
| `star` | Beside how many stars are taken | A drawn placeholder, until one is made with the `gfx taw` command |
| `flag_checkpoint_taken` | A checkpoint once taken | `flag_checkpoint` with its cloth coloured green, by `tools/ui_icons.cmake` |
| `menu_*` | Before the main menu's entries | The `gfx taw` command |
| `marble_*` | The designed marbles | `tools/marble_pictures.cmake` |

The `gfx taw` command is in DevNotes (`_shared/gfx`): it runs FLUX 3 Image Klein locally, in one style of maple, walnut and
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

The medals share one outline: the gold one was made first, and the model turned it into the others, so only the metal and the middle change.

- **Gold:** a thick round coin of polished solid gold set in a dark walnut wood ring, a large bold raised numeral 1 in the middle, a simple raised laurel
  branch on each side, hanging from a short V-shaped ribbon of woven navy blue fabric with one red stripe by a small metal loop. The coin was then enlarged
  by 17% inside its ring, for more metal and less wood (user).
- **Silver:** the gold becomes polished sterling silver, the 1 a 2.
- **Bronze:** light, bright, freshly polished bronze, a warm orange copper-amber; the 1 a 3.
- **Creator:** deep emerald green metal, a green glass marble wearing a small crown instead of the numeral, a black ribbon with a green stripe.

All four are cut with the gold one's ribbon and an exact circle, as silver is too close to the white behind it to be cut by colour.

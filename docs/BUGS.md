# Deferred bugs

Minor and Trivial review findings (from PR reviews or our own) that were deferred instead of starting a review round
(AGENTS.md, "One push per review round"). One line each: what is wrong, and where it was found.
Fix them in a later PR: delete the line in the PR that fixes it (the commit is the history). Declined findings are not
listed here; their reasoning lives in the review thread.

`PR #n` links point at the finding's thread (or the PR when the finding was only in a review body).

## Debug overlay (Kiln `debug_ui`, F1 panel)

- [ ] F1 can't close the panel while an ImGui text field has keyboard capture: reserve the toggle key before capture
  ([PR #102](https://github.com/hyzor/taw/pull/102#discussion_r4984211767)).
- [ ] A failed ImGui Vulkan device-object creation or descriptor allocation doesn't fail `DebugUi::create`
  ([PR #102](https://github.com/hyzor/taw/pull/102#discussion_r4984211771),
  [PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201733)).
- [ ] The ImGui pipeline isn't rebuilt when the swapchain format changes
  ([PR #102](https://github.com/hyzor/taw/pull/102#discussion_r4984211776)).
- [ ] SDL text input stays on when the panel closes mid-entry
  ([PR #102](https://github.com/hyzor/taw/pull/102#discussion_r4984396858)).
- [ ] Mouse-button releases aren't forwarded to ImGui while the panel is closed (a drag released after F1 sticks)
  ([PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985206835)).
- [ ] Ctrl-click input on the camera sliders isn't clamped, unlike the marble sliders
  ([PR #102](https://github.com/hyzor/taw/pull/102#discussion_r4984396842)).

## Game UI (Kiln `ui`, HUD, menu)

- [ ] A very long course name fills the UI batch and drops the HUD's time and falls line: elide the title at a UTF-8
  boundary ([PR #103](https://github.com/hyzor/taw/pull/103#discussion_r4985208199),
  [PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201680)).
- [ ] A very long load error widens the menu panel and pushes the entries off screen
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201682)).
- [ ] After a failed atlas build at one size, `rebuild_atlas` never retries that size
  ([PR #103](https://github.com/hyzor/taw/pull/103#discussion_r4985208207)).
- [ ] Invalid UTF-8 isn't rejected before a glyph is picked
  ([PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985206841)).

## Course switching and runs (10.3d, 10.3e)

- [ ] When both the switch and the restore fail, the game quits with exit status 0
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201721),
  [PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985206824)).
- [ ] A failed switch away from the lighting test scene doesn't restore it
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201719),
  [PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985206820)).
- [ ] The previous course's queued and playing impact sounds aren't stopped on a switch (PLAN: "one-shot sounds stop")
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201707),
  [PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985206807)).
- [ ] A failed next-course load that opens the menu doesn't mute the rolling sound
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201725)).
- [ ] Menu Restart returns before the run-dependent visuals (pads, flags) are refreshed
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985262153),
  [PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985206833)).
- [ ] Enter after finishing the last course does nothing; it should open the menu
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985262160)).
- [ ] The last course is saved on entry before the entry is known to have succeeded
  ([PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985206798),
  [PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985360817)).
- [ ] Saving over an unparsable `progress.toml` renames it to `.bad` before the write, so a failed write leaves no
  live file: copy to `.bad` instead so it stays in place (the next launch still quarantines it and starts fresh) ([PR #111](https://github.com/hyzor/taw/pull/111)).
- [ ] Two instances saving at the same moment can still lose the better result: the read-merge-write isn't locked
  across processes ([PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985360811)). It also loses a
  newer build's best that G-108 otherwise keeps ([PR #115](https://github.com/hyzor/taw/pull/115)).
- [ ] A new best is decided before disk progress is merged, so "New best" can show for a time another instance beat
  ([PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985360822)).
- [ ] The merged save isn't reflected back into the running game (menu unlocks, HUD best), and the startup `.bad`
  recovery can race a second instance; Trivial: a finish save can take over the resume target
  ([PR #105](https://github.com/hyzor/taw/pull/105)).
- [ ] Across a revision bump, an older build sharing the profile can announce "New record!" for a best it can't save
  (a newer revision's best wins on disk); rollback only, as with any revision bump (its ghost cleanup no longer
  reaches another revision's ghost since #121 named ghosts by revision)
  ([PR #116](https://github.com/hyzor/taw/pull/116#pullrequestreview-6427554763)).
- [ ] A course file reverted between the startup revision scan and course entry can drop its saved best: the
  course-entry last-course save judges progress by the startup revision; skip that save while `layout_changed_` is
  set ([PR #121](https://github.com/hyzor/taw/pull/121#pullrequestreview-6448384098)).
- [ ] A stale level file without `direction` on `[goal]`/`[[checkpoint]]` still loads (default "forward") and can save
  records under the new revision with a wrong line; make `direction` required for lines
  ([PR #116](https://github.com/hyzor/taw/pull/116#pullrequestreview-6427668203)).
- [ ] Course switching isn't marked as one-off allocation work for the allocation tracker
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201712)).
- [ ] Check that nothing of the old reflection probe survives a rebuild (`rebuild_course` already forces a recapture)
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201702)).
- [ ] Trivial: a pending F12 request can carry into the next course ([PR #104](https://github.com/hyzor/taw/pull/104)).

## Race ghost (10.7)

- [ ] Two instances finishing a course at the same moment can both pass the ghost save's comparison and leave the
  slower ghost on disk; load removes it as an orphan, but the faster run's ghost is lost until the next best. Needs
  a cross-process lock around compare-and-publish
  ([PR #115](https://github.com/hyzor/taw/pull/115#discussion_r4990375227)).
- [ ] With two instances open, a stale instance finishing on exactly the saved score replaces the incumbent ghost
  ([PR #115](https://github.com/hyzor/taw/pull/115#issuecomment-7876859654)).
- [ ] A loaded ghost isn't reloaded when a save adopts another instance's best (G toggle, a finish that isn't a
  best) ([PR #115](https://github.com/hyzor/taw/pull/115#discussion_r4990495396)).
- [ ] A finish can publish a ghost while a newer build's best (`CourseProgress::newer`) is what progress keeps
  ([PR #115](https://github.com/hyzor/taw/pull/115#discussion_r4990495391)).
- [ ] A failed progress save on course entry leaves a stale best that can remove another instance's valid ghost
  ([PR #115](https://github.com/hyzor/taw/pull/115#discussion_r4990495381)).

## Marble and glass shaders (11.6)

- [ ] Dispersion switches between the sky's and the platform's sample distance at a blend weight of 0.5, so a faint
  coloured seam is possible where a platform edge meets the sky; blend the two corrections instead
  ([PR #130](https://github.com/hyzor/taw/pull/130#discussion_r5011467337)).
- [ ] The ribbons' streaks can lift a colour about 4% above 1, which `glass_shadow.frag` uses as transmittance; clamp it
  there ([PR #130](https://github.com/hyzor/taw/pull/130#discussion_r5011467342)).
- [ ] The ribbon search misses a fold crossed twice within one step, trimming a thin sliver at the fold's edge; revisit
  if fold edges flicker ([PR #130](https://github.com/hyzor/taw/pull/130#discussion_r5011467349)).

## Level loading

- [ ] The parser doesn't reject a `[start]` within reach of the goal's colliding pole
  ([PR #101](https://github.com/hyzor/taw/pull/101)).

## Screenshots and tests

- [ ] The pointer's self test pushes SDL events from `kiln/tests/debug_ui.cpp`; platform APIs belong in
  `kiln/src/platform/` ([PR #127](https://github.com/hyzor/taw/pull/127#pullrequestreview-6451502649)).
- [ ] View runs rotate `latest/` → `previous/` before the UI's startup checks, so a failed start can cost the previous
  set ([PR #103](https://github.com/hyzor/taw/pull/103)).
- [ ] The switching self test calls `game.physics()` even when both the switch and the restore failed
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201688)).
- [ ] `groove.glsl`: at a plank corner where one joint is too fine to resolve and the other isn't, the bent ambient
  direction depends on which joint `add_seam()` handles first (corner pixels at middle distance; not visible so far)
  ([PR #133](https://github.com/hyzor/taw/pull/133#discussion_r5019883201)).

## Pieces

- [ ] A disk's pull (`drag_round()`) also acts on a marble that rides on top of a spinner's arm or hub, at most 1.8 m/s²: only disks should
  have it ([PR #201](https://github.com/hyzor/taw/pull/201#discussion_r5107022180)).

## Random courses

- [ ] `--generate 5-56` can't be finished on the bold route in the clang Release build (the loop at (-161, -43, -31)), but can in the GCC
  build: probably a rounding difference, not confirmed (`--generator-sweep 150 5`; found 2026-12-31, `main` too).

## Controllers and settings

- [ ] The controller self tests (stick push, camera turn, menu, rumble) fail now and then with a real controller connected: its
  stick mixes with the virtual one's. They pass with `/dev/input` and `/dev/hidraw*` hidden (found 2026-12-25, `main` too).
- [ ] A stick flicked there and back within one tick on a controller not in use yet doesn't press in the menu; the next
  one does ([PR #142](https://github.com/hyzor/taw/pull/142#discussion_r5026085593)).
- [ ] Two running instances: toggling the ghost in one writes the rumble setting it read at startup over the other's
  change ([PR #142](https://github.com/hyzor/taw/pull/142#pullrequestreview-6471291753)).

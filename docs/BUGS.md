# Deferred bugs

Minor and Trivial review findings (CodeRabbit or our own) that were deferred instead of starting a review round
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
- [ ] The rolling sound's gain reaches full at the default 8 m/s even when `push_top_speed` is tuned higher
  ([PR #102](https://github.com/hyzor/taw/pull/102#discussion_r4984396848)).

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
- [ ] The progress save overwrites the file when the existing one can't be read or parsed, instead of failing
  ([PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985360802)).
- [ ] The save merge skips a course that's `finished` on disk without a best (hand-edited file), so it can relock
  the next course ([PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985360805)).
- [ ] Two instances saving at the same moment can still lose the better result: the read-merge-write isn't locked
  across processes ([PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985360811)).
- [ ] A new best is decided before disk progress is merged, so "New best" can show for a time another instance beat
  ([PR #105](https://github.com/hyzor/taw/pull/105#discussion_r4985360822)).
- [ ] The merged save isn't reflected back into the running game (menu unlocks, HUD best), and the startup `.bad`
  recovery can race a second instance; Trivial: a finish save can take over the resume target
  ([PR #105](https://github.com/hyzor/taw/pull/105)).
- [ ] Course switching isn't marked as one-off allocation work for the allocation tracker
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201712)).
- [ ] Check that nothing of the old reflection probe survives a rebuild (`rebuild_course` already forces a recapture)
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201702)).
- [ ] Trivial: a pending F12 request can carry into the next course ([PR #104](https://github.com/hyzor/taw/pull/104)).

## Screenshots and tests

- [ ] View runs rotate `latest/` → `previous/` before the UI's startup checks, so a failed start can cost the previous
  set ([PR #103](https://github.com/hyzor/taw/pull/103)).
- [ ] The switching self test calls `game.physics()` even when both the switch and the restore failed
  ([PR #104](https://github.com/hyzor/taw/pull/104#discussion_r4985201688)).

## Docs

- [ ] PLAN 10.3c: `panel(rect, colour)` should be the four-coordinate signature, and the widgets that moved to 10.3d
  are still listed under 10.3c ([PR #103](https://github.com/hyzor/taw/pull/103)).
- [ ] PERF.md's 10.3b and 10.3c rows lack the measured commit or PR ([PR #105](https://github.com/hyzor/taw/pull/105)).

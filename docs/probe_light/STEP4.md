# Probe Light step 4: release checks

## Screen Space Shaders 24 only

Decided by Walter on 2026-12-26: Probe Light needs Atmospherics 2.69 for Screen Space Shaders 24. With RC8.2 or RC8 Hotfix 4 the shaders stay as installed, `r_rt 1` says why in the log and the menu rows are hidden. Commit 6c9f0f101 had a second set of edits for RC8.2 with Screen Space Shaders 23. It compiled but was never seen in game.

## Video memory

Kept while on: probes 76 MB, acceleration structure 29-40 MB, triangles 10-14 MB, plus 10 bytes per render pixel for each view (about 20 MB at 1920 x 1080). So 135-150 MB on the levels measured. The log line `level scene` also gives the memory used only while building. While off: nothing.

To imitate an 8 GB card on a bigger one: `r__tex_stream_budget 6gb` (an 8 GB card gets 6.5 GB by itself). This limits textures only. It is no replacement for a tester with such a card.

## Result on the RTX 5080, 2026-12-26

Build 12 on `RTX TEST` (Military, Dark Valley, X18), look confirmed by Walter, no light leaks seen in X18. Smoke stages all OK, no `[RT]` errors.

- Trace 0.14-0.29 ms average, 0.80 worst, no skipped frames. X18: 32 of up to 157 lights used, lamps and doors 0.03 ms CPU average.
- Memory while on: 129-132 MB outdoors, 91 MB in X18, without the per-view part. 222-224 MB more while building.
- `r__tex_stream_budget 6gb` was on for only about 35 s, with 8.5 GB in use at the start. No problem seen, but that is too short to say much about 8 GB cards.

## Open

- Testers with a 60-class card and an AMD card.

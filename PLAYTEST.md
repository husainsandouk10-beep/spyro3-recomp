# Playtest checklist (v0.1.1-alpha)

Automated tests load every level directly (warping), move Spyro, and open the pause menu and the Atlas. Nobody has played the game from start to finish on this recomp yet. This checklist covers what a full playthrough needs to check.

## Before you start

- Back up `saves/spyro3_slot1.mcr` if you already have a save you care about.
- Play in HD (`F1` switches HD / Classic) with whatever aspect you like (`F2` switches 16:9 / 4:3). Switch to Classic for a minute in each homeworld to compare.
- Logs are in the `logs/` folder next to the game:
  - `latest_session.log` is the current (or last) run.
  - `previous_session.log` is the run before it.
  - If you start the game more than twice before reporting, copy the `logs/` folder somewhere first.

## When something looks wrong: press F12

- `F12` saves a screenshot as `logs/snap_NNN.bmp`. It also writes a `[SNAPSHOT #N]` line with the game state to `logs/latest_session.log`.
- Numbers keep counting up across restarts, so older screenshots are not overwritten.
- Press it right away, while the problem is on screen. Then write down:
  - the level;
  - what you were doing;
  - the snapshot number.
- If the game stops with a message box, the reason is in `logs/latest_session.log` (a `[FATAL]` line) and the screen is in `logs/crash_screen.bmp`. Attach both.
- If the game freezes without a message box, note the time and what was on screen. If the window still responds, press `F12` first.

## What to look for

- **Stops and freezes**:
  - a message box;
  - the window stops responding;
  - a black screen for more than about 10 seconds (loading normally takes a few seconds).
- **Graphics**:
  - missing or flickering polygons;
  - garbled or wrong textures;
  - wrong colours;
  - text or HUD cut off.
- **HD**: lines or seams at the edges of the HUD, text, sprites or the timer (compare with Classic using `F1`).
- **Widescreen**:
  - The title, loading screens and Atlas should be 4:3 with black side bars; 3D gameplay should fill 16:9.
  - Note objects popping in or out at the left and right edges, and how bad it is.
- **Classic mode**: junk or garbage at the left or right edge of the picture.
- **Sound**:
  - music or speech cutting out or looping;
  - crackling;
  - speech out of sync in cutscenes.
- **Controls**: missed or stuck inputs, camera buttons, rumble.
- **Progress**:
  - Every level change writes `[PROGRESS] level A -> B | total gems=G eggs=E` to the log.
  - A `[WARN] total gems went down` or `[WARN] total eggs went down` line means progress was lost. Report it with the level and what happened just before.
- **Speed**: slowdown or stutter. `[SLOW]` lines in the log mark slow frames.

## Save, quit and reload (once per homeworld)

Do this once in each of the four homeworlds:

1. Let the game save to the memory card. Wait until any save message is gone.
2. Note the gem and egg totals (the HUD shows them when you collect something).
3. Quit with `Esc`. Start the game again and load the save from the title screen.
4. Check:
   - you are back in the right place;
   - the gem and egg totals match;
   - eggs, gems and talked-to characters from before the save are still collected or done.
5. Compare the last `[PROGRESS]` line in `logs/previous_session.log` with the first one in `logs/latest_session.log`.

- [ ] Sunrise Spring
- [ ] Midday Garden
- [ ] Evening Lake
- [ ] Midnight Mountain

## Checklist

Level numbers match the ones in the logs.

### Sunrise Spring (homeworld 10)
- [ ] Sunrise Spring Home (10), including the opening cutscene and the first dialogue
- [ ] Sunny Villa (11), including the skateboarding section
- [ ] Cloud Spires (12)
- [ ] Molten Crater (13)
- [ ] Seashell Shore (14)
- [ ] Mushroom Speedway (15): speedway
- [ ] Sheila's Alp (16): Sheila
- [ ] Buzz's Dungeon (17): boss, Buzz
- [ ] Crawdad Farm (18): Sparx
- [ ] Save / quit / reload

### Midday Garden (homeworld 20)
- [ ] Midday Garden Home (20)
- [ ] Icy Peak (21)
- [ ] Enchanted Towers (22), including the skateboarding section
- [ ] Spooky Swamp (23)
- [ ] Bamboo Terrace (24)
- [ ] Country Speedway (25): speedway
- [ ] Sgt. Byrd's Base (26): Sgt. Byrd
- [ ] Spike's Arena (27): boss, Spike
- [ ] Spider Town (28): Sparx
- [ ] Save / quit / reload

### Evening Lake (homeworld 30)
- [ ] Evening Lake Home (30)
- [ ] Frozen Altars (31)
- [ ] Lost Fleet (32), including the skateboarding section
- [ ] Fireworks Factory (33)
- [ ] Charmed Ridge (34)
- [ ] Honey Speedway (35): speedway
- [ ] Bentley's Outpost (36): Bentley
- [ ] Scorch's Pit (37): boss, Scorch
- [ ] Starfish Reef (38): Sparx
- [ ] Save / quit / reload

### Midnight Mountain (homeworld 40)
- [ ] Midnight Mountain Home (40)
- [ ] Crystal Islands (41)
- [ ] Desert Ruins (42)
- [ ] Haunted Tomb (43)
- [ ] Dino Mines (44)
- [ ] Harbor Speedway (45): speedway
- [ ] Agent 9's Lab (46): Agent 9 (this level runs the most code through the interpreter, so watch its speed)
- [ ] Sorceress's Lair (47): first Sorceress fight, then the ending cutscenes
- [ ] Bugbot Factory (48): Sparx
- [ ] Save / quit / reload

### After the ending
- [ ] Super Bonus Round (50), including the second Sorceress fight
- [ ] Credits / epilogue cutscenes

### Minigames: at least one of each
Most of these also appear as side sections inside normal levels. Try at least one of those too.
- [ ] Sheila (Sheila's Alp, plus one Sheila section in another level)
- [ ] Sgt. Byrd (Sgt. Byrd's Base, plus one Sgt. Byrd section)
- [ ] Bentley (Bentley's Outpost, plus one Bentley section)
- [ ] Agent 9 (Agent 9's Lab, plus one Agent 9 section)
- [ ] Skateboarding (Sunny Villa, Enchanted Towers, Lost Fleet)
- [ ] Speedways: all four (15, 25, 35, 45)
- [ ] Sparx: all four (18, 28, 38, 48)

## Reporting

For each problem, send:
- the level;
- what you were doing;
- what went wrong;
- the `snap_NNN.bmp` number.

Attach `logs/latest_session.log` and `logs/previous_session.log`, and `logs/crash_screen.bmp` if there is one.

# Changelog

What changed for the user, one section per version from now on. POEFixer shows it with the update, and a release without it fails.

## 1.0.0

- New: for every counted unique kill, the enemy's buffs, debuffs and stats, resistances included, are saved to `ttk_state.log` in the plugin folder. It holds everything at the first hit and then every change, so you can see what slowed down your damage.
- Stats only have the game's internal number, not a name.

## 0.9.0

- New: for every counted unique kill, the enemy's life over the fight is saved about every 0.1 seconds to `ttk_life.log` in the plugin folder. This shows the steady damage and any pauses, not only the total time.

## 0.8.2

- Changed: only the bars of Delirium's hidden helpers are removed now. Normal monsters keep their bar, even when they stand right on a rare or unique enemy.

## 0.8.1

- Fixed: a second, smaller health bar no longer sits inside the bar of a rare or unique enemy when a lesser monster is attached to it.
- The time to kill tooltip shows the map's real name, such as Cabaret instead of MapCabaret.
- Fixed: a possible crash when the effect icons are loaded a second time.

## 0.8.0

- New: a time to kill (TTK) line above the DPS number. It shows how long the last killed enemy took, from the first damage to its death.
- Choose in the DPS tab which rarities count. Only Unique is ticked at first.
- Point at the line to see the enemy's name, rarity and map.
- Every counted kill is also written to `ttk.log` in the plugin folder, so you can compare runs.

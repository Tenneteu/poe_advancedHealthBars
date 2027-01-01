# Advanced Health Bars 1.0.0

A local POEFixer overlay with enemy life, shield, debuff icons, Wither counts and an experimental Soulrend estimate. This repository starts at 0.4.0.

![Simulated demo: editing a bar in the live preview, choosing effect icons, then health bars, debuffs, Decay, DPS and the time to kill of the last boss in a fight](docs/healthbars.gif)

## Setup

Build with MSVC x64 and the Windows SDK using build.ps1. The build downloads and checks the pinned ExamplePlugin SDK archive, or accepts -Sdk pointing at its POEFixer directory. It runs synthetic tests before copying the DLL. In POEFixer, open Plugins > Plugin Manager > Add from GitHub and enter https://github.com/Tenneteu/poe_advancedHealthBars. If upgrading from DecayProbe, disable the old plugin first and back up its bars.ini and captures folder. Copy them into Plugins/poe_advancedHealthBars before enabling this build. Reload the DLL or restart the host. Enable Show health bars in Advanced Health Bars. Avoid double drawing by disabling the host's own enemy bars.

## Effects

Open **Effects** to search the local POEFixer icon catalog by English name or ID. Use the checkboxes to control which effects appear across all health bars and previews. **Enable all** and **Disable all** affect the entire catalog, even during a search. **Restore debuffs only** restores the previous selection defaults. The separate Decay indicator and diagnostic readings are unaffected. The maximum icon count applies after filtering.

**Active on you** uses recent samples from the **You** bar, including effects you chose to hide. Keep that bar and icons enabled and visible. Entries without an icon in the catalog and internal trackers are excluded.

## Doryani’s Triumph

With **Merge duplicate health bars** enabled, the map encounter shows the mech's bar while Doryani is mounted. Both bars appear once the parts separate and their rows clear each other. Each keeps its own health, shield, Decay and effects. The rule only changes rendering for this specific pair of monster paths. DPS tracking and the boss recorder continue to see both entities.

## Delirium helpers

Delirium ties unseen attackers with their own life to rare and unique enemies. The game calls them Manifested Demons. They never get a bar. Real Delirium enemies such as Kosis and Omniphobia do, and so does every normal monster, even right on top of a boss. DPS and TTK still see the helpers. If another monster stands exactly on a rare or unique one, the pair is noted in `overlaps.log` in the plugin folder.

## Boss phase diagnostics

In the recorder, optionally enter the exact title shown on the native boss bar and click **Record boss phases** before the phase change. The recorder samples every 200 ms for up to 90 seconds, including gaps between phases. Stop after dealing damage to the transformed boss and click **Save Boss TSVs**. Two local files share a timestamp.

- **Boss-** records unique enemies acquired within 250 grid units, including new phase IDs. Compare HP, shield, Decay, effects, targeting flags and component aliases. Aliases are comparable within one sample only.
- **BossUI-** records visible boss control candidates, their text and screen rectangles. If named controls are absent, it samples a bounded set of upper-centre UI elements. This can include unrelated UI text. Review before sharing. A no_match sample means no candidate was found.

The SDK does not provide a direct link between the native bar and an entity. UI candidates are unverified. Recording leaves bar selection and DPS grouping unchanged.

## Tagged releases

Push a version tag matching the plugin version (for example `v1.0.0`) to run the Windows build and synthetic tests. GitHub Actions validates the ZIP layout and publishes it with its section of CHANGELOG.md as release notes. The workflow never needs local settings, captures or game files.

## Panels

In **Panels**, choose which windows hide all bars, debuffs and Decay. Ritual Favours, personal and guild stash, NPC vendor, standalone inventory, passive tree and Atlas are enabled by default. The Atlas setting covers both the map and Atlas Skills. The latter checks visible panel controls and the top-centre English heading. Allow up to 450 ms for detection. Ground Effects (AHB) follows this signal when its follow option is enabled. When a shop or stash opens the backpack, its own setting takes priority. Detection depends on the panel data POEFixer provides and polls at 150 ms intervals except for the passive tree, which uses the current snapshot.

The [Ground Effects fork](https://github.com/Tenneteu/poe_groundEffects) can follow these selections when both plugins are enabled in the same POEFixer instance. Only the current hide decision is shared through a Windows event scoped by process ID.

DPS stays visible and keeps tracking behind panels. When POEFixer reports a game pause, the meter freezes its damage history, display interval and idle timer until play resumes.

## DPS and debuff layout

In **Debuffs & Soulrend**, set icon size (12–48 px) and spacing (0–20 px) for both the overlay and previews. The defaults are 22 and 2 at 100% scale.

**DPS** shows average observed enemy life and energy shield loss per second in compact units such as 23.45K or 3.21M. Set **Averaging window** from 1 to 10 seconds (default 1). The meter divides damage by the full selected window, including idle time. Changing the slider uses available history immediately. **Display interval** controls how often the number refreshes, from 0.1 to 1.0 seconds (default 0.2). Tracking continues every unpaused overlay frame. Set **Idle delay** from 1 to 10 seconds (default 5). After that long without damage, the meter shows the DPS at the last damage event in red until damage resumes. The number starts above the right-hand skill bar. Adjust the centre with **From right** and **From bottom** in units scaled from 1440p. Turn off **Show DPS** to clear history and skip tracking and drawing entirely. The main overlay must be enabled.

The meter uses the health bar duplicate rules independently of visual merging and group visibility. A monster leaving the snapshot does not count as a kill. Losses between samples, regeneration, shield modifiers and other damage sources can affect this estimate. The SDK provides no per-hit attribution here.

## Animated groups

Under **You**, **Ignore reserved life** uses available life for bar fill, text and damage filtering. Adjust **Reserved life** from 0% to 100% to switch to manual mode. Ctrl-click to type an exact percentage. For example, 66.25% leaves 735 out of 2,178 life. Manual mode rounds to the nearest point with a minimum of 1. Enable **Automatic reservation** to use SDK values again. Auto assumes hundredths of a percent plus flat reservation. Missing or inconsistent data falls back to full maximum life.

Click an animated preview to open Appearance for that group. Previews use the game overlay scale and wrap to additional rows as needed. They show bar styles even in Debuffs only mode. Sample debuffs show stacks, timers and icon offsets. Enemy samples build Decay while life falls. Debuffs only still hides bars during gameplay. Disabled groups stay selectable. Configure visibility, damage filtering, life, shield, frame, size, segments, offset, labels and colours per group. You can also show your own mana. The four enemy groups start enabled.

Minions includes friendly monsters regardless of owner. Party uses a local list of exact character names and does not verify party membership. You uses the local player. These three groups default to off.

Behaviour controls towns, hideouts, scaling, text, movement, damage trails, fades and culling markers. Smoothing defaults to off. Disable Use model height to set a fixed world height. Reset thresholds restores 30/20/10/5 percent for Normal through Unique. These are configurable visual guides. Hidden monsters filters by metadata path across area levels.

Vertical offset starts at 0 for each group. This places bars 150 px above the projected model anchor before bar and resolution scaling. Positive values move up. Use -150 to align with the model anchor. The preview shows adjustments relative to the shared baseline. Old offsets of 8 become 0, and custom offsets keep their difference from 8. Debuff spacing is unchanged.

Existing display preferences migrate on load. Reset all restores display defaults and clears the party and hidden lists after confirmation. Recordings remain on disk.

## Reading the bar

**Decay display** applies to all enemy groups. Choose Off, Separate bar or Life bar threshold. The threshold requires Life and always uses estimated stored damage divided by maximum life. For example, 8,000 estimated damage against 20,000 maximum life places the marker at 40%. It brightens once remaining life falls to 8,000 or less. A gold tip indicates estimated single-application coverage without energy shield. The regular Culling Strike setting is independent.

The purple strip estimates the bonus from stored Decay as a proportion of remaining life. Bright purple means estimated coverage reaches 100%. Gold means one debuff duration can theoretically cover current HP with no shield. The strip uses ~ for estimates. A ? means the tracker is present without a usable amount. No indicator guarantees a kill.

The estimate multiplies stored Decay by the selected bonus damage per point, a manual target multiplier and the remaining fraction after a safety margin. Gold additionally caps usable Decay at consumption per second times debuff duration. The two provisional profiles assume a particular level 21 setup. Choose normal or 10 Demonflame manually. Current gear, resistance, curses, Wither, immunity, temporary buffs, ongoing generation and recovery are not automatically modeled. Shield is separate. Switch off coverage to show stored duration instead.

## Time to kill

The **TTK** line shows how long the last killed enemy took. In the **DPS** tab, turn it on or off and tick the rarities that count. Only Unique is ticked at first. Point at the line in game to see name, rarity and map. The line sits above the DPS number and keeps its last result when you change maps. It is empty again after a restart.

- The time starts with the first life or shield the enemy loses, from any source. It ends when its life reaches 0 or when it disappears within 90 grid units of you, which is how most deaths look in the game data.
- Phases in which an enemy cannot be damaged count. A paused game does not.
- If a boss leaves and returns as the same entity, the time goes on. A phase that spawns a new entity is timed on its own.
- Your own death or leaving the area starts over.
- An enemy that dies in one hit may not be counted. The game data updates about every 0.1 seconds, which is also the accuracy.

Names come from POEFixer's English text catalog. Rare monsters show their monster type. Every counted kill is added to `ttk.log` in the plugin folder, up to 1 MB. It also lists how long a unique enemy could not be targeted.

For unique kills, `ttk_life.log` next to it holds the enemy's life and shield about every 0.1 seconds of the fight. `time` and `id` match the line in `ttk.log`. At 5 MB it is moved to `ttk_life.old.log`, which replaces the older one.

`ttk_state.log` holds the same enemy's buffs, debuffs and stats: everything at the first hit, then only what changes. Stats only have the game's internal number, which can move with a game patch. Resistances are among them. The last lines of each kill show how long the reading took.

## Debuffs only

Keep Show health bars enabled and select **Debuffs only** under Debuffs & Soulrend. The overlay displays tracked icons, stacks and optional timers. Enemies without tracked debuffs have no row. Switch the mode off to restore your previous bar settings.

**Debuff vertical offset** moves the icon row independently of the overall vertical offset in either mode. Positive values move up and negative values move down. The range is −120 to +180 pixels at 100% scale. Start at zero and adjust the row above the built-in bars.

## Movement

Refresh render positions each frame requests a current position from the SDK once per visible bar. Invalid or implausible readings fall back to the snapshot. Predict motion between updates bridges repeated screen positions for up to 55 ms of forward motion, capped at 40 pixels. The correction fades if movement stops. Both settings default to on. Disable prediction first if the bars overshoot on turns. Disable render refresh if dense encounters reduce performance.

## Overlapping enemies

With grouping enabled, entries sharing Life and Render components, path, rarity, life and shield produce one bar even when coordinates drift. Missing component pairs fall back to matching world and grid coordinates. The overlay prefers the player’s target, then targetable and highlightable entities, then available buff and stat components. The lowest ID breaks ties. Only the chosen ID receives normal buff and stat sampling for that group. The choice is provisional. Independent enemies can overlap, and differing values separate them again.

To investigate, enable **Record overlapping group** and select one matching row before attacking. Target the enemy, apply Decay, and let the group move or die. Stop and choose **Save Group TSV** before reloading. The recorder follows the initial nearby matches at up to 10 samples per second, even after they separate. Only this diagnostic mode samples all members together. An asterisk marks the preferred candidate. Missing rows have present=0. Equal nonzero component group numbers indicate shared components within one sample only. No addresses are saved.

## Recording

Select an enemy to record. Skill-only mode omits enemy data. Capture a baseline before applying Soulrend and allow the debuff to expire. Stop and save TSV before resetting or reloading. The plugin records enemy effects and stats, local player effects and selected skill sets, up to 40 target samples per second for 45 seconds or 32 MiB. Captures and settings stay local. The calibration button estimates consumption only from clean falling intervals without active generation. It does not measure damage multipliers.

## Testing

ProbeTest.exe uses a mock host. For optional replay, run it from an isolated test directory with the Plugins tree, passing the plugin directory and TSV file paths as arguments. The test writes a synthetic capture locally. Live rendering and combat estimates require in-game validation.

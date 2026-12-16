# Advanced Health Bars 0.4.1

A local POEFixer overlay with enemy life, shield, debuff icons, Wither counts and an experimental Soulrend estimate. This repository starts at 0.4.0.

## Setup

Build with MSVC x64 and the Windows SDK using build.ps1. The build downloads and checks the pinned ExamplePlugin SDK archive, or accepts -Sdk pointing at its POEFixer directory. It runs synthetic tests before copying the DLL. In POEFixer, open Plugins > Plugin Manager > Add from GitHub and enter https://github.com/Tenneteu/poe_advancedHealthBars. If upgrading from DecayProbe, disable the old plugin first and back up its bars.ini and captures folder. Copy them into Plugins/poe_advancedHealthBars before enabling this build. Reload the DLL or restart the host. Enable Custom enemy health bars in Advanced Health Bars. Avoid double drawing by disabling the host's own enemy bars.

## Reading the bar

The purple strip estimates the bonus from stored Decay as a proportion of remaining life. Bright purple means estimated coverage reaches 100%. Gold means one debuff duration can theoretically cover current HP with no shield. All damage predictions carry a ~. A ? means the tracker is present without a usable amount. No indicator guarantees a kill.

The estimate multiplies stored Decay by the selected bonus damage per point, a manual target multiplier and the remaining fraction after a safety margin. Gold additionally caps usable Decay at consumption per second times debuff duration. The two provisional profiles assume a particular level 21 setup. Choose normal or 10 Demonflame manually. Current gear, resistance, curses, Wither, immunity, temporary buffs, ongoing generation and recovery are not automatically modeled. Shield is separate. Switch off coverage to show stored duration instead.

## Recording

Select an enemy to record. Skill-only mode omits enemy data. Capture a baseline before applying Soulrend and allow the debuff to expire. Stop and save TSV before resetting or reloading. The plugin records enemy effects and stats, local player effects and selected skill sets, up to 40 target samples per second for 45 seconds or 32 MiB. Captures and settings stay local. The calibration button estimates consumption only from clean falling intervals without active generation. It does not measure damage multipliers.

## Testing

ProbeTest.exe uses a mock host. For optional replay, run it from an isolated test directory with the Plugins tree, passing the plugin directory and TSV file paths as arguments. The test writes a synthetic capture locally. Live rendering and combat estimates require in-game validation.

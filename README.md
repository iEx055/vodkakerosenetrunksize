# Trunk Capacity for Kerosene

A GTA VI story-mode addon that lets you inspect a car’s stash-bag trunk and try larger capacities in-game on VODKA.

A vibe-coded experiment by Codex, with help from a human tester.

Copy `TrunkCapacity.asi` next to `Kerosene.asi` with the game closed. On build **1.0.2.1 (1794606036)**, sit in a car with an empty trunk and open **Kerosene → Addons → Trunk Capacity**. Choose **Inspect current trunk**, then try 4, 6, 8, 10, or **16 bags (experimental)**. Use **Restore stock capacity** after emptying the trunk.

This version changes one live trunk definition at a time. Use a disposable story slot while testing. The addon writes no save files itself, but the game can save items stowed during a session. The 16-slot option requires a matching entry in the live item catalog. A stash-bag duplication issue was reported and its cause is unconfirmed.

**Empty stash trunk (experimental)** previews the stash-slot item count. Select it again within eight seconds to remove those items and their loot, then reopen Storage. In a VODKA playtest the game accepted the removal and the trunk later passed the empty-trunk check. This does not establish that the cleanup fixes every duplication glitch.

To build the addon, run `build-trunk.cmd` with the Visual Studio C++ Build Tools installed. [Kerosene addon documentation](https://kerosene.gg/docs/addons/)

## Reuse and updates

Feel free to use, change, share, or build on the code in your own projects. This was an experiment, so I probably won’t update this repository. If you want to keep it going, feel free to fork it.

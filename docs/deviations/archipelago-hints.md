# Archipelago: in-game hints

An Archipelago seed carries the same `hints` object a normal Ship2Ship seed does, so the games treat it the same way:
OoT's gossip stones, Ganondorf, the warp songs, the Temple of Time altar and the NPC item hints, MM's gossip stones and
its other hint settings, and the hint tracker. Without that object OoT forces its hint settings off
(`SOH_SetComboHintsPresent(0)`, `OTRGlobals.cpp`) and MM's stones draw only from MM's own checks.

The oracle's `finalize` writes the object (`ComboRandoHeadless.cpp` `buildHints`, `CrossHints.h` `Generate`) from the
slot's placements and the settings the slot was opened with (`oot_settings`, `mm_settings`). The same seed gives the same
hints: the RNG is `masterSeed ^ tag`, as for a normal seed.

## What a seed knows

A seed is one slot's. It knows its own world, so every hint is about a check of this world:

- **A check that holds another player's item** is hinted as that item with its owner, as the seed names it for the
  game ("Player2's Hookshot"; `ApShownName`). The placement behind it is native junk, which a hint never names.
- **An item of this slot that is not at any check of this world** is in another world. The seed cannot say where, so
  every hint that names a location for it says "another world": Ganondorf's, Sheik's, the boss-key, Saria, Mido, Dampé,
  Greg and fishing-pole hints, the altar's rewards, and MM's NPC hints (`hints.mm.itemLocations`).
- Only another player's **advancement** item is hinted as content. Filler, useful and trap items are not, except where a
  hint is about a fixed check whatever it holds (the always-hint checks).

## Requiredness: Way of the Hero and Foolish

The in-game generator finds the required items by taking each advancement item out of the finished seed and walking it
again. In a slot the walk cannot be run as it is: items of this slot sit in other worlds, so the walk never wins.

- **Way of the Hero** (and the "named item" hints, which pick a required item): the walk **starts with every item of this
  slot that no check of this world holds** (`ItemsOutsideWorld`, the pare-down's `startItems`). An item it then calls
  required is required whatever else arrives, so these hints never lie. They name fewer areas than a normal seed's,
  because an item whose job another item could do is not required.
- **Foolish: left out.** Calling an area foolish says that nothing in it is needed. For an item of this slot the walk can
  only say "not needed even with every outside item in hand", and an item can pass that test only because an item from
  another world could do its job (three of five dungeon rewards for the bridge, any 50 Gold Skulltula tokens), which may
  not arrive until this item has been found. So a slot has no Foolish hints, and the stones carry the other kinds.
- **If the walk still cannot win** even with every outside item (`RequirednessResult::baselineWon` is false), the Way of
  the Hero and named-item hints are left out too and the stones are filled with the other kinds. `comborando`
  says so on stderr.

## Left as it was

- A slot's own items in other worlds are never located (no "your Hookshot is in Player2's Water Temple"): the seed has no
  record of it. Archipelago's own `!hint` does that, and shows in the console and the hint tracker.
- The requiredness of items for **other** players' goals is not computed: another player's item is hinted for what it
  is and who owns it, never as required.
- A slot's start inventory counts as an item in another world, so a hint about an item that was given at the start says
  "another world".

## What is tested

- `combo/tests/ComboApHintsTest.cpp` (`comboApHintsTest`, run by CI): another player's item is hinted with its owner and
  its junk stand-in never is; filler is not hinted; an always-hint check names the other player's item; a normal seed
  hints foolish areas and a slot does not; a required item makes its area Way of the Hero; items in other worlds are named; the same seed gives the same hints, and a slot with nothing of another
  player's gives a normal seed's hints; the pare-down is optimistic about outside items and reports a lost baseline;
  `ItemsOutsideWorld`.
- `scripts/ap/ap_generate.py` checks every generated slot for both games' hints and for another player's advancement
  items among them.

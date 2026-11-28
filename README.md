# Hearthbrew

Brew potions by hand at Skyrim's alchemy lab, in SE, AE and GOG. A sibling of Hearthcooking: the same renderer,
overlay and input, and the game's own meshes wherever your load order has them.

Brew a potion at an alchemy lab as always: pick the ingredients in the game's own menu and make it. Then:

- **Quick Brew** keeps the game's own potion, as it is.
- **Brew by Hand** opens the lab, drawn over the paused game, where you make it yourself. How well you brewed it goes
  in front of its name, from *Failed Poison of Paralysis* to *Master Poison of Paralysis*.

The game still does everything it always does (your Alchemy skill, perks and Fortify Alchemy, the ingredients used up,
the effects learnt, the skill raised); brewing by hand only changes how strong the potion you get is, never which
effects it has. Every ingredient and effect in your game is used as it is, the game's own and any mod's.

## Brewing

| Step | What you do | What you read it from |
| --- | --- | --- |
| Grind | Drag an ingredient into the mortar, hold the pestle and grind in circles. Petals and leaves want a coarse grind, caps and flesh medium, roots, bone, scales and crystals fine. Past it the powder turns to paste. Drag the mortar over a dish to tip it out. | The powder in the mortar |
| (or juice) | Berries and grapes are juiced: drag them into the juicing bowl (front left, with a pestle of its own), crush them with it (the more you crush, the more juice), then drag the bowl by its rim over a dish to tip the juice in. | The berries crushed flat in their juice |
| (or not) | Eggs, oils, blood, venom, ichor, ectoplasm, fat, honey, jelly and sap need no grinding: drag them straight onto a dish, cracked or poured. Dusts, salts and bone meal are powders already: straight onto a dish too. Only what's ground is judged on its grind. | |
| Chop | Mushrooms and fungus, hearts, flesh, ears, eyes, toes, tails and hides are chopped, not ground: drag one onto the cutting board, pick up the knife and draw it back and forth across it. Each stroke that comes down somewhere new cuts it (the cut faces show what's inside: a mushroom's pale flesh, a heart's dark muscle). Tip the board into the stone mortar at the back and mash the pieces to a smooth paste with its pestle, then scrape the paste into a dish. | The pieces, then the paste |
| Heat | Drag lumps of charcoal from their dish into the brazier's pan under the flask and light them: cast a fire spell you know at them (Flames, Firebolt ..., for its magicka), or hold the taper's end in the candle's flame and then over the coals. Wind the pan up its notched post toward the flask for more heat, down for less; pump the bellows for a quick flare. The coals take a few seconds to catch and slowly burn down, so add more as it goes. Bring the water to a simmer and keep it there. | The bubbles and the steam, the coals' glow |
| Measure and add | Carry each dish over the flask's neck to pour a dose (about two thirds of the dish), hardest first, each once the last has gone into the water. Not into cold water. | The colour swirling into the water |
| Steep | Keep it at a simmer while it steeps. | The colour deepening |
| Distil | Click the alembic's head to seat it on the neck, and bring up the heat. The first drops off the spout are cloudy (the heads), then it runs clear (the heart), then cloudy again (the tails). Slide the vial under for the clear heart only. Too much heat muddies it. | The drops at the spout |
| Stopper | Stopper the vial. | |

A heat gauge stands beside the flask (cold, simmer, distil, too hot; `TempMeter = 0` in the INI to read it from the
bubbles and the steam alone). Right-click puts back what you're holding,
H shows how to brew, Tab stops brewing (you keep the game's own potion).

## The ranks

| Rank | Example | Strength, duration and price |
| --- | --- | --- |
| Failed | Failed Poison of Paralysis | -5% |
| Apprentice | Apprentice Poison of Paralysis | +5% |
| Adept | Adept Poison of Paralysis | +10% |
| Expert | Expert Poison of Paralysis | +15% |
| Master | Master Poison of Paralysis | +20% |
| (Quick Brew) | Poison of Paralysis | the game's own |

Each step counts (the grind, the measure, the order, the heat, the steep), and the cut most of all: a potion can rank
no higher than the clearness of what's in the vial allows. When you stopper the vial, the card shows how each step
went and what to do better next time. The bonus sits on top of everything the game already does. `MaxBonus` in the
INI sets what a Master earns (the other ranks are steps up to it), `FailedPenalty` what a Failed brew loses, and
`[Names]` the words for each rank.

`Hearthbrew.esp` (a light plugin, ESL-flagged) holds 500 empty potions. The first time you brew a potion of a given
strength by hand, one of them is made into it (its name with the rank in front, the brewed potion's bottle, its
effects stronger or weaker, its value, the merchants' keyword), and the SKSE co-save keeps what each one is, so they
stay what they are across saves.

## The lab's things

The lab uses the game's own meshes wherever your load order has them: the table, wooden bowls for the dishes and the
slop dish under the spout, a candle (or an oil lamp) to light the taper at, a cutting board and a knife, the game's charcoal for the coals; nothing else is set about. The mortar and pestle
are Hearthbrew's own (granite and turned wood: the game's are one mesh, its pestle part of the bowl), as is the cork.
The vial is the brewed potion's own bottle, by the mesh your load order gives it (so a potion replacer's bottle is the
one you fill, and the one you get): empty glass above the level, the potion itself below it. A part of it named for
its cork is left off until it's stoppered. `PotionBottle = 0` in the INI uses Hearthbrew's own vial instead. The ingredients are drawn from their own meshes; if one has nothing the lab can draw, every
other mesh carrying the ingredient's name is tried (an item's, a static's, the plant it's picked from) and the one that
shows is kept in `[Ingredients]` in the INI (a stand-in only if none does); one that comes in a bowl of its own (bone
meal) is set out as its own dish. They're found when the game starts, by item name
and mesh file name, and fitted into the space the lab gives each one. Anything not found uses Hearthbrew's own mesh
(the brazier, its post and the bellows, the taper, the stand, the round glass flask and the alembic). `Hearthbrew.log` lists what was
picked and what else could have been; `[Meshes]` in the INI sets any of them by hand.

## Translations

Every line the lab shows is written in English in the code (`Tr("...")`, `TrF("... {} ...", x)`, `N_("...")`) and
looked up in `Data\SKSE\Plugins\Hearthbrew\Translations\Hearthbrew_<LANGUAGE>.txt` (the game's `sLanguage`, or
`[General] Language` in Hearthbrew.ini), one `English<TAB>translation` per line, UTF-16 LE or UTF-8. `{}` gaps can be
numbered (`{0}`, `{1}`) to change their order. The template, `assets/translations/Hearthbrew_ENGLISH.txt`, is made from
the code by `python3 tools/translations.py`; CI fails if it's out of date. Letters beyond Latin-1 (in the translation or
in the game's own ingredient and potion names) are merged into the fonts from a Windows font that has them.

## How it's built

- `src/sim/Lab` - the rules, plain C++ with no game code: the grind, the brazier and the flask's heat, the powders going
  into the water, the steep, the alembic, the distillate's heads, heart and tails, and the rank. Tested by
  `tests/lab_test.cpp`, which plays careful and careless alchemists by script.
- `src/plugin` - the SKSE plugin. `Brew` runs the lab and its interface, `Potions` watches the alchemy lab and makes the
  ranked potions, `Kit` finds the game's meshes for the lab's things, `Scene` and `Render3D` draw the lab with
  Hearthcooking's renderer.
- `tools/make_meshes.py` makes Hearthbrew's own meshes and textures (the fallbacks; nothing of Bethesda's ships, and
  the layout is read from `src/sim/Lab.h`), `tools/make_sounds.py` synthesizes the sounds.

Built by CI on Windows: every push runs the tests and compiles the plugin; running the workflow by hand publishes the
package to the `dist` branch.

```
g++ -std=c++20 -O2 -o build/lab_test tests/lab_test.cpp src/sim/Lab.cpp && ./build/lab_test
```

Requires SKSE64 and Address Library for SKSE Plugins. SKSE Menu Framework is optional (settings page); everything is
also in `Hearthbrew.ini`. One DLL for SE 1.5.97, AE 1.6.x and 1.7.104 (SKSE 2.3.x), Steam and GOG, as Hearthcooking.
Not for Skyrim VR.

## Credits

- Interface fonts: Barlow Condensed, IM Fell English, Fondamento (SIL Open Font License, see `assets/fonts`).
- Settings page: SKSE Menu Framework header (MIT).
- Sounds: "chex - in mortar and pestle" by Anthousai (freesound.org/s/398762, CC BY) and "small bellows" by
  mrthomas2000 (freesound.org/s/542921, CC BY), cut and levelled; "Egg crack" by OpenWindow_2023_Group_14
  (Liora Caplan), freesound.org/s/708312, CC BY 4.0, trimmed and converted (as in Hearthcooking); fire, simmer, boil,
  knife, glass, crushing, lighter, drops, charcoal, cork, stopper, pouring and mashing recorded by Joseph Sardin,
  BigSoundBank.com (CC0); the rest synthesized by `tools/make_sounds.py`.
- The renderer, overlay and input plumbing come from Hearthcooking and Skyrim Yacht.

GPL-3.0 (LICENSE.txt).

# Hearthbrew

Brew potions by hand at Skyrim's alchemy lab. A sibling of Hearthcooking: same renderer, overlay and input, the game's
own meshes wherever your load order has them.

Use an alchemy lab and pick your ingredients in the game's own menu as always. Then:

- **Quick Brew** makes the game's own potion, as if Hearthbrew weren't installed.
- **Brew by Hand** opens the lab drawn over the paused game, where you make it yourself. How well you brewed it goes
  in front of its name, from *Failed Poison of Paralysis* to *Master Poison of Paralysis*, and each rank is stronger
  than the game's own. A Failed brew is simply as strong as the game's: brewing by hand never makes anything worse.

Every ingredient and effect in your game is used as it is (the game's own and any mod's). Hearthbrew only changes how
strong the potion you make is, never which effects it has.

## Brewing

| Step | What you do | What you read it from |
| --- | --- | --- |
| Grind | Turn the pestle round the mortar for each ingredient. Petals and leaves want a coarse grind, caps and flesh medium, roots, bone, scales and crystals fine. Past it the powder turns to paste. | The powder in the mortar |
| Heat | Turn the burner's knob to bring the flask of water to a simmer, and keep it there. | Its bubbles and the vapour in the alembic |
| Measure and add | Pour a measured dose of each powder into the flask, hardest first, each once the last has gone into the water. Not into cold water. | The colour swirling through the water |
| Steep | Keep it simmering while it steeps. | The colour deepening |
| Distil | Turn the flame up. The first drops off the alembic are cloudy (the heads), then it runs clear (the heart), then cloudy again (the tails). Slide the vial under for the clear heart only. Too much flame muddies it. | The drops at the spout |

There are no gauges: as in Hearthcooking, you read the lab from the lab.

## The ranks

A potion brewed by hand is named for how well it was made; one from Quick Brew keeps the game's own name
(*Poison of Paralysis*), so you can always tell your own work from the game's.

| Rank | Example | Strength, duration and price |
| --- | --- | --- |
| Failed | Failed Poison of Paralysis | the game's own |
| Apprentice | Apprentice Poison of Paralysis | +5% |
| Adept | Adept Poison of Paralysis | +10% |
| Expert | Expert Poison of Paralysis | +15% |
| Master | Master Poison of Paralysis | +20% |

Each step counts (the grind, the measure, the order, the heat, the steep), and the cut most of all: a potion can rank
no higher than the clearness of what's in the vial allows. When you stopper the vial, the recipe card shows how each
step went and the rank it earned. The bonus sits on top of everything the game already does (your Alchemy skill,
perks, Fortify Alchemy). `MaxBonus` in the INI sets what a Master earns (the other ranks are steps up to it), and
`[Names]` the words for each rank.

## How it's built

- `src/sim/Lab` - the rules, plain C++ with no game code: the grind, the burner and the flask's heat, the powders going
  into the water, the steep, the distillate's heads, heart and tails, and the rank it earns. Tested by `tests/lab_test.cpp`,
  which plays careful and careless alchemists by script.
- `src/plugin` - the SKSE plugin (to come): the menu over the alchemy lab, the lab scene with Hearthcooking's renderer,
  and the rank's name and bonus on the potion the game makes.

```
g++ -std=c++20 -O2 -o build/lab_test tests/lab_test.cpp src/sim/Lab.cpp && ./build/lab_test
```

For SE 1.5.97, AE 1.6.x and 1.7.104 (SKSE 2.3.x) on Steam and GOG, one DLL, as Hearthcooking. Not for Skyrim VR.

GPL-3.0 (LICENSE.txt).

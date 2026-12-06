Hearthbrew - brew potions by hand in Skyrim SE, AE and GOG
==========================================================

Needs: SKSE64, Address Library for SKSE Plugins. Enable Hearthbrew.esp (a light plugin). Optional: SKSE Menu Framework (in-game settings).

Brew a potion at an alchemy lab as always. Then:
  - Quick Brew: the game's own potion, as it is.
  - Brew by Hand: the lab opens and you make it yourself. It comes out named for how well it went:
    Failed (-5%), Apprentice (+5%), Adept (+10%), Expert (+15%) or Master (+20%) -
    "Master Potion of Restore Health".

Controls in the lab
  Left button      hold to pick up or turn, let go to put down; drag the flask's stopper to its mouth to seal it
  Right button     put back what you're holding
  Left / Right     how many potions at once (asking card, up to 5)
  H                how to brew
  M                the sound panel: a slider for every sound
  Tab / Esc        stop brewing (you keep the game's own potion)

Controller
  Left stick       the pointer (right stick: finely)
  A / RT           pick up, hold, grind; let go to put down
  LT               put back what you're holding
  LB               pump the bellows
  RB               Brew by Hand, Done
  X                how to brew      View: the sound panel      Y / B: stop brewing

Settings: Data\SKSE\Plugins\Hearthbrew.ini (or SKSE Menu Framework > Hearthbrew).
Set Enabled = 0 to switch it off and get the game's own alchemy back.
The lab uses your game's own meshes wherever it finds them; Hearthbrew.log lists what it picked.

Ingredients from other mods
  Every ingredient works. Hearthbrew works out how to prepare each one (grind, chop, crush to a paste, pour, squeeze)
  from its name, then from its mesh's file name. Recipes a mod adds at the alchemy lab bring their water, oils and
  salts into the flask too. When it can only guess, Hearthbrew.log says so and gives the line to set it by hand in
  Data\SKSE\Plugins\Hearthbrew\Ingredients\ (any .ini there; see Hearthbrew_Ingredients.ini for how).

Translations
  Every word the lab shows can be translated. Hearthbrew reads Data\SKSE\Plugins\Hearthbrew\Translations\
  Hearthbrew_<LANGUAGE>.txt for your game's language (KOREAN, FRENCH, GERMAN, RUSSIAN, CHINESE, JAPANESE, POLISH,
  SPANISH, ITALIAN...), or the one set by Language in Hearthbrew.ini's [General]. Hearthbrew_ENGLISH.txt there is the
  template: copy it, rename it, and write each line's translation after its TAB. Its first lines tell you how.
  Ingredient and potion names are your game's own, so they're already in your language. Letters beyond Latin
  (Korean, Chinese, Japanese, Cyrillic...) are drawn from a Windows font that has them.
  In game, SKSE Menu Framework > Hearthbrew > Language > Reload the translation picks up changes without a restart,
  and Hearthbrew.log lists every line the lab showed that isn't translated yet. Translators are welcome to share
  their files as their own mods.

Sounds
  - The pestle grinding: "chex - in mortar and pestle" by Anthousai, https://freesound.org/s/398762/ ,
    licensed under Creative Commons Attribution (CC BY). Cut into single crunches and levelled.
  - The bellows: "small bellows" by mrthomas2000, https://freesound.org/s/542921/ ,
    licensed under Creative Commons Attribution (CC BY). Cut into single pumps and levelled.
  - The egg cracking: "Egg crack" by OpenWindow_2023_Group_14 (Liora Caplan), https://freesound.org/s/708312/ ,
    licensed under Creative Commons Attribution 4.0 (CC BY 4.0). Trimmed and converted.
  - The coals' fire, the simmer and the boil, the knife on the board, glass set down, the berries crushed, the
    lighter, the drops, the charcoal, the cork, the flask's stopper, the liquid poured in and the mashing: recordings by
    Joseph Sardin, BigSoundBank.com (CC0, public domain). Cut, looped and levelled.
  - The rest are made by Hearthbrew.

Source and licence: GPL-3.0 (LICENSE.txt in this folder).

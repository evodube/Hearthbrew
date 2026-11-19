Hearthbrew - brew potions by hand in Skyrim SE, AE and GOG
==========================================================

Needs: SKSE64, Address Library for SKSE Plugins. Enable Hearthbrew.esp (a light plugin). Optional: SKSE Menu Framework (in-game settings).

Brew a potion at an alchemy lab as always. Then:
  - Quick Brew: the game's own potion, as it is.
  - Brew by Hand: the lab opens and you make it yourself. It comes out named for how well it went:
    Failed (-5%), Apprentice (+5%), Adept (+10%), Expert (+15%) or Master (+20%) -
    "Master Potion of Restore Health".

Controls in the lab
  Left button      hold to pick up or turn, let go to put down; click the alembic's head to seat or lift it
  Right button     put back what you're holding
  H                how to brew
  M                sound on/off
  Tab / Esc        stop brewing (you keep the game's own potion)

Settings: Data\SKSE\Plugins\Hearthbrew.ini (or SKSE Menu Framework > Hearthbrew).
Set Enabled = 0 to switch it off and get the game's own alchemy back.
The lab uses your game's own meshes wherever it finds them; Hearthbrew.log lists what it picked.

Source and licence: GPL-3.0 (LICENSE.txt in this folder).

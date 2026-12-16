// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

#include "../sim/Lab.h"

// The potions: what the game just brewed, the ingredients that went into it, and the hand-brewed potion that takes its
// place.
//
// The game brews as it always does (your skill, perks and Fortify Alchemy, the ingredients used up, the effects learnt,
// the skill raised). Brewing it by hand then swaps that potion for one of the same effects, as much stronger and longer
// as the rank earned (or weaker, if it Failed), named for its rank ("Master Poison of Paralysis"): one of the empty
// potions in Hearthbrew.esp, made into it (as Hearthcooking's dishes), kept whole in the SKSE co-save. Quick Brew leaves
// the game's own.
namespace Potions
{
	// How an ingredient's made ready: ground in the mortar, or (a liquid, or a powder already) straight into a dish
	enum class Prep
	{
		Grind,
		Liquid,  // an egg cracked, an oil or blood poured
		Powder,  // a dust, salts, bone meal: tipped in as it is
		Juice,   // berries, grapes: squeezed in a dish, the juice poured
		Chop     // mushrooms, hearts, flesh: chopped with a knife on the board
	};

	struct Ingredient
	{
		RE::TESBoundObject* form = nullptr;  // (an ingredient; or a mod recipe's water, oil, salt ...)
		std::string         name;
		std::string         model;     // meshes\-relative
		double              hardness = 0.5;  // 0 a petal .. 1 a bone (how fine it grinds, how long it steeps)
		Prep                prep = Prep::Grind;
		float               colour[3]{ 0.8f, 0.6f, 0.25f };  // a liquid's colour in its dish
		bool                powderKnown = false;              // its ground colour is known (else from its own skin)
		bool                paste = false;                    // crushed to a paste, not a powder (garlic)
		bool                bulb = false;                     // a head that breaks into its cloves first (garlic)
		float               powder[3]{ 0.86f, 0.82f, 0.72f };  // the colour it grinds to (garlic ivory, deathbell violet ...)
	};

	struct Brew
	{
		RE::AlchemyItem*        potion = nullptr;  // what the game made
		std::string             name;              // its name
		bool                    poison = false;
		std::vector<Ingredient> ings;              // what went into it (two or three)
		float                   colour[3]{ 0.8f, 0.3f, 0.25f };  // the brew's colour in the flask
	};

	void OnDataLoaded();  // starts watching the alchemy lab
	void HushCraftSound(bool a_on);  // the game's potion-made sound held back (the crafting menu open, Hearthbrew on)
	void PlayCraftSound(bool a_poison);  // ... and played when the potion really is made
	void SetOnBrewed(std::function<void()> a_fn);  // called (main thread) a frame after the game brews a potion at a lab

	// The potion the game just brewed at an alchemy lab, and its ingredients; false if there's none waiting
	bool TakeWaiting(Brew& a_out);

	// Swaps the player's newly brewed potion for the hand-brewed one at a rank; returns what was given (the game's own
	// if it couldn't be made) and its name
	RE::AlchemyItem* Give(const Brew& a_brew, hb::Rank a_rank, std::string& a_name, int a_count = 1);

	// Brewing several at once (the same recipe, the same rank): how many the pack holds the ingredients for, the one
	// already brewed included (1 .. kMaxBatch); and taking the ingredients for the extra ones
	inline constexpr int kMaxBatch = 5;
	int  MaxBatch(const Brew& a_brew);
	void TakeBatch(const Brew& a_brew, int a_extra);
	void GiveExtraPlain(const Brew& a_brew, int a_extra);  // (Quick Brew: more of the game's own)
	// Alchemy experience, as a share of what the game gives for brewing this potion once
	void AwardXp(const Brew& a_brew, double a_share);
	// character level experience, straight to the level (as a skill going up gives it)
	void AwardLevelXp(float a_points);

	// The bottle a brewed potion goes in: the one the game's (or a potion mod's) own potion of the same kind (its
	// strongest effect, potion or poison) comes in, the simplest of them; else the brewed one's own. A brewed potion
	// takes a generic bottle from the game, where bottle mods give each kind of potion its own.
	std::string BottleFor(const RE::AlchemyItem* a_potion);
	// The game's own brewed potions (Quick Brew, or Hearthbrew off) put in that bottle too: as they're brewed, and
	// those in the pack when a game loads (the game gives them back its generic bottle)
	void Dress(RE::AlchemyItem* a_potion);
	void DressPack();

	double Hardness(const std::string& a_name);
	double Hardness(const std::string& a_name, bool& a_known);  // known: its name said (else middling)
	bool   EspLoaded();  // Hearthbrew.esp is in the load order (its empty potions are the ranked ones)
	Prep   PrepOf(const std::string& a_name, float (&a_colour)[3]);
	Prep   PrepOf(const std::string& a_name, float (&a_colour)[3], bool& a_known);  // known: its name said
	Prep   PrepOfModel(const std::string& a_model, float (&a_colour)[3], bool& a_known);  // by its mesh's file name
	double HardnessOfModel(const std::string& a_model);  // -1: nothing to go by
	bool   PasteOf(const std::string& a_name);  // crushed to a paste in the mortar (garlic, roots, moss, honeycomb ...)
	bool   PowderColour(const std::string& a_name, float (&a_out)[3]);  // what it grinds to, if it's known

	// SKSE co-save: which created potions are ours, and their names
	void Save(SKSE::SerializationInterface* a_intfc);
	void Load(SKSE::SerializationInterface* a_intfc);
	void Revert();
}

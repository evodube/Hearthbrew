// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// The lab's things, from the game's own meshes wherever the game has one: the table, the mortar and pestle, the dishes,
// the burner (an oil lamp or a candle), the flask, the slop bucket, and clutter set about. Each is found in the
// player's load order when the game starts (by the item's name and the mesh's file name, as Hearthcooking finds its
// kitchen), fitted into the space the lab gives it, and logged; anything the game doesn't have uses Hearthbrew's own
// mesh. Any of them can be set in Hearthbrew.ini ([Meshes]). The ingredients and the potion are always their own.
namespace Kit
{
	enum class Role
	{
		Table,
		Mortar,
		Pestle,
		Dish,
		Burner,
		Flask,
		Slop,
		Vial,
		Knife,  // the knife and the cutting board, for what's chopped (mushrooms, hearts, flesh)
		Board,
		Count
	};

	struct Mesh
	{
		std::string path;             // meshes\-relative
		bool        vanilla = false;  // the game's (else ours, made to measure)
		double      turn = 0.0;       // degrees about the vertical, to face it the way the lab wants
		double      tilt = 0.0;       // degrees about x (a mesh modelled lying down that should stand, or the reverse)
		// the game's mortar and pestle come as one mesh: the shapes whose names hold these are the pestle (lower case)
		std::vector<std::string> pestleShapes{ "pestle" };
	};

	void        Resolve();  // kDataLoaded
	const Mesh& Get(Role a_role);
	const char* Name(Role a_role);
	std::string Ours(Role a_role);  // Hearthbrew's own mesh for it
	bool        OursMissing();      // Hearthbrew's meshes aren't installed (the game can't find them)

	// The clutter set about the bench (only what the INI names)
	const std::vector<std::string>& Decor();

	// An ingredient's meshes to try, best first: the one kept in Hearthbrew.ini [Ingredients] (once one has shown), its
	// own, then every other mesh in the load order carrying its name (a clutter item, a static, the plant it's picked
	// from), for when its own has nothing the lab can draw
	std::vector<std::string> IngredientMeshes(const std::string& a_name, const std::string& a_own);
	void                     KeepIngredientMesh(const std::string& a_name, const std::string& a_path);
}

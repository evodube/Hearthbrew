// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

#include <array>

struct ID3D11Buffer;
struct ID3D11ShaderResourceView;
struct ID3D11Device;
struct ID3D11DeviceContext;
struct IDXGISwapChain;

// The lab drawn by us, over the paused game (as Skyrim Yacht draws its table): our own camera and lights (a warm
// key light with soft shadows, a hemisphere fill, and the fire itself as a flickering point light), MSAA, filmic tone
// mapping, and the world behind blurred. The meshes are the game's (loaded with BSModelDB, ours and the food's own):
// we draw their vertex and index buffers and textures directly. Fire, steam, bubbles and salt are sprites.
namespace Render3D
{
	struct Item
	{
		ID3D11Buffer*             vb = nullptr;
		ID3D11Buffer*             ib = nullptr;
		std::uint64_t             desc = 0;  // BSGraphics::VertexDesc
		std::uint32_t             indexCount = 0;
		std::uint32_t             vertexCount = 0;
		std::string               name;
		float                     rot[9]{};  // world rotation (row-major), translation, uniform scale
		float                     pos[3]{};
		float                     scale = 1.0f;
		float                     scale3[3]{ 1, 1, 1 };  // and a stretch along the mesh's own axes (the pieces)
		ID3D11ShaderResourceView* diffuse = nullptr;
		ID3D11ShaderResourceView* normal = nullptr;
		ID3D11ShaderResourceView* env = nullptr;  // a cube map
		ID3D11ShaderResourceView* envMask = nullptr;
		bool                      sear = false;     // cooks darker (red meat seared), not golden
		bool                      unshadowed = false;  // takes no shadow (a pot's broth: its wall's shadow lay across it)
		ID3D11ShaderResourceView* fleshTex = nullptr;  // what's inside it, for its cut faces (an atlas: across | along)
		float                     specColor[3]{ 1, 1, 1 };
		float                     specScale = 1.0f, gloss = 30.0f, envScale = 0.0f, alpha = 1.0f, alphaRef = 0.0f;
		bool                      blend = false;
		bool                      fade = false;  // blended by its alpha alone, not its texture's (faded in)
		bool                      test = false;

		// Our touches
		float tint[3]{ 1, 1, 1 };      // multiplies the colour
		float lift[4]{};               // rgb, amount: lerps the colour toward rgb (raw dough, the broth's colour)
		float emissive[3]{};           // light of its own (embers, a burning log), linear
		float clips[6][4]{};           // planes (world): what's past n.p > d isn't drawn; n = 0 for none
		float flesh[4]{};              // rgb, on: the inside seen through a cut is drawn as a flat face this colour
		float shape[4][4]{};           // the whole's rough shape (middle, w the ends' power; axes over radii): no cut
		                               // face outside it (a leaf or a stem seen from behind isn't flesh)
		float uv[4]{ 1, 1, 0, 0 };     // uv scale and offset (a piece shows a patch of its ingredient's skin)
		int   cookMode = 0;            // 0 none, 1 all over (cook[0]), 2 by side round an axis (the spit)
		float cook[12]{};              // how browned: 0 raw, 1 golden, 1.4 dark, 1.8 black
		float cookAxis[3]{ 1, 0, 0 };  // mode 2: the axis (world), and the side that's band 0
		float cookRef[3]{ 0, 0, -1 };
		bool  shadow = true;           // casts a shadow
		float hollow[4]{};             // a hollow it's in or is (a pot): its rim's middle (world) and radius - darker
		float hollowDepth = 0.0f;      // down inside it, and toward its wall (0: none)
		float fx[4]{};                 // lumps (unkneaded dough), flour dusted on, crust (blistered, uneven), wet glisten
		float spot[4]{};               // where the flour is (middle, radius; 0: all over)
		float fx2[4]{};                // a liquid's surface rippling, fat glinting on it
		float glass[4]{};              // fine glass (drawn last, far wall then near): rgb its tint, w on
	};

	struct Sprite
	{
		enum class Kind
		{
			Flame = 0,  // additive, upright
			Smoke = 1,  // soft puff (steam, smoke)
			Ember = 2,  // a bright speck, additive
			Glow = 3,   // a soft radial glow, additive
			Bubble = 4, // a ring on the broth
			Grain = 5   // a speck of salt or flour
		};
		float pos[3]{};
		float size = 1.0f;       // half-width (world units)
		float stretch = 1.0f;    // height / width
		float color[4]{ 1, 1, 1, 1 };
		Kind  kind = Kind::Flame;
		float seed = 0.0f;
		float rot = 0.0f;
	};

	struct Frame
	{
		std::vector<Item>   items;
		std::vector<Sprite> sprites;
		std::vector<std::array<float, 4>> occluders;  // what's on the board, as rough balls (middle, radius): soft
		                                              // shade on what's under and beside them
		float               viewProj[16]{};  // row-major: clip = M * (x, y, z, 1), in kitchen space (z up)
		float               camPos[3]{};
		float               camRight[3]{ 1, 0, 0 };
		float               camUp[3]{ 0, 0, 1 };
		float               reveal = 0.0f;  // the lab fading in (0..1)
		float               blur = 0.0f;    // the world behind blurred and darkened (0..1)
		float               keyDir[3]{ -0.32f, -0.45f, 0.83f };  // toward the key light
		float               shadowCenter[3]{ 0, 0, 0 };
		float               shadowHalf[2]{ 40, 24 };
		float               fire[4]{ 18, 3, 3, 40 };    // the fire's light: where, and its reach
		float               fireColor[3]{ 1.0f, 0.5f, 0.2f };  // linear, its brightness included
		float               fireHeat = 0.0f;  // how big the fire is (its flicker grows with it)
		float               haze[4]{};  // heat shimmer rising from here (world), and how strong (0: none)
		float               exposure = 1.1f;
		bool                show = false;
	};

	void Prewarm();  // at load: compiles the shaders in the background, so the lab opens without a pause
	void Submit(Frame&& a_frame);  // main thread, every frame the lab is open
	void Clear();                  // closed: drop everything

	// The bounds of a mesh's vertices (in its own space), read back from the graphics card once: the food's meshes
	// don't say which way they're long, and the board needs to lay them along it. Ask on the main thread, collect later.
	void RequestMeasure(std::uint64_t a_id, ID3D11Buffer* a_vb, std::uint64_t a_desc, std::uint32_t a_vertexCount);
	bool MeasureResult(std::uint64_t a_id, float (&a_min)[3], float (&a_max)[3]);  // true once it's in
	// the colour a texture mostly is (its colourful texels counted most): asked for, then in a frame or two; alpha 1
	// when it had colour to go by
	void RequestAverage(ID3D11ShaderResourceView* a_tex);
	bool AverageResult(float (&a_out)[4]);
	void ForgetMeasures();  // the lab's meshes are let go: their buffers too

	// A mesh's positions and triangles, read back from the graphics card once (as RequestMeasure): for splitting a
	// mesh into its parts (the game's mortar and pestle are one). Positions are xyz in the shape's own space.
	void RequestGeometry(std::uint64_t a_id, ID3D11Buffer* a_vb, ID3D11Buffer* a_ib, std::uint64_t a_desc, std::uint32_t a_vertexCount, std::uint32_t a_indexCount);
	bool GeometryResult(std::uint64_t a_id, std::vector<float>& a_positions, std::vector<std::uint16_t>& a_indices);
	// An index buffer of our own (16-bit), for drawing part of a mesh; null if the graphics card isn't ready yet
	ID3D11Buffer* MakeIndexBuffer(const std::vector<std::uint16_t>& a_indices);

	// Render thread (Present), before the interface draws.
	void Draw(IDXGISwapChain* a_swapChain, ID3D11Device* a_device, ID3D11DeviceContext* a_ctx);
	// Where Draw draws: the swap chain's buffer (null, the default), or the game's interface layer (Community Shaders
	// and the like composite the interface themselves): there the world behind isn't in the picture, so it's veiled
	void SetTarget(ID3D11Texture2D* a_target);
}

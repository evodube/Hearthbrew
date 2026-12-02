// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Scene.h"

#include "Config.h"
#include "Brew.h"
#include "Overlay.h"

#include <TlHelp32.h>
#include <cwctype>

namespace Scene
{
	namespace
	{
		const char* ErrName(RE::BSResource::ErrorCode a_err)
		{
			switch (a_err) {
			case RE::BSResource::ErrorCode::kNone: return "none";
			case RE::BSResource::ErrorCode::kNotExist: return "not found";
			case RE::BSResource::ErrorCode::kInvalidPath: return "bad path";
			case RE::BSResource::ErrorCode::kFileError: return "file error";
			case RE::BSResource::ErrorCode::kInvalidType: return "wrong type";
			case RE::BSResource::ErrorCode::kMemoryError: return "out of memory";
			case RE::BSResource::ErrorCode::kBusy: return "busy";
			case RE::BSResource::ErrorCode::kInvalidParam: return "bad parameter";
			case RE::BSResource::ErrorCode::kUnsupported: return "unsupported";
			default: return "?";
			}
		}

		std::string ModuleAt(std::uintptr_t a_addr)
		{
			HMODULE mod = nullptr;
			wchar_t path[MAX_PATH]{};
			if (!a_addr || !::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
							   reinterpret_cast<LPCWSTR>(a_addr), &mod)) {
				return "nothing loaded";
			}
			::GetModuleFileNameW(mod, path, MAX_PATH);
			return fmt::format("{}+0x{:X}", std::filesystem::path(path).filename().string(), a_addr - reinterpret_cast<std::uintptr_t>(mod));
		}

		// Where does a jump at the start of a function go? (another plugin's hook puts one there)
		std::uintptr_t JumpTarget(const std::uint8_t* a_op)
		{
			if (a_op[0] == 0xE9) {  // jmp rel32
				return reinterpret_cast<std::uintptr_t>(a_op) + 5 + *reinterpret_cast<const std::int32_t*>(a_op + 1);
			}
			if (a_op[0] == 0xFF && a_op[1] == 0x25) {  // jmp [rip+rel32]
				const auto slot = reinterpret_cast<std::uintptr_t>(a_op) + 6 + *reinterpret_cast<const std::int32_t*>(a_op + 2);
				return *reinterpret_cast<const std::uintptr_t*>(slot);
			}
			if ((a_op[0] == 0x48 || a_op[0] == 0x49) && (a_op[1] >= 0xB8 && a_op[1] <= 0xBF)) {  // mov r64, imm64; jmp r64
				if ((a_op[10] == 0xFF && (a_op[11] & 0xF8) == 0xE0) || (a_op[10] == 0x41 && a_op[11] == 0xFF)) {
					return *reinterpret_cast<const std::uintptr_t*>(a_op + 2);
				}
			}
			return 0;
		}

		// Our meshes didn't load though the game can open the file: write down everything that could tell why
		void DiagnoseMesh(const std::string& a_path, RE::BSResource::ErrorCode a_err)
		{
			spdlog::error("Mesh check: the game's model loader won't load {} ({} - error {})", a_path, ErrName(a_err), static_cast<int>(a_err));

			// 1. can the game's file system open it, and what's in it?
			{
				RE::BSResourceNiBinaryStream stream("meshes\\" + a_path);
				if (!stream.good()) {
					spdlog::error("Mesh check: the game can't open meshes\\{} either ({}): the file isn't where the game looks", a_path, ErrName(stream.lastError));
				} else {
					char head[96]{};
					stream.read(head, static_cast<std::uint32_t>(sizeof(head)));
					const std::string_view text(head, sizeof(head));
					const auto             nl = text.find('\n');
					if (nl == std::string_view::npos || nl + 17 > sizeof(head)) {
						spdlog::error("Mesh check: the game opens it, but it doesn't start like a mesh: '{}'", std::string(text.substr(0, 40)));
					} else {
						std::uint32_t ver = 0, user = 0, blocks = 0, bs = 0;
						std::memcpy(&ver, head + nl + 1, 4);
						std::memcpy(&user, head + nl + 6, 4);
						std::memcpy(&blocks, head + nl + 10, 4);
						std::memcpy(&bs, head + nl + 14, 4);
						spdlog::info("Mesh check: the game opens it: '{}', version {:X}, user {}, {} blocks, Bethesda version {} ({})", std::string(text.substr(0, nl)), ver,
							user, blocks, bs, bs == 100 ? "Skyrim SE, as it should be" : "NOT Skyrim SE's 100");
					}
				}
			}

			// 2. does the same path in lower case load? (a loader keyed by exact path)
			{
				std::string lower = a_path;
				std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				RE::NiPointer<RE::NiNode>         node;
				RE::BSModelDB::DBTraits::ArgsType args{};
				const auto                        err = RE::BSModelDB::Demand(lower.c_str(), node, args);
				spdlog::info("Mesh check: as '{}': {}", lower, node ? "loads" : fmt::format("{} (error {})", ErrName(err), static_cast<int>(err)));
			}

			// 3. is the game's model loader hooked by another plugin?
			{
				REL::Relocation<std::uintptr_t> demand{ RELOCATION_ID(74040, 75782) };
				const auto*                     op = reinterpret_cast<const std::uint8_t*>(demand.address());
				std::string                     bytes;
				for (int i = 0; i < 16; ++i) {
					bytes += fmt::format("{:02X} ", op[i]);
				}
				const auto to = JumpTarget(op);
				if (to) {
					spdlog::warn("Mesh check: the game's model loader ({}) is hooked: it jumps to {}", ModuleAt(demand.address()), ModuleAt(to));
				} else {
					spdlog::info("Mesh check: the game's model loader ({}) starts as the game's own: {}", ModuleAt(demand.address()), bytes);
				}
			}

			// 4. the SKSE plugins in the game, for a mod that changes how meshes are loaded
			{
				std::vector<std::string> names;
				if (const HANDLE snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, ::GetCurrentProcessId()); snap != INVALID_HANDLE_VALUE) {
					MODULEENTRY32W me{};
					me.dwSize = sizeof(me);
					for (BOOL ok = ::Module32FirstW(snap, &me); ok; ok = ::Module32NextW(snap, &me)) {
						std::wstring path = me.szExePath;
						std::wstring low = path;
						std::transform(low.begin(), low.end(), low.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
						if (low.find(L"\\skse\\plugins\\") != std::wstring::npos || low.find(L"\\usvfs") != std::wstring::npos ||
							low.find(L"\\d3d11.dll") != std::wstring::npos || low.find(L"\\dxgi.dll") != std::wstring::npos) {
							names.push_back(std::filesystem::path(path).filename().string());
						}
					}
					::CloseHandle(snap);
				}
				std::string list;
				for (const auto& n : names) {
					list += (list.empty() ? "" : ", ") + n;
				}
				spdlog::info("Mesh check: {} plugins and loaders in the game: {}", names.size(), list);
			}
		}

		constexpr std::string_view kMenuName = "HearthbrewMenu";

		struct Prop
		{
			RE::NiPointer<RE::NiAVObject> node;
			std::string                   model;
			Look                          look;
			float                         scale3[3]{ 1, 1, 1 };
			float                         world3[3]{ 1, 1, 1 };
			bool                          used = false, placed = false, hidden = false;
			bool                          measured = false, asked = false;
			int                           tries = 0;  // frames spent waiting for its measurement
			hb::Vec3                      bmin, bmax;
			int                           flatIndex = -1;  // its flattest shape, when it has more than one
			hb::Vec3                      fmin, fmax;
			ID3D11ShaderResourceView*     skin = nullptr;
			struct Swap
			{
				std::string shape, diffuse, normal;
				int         index = -1;
			};
			std::vector<Swap> swaps;
			std::vector<std::string> hideShapes;
			std::vector<ShapeBox>    shapeBoxes;  // each part's box, as last measured
			int                      topState = 0;  // its highest point: 0 not asked, 1 asked, 2 known, 3 never came
			hb::Vec3                 top;
			int                      topTries = 0;
			std::vector<std::string> keepShapes;  // (when set: only the shapes whose names hold one of these)
			// One part of a mesh split by its pieces (1 the bowl, 2 the pestle; 0 the whole): our own index buffers
			// for each shape, holding only that part's triangles
			int part = 0;
			int partState = 0;
			int drawn = 0;  // how many of its parts went to be drawn last frame
			bool relaxed = false;  // drawn with its hidden parts, and parts with an effect shader (a plant that showed nothing)  // 0 working on it, 1 split, 2 couldn't be split, 3 split but the bowl has a hole
			std::vector<std::tuple<int, ::ID3D11Buffer*, std::uint32_t>> partIb;  // shape index, its buffer, its index count
		};

		bool LeftOut(const Prop& a_p, RE::BSGeometry* a_geo)
		{
			if ((a_p.hideShapes.empty() && a_p.keepShapes.empty()) || !a_geo) {
				return false;
			}
			std::string n = a_geo->name.c_str() ? a_geo->name.c_str() : "";
			std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (!a_p.keepShapes.empty()) {
				bool keep = false;
				for (const auto& w : a_p.keepShapes) {
					keep |= n.find(w) != std::string::npos;
				}
				if (!keep) {
					return true;
				}
			}
			for (const auto& w : a_p.hideShapes) {
				if (n.find(w) != std::string::npos) {
					return true;
				}
			}
			return false;
		}

		std::vector<Prop>             g_props;
		RE::NiPointer<RE::NiNode>     g_root;
		std::unordered_map<std::string, RE::NiPointer<RE::NiTexture>> g_texCache;
		std::vector<Render3D::Sprite> g_sprites;
		bool                          g_open = false, g_shown = false;
		std::chrono::steady_clock::time_point g_shownAt{};

		// the camera: where it looks, how far, eased toward what's asked
		hb::Vec3 g_camAt{ 0, -1, 0 }, g_camWant{ 0, -1, 0 };
		float    g_camDist = 90.0f, g_camDistWant = 90.0f;
		float    g_vp[16]{};
		float    g_eye[3]{}, g_right[3]{ 1, 0, 0 }, g_up[3]{ 0, 0, 1 }, g_fwd[3]{ 0, 1, 0 };
		float    g_screenW = 1920.0f, g_screenH = 1080.0f;
		float    g_th = 0.34f;  // tan(half the vertical field of view)
		bool     g_placed = false;

		hb::Vec3 g_firePos{ 18, 3, 3 };
		hb::Vec3 g_hazePos{};
		float    g_haze = 0.0f;
		float    g_fireHeat = 0.0f;

		// the game's own sounds (the fire, the bard, the wind) keep playing while it's paused: hush them in the lab.
		// The volumes they're given back are the ones they had before the lab: a category set back fades up, so one
		// read again soon after (the lab opened again within moments, brewing several in a row) is still on its way up
		// and would keep the game quieter each time.
		std::vector<std::pair<RE::BGSSoundCategory*, float>> g_hushed;
		std::unordered_map<RE::BGSSoundCategory*, float>      g_before;  // (each category's volume before the lab)
		std::chrono::steady_clock::time_point                 g_unhushedAt{};
		void HushGame(bool a_hush)
		{
			if (!a_hush) {
				for (auto& [cat, vol] : g_hushed) {
					cat->SetCategoryVolume(vol);
				}
				if (!g_hushed.empty()) {
					g_unhushedAt = std::chrono::steady_clock::now();
				}
				g_hushed.clear();
				return;
			}
			if (!g_hushed.empty()) {
				return;
			}
			const bool soon = g_unhushedAt.time_since_epoch().count() != 0 && std::chrono::steady_clock::now() - g_unhushedAt < std::chrono::seconds(8);
			if (auto* dh = RE::TESDataHandler::GetSingleton()) {
				for (auto* cat : dh->GetFormArray<RE::BGSSoundCategory>()) {
					if (cat && !cat->parentCategory) {
						const float now = cat->GetCategoryVolume();
						auto        it = g_before.find(cat);
						// read afresh, unless it's still fading back up from the last time (or reads as silent)
						if (it == g_before.end() || (!soon && now > 0.001f)) {
							g_before[cat] = now;
						}
						g_hushed.emplace_back(cat, g_before[cat]);
						cat->SetCategoryVolume(0.0f);
					}
				}
			}
		}

		RE::NiPointer<RE::NiAVObject> Instance(const std::string& a_path)
		{
			RE::NiPointer<RE::NiNode>         node;
			RE::BSModelDB::DBTraits::ArgsType args{};
			const auto                        err = RE::BSModelDB::Demand(a_path.c_str(), node, args);
			if (!node) {
				spdlog::warn("Could not load mesh {} ({} - error {})", a_path, ErrName(err), static_cast<int>(err));
				return nullptr;
			}
			// each prop needs its own copy: the database hands out one shared node per file
			RE::NiPointer<RE::NiAVObject> copy(static_cast<RE::NiAVObject*>(node->Clone()));
			// the game's meshes carry physics bodies; ours are moved by hand
			RE::BSVisit::TraverseScenegraphObjects(copy.get(), [](RE::NiAVObject* a_obj) {
				if (a_obj) {
					a_obj->collisionObject.reset();
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return copy;
		}

		RE::NiMatrix3 FromQuat(const hb::Quat& q)
		{
			RE::NiMatrix3 m;
			const double  w = q.w, x = q.x, y = q.y, z = q.z;
			m.entry[0][0] = static_cast<float>(1 - 2 * (y * y + z * z));
			m.entry[0][1] = static_cast<float>(2 * (x * y - w * z));
			m.entry[0][2] = static_cast<float>(2 * (x * z + w * y));
			m.entry[1][0] = static_cast<float>(2 * (x * y + w * z));
			m.entry[1][1] = static_cast<float>(1 - 2 * (x * x + z * z));
			m.entry[1][2] = static_cast<float>(2 * (y * z - w * x));
			m.entry[2][0] = static_cast<float>(2 * (x * z - w * y));
			m.entry[2][1] = static_cast<float>(2 * (y * z + w * x));
			m.entry[2][2] = static_cast<float>(1 - 2 * (x * x + y * y));
			return m;
		}

		ID3D11ShaderResourceView* SrvOf(RE::NiSourceTexture* a_tex)
		{
			// the renderer's texture record is laid out as NiTexture::RendererData (texture, -, view)
			auto* rt = a_tex ? reinterpret_cast<RE::NiTexture::RendererData*>(a_tex->rendererTexture) : nullptr;
			return rt ? reinterpret_cast<::ID3D11ShaderResourceView*>(rt->resourceView) : nullptr;
		}
		ID3D11ShaderResourceView* SrvOfPath(const char* a_path)
		{
			if (!a_path || !*a_path) {
				return nullptr;
			}
			auto it = g_texCache.find(a_path);
			if (it == g_texCache.end()) {
				RE::NiPointer<RE::NiTexture> tex;
				RE::BSShaderManager::GetTexture(a_path, true, tex, false);
				it = g_texCache.emplace(a_path, tex).first;
			}
			auto* src = it->second ? netimmerse_cast<RE::NiSourceTexture*>(it->second.get()) : nullptr;
			return SrvOf(src);
		}

		bool Visible(RE::NiAVObject* a_obj, RE::NiAVObject* a_top)
		{
			for (auto* o = a_obj; o; o = o->parent) {
				if (o->GetFlags().any(RE::NiAVObject::Flag::kHidden)) {
					return false;
				}
				if (o == a_top) {
					break;
				}
			}
			return true;
		}

		// The geometry's place relative to its prop's root (to measure the prop in its own space)
		void Relative(const RE::NiTransform& a_root, const RE::NiTransform& a_geo, float (&a_rot)[9], float (&a_pos)[3], float& a_scale)
		{
			const RE::NiMatrix3 rt = a_root.rotate.Transpose();
			const RE::NiMatrix3 r = rt * a_geo.rotate;
			const float         rs = a_root.scale != 0.0f ? a_root.scale : 1.0f;
			const RE::NiPoint3  d = a_geo.translate - a_root.translate;
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					a_rot[i * 3 + j] = r.entry[i][j];
				}
				a_pos[i] = (rt.entry[i][0] * d.x + rt.entry[i][1] * d.y + rt.entry[i][2] * d.z) / rs;
			}
			a_scale = a_geo.scale / rs;
		}

		// Collects a prop's measured geometries into its own-space bounds, once every one is in
		// A shape's buffers: its own, or for a skinned one (some of the game's meat) its skin partition's - drawn as
		// it was modelled, unposed
		struct Buffers
		{
			::ID3D11Buffer* vb = nullptr;
			::ID3D11Buffer* ib = nullptr;
			std::uint64_t   desc = 0;
			std::uint32_t   indexCount = 0, vertexCount = 0;
		};
		bool BuffersOf(RE::BSGeometry* a_geo, Buffers& a_out)
		{
			auto* tri = a_geo ? a_geo->AsTriShape() : nullptr;
			if (!tri) {
				return false;
			}
			auto& gd = a_geo->GetGeometryRuntimeData();
			if (auto* rd = gd.rendererData; rd && rd->vertexBuffer && rd->indexBuffer) {
				a_out.vb = reinterpret_cast<::ID3D11Buffer*>(rd->vertexBuffer);
				a_out.ib = reinterpret_cast<::ID3D11Buffer*>(rd->indexBuffer);
				std::memcpy(&a_out.desc, &rd->vertexDesc, sizeof(a_out.desc));
				a_out.indexCount = static_cast<std::uint32_t>(tri->GetTrishapeRuntimeData().triangleCount) * 3;
				a_out.vertexCount = tri->GetTrishapeRuntimeData().vertexCount;
				return true;
			}
			auto* skin = gd.skinInstance.get();
			auto* part = skin ? skin->skinPartition.get() : nullptr;
			if (!part || part->numPartitions == 0) {
				return false;
			}
			const auto& p0 = part->partitions[0];
			auto*       bd = p0.buffData;
			if (!bd || !bd->vertexBuffer || !bd->indexBuffer) {
				return false;
			}
			a_out.vb = reinterpret_cast<::ID3D11Buffer*>(bd->vertexBuffer);
			a_out.ib = reinterpret_cast<::ID3D11Buffer*>(bd->indexBuffer);
			std::memcpy(&a_out.desc, &bd->vertexDesc, sizeof(a_out.desc));
			a_out.indexCount = static_cast<std::uint32_t>(p0.triangles) * 3;
			a_out.vertexCount = part->vertexCount;
			return true;
		}

		struct Vec3d
		{
			double x = 0, y = 0, z = 0;
			Vec3d operator+(const Vec3d& o) const { return { x + o.x, y + o.y, z + o.z }; }
			Vec3d operator*(double k) const { return { x * k, y * k, z * k }; }
		};
		std::function<double(const std::array<float, 3>&)> g_axisDist;

		// Splits a mesh into a bowl and a pestle: its triangles in connected pieces (welded by position, across all its
		// shapes, in the mesh's own space), the widest piece the bowl, the long thin pieces the pestle. Then checks the
		// bowl for a hole where the pestle was (open edges low down inside the pestle's bounds): a modeller may have
		// left out the faces the pestle hid.
		void TrySplit(Prop& a_p)
		{
			if (a_p.measured || a_p.partState == 2 || !a_p.node) {
				return;
			}
			struct Shape
			{
				int                        index;
				std::vector<float>         pos;  // in the mesh's space
				std::vector<std::uint16_t> idx;
			};
			std::vector<Shape> shapes;
			bool               all = true;
			int                index = -1;
			RE::BSVisit::TraverseScenegraphGeometries(a_p.node.get(), [&](RE::BSGeometry* a_geo) {
				++index;
				Buffers bufs;
				if (!BuffersOf(a_geo, bufs) || !Visible(a_geo, a_p.node.get())) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				const auto id = (reinterpret_cast<std::uint64_t>(bufs.vb) ^ (static_cast<std::uint64_t>(bufs.vertexCount) << 48) ^ (bufs.desc * 0x9E3779B97F4A7C15ull)) + 0x5157;
				Shape sh{ index, {}, {} };
				if (!Render3D::GeometryResult(id, sh.pos, sh.idx)) {
					Render3D::RequestGeometry(id, bufs.vb, bufs.ib, bufs.desc, bufs.vertexCount, bufs.indexCount);
					all = false;
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				float rot[9], pos[3], sc;
				Relative(a_p.node->world, a_geo->world, rot, pos, sc);
				for (std::size_t k = 0; k + 2 < sh.pos.size(); k += 3) {
					const float v[3] = { sh.pos[k], sh.pos[k + 1], sh.pos[k + 2] };
					for (int i = 0; i < 3; ++i) {
						sh.pos[k + i] = (rot[i * 3] * v[0] + rot[i * 3 + 1] * v[1] + rot[i * 3 + 2] * v[2]) * sc + pos[i];
					}
				}
				shapes.push_back(std::move(sh));
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			if (!all || shapes.empty()) {
				if (++a_p.tries > 120) {
					a_p.partState = 2;
					spdlog::warn("Split {}: its triangles never came back from the graphics card", a_p.model);
				}
				return;
			}
			// every vertex, welded by position; each triangle joins its three
			std::vector<std::size_t> base;
			std::size_t              total = 0;
			for (const auto& sh : shapes) {
				base.push_back(total);
				total += sh.pos.size() / 3;
			}
			std::vector<int>                         weld(total);
			std::unordered_map<std::uint64_t, int>   keys;
			std::vector<std::array<float, 3>>        wpos;
			for (std::size_t s2 = 0; s2 < shapes.size(); ++s2) {
				const auto& sh = shapes[s2];
				for (std::size_t v = 0; v < sh.pos.size() / 3; ++v) {
					const auto q = [&](int i) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(sh.pos[v * 3 + i] * 200.0f)) & 0x1FFFFF); };
					const std::uint64_t key = q(0) | (q(1) << 21) | (q(2) << 42);
					auto [it, fresh] = keys.try_emplace(key, static_cast<int>(wpos.size()));
					if (fresh) {
						wpos.push_back({ sh.pos[v * 3], sh.pos[v * 3 + 1], sh.pos[v * 3 + 2] });
					}
					weld[base[s2] + v] = it->second;
				}
			}
			std::vector<int> parent(wpos.size());
			for (std::size_t i = 0; i < parent.size(); ++i) {
				parent[i] = static_cast<int>(i);
			}
			std::function<int(int)> find = [&](int x) {
				while (parent[x] != x) {
					parent[x] = parent[parent[x]];
					x = parent[x];
				}
				return x;
			};
			auto tri = [&](std::size_t s2, std::size_t t, int k) {
				const auto v = shapes[s2].idx[t * 3 + k];
				return v < shapes[s2].pos.size() / 3 ? weld[base[s2] + v] : -1;
			};
			for (std::size_t s2 = 0; s2 < shapes.size(); ++s2) {
				for (std::size_t t = 0; t < shapes[s2].idx.size() / 3; ++t) {
					const int a = tri(s2, t, 0), b = tri(s2, t, 1), c = tri(s2, t, 2);
					if (a < 0 || b < 0 || c < 0) {
						continue;
					}
					parent[find(a)] = find(b);
					parent[find(b)] = find(c);
				}
			}
			// the pieces: their bounds and their triangles
			struct Piece
			{
				hb::Vec3 lo{ 1e9, 1e9, 1e9 }, hi{ -1e9, -1e9, -1e9 };
				int      tris = 0;
				double   d[3]{};  // its sides, longest first
			};
			std::unordered_map<int, Piece> pieces;
			for (std::size_t w = 0; w < wpos.size(); ++w) {
				auto& pc = pieces[find(static_cast<int>(w))];
				const auto& v = wpos[w];
				pc.lo = { (std::min)(pc.lo.x, double(v[0])), (std::min)(pc.lo.y, double(v[1])), (std::min)(pc.lo.z, double(v[2])) };
				pc.hi = { (std::max)(pc.hi.x, double(v[0])), (std::max)(pc.hi.y, double(v[1])), (std::max)(pc.hi.z, double(v[2])) };
			}
			for (std::size_t s2 = 0; s2 < shapes.size(); ++s2) {
				for (std::size_t t = 0; t < shapes[s2].idx.size() / 3; ++t) {
					if (const int a = tri(s2, t, 0); a >= 0) {
						++pieces[find(a)].tris;
					}
				}
			}
			int    bowl = -1;
			double bowlMid = -1.0;
			for (auto& [root, pc] : pieces) {
				double e[3] = { pc.hi.x - pc.lo.x, pc.hi.y - pc.lo.y, pc.hi.z - pc.lo.z };
				std::sort(e, e + 3, std::greater<double>());
				std::copy(e, e + 3, pc.d);
				if (pc.tris > 0 && pc.d[1] > bowlMid) {
					bowlMid = pc.d[1];
					bowl = root;
				}
			}
			std::set<int> pestle;
			hb::Vec3      plo{ 1e9, 1e9, 1e9 }, phi{ -1e9, -1e9, -1e9 };
			for (const auto& [root, pc] : pieces) {
				if (root == bowl || pc.tris == 0 || bowl < 0) {
					continue;
				}
				const double elong = pc.d[0] / (std::max)(pc.d[1], 1e-3);
				if (elong >= 1.8 && pc.d[0] >= 0.4 * pieces[bowl].d[0]) {
					pestle.insert(root);
					plo = { (std::min)(plo.x, pc.lo.x), (std::min)(plo.y, pc.lo.y), (std::min)(plo.z, pc.lo.z) };
					phi = { (std::max)(phi.x, pc.hi.x), (std::max)(phi.y, pc.hi.y), (std::max)(phi.z, pc.hi.z) };
				}
			}
			// No piece of its own: the pestle's welded into the bowl. Find it by its handle instead: what stands up above
			// the bowl (the top fifth of the mesh) is the pestle; its axis (the line those points lie along) runs down
			// into the bowl, and every triangle close round that line is the pestle's.
			bool   byAxis = false;
			Vec3d  axisC, axisD;
			double axisR = 0.0, axisFloor = 0.0;
			if (pestle.empty()) {
				double zmin = 1e9, zmax = -1e9;
				for (const auto& v : wpos) {
					zmin = (std::min)(zmin, double(v[2]));
					zmax = (std::max)(zmax, double(v[2]));
				}
				const double h = zmax - zmin, cut = zmin + 0.8 * h;
				std::vector<Vec3d> top;
				for (const auto& v : wpos) {
					if (v[2] > cut) {
						top.push_back({ v[0], v[1], v[2] });
					}
				}
				if (top.size() >= 8 && h > 1e-3) {
					Vec3d m{};
					for (const auto& p : top) {
						m = m + p;
					}
					m = m * (1.0 / top.size());
					double c[3][3]{};
					for (const auto& p : top) {
						const double d[3] = { p.x - m.x, p.y - m.y, p.z - m.z };
						for (int i = 0; i < 3; ++i) {
							for (int j = 0; j < 3; ++j) {
								c[i][j] += d[i] * d[j];
							}
						}
					}
					// the top's own length is short: lean its axis toward straight up, through the mean of the points
					Vec3d d{ 0, 0, 1 };
					for (int it = 0; it < 40; ++it) {
						Vec3d n{ c[0][0] * d.x + c[0][1] * d.y + c[0][2] * d.z, c[1][0] * d.x + c[1][1] * d.y + c[1][2] * d.z, c[2][0] * d.x + c[2][1] * d.y + c[2][2] * d.z };
						const double l = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
						if (l < 1e-12) {
							break;
						}
						d = n * (1.0 / l);
					}
					if (d.z < 0) {
						d = d * -1.0;
					}
					auto dist = [&](const std::array<float, 3>& a_v) {
						const Vec3d  q{ a_v[0] - m.x, a_v[1] - m.y, a_v[2] - m.z };
						const double along = q.x * d.x + q.y * d.y + q.z * d.z;
						const Vec3d  r{ q.x - d.x * along, q.y - d.y * along, q.z - d.z * along };
						return std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z);
					};
					double r0 = 0.0;
					for (const auto& p : top) {
						r0 = (std::max)(r0, dist({ static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z) }));
					}
					axisC = m;
					axisD = d;
					axisR = r0 * 1.5;  // (its grinding end's wider than its handle)
					axisFloor = zmin + 0.12 * h;
					// the pestle: every triangle wholly inside that round, above the bowl's floor
					int count = 0, total = 0;
					for (std::size_t s2 = 0; s2 < shapes.size(); ++s2) {
						for (std::size_t t = 0; t < shapes[s2].idx.size() / 3; ++t) {
							bool in = true;
							for (int k = 0; k < 3 && in; ++k) {
								const int w = tri(s2, t, k);
								in = w >= 0 && dist(wpos[w]) < axisR && wpos[w][2] > axisFloor;
							}
							count += in;
							++total;
						}
					}
					byAxis = total > 0 && count > total / 20 && count < total * 3 / 5;
					if (byAxis) {
						plo = { 1e9, 1e9, 1e9 };
						phi = { -1e9, -1e9, -1e9 };
						for (const auto& v : wpos) {
							if (dist(v) < axisR && v[2] > axisFloor) {
								plo = { (std::min)(plo.x, double(v[0])), (std::min)(plo.y, double(v[1])), (std::min)(plo.z, double(v[2])) };
								phi = { (std::max)(phi.x, double(v[0])), (std::max)(phi.y, double(v[1])), (std::max)(phi.z, double(v[2])) };
							}
						}
						spdlog::info("Split {}: its pestle is welded to its bowl: taken by its axis ({} of {} triangles)", a_p.model, count, total);
					}
					auto distTo = dist;
					g_axisDist = [distTo](const std::array<float, 3>& a_v) { return distTo(a_v); };
				}
			}
			if (pestle.empty() && !byAxis) {
				a_p.partState = 2;
				std::string list;
				for (const auto& [root, pc] : pieces) {
					list += fmt::format(" [{} triangles, {:.1f} x {:.1f} x {:.1f}]", pc.tris, pc.d[0], pc.d[1], pc.d[2]);
				}
				spdlog::warn("Split {}: no pestle found among its {} pieces:{}", a_p.model, pieces.size(), list);
				return;
			}
			// a triangle is the pestle's: its piece is, or (welded) it lies wholly round the pestle's axis
			auto isPestle = [&](std::size_t s2, std::size_t t) {
				const int a = tri(s2, t, 0);
				if (a < 0) {
					return false;
				}
				if (!byAxis) {
					return pestle.count(find(a)) != 0;
				}
				for (int k = 0; k < 3; ++k) {
					const int w = tri(s2, t, k);
					if (w < 0 || g_axisDist(wpos[w]) >= axisR || wpos[w][2] <= axisFloor) {
						return false;
					}
				}
				return true;
			};
			// a hole in the bowl where the pestle was: open edges (used by one triangle) low down inside the pestle's bounds
			int holeEdges = 0, openEdges = 0;
			if (a_p.part == 1) {
				std::unordered_map<std::uint64_t, int> edges;
				for (std::size_t s2 = 0; s2 < shapes.size(); ++s2) {
					for (std::size_t t = 0; t < shapes[s2].idx.size() / 3; ++t) {
						int v[3] = { tri(s2, t, 0), tri(s2, t, 1), tri(s2, t, 2) };
						if (v[0] < 0 || isPestle(s2, t)) {
							continue;
						}
						for (int k = 0; k < 3; ++k) {
							const int a = (std::min)(v[k], v[(k + 1) % 3]), b = (std::max)(v[k], v[(k + 1) % 3]);
							++edges[(static_cast<std::uint64_t>(a) << 32) | static_cast<std::uint32_t>(b)];
						}
					}
				}
				const auto&  bw = pieces[bowl];  // (welded: the whole)
				const double top = bw.lo.z + 0.85 * (bw.hi.z - bw.lo.z);
				const double pad = 0.05 * pieces[bowl].d[0];
				for (const auto& [key, n] : edges) {
					if (n != 1) {
						continue;
					}
					++openEdges;
					const auto& a = wpos[key >> 32];
					const auto& b = wpos[key & 0xFFFFFFFF];
					const double m[3] = { (a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5, (a[2] + b[2]) * 0.5 };
					if (m[0] > plo.x - pad && m[0] < phi.x + pad && m[1] > plo.y - pad && m[1] < phi.y + pad && m[2] > plo.z - pad && m[2] < phi.z + pad && m[2] < top) {
						++holeEdges;
					}
				}
			}
			// this part's triangles, shape by shape, in buffers of our own
			std::vector<std::tuple<int, ::ID3D11Buffer*, std::uint32_t>> ibs;
			hb::Vec3 lo{ 1e9, 1e9, 1e9 }, hi{ -1e9, -1e9, -1e9 };
			bool     ok = true;
			for (std::size_t s2 = 0; s2 < shapes.size() && ok; ++s2) {
				std::vector<std::uint16_t> mine;
				for (std::size_t t = 0; t < shapes[s2].idx.size() / 3; ++t) {
					const int a = tri(s2, t, 0);
					if (a < 0 || isPestle(s2, t) != (a_p.part == 2)) {
						continue;
					}
					for (int k = 0; k < 3; ++k) {
						const auto v = shapes[s2].idx[t * 3 + k];
						mine.push_back(v);
						const float* q = &shapes[s2].pos[static_cast<std::size_t>(v) * 3];
						lo = { (std::min)(lo.x, double(q[0])), (std::min)(lo.y, double(q[1])), (std::min)(lo.z, double(q[2])) };
						hi = { (std::max)(hi.x, double(q[0])), (std::max)(hi.y, double(q[1])), (std::max)(hi.z, double(q[2])) };
					}
				}
				if (mine.empty()) {
					continue;
				}
				auto* ib = Render3D::MakeIndexBuffer(mine);
				if (!ib) {
					ok = false;  // (the graphics card isn't ready: next frame)
					break;
				}
				ibs.emplace_back(shapes[s2].index, ib, static_cast<std::uint32_t>(mine.size()));
			}
			if (!ok || ibs.empty()) {
				for (auto& [i, ib, n] : ibs) {
					ib->Release();
				}
				if (ok) {
					a_p.partState = 2;
				}
				return;
			}
			a_p.partIb = std::move(ibs);
			a_p.bmin = lo;
			a_p.bmax = hi;
			a_p.fmin = lo;
			a_p.fmax = hi;
			a_p.flatIndex = -1;
			a_p.measured = true;
			a_p.partState = holeEdges > 3 ? 3 : 1;
			if (a_p.part == 1) {
				spdlog::info("Split {}: {} pieces; the pestle {}; the bowl has {} open edges, {} where the pestle was",
					a_p.model, pieces.size(), byAxis ? "by its axis" : fmt::format("{} piece(s)", pestle.size()), openEdges, holeEdges);
			}
		}

		void TryBounds(Prop& a_p)
		{
			if (a_p.part != 0) {
				TrySplit(a_p);
				return;
			}
			if (a_p.measured || !a_p.node) {
				return;
			}
			hb::Vec3 lo{ 1e9, 1e9, 1e9 }, hi{ -1e9, -1e9, -1e9 };
			bool     all = true, any = false;
			int      shapes = 0, noData = 0, index = -1;
			std::string kinds;
			std::vector<ShapeBox> boxes;
			RE::BSVisit::TraverseScenegraphGeometries(a_p.node.get(), [&](RE::BSGeometry* a_geo) {
				++index;
				auto* tri = a_geo ? a_geo->AsTriShape() : nullptr;
				auto* rd = a_geo ? a_geo->GetGeometryRuntimeData().rendererData : nullptr;
				if (LeftOut(a_p, a_geo) || (!a_p.relaxed && !Visible(a_geo, a_p.node.get()))) {
					return RE::BSVisit::BSVisitControl::kContinue;  // (nor anything hidden: a marker's size isn't the thing's)
				}
				++shapes;
				if (a_p.tries == 0 && a_geo && a_geo->GetRTTI()) {
					kinds += fmt::format("{}'{}' ", a_geo->GetRTTI()->name, a_geo->name.c_str());
				}
				Buffers bufs;
				if (!BuffersOf(a_geo, bufs)) {
					++noData;
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				(void)rd;
				(void)tri;
				auto*         vb = bufs.vb;
				std::uint64_t desc = bufs.desc;
				const auto id = reinterpret_cast<std::uint64_t>(vb) ^ (static_cast<std::uint64_t>(bufs.vertexCount) << 48) ^ (desc * 0x9E3779B97F4A7C15ull);
				if (!a_p.asked) {
					Render3D::RequestMeasure(id, vb, desc, bufs.vertexCount);
				}
				float mn[3], mx[3];
				if (!Render3D::MeasureResult(id, mn, mx)) {
					all = false;
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				float rot[9], pos[3], sc;
				Relative(a_p.node->world, a_geo->world, rot, pos, sc);
				ShapeBox sb{ index, a_geo->name.c_str() ? a_geo->name.c_str() : "", { 1e9, 1e9, 1e9 }, { -1e9, -1e9, -1e9 } };
				std::transform(sb.name.begin(), sb.name.end(), sb.name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				for (int c = 0; c < 8; ++c) {
					const float v[3] = { (c & 1) ? mx[0] : mn[0], (c & 2) ? mx[1] : mn[1], (c & 4) ? mx[2] : mn[2] };
					double      w[3];
					for (int i = 0; i < 3; ++i) {
						w[i] = (rot[i * 3] * v[0] + rot[i * 3 + 1] * v[1] + rot[i * 3 + 2] * v[2]) * sc + pos[i];
					}
					lo = { (std::min)(lo.x, w[0]), (std::min)(lo.y, w[1]), (std::min)(lo.z, w[2]) };
					hi = { (std::max)(hi.x, w[0]), (std::max)(hi.y, w[1]), (std::max)(hi.z, w[2]) };
					sb.lo = { (std::min)(sb.lo.x, w[0]), (std::min)(sb.lo.y, w[1]), (std::min)(sb.lo.z, w[2]) };
					sb.hi = { (std::max)(sb.hi.x, w[0]), (std::max)(sb.hi.y, w[1]), (std::max)(sb.hi.z, w[2]) };
				}
				boxes.push_back(sb);
				any = true;
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			a_p.asked = true;
			if (a_p.tries == 0) {
				spdlog::info("Mesh {}: {} shapes ({} without vertex data): {}", a_p.model, shapes, noData, kinds);
			}
			++a_p.tries;
			if (all && any) {
				a_p.measured = true;
				a_p.bmin = lo;
				a_p.bmax = hi;
				a_p.shapeBoxes = boxes;
				// the flattest of its shapes (its height over its width): in a dish, the food lying in the bowl
				a_p.flatIndex = -1;
				a_p.fmin = lo;
				a_p.fmax = hi;
				if (boxes.size() > 1) {
					double best = 1e9;
					for (const auto& b : boxes) {
						const double wide = (std::max)(b.hi.x - b.lo.x, b.hi.y - b.lo.y);
						const double flat = wide > 1e-3 ? (b.hi.z - b.lo.z) / wide : 1e9;
						if (flat < best) {
							best = flat;
							a_p.flatIndex = b.index;
							a_p.fmin = b.lo;
							a_p.fmax = b.hi;
						}
					}
				}
				spdlog::info("Measured {}: ({:.1f}, {:.1f}, {:.1f}) .. ({:.1f}, {:.1f}, {:.1f})", a_p.model, lo.x, lo.y, lo.z, hi.x, hi.y, hi.z);
			} else if (a_p.tries > 45) {
				// the graphics card never said: go by the mesh's bounding sphere, so it shows at all
				const auto&  wb = a_p.node->worldBound;
				const auto&  w = a_p.node->world;
				const float  sc = w.scale != 0.0f ? w.scale : 1.0f;
				const auto   d = wb.center - w.translate;
				const auto   rt = w.rotate.Transpose();
				const double cx = (rt.entry[0][0] * d.x + rt.entry[0][1] * d.y + rt.entry[0][2] * d.z) / sc;
				const double cy = (rt.entry[1][0] * d.x + rt.entry[1][1] * d.y + rt.entry[1][2] * d.z) / sc;
				const double cz = (rt.entry[2][0] * d.x + rt.entry[2][1] * d.y + rt.entry[2][2] * d.z) / sc;
				const double r = wb.radius > 0.0f ? wb.radius / sc * 0.75 : 5.0;
				a_p.measured = true;
				a_p.bmin = { cx - r, cy - r, cz - r * 0.8 };
				a_p.bmax = { cx + r, cy + r, cz + r * 0.8 };
				spdlog::warn("Measured {} by its bounding sphere (radius {:.1f}): {} of {} shapes had no vertex data to read", a_p.model, r, noData, shapes);
			}
		}

		void Camera(float a_dt)
		{
			Overlay::ScreenSize(g_screenW, g_screenH);
			const float k = g_placed ? (std::min)(1.0f, a_dt * 3.0f) : 1.0f;
			g_camAt = g_camAt + (g_camWant - g_camAt) * k;
			g_camDist += (g_camDistWant - g_camDist) * k;
			const auto& cfg = Config::Get();
			const float aspect = g_screenW / (std::max)(1.0f, g_screenH);
			const float vfov = 38.0f * 0.0174533f;
			g_th = std::tan(vfov * 0.5f);
			// narrower screens than 16:9 step back, so the lab's width still fits
			const float wide = (std::max)(1.0f, (16.0f / 9.0f) / (std::max)(0.5f, aspect));
			const float dist = g_camDist / std::clamp(cfg.zoom, 0.5f, 2.0f) * wide;
			const float tilt = std::clamp(cfg.tiltDeg, 25.0f, 85.0f) * 0.0174533f;
			const float at[3] = { static_cast<float>(g_camAt.x), static_cast<float>(g_camAt.y), static_cast<float>(g_camAt.z) };
			const float eye[3] = { at[0], at[1] - std::cos(tilt) * dist, at[2] + std::sin(tilt) * dist };
			float       f[3] = { at[0] - eye[0], at[1] - eye[1], at[2] - eye[2] };
			const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
			for (auto& v : f) {
				v /= fl;
			}
			const float up[3] = { 0, 0, 1 };
			float       r[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
			const float rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
			for (auto& v : r) {
				v /= rl;
			}
			const float u[3] = { r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0] };
			auto        dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
			const float view[16] = { r[0], r[1], r[2], -dot(r, eye), u[0], u[1], u[2], -dot(u, eye), -f[0], -f[1], -f[2], dot(f, eye), 0, 0, 0, 1 };
			const float n = 1.0f, fa = 600.0f;
			const float proj[16] = { 1.0f / (g_th * aspect), 0, 0, 0, 0, 1.0f / g_th, 0, 0, 0, 0, fa / (n - fa), n * fa / (n - fa), 0, 0, -1, 0 };
			for (int i = 0; i < 4; ++i) {
				for (int j = 0; j < 4; ++j) {
					float s = 0;
					for (int q = 0; q < 4; ++q) {
						s += proj[i * 4 + q] * view[q * 4 + j];
					}
					g_vp[i * 4 + j] = s;
				}
			}
			std::memcpy(g_eye, eye, sizeof(eye));
			std::memcpy(g_right, r, sizeof(r));
			std::memcpy(g_up, u, sizeof(u));
			std::memcpy(g_fwd, f, sizeof(f));
			g_placed = true;
		}

		void SafeMenuDisplay()
		{
			__try {
				Overlay::OnMenuDisplay();
			} __except (Overlay::SehFilter(GetExceptionInformation(), "MenuDisplay")) {
			}
		}

		// ---- the menu: pauses the game, and is where the lab runs each frame
		class LabMenu : public RE::IMenu
		{
		public:
			static RE::IMenu* Create()
			{
				using Flag = RE::UI_MENU_FLAGS;
				auto* m = new LabMenu();
				m->menuFlags.set(Flag::kPausesGame, Flag::kDisablePauseMenu, Flag::kUsesMenuContext, Flag::kCustomRendering, Flag::kRequiresUpdate);
				m->depthPriority = 12;  // over the crafting menu we sit on
				return m;
			}

			RE::UI_MESSAGE_RESULTS ProcessMessage(RE::UIMessage& a_message) override
			{
				switch (a_message.type.get()) {
				case RE::UI_MESSAGE_TYPE::kShow:
					g_shown = true;
					g_shownAt = std::chrono::steady_clock::now();
					g_placed = false;
					HushGame(true);
					if (auto* subs = RE::SubtitleManager::GetSingleton()) {
						subs->KillSubtitles();
					}
					break;
				case RE::UI_MESSAGE_TYPE::kHide:
				case RE::UI_MESSAGE_TYPE::kForceHide:
					if (g_shown) {
						g_shown = false;
						HushGame(false);
						Render3D::Clear();
					}
					break;
				default:
					break;
				}
				return RE::IMenu::ProcessMessage(a_message);
			}

			void AdvanceMovie(float a_interval, std::uint32_t a_currentTime) override
			{
				// menus keep advancing while the game is paused: the lab runs here, before the frame draws
				__try {
					Brew::Tick(a_interval);
					Scene::Update(a_interval);
				} __except (Overlay::SehFilter(GetExceptionInformation(), "Tick")) {
					g_failed = true;
				}
				if (g_failed) {
					g_failed = false;
					Brew::Abort();
				}
				RE::IMenu::AdvanceMovie(a_interval, a_currentTime);
			}

			void PostDisplay() override
			{
				RE::IMenu::PostDisplay();
				SafeMenuDisplay();  // the lab drawn here, so the game's cursor (a menu above ours) draws over it
			}

		private:
			static inline bool g_failed = false;
		};
	}

	void Register()
	{
		if (auto* ui = RE::UI::GetSingleton()) {
			ui->Register(kMenuName, LabMenu::Create);
			spdlog::info("Menu registered");
		}
	}

	void Open()
	{
		if (g_open) {
			return;
		}
		g_open = true;
		if (!g_root) {
			g_root = RE::NiPointer<RE::NiNode>(RE::NiNode::Create(64));
		}
		Overlay::SetOpen(true);
		if (auto* q = RE::UIMessageQueue::GetSingleton()) {
			q->AddMessage(kMenuName, RE::UI_MESSAGE_TYPE::kShow, nullptr);
		}
	}

	void Close()
	{
		if (!g_open) {
			return;
		}
		g_open = false;
		Overlay::SetOpen(false);
		RemoveAll();
		g_sprites.clear();
		Render3D::Clear();
		if (auto* q = RE::UIMessageQueue::GetSingleton()) {
			q->AddMessage(kMenuName, RE::UI_MESSAGE_TYPE::kHide, nullptr);
		}
	}

	bool IsOpen() { return g_open; }

	void Preload(const std::vector<std::string>& a_models)
	{
		// loaded once now (the game's model cache keeps them while they're held), so opening the lab only copies them
		static std::vector<RE::NiPointer<RE::NiNode>> s_held;
		int                                           loaded = 0, oursLoaded = 0, ours = 0;
		std::string                                   failed;
		std::string                                   firstOurs;
		RE::BSResource::ErrorCode                     firstErr{};
		for (const auto& m : a_models) {
			RE::NiPointer<RE::NiNode>         node;
			RE::BSModelDB::DBTraits::ArgsType args{};
			const auto                        err = RE::BSModelDB::Demand(m.c_str(), node, args);
			const bool                        isOurs = m.rfind("Hearthbrew\\", 0) == 0;
			ours += isOurs;
			if (node) {
				s_held.push_back(node);
				++loaded;
				oursLoaded += isOurs;
				continue;
			}
			failed += fmt::format("{}{} ({})", failed.empty() ? "" : ", ", m, static_cast<int>(err));
			if (isOurs && firstOurs.empty() && err != RE::BSResource::ErrorCode::kNone) {
				firstOurs = m;
				firstErr = err;
			}
		}
		spdlog::info("Preload: {} of {} meshes loaded ({} of {} of ours)", loaded, a_models.size(), oursLoaded, ours);
		if (!failed.empty()) {
			spdlog::warn("Preload: didn't load: {}", failed);
		}
		if (!firstOurs.empty()) {
			DiagnoseMesh(firstOurs, firstErr);
		}
	}

	Id Add(const std::string& a_model)
	{
		if (!g_root) {
			g_root = RE::NiPointer<RE::NiNode>(RE::NiNode::Create(64));
		}
		auto node = Instance(a_model);
		if (!node) {
			return -1;
		}
		int id = -1;
		for (int i = 0; i < static_cast<int>(g_props.size()); ++i) {
			if (!g_props[i].used) {
				id = i;
				break;
			}
		}
		if (id < 0) {
			id = static_cast<int>(g_props.size());
			g_props.emplace_back();
		}
		auto& p = g_props[id];
		p = Prop{};
		p.used = true;
		p.model = a_model;
		p.node = node;
		node->local = RE::NiTransform();
		g_root->AttachChild(node.get(), true);
		return id;
	}

	bool Valid(Id a_id) { return a_id >= 0 && a_id < static_cast<int>(g_props.size()) && g_props[a_id].used; }

	void Remove(Id a_id)
	{
		if (!Valid(a_id)) {
			return;
		}
		auto& p = g_props[a_id];
		if (p.node && g_root) {
			g_root->DetachChild2(p.node.get());
		}
		for (auto& [i, ib, n] : p.partIb) {
			if (ib) {
				ib->Release();
			}
		}
		p = Prop{};
	}

	void RemoveAll()
	{
		for (int i = 0; i < static_cast<int>(g_props.size()); ++i) {
			Remove(i);
		}
		g_props.clear();
		Render3D::ForgetMeasures();
	}

	void Place(Id a_id, const hb::Vec3& a_pos, const hb::Quat& a_rot, float a_scale)
	{
		if (!Valid(a_id)) {
			return;
		}
		auto& p = g_props[a_id];
		p.node->local.translate = { static_cast<float>(a_pos.x), static_cast<float>(a_pos.y), static_cast<float>(a_pos.z) };
		p.node->local.rotate = FromQuat(a_rot);
		p.node->local.scale = a_scale;
		p.placed = true;
	}

	::ID3D11ShaderResourceView* FoodTexture(Id a_id)
	{
		if (!Valid(a_id) || !g_props[a_id].node) {
			return nullptr;
		}
		auto&                       p = g_props[a_id];
		::ID3D11ShaderResourceView* found = nullptr;
		int                         shapeIndex = -1;
		RE::BSVisit::TraverseScenegraphGeometries(p.node.get(), [&](RE::BSGeometry* a_geo) {
			++shapeIndex;
			if (!a_geo || found) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			std::string n = a_geo->name.c_str() ? a_geo->name.c_str() : "";
			std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (n.find("bowl") != std::string::npos || n.find("plate") != std::string::npos || n.find("spoon") != std::string::npos) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			::ID3D11ShaderResourceView* d = nullptr;
			for (const auto& sw : p.swaps) {
				const bool named = !sw.shape.empty() && _stricmp(sw.shape.c_str(), a_geo->name.c_str()) == 0;
				if (named || (sw.shape.empty() && sw.index == shapeIndex)) {
					d = SrvOfPath(sw.diffuse.c_str());
				}
			}
			if (!d) {
				auto* prop = a_geo->GetGeometryRuntimeData().shaderProperty.get();
				auto* lit = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
				auto* mat = lit ? static_cast<RE::BSLightingShaderMaterialBase*>(lit->material) : nullptr;
				if (mat) {
					d = SrvOf(mat->diffuseTexture.get());
					if (!d && mat->textureSet) {
						d = SrvOfPath(mat->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse));
					}
				}
			}
			found = d;
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		return found;
	}

	void HideShapes(Id a_id, std::vector<std::string> a_words)
	{
		if (Valid(a_id)) {
			g_props[a_id].hideShapes = std::move(a_words);
			g_props[a_id].measured = false;
			g_props[a_id].asked = false;
		}
	}

	void KeepShapes(Id a_id, std::vector<std::string> a_words)
	{
		if (Valid(a_id)) {
			g_props[a_id].keepShapes = std::move(a_words);
			g_props[a_id].measured = false;
			g_props[a_id].asked = false;
		}
	}

	bool TexturePaths(Id a_id, std::string& a_diffuse, std::string& a_normal)
	{
		if (!Valid(a_id) || !g_props[a_id].node) {
			return false;
		}
		bool found = false;
		RE::BSVisit::TraverseScenegraphGeometries(g_props[a_id].node.get(), [&](RE::BSGeometry* a_geo) {
			auto* prop = a_geo ? a_geo->GetGeometryRuntimeData().shaderProperty.get() : nullptr;
			auto* lit = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
			auto* mat = lit ? static_cast<RE::BSLightingShaderMaterialBase*>(lit->material) : nullptr;
			auto* set = mat ? mat->textureSet.get() : nullptr;
			if (!set) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			const char* d = set->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse);
			const char* n = set->GetTexturePath(RE::BSTextureSet::Texture::kNormal);
			a_diffuse = d ? d : "";
			a_normal = n ? n : "";
			found = !a_diffuse.empty();
			return found ? RE::BSVisit::BSVisitControl::kStop : RE::BSVisit::BSVisitControl::kContinue;
		});
		return found;
	}

	void SetPart(Id a_id, int a_part)
	{
		if (Valid(a_id)) {
			auto& p = g_props[a_id];
			p.part = a_part;
			p.partState = 0;
			p.measured = false;
			p.asked = false;
			p.tries = 0;
		}
	}

	int PartState(Id a_id) { return Valid(a_id) ? g_props[a_id].partState : 2; }

	int Drawn(Id a_id) { return Valid(a_id) ? g_props[a_id].drawn : 0; }

	void Relax(Id a_id)
	{
		if (Valid(a_id)) {
			auto& p = g_props[a_id];
			p.relaxed = true;
			p.measured = false;
			p.asked = false;
			p.tries = 0;
		}
	}

	std::string WhyNotDrawn(Id a_id)
	{
		if (!Valid(a_id) || !g_props[a_id].node) {
			return "not loaded";
		}
		auto&       p = g_props[a_id];
		std::string out;
		int         n = 0;
		RE::BSVisit::TraverseScenegraphGeometries(p.node.get(), [&](RE::BSGeometry* a_geo) {
			++n;
			const char* kind = a_geo && a_geo->GetRTTI() ? a_geo->GetRTTI()->name : "?";
			std::string why;
			auto*       tri = a_geo ? a_geo->AsTriShape() : nullptr;
			auto&       gd = a_geo->GetGeometryRuntimeData();
			auto*       prop = gd.shaderProperty.get();
			auto*       lit = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
			Buffers     bufs;
			if (!tri) {
				why = "not a triangle shape";
			} else if (!Visible(a_geo, p.node.get())) {
				why = "hidden";
			} else if (!lit) {
				why = fmt::format("its shader isn't a lighting shader ({})", prop && prop->GetRTTI() ? prop->GetRTTI()->name : "none");
			} else if (!lit->material) {
				why = "no material";
			} else if (!BuffersOf(a_geo, bufs)) {
				why = fmt::format("no vertex data on the graphics card (renderer data {}, skin {})", gd.rendererData ? "yes" : "none", gd.skinInstance ? "yes" : "none");
			} else {
				why = "drawable";
			}
			out += fmt::format("{}[{} '{}': {}]", out.empty() ? "" : " ", kind, a_geo && a_geo->name.c_str() ? a_geo->name.c_str() : "", why);
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		return n ? out : "no shapes at all";
	}

	bool TopPoint(Id a_id, hb::Vec3& a_out)
	{
		if (!Valid(a_id) || !g_props[a_id].node) {
			return false;
		}
		auto& p = g_props[a_id];
		if (p.topState == 2) {
			a_out = p.top;
			return true;
		}
		if (p.topState == 3) {
			return false;
		}
		std::vector<float> all;
		bool               ready = true;
		RE::BSVisit::TraverseScenegraphGeometries(p.node.get(), [&](RE::BSGeometry* a_geo) {
			Buffers bufs;
			if (LeftOut(p, a_geo) || !BuffersOf(a_geo, bufs) || !Visible(a_geo, p.node.get())) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			const auto id = (reinterpret_cast<std::uint64_t>(bufs.vb) ^ (static_cast<std::uint64_t>(bufs.vertexCount) << 48) ^ (bufs.desc * 0x9E3779B97F4A7C15ull)) + 0x5157;
			std::vector<float>         pos;
			std::vector<std::uint16_t> idx;
			if (!Render3D::GeometryResult(id, pos, idx)) {
				Render3D::RequestGeometry(id, bufs.vb, bufs.ib, bufs.desc, bufs.vertexCount, bufs.indexCount);
				ready = false;
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			float rot[9], tr[3], sc;
			Relative(p.node->world, a_geo->world, rot, tr, sc);
			for (std::size_t k = 0; k + 2 < pos.size(); k += 3) {
				for (int i = 0; i < 3; ++i) {
					all.push_back((rot[i * 3] * pos[k] + rot[i * 3 + 1] * pos[k + 1] + rot[i * 3 + 2] * pos[k + 2]) * sc + tr[i]);
				}
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		if (!ready || all.empty()) {
			if (++p.topTries > 120) {
				p.topState = 3;
			}
			return false;
		}
		float lo = 1e9f, hi = -1e9f;
		for (std::size_t k = 2; k < all.size(); k += 3) {
			lo = (std::min)(lo, all[k]);
			hi = (std::max)(hi, all[k]);
		}
		// the middle of what's near the very top (a candle's wick, the tallest candle's tip)
		const float cut = hi - (hi - lo) * 0.04f;
		double      sx = 0, sy = 0;
		int         n = 0;
		for (std::size_t k = 0; k + 2 < all.size(); k += 3) {
			if (all[k + 2] >= cut) {
				sx += all[k];
				sy += all[k + 1];
				++n;
			}
		}
		p.top = { sx / (std::max)(1, n), sy / (std::max)(1, n), hi };
		p.topState = 2;
		a_out = p.top;
		return true;
	}

	bool NodeAt(Id a_id, const char* a_name, hb::Vec3& a_out)
	{
		if (!Valid(a_id) || !g_props[a_id].node) {
			return false;
		}
		auto& p = g_props[a_id];
		auto* o = p.node->GetObjectByName(RE::BSFixedString(a_name));
		if (!o) {
			return false;
		}
		float rot[9], pos[3], sc;
		Relative(p.node->world, o->world, rot, pos, sc);
		a_out = { pos[0], pos[1], pos[2] };
		return true;
	}

	std::vector<ShapeBox> ShapeBoxes(Id a_id)
	{
		if (!Valid(a_id) || !g_props[a_id].measured) {
			return {};
		}
		return g_props[a_id].shapeBoxes;
	}

	std::vector<std::string> ShapeNames(Id a_id)
	{
		std::vector<std::string> out;
		if (!Valid(a_id) || !g_props[a_id].node) {
			return out;
		}
		RE::BSVisit::TraverseScenegraphGeometries(g_props[a_id].node.get(), [&](RE::BSGeometry* a_geo) {
			std::string n = a_geo && a_geo->name.c_str() ? a_geo->name.c_str() : "";
			std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			out.push_back(std::move(n));
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		return out;
	}

	void SwapTextures(Id a_id, const std::string& a_shape, int a_index, const std::string& a_diffuse, const std::string& a_normal)
	{
		if (Valid(a_id)) {
			auto full = [](const std::string& a_p) {
				if (a_p.empty()) {
					return a_p;
				}
				std::string l = a_p;
				std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				return l.rfind("textures\\", 0) == 0 || l.rfind("textures/", 0) == 0 ? a_p : "textures\\" + a_p;
			};
			g_props[a_id].swaps.push_back({ a_shape, full(a_diffuse), full(a_normal), a_index });
		}
	}

	void Stretch(Id a_id, float a_x, float a_y, float a_z)
	{
		if (Valid(a_id)) {
			auto& p = g_props[a_id];
			p.scale3[0] = a_x;
			p.scale3[1] = a_y;
			p.scale3[2] = a_z;
		}
	}

	void StretchWorld(Id a_id, float a_x, float a_y, float a_z)
	{
		if (Valid(a_id)) {
			auto& p = g_props[a_id];
			p.world3[0] = a_x;
			p.world3[1] = a_y;
			p.world3[2] = a_z;
		}
	}

	void Hide(Id a_id, bool a_hidden)
	{
		if (Valid(a_id)) {
			g_props[a_id].hidden = a_hidden;
		}
	}

	Look& LookOf(Id a_id)
	{
		static Look s_none;
		return Valid(a_id) ? g_props[a_id].look : (s_none = Look{});
	}

	bool FlatBounds(Id a_id, hb::Vec3& a_min, hb::Vec3& a_max)
	{
		if (!Valid(a_id)) {
			return false;
		}
		auto& p = g_props[a_id];
		TryBounds(p);
		if (!p.measured) {
			return false;
		}
		a_min = p.fmin;
		a_max = p.fmax;
		return true;
	}

	bool Bounds(Id a_id, hb::Vec3& a_min, hb::Vec3& a_max)
	{
		if (!Valid(a_id)) {
			return false;
		}
		auto& p = g_props[a_id];
		TryBounds(p);
		if (!p.measured) {
			return false;
		}
		a_min = p.bmin;
		a_max = p.bmax;
		return true;
	}

	ID3D11ShaderResourceView* Skin(Id a_id) { return Valid(a_id) ? g_props[a_id].skin : nullptr; }
	ID3D11ShaderResourceView* Texture(const char* a_path) { return SrvOfPath(a_path); }

	void SetCamera(const hb::Vec3& a_target, float a_dist, bool a_snap)
	{
		g_camWant = a_target;
		g_camDistWant = a_dist;
		if (a_snap) {
			g_camAt = a_target;
			g_camDist = a_dist;
		}
	}

	void SetHaze(const hb::Vec3& a_pos, float a_amount)
	{
		g_hazePos = a_pos;
		g_haze = a_amount;
	}

	void SetFire(const hb::Vec3& a_pos, float a_heat)
	{
		g_firePos = a_pos;
		g_fireHeat = a_heat;
	}

	void SetSprites(std::vector<Render3D::Sprite>&& a_sprites) { g_sprites = std::move(a_sprites); }

	bool Project(const hb::Vec3& a_p, float& a_sx, float& a_sy)
	{
		if (!g_placed) {
			return false;
		}
		const float x = static_cast<float>(a_p.x), y = static_cast<float>(a_p.y), z = static_cast<float>(a_p.z);
		const float cx = g_vp[0] * x + g_vp[1] * y + g_vp[2] * z + g_vp[3];
		const float cy = g_vp[4] * x + g_vp[5] * y + g_vp[6] * z + g_vp[7];
		const float cw = g_vp[12] * x + g_vp[13] * y + g_vp[14] * z + g_vp[15];
		if (cw <= 0.01f) {
			return false;
		}
		a_sx = (cx / cw * 0.5f + 0.5f) * g_screenW;
		a_sy = (0.5f - cy / cw * 0.5f) * g_screenH;
		return std::isfinite(a_sx) && std::isfinite(a_sy);
	}

	bool Unproject(float a_sx, float a_sy, double a_planeZ, double& a_x, double& a_y)
	{
		if (!g_placed) {
			return false;
		}
		// the ray from the eye through the pixel, onto the plane z = a_planeZ
		const float aspect = g_screenW / (std::max)(1.0f, g_screenH);
		const float nx = (a_sx / g_screenW * 2.0f - 1.0f) * g_th * aspect;
		const float ny = (1.0f - a_sy / g_screenH * 2.0f) * g_th;
		const double d[3] = { g_fwd[0] + g_right[0] * nx + g_up[0] * ny, g_fwd[1] + g_right[1] * nx + g_up[1] * ny, g_fwd[2] + g_right[2] * nx + g_up[2] * ny };
		if (std::abs(d[2]) < 1e-6) {
			return false;
		}
		const double t = (a_planeZ - g_eye[2]) / d[2];
		if (t <= 0.0) {
			return false;
		}
		a_x = g_eye[0] + d[0] * t;
		a_y = g_eye[1] + d[1] * t;
		return true;
	}

	float PixelsPerUnit(const hb::Vec3& a_at)
	{
		float ax = 0, ay = 0, bx = 0, by = 0;
		if (!Project(a_at, ax, ay) || !Project({ a_at.x + 1.0, a_at.y, a_at.z }, bx, by)) {
			return 10.0f;
		}
		return std::hypot(bx - ax, by - ay);
	}

	void Update(float a_dt)
	{
		if (!g_open || !g_root) {
			return;
		}
		Camera(a_dt);
		RE::NiUpdateData ud;
		g_root->Update(ud);

		Render3D::Frame f;
		f.show = true;
		const float since = std::chrono::duration<float>(std::chrono::steady_clock::now() - g_shownAt).count();
		f.blur = std::clamp(since / 0.4f, 0.0f, 1.0f);
		f.reveal = std::clamp((since - 0.1f) / 0.6f, 0.0f, 1.0f);
		std::memcpy(f.viewProj, g_vp, sizeof(g_vp));
		std::memcpy(f.camPos, g_eye, sizeof(g_eye));
		std::memcpy(f.camRight, g_right, sizeof(g_right));
		std::memcpy(f.camUp, g_up, sizeof(g_up));
		f.shadowCenter[0] = 0.0f;
		f.shadowCenter[1] = 0.0f;
		f.shadowHalf[0] = 44.0f;
		f.shadowHalf[1] = 30.0f;
		f.fire[0] = static_cast<float>(g_firePos.x);
		f.fire[1] = static_cast<float>(g_firePos.y);
		f.fire[2] = static_cast<float>(g_firePos.z);
		// the fire's glow: reaching further and brighter as it grows (onto the pot, the board, the dough)
		f.fire[3] = 40.0f + 40.0f * std::clamp(g_fireHeat, 0.0f, 1.3f);
		const float fh = std::clamp(g_fireHeat, 0.0f, 1.4f);
		f.fireColor[0] = 1.0f * fh * 2.2f;
		f.fireColor[1] = 0.44f * fh * 2.2f;
		f.fireColor[2] = 0.13f * fh * 2.2f;
		f.fireHeat = fh;
		f.haze[0] = static_cast<float>(g_hazePos.x);
		f.haze[1] = static_cast<float>(g_hazePos.y);
		f.haze[2] = static_cast<float>(g_hazePos.z);
		f.haze[3] = g_haze;
		f.sprites = g_sprites;
		for (auto& p : g_props) {
			if (!p.used || !p.placed || p.hidden || !p.node) {
				continue;
			}
			p.drawn = 0;
			TryBounds(p);
			if (p.part != 0 && !p.measured) {
				continue;  // (split, but not yet)
			}
			int shapeIndex = -1;
			RE::BSVisit::TraverseScenegraphGeometries(p.node.get(), [&](RE::BSGeometry* a_geo) {
				++shapeIndex;
				auto* tri = a_geo ? a_geo->AsTriShape() : nullptr;
				if (!tri || (!p.relaxed && !Visible(a_geo, p.node.get())) || LeftOut(p, a_geo)) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				if (p.look.onlyFlat && p.measured && p.flatIndex >= 0 && shapeIndex != p.flatIndex) {
					return RE::BSVisit::BSVisitControl::kContinue;  // (its bowl)
				}
				if (p.look.hideFlat && p.measured && p.flatIndex >= 0 && shapeIndex == p.flatIndex) {
					return RE::BSVisit::BSVisitControl::kContinue;  // (the stew modelled in a game pot)
				}
				auto& gd = a_geo->GetGeometryRuntimeData();
				auto* rd = gd.rendererData;
				auto* prop = gd.shaderProperty.get();
				auto* lit = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
				auto* mat = lit ? static_cast<RE::BSLightingShaderMaterialBase*>(lit->material) : nullptr;
				// relaxed: a part with an effect shader is drawn too, by its own texture
				auto* efp = !mat && p.relaxed && prop ? netimmerse_cast<RE::BSEffectShaderProperty*>(prop) : nullptr;
				auto* efm = efp ? static_cast<RE::BSEffectShaderMaterial*>(efp->material) : nullptr;
				Buffers bufs;
				(void)rd;
				if ((!mat && !efm) || !BuffersOf(a_geo, bufs)) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				Render3D::Item it;
				it.vb = bufs.vb;
				it.ib = bufs.ib;
				it.desc = bufs.desc;
				it.indexCount = bufs.indexCount;
				if (p.part != 0) {
					// only this part's triangles (nothing of it in this shape: the shape isn't drawn)
					bool found = false;
					for (const auto& [si, ib, n] : p.partIb) {
						if (si == shapeIndex) {
							it.ib = ib;
							it.indexCount = n;
							found = true;
						}
					}
					if (!found) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
				}
				it.vertexCount = bufs.vertexCount;
				it.name = a_geo->name.c_str();
				// The geometry's place, with the prop's stretches: along its own axes (inside its rotation) and along the
				// lab's (outside it). One matrix, not a pure rotation: world = W R S (rel) * s + t.
				{
					float rel[9], relPos[3], relScale = 1.0f;
					Relative(p.node->world, a_geo->world, rel, relPos, relScale);
					const auto& pw = p.node->world;
					const float ps = pw.scale;
					float       m[9];
					for (int r = 0; r < 3; ++r) {
						for (int c = 0; c < 3; ++c) {
							float v = 0.0f;
							for (int k = 0; k < 3; ++k) {
								v += pw.rotate.entry[r][k] * p.scale3[k] * rel[k * 3 + c];
							}
							m[r * 3 + c] = p.world3[r] * v * relScale * ps;
						}
					}
					float t[3];
					for (int r = 0; r < 3; ++r) {
						float v = 0.0f;
						for (int k = 0; k < 3; ++k) {
							v += pw.rotate.entry[r][k] * p.scale3[k] * relPos[k];
						}
						t[r] = p.world3[r] * v * ps;
					}
					std::memcpy(it.rot, m, sizeof(m));
					it.pos[0] = pw.translate.x + t[0];
					it.pos[1] = pw.translate.y + t[1];
					it.pos[2] = pw.translate.z + t[2];
					it.scale = 1.0f;
				}
				auto* set = mat ? mat->textureSet.get() : nullptr;
				it.diffuse = mat ? SrvOf(mat->diffuseTexture.get()) : SrvOf(efm->sourceTexture.get());
				if (!it.diffuse && set) {
					it.diffuse = SrvOfPath(set->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse));
				}
				if (!it.diffuse && efm && efm->sourceTexturePath.c_str() && *efm->sourceTexturePath.c_str()) {
					it.diffuse = SrvOfPath(efm->sourceTexturePath.c_str());
				}
				// the form's own textures for this shape (the game's stews share one mesh, told apart this way)
				for (const auto& sw : p.swaps) {
					const bool named = !sw.shape.empty() && _stricmp(sw.shape.c_str(), a_geo->name.c_str()) == 0;
					if (named || (sw.shape.empty() && sw.index == shapeIndex)) {
						if (auto* d = SrvOfPath(sw.diffuse.c_str())) {
							it.diffuse = d;
							// a swapped texture's alpha needn't be what the shape's own material cuts by (the game's
							// cabbage wore one and vanished): no cut-out on it
							it.test = false;
							it.blend = false;
						}
						if (auto* n = SrvOfPath(sw.normal.c_str())) {
							it.normal = n;
						}
					}
				}
				if (!p.skin && it.diffuse) {
					p.skin = it.diffuse;
				}
				if (mat) {
					it.normal = SrvOf(mat->normalTexture.get());
					if (!it.normal && set) {
						it.normal = SrvOfPath(set->GetTexturePath(RE::BSTextureSet::Texture::kNormal));
					}
					if (mat->GetFeature() == RE::BSShaderMaterial::Feature::kEnvironmentMap) {
						auto* env = static_cast<RE::BSLightingShaderMaterialEnvmap*>(mat);
						it.env = SrvOf(env->envTexture.get());
						it.envMask = SrvOf(env->envMaskTexture.get());
						it.envScale = env->envMapScale;
					}
					const bool specular = lit->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kSpecular);
					it.specColor[0] = mat->specularColor.red;
					it.specColor[1] = mat->specularColor.green;
					it.specColor[2] = mat->specularColor.blue;
					it.specScale = specular ? mat->specularColorScale : 0.0f;
					it.gloss = mat->specularPower;
					it.alpha = mat->materialAlpha;
				} else {
					it.specScale = 0.0f;
					it.gloss = 10.0f;
					it.alpha = 1.0f;
				}
				if (auto* ap = gd.alphaProperty.get()) {
					it.blend = ap->GetAlphaBlending();
					it.test = ap->GetAlphaTesting();
					it.alphaRef = ap->alphaThreshold / 255.0f;
				}
				const auto& lk = p.look;
				if (lk.skin) {
					it.diffuse = lk.skin;
					it.normal = nullptr;
				}
				std::memcpy(it.tint, lk.tint, sizeof(it.tint));
				std::memcpy(it.lift, lk.lift, sizeof(it.lift));
				std::memcpy(it.emissive, lk.emissive, sizeof(it.emissive));
				std::memcpy(it.clips, lk.clips, sizeof(it.clips));
				std::memcpy(it.flesh, lk.flesh, sizeof(it.flesh));
				std::memcpy(it.shape, lk.shape, sizeof(it.shape));
				std::memcpy(it.uv, lk.uv, sizeof(it.uv));
				it.cookMode = lk.cookMode;
				std::memcpy(it.cook, lk.cook, sizeof(it.cook));
				std::memcpy(it.cookAxis, lk.cookAxis, sizeof(it.cookAxis));
				std::memcpy(it.cookRef, lk.cookRef, sizeof(it.cookRef));
				it.shadow = lk.shadow;
				it.fleshTex = lk.fleshTex;
				it.sear = lk.sear;
				it.unshadowed = lk.unshadowed;
				std::memcpy(it.hollow, lk.hollow, sizeof(it.hollow));
				it.hollowDepth = lk.hollowDepth;
				std::memcpy(it.fx, lk.fx, sizeof(it.fx));
				std::memcpy(it.spot, lk.spot, sizeof(it.spot));
				std::memcpy(it.fx2, lk.fx2, sizeof(it.fx2));
				std::memcpy(it.glass, lk.glass, sizeof(it.glass));
				if (lk.glass[3] > 0.5f) {
					it.blend = true;
					it.test = false;
					it.shadow = false;
				}
				if (lk.alpha < 0.999f) {
					it.alpha = lk.alpha;
					it.blend = true;
					it.fade = true;
					it.test = false;
					it.shadow = false;
				}
				f.items.push_back(std::move(it));
				++p.drawn;
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}
		Render3D::Submit(std::move(f));
	}
}

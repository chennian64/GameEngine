# CustomGameEngine — A WoW-style Editor & Custom Game Engine (C++20 + Lua 5.4)

**English** | [简体中文](README.zh-CN.md)

A self-built **C++20 + Lua 5.4.7** game engine and desktop world editor: from object database and script sandbox, through headless simulation, to a four-backend renderer, WoW-style UI and a standalone playable client — all first-party. ~123K lines of C++ across 9 modules, 24 CTest regression suites, 4 RHI backends.

**Core architectural rules**: three-layer decoupling (Authoring / Data / Runtime) · logic separated from presentation (fixed 30 Hz tick + snapshots) · stable keys with isolated localization · safe sandboxing and non-blocking debugging first.

---

## Screenshots

| Combat & damage meters | Elite encounter |
| --- | --- |
| ![Combat](screenshots/1.png) | ![Elite encounter](screenshots/2.png) |

| Character sheet | Specializations & talents |
| --- | --- |
| ![Character sheet](screenshots/3.png) | ![Talents](screenshots/4.png) |

| Item tooltip & affixes | Group encounter |
| --- | --- |
| ![Item tooltip](screenshots/5.png) | ![Group encounter](screenshots/6.png) |

| Reputation / mounts / glyphs | Quest log & bags |
| --- | --- |
| ![Reputation and mounts](screenshots/7.png) | ![Quests and bags](screenshots/8.png) |

| Editor · talent tree visual system | Editor · item & 3D try-on |
| --- | --- |
| ![Talent tree editor](screenshots/9.png) | ![Item editor](screenshots/10.png) |

![Editor workspace](screenshots/11.png)

---

## Architecture

| Layer | Directory | Files / LOC | Responsibilities |
| --- | --- | --- | --- |
| Core foundation | `src/CoreBase` | 8 / 1.2K | Pure C++20 STL: `consteval` compile-time `StringId` (`"..."_id`), 64-bit generational `EntityHandle`, fixed-point `Fixed32_16`, deterministic `Xoshiro256**` PRNG, SHA-256, `.wmap` archive + `Vfs`, structured `Logger` |
| Object database | `src/ObjectDB` | 5 / 4.9K | Schema-driven (`schemas/object_schema.json`), Base → Delta multi-level inheritance overrides, arithmetic/geometric batch fill for level arrays, cross-table delete reference checks, `StringTable` localization isolation, drift-free `ModifierStack`, runtime Flyweight binary baking, reputation system |
| Scripting & compilation | `src/ScriptRuntime` | 8 / 4.6K | Lua 5.4.7 sandbox with memory and instruction quotas, C++20 Concepts binding bridge, declarative `TriggerApiRegistry` (`schemas/trigger_api.json`), strongly-typed ECA AST → Lua transpiler with bidirectional `SourceMap`, per-coroutine `EventContext` snapshot scheduling, `LUA_MASKLINE` non-blocking breakpoint/step debugger, AI script templates |
| Headless simulation core | `src/SimCore` | 27 / 36.2K | **Zero render/UI dependencies**: EnTT ECS, 30 Hz fixed-step main loop, 2D spatial hash grid (deterministically ordered by `EntityHandle::index`), heightmap/cliff/A* and flow-field pathfinding, area enter/exit with deferred event queue, input-frame replay with deterministic world hash, double-buffered `RenderSnapshot`, dungeon/monster AI/combat/progression/cheat systems |
| Map toolchain | `src/AssetPacker` | 5 / 4.8K | Map project JSON I/O, object and terrain binary baking, ECA transpilation with Lua bytecode precompilation (`lua_dump`), SHA-256 verified single-file `.wmap` packing/loading, campaign packing, `AssetPackerCli` |
| Renderer | `src/RenderCore` | 34 / 20.9K | Four RHI backends (OpenGL 3.3 / D3D11 / D3D12 / Vulkan), HLSL shaders compiled via `dxc` (including SPIR-V); chunked heightmap + 8-layer splatmap terrain + pathfinding texture flags + blighted ground, local water/lava volumes, point lights and bloom, HD skeletal skinning with modular weapon/armor attachment, spell VFX, spatial audio, offscreen 3D preview |
| WoW-style UI | `src/WowUi` | 26 / 13.2K | Custom-painted UI suite independent of ImGui defaults: character sheet, talent trees, spellbook, bags, quest log, shop/auction, enchanter, dungeon finder, dialogue window, progression windows, buff bar, RTS command card |
| World editor | `src/WorldEditor` | 11 / 28.5K | Dear ImGui docking workspaces: terrain/pathfinding/water/point-light/ambient-audio viewport editing, 3-axis gizmo, object & visual system editors (talent trees / item sets / loot / growth / ECA triggers / quest-graph UI canvas / AI rules / tech tree / campaigns), Lua code editor with debugger, non-blocking PIE debugging, `.wmap` and campaign export, global command undo stack |
| Playable client | `src/GameClient` | 1 / 8.4K | Standalone runner for `.wmap` / campaigns / TD mode with full combat, bags, talents, reputation, mounts, damage meters and auto-play AI |

## Repository layout

```
src/            9 engine modules (see table above)
tests/          24 CTest regression suites (~17K lines)
schemas/        object schema, built-in prototypes, class prototypes, trigger API, content packs
tools/artgen/   71 procedural art generation scripts (GLB / icons / portraits / BGM / .wmap packing)
tools/          dungeon_shot (offscreen screenshots), compile_shaders, equipment viewer generator
third_party/    dxc headers and licenses (HLSL → DXIL / SPIR-V)
cmake/          FetchContent dependency declarations
screenshots/    README screenshots
assets/         generated game assets (not tracked — see below)
```

## Build

**Requirements**: Windows 10/11 x64, Visual Studio 2022 (MSVC v143), CMake ≥ 3.24, Git. Dependencies are fetched automatically via `FetchContent`: Lua 5.4.7, EnTT 3.14.0, nlohmann/json 3.11.3, GLFW 3.4, Dear ImGui 1.91.8-docking, Vulkan-Headers 1.3.296 (the Vulkan backend loads `vulkan-1.dll` dynamically, so no Vulkan SDK is required).

```powershell
# 1. Configure (downloads dependencies on first run)
cmake -S D:\GameEngine -B D:\GameEngine\build -G "Visual Studio 17 2022" -A x64

# 2. Build everything in parallel (Release)
cmake --build D:\GameEngine\build --config Release --parallel

# 3. Run the headless regression suite
ctest --test-dir D:\GameEngine\build -C Release --output-on-failure
```

CMake options: `WCE_BUILD_GUI` (ON by default — turn off for a headless engine + packer only build), `WCE_BUILD_TESTS` (ON by default), `WCE_ENABLE_LTO` (OFF by default).

## Running

### 1) From a source build

After `cmake --build ... --config Release`, binaries land under `build\`:

| Executable | Purpose |
| --- | --- |
| `build\src\WorldEditor\Release\WorldEditor.exe` | World editor with a built-in demo project and PIE debugging |
| `build\src\GameClient\Release\GameClient.exe <map.wmap>` | Playable client; also supports `--campaign <file> [chapter]` and `--td` |
| `build\src\AssetPacker\Release\AssetPackerCli.exe <src> <schemaDir> <out.wmap>` | Map packing; `--project-out <dir>` exports the project, `--demo` generates the demo battlefield |
| `build\dungeon_shot\Release\dungeon_shot.exe` | Offscreen screenshots (hidden window, never steals focus) |

Common commands, run from the repository root:

```powershell
# HD showcase map — the default when no map path is given
build\src\GameClient\Release\GameClient.exe

# Tower-defense demo map (regenerated into assets\maps\azeroth_bastion_td.wmap)
build\src\GameClient\Release\GameClient.exe --td

# Any packed map, relative or absolute path
build\src\GameClient\Release\GameClient.exe assets\maps\azeroth_hd_showcase.wmap

# Campaign with an optional 0-based chapter index
build\src\GameClient\Release\GameClient.exe --campaign assets\maps\my_campaign.wcamp 0

# World editor
build\src\WorldEditor\Release\WorldEditor.exe

# Pack a map project into a single .wmap
build\src\AssetPacker\Release\AssetPackerCli.exe --demo schemas assets\maps\my_map.wmap --project-out assets\maps\my_map
```

### 2) From the GitHub release

The [v1.0 release](https://github.com/chennian64/GameEngine/releases/tag/v1.0) ships prebuilt `WorldEditor.exe`, `GameClient.exe`, the two demo maps and the HD art pack `wce_hd_art.wmap` (~674 MB).

The binaries resolve `schemas/` and `assets/` against the source directory they were built in (`D:\GameEngine`), so lay the downloaded files out like this before running:

```
D:\GameEngine\
├─ schemas\                          copy from the repo (5 JSON files)
└─ assets\
   ├─ wce_hd_art.wmap                from the release
   └─ maps\
      ├─ azeroth_hd_showcase.wmap    from the release
      └─ azeroth_bastion_td.wmap     from the release
```

Then, from `D:\GameEngine`:

```powershell
# Client with the showcase map
<path to>\GameClient.exe assets\maps\azeroth_hd_showcase.wmap

# Client with the tower-defense map
<path to>\GameClient.exe assets\maps\azeroth_bastion_td.wmap

# World editor
<path to>\WorldEditor.exe
```

For a fully relocatable build, build from source into the directory layout you want — `schemas/` and `assets/` are the only runtime inputs besides the exe itself.

### 3) Choosing a render backend

Pass `--backend gl|d3d11|d3d12|vulkan` or set the `WCE_BACKEND` environment variable. OpenGL 3.3 is the default; the Vulkan backend loads `vulkan-1.dll` at runtime and falls back with a message if the driver is missing.

## Assets are not in the repository

The 2000+ models, icons, portraits, audio files and `.wmap` archives under `assets/` are all **procedurally generated artifacts** and are excluded by `.gitignore`. From a clean clone, regenerate them like this:

```powershell
python tools\artgen\generate_all.py            # full generation of GLB / icons / portraits / BGM
python tools\artgen\audit_assets.py            # asset gap audit (--json for scripting)
build\src\AssetPacker\Release\AssetPackerCli.exe --demo schemas assets\maps\azeroth_td.wmap --project-out assets\maps\azeroth_td
```

Incremental workflow (avoid a full rerun): `patch_proto_models.py` to fill in `model_kind`/`scale` → the matching `pack_*.py` to generate and merge into the `.wmap` → `audit_assets.py` to verify.

## Tests

The 24 suites under `tests/` cover: CoreBase, ObjectDB, Lua sandbox and transpiler, simulation determinism (world hash + input replay), `.wmap` round-trip, trigger actions, hero/monster/script AI, progression systems, glyphs and runes, gem socketing, item affixes and sets, cheats, buffs, PvP duels/arenas/lockstep, save/load, editor backend and gap features, audio and assets. All are headless — no renderer or manual interaction required.

## License

[MIT](LICENSE) © 2026 chennian

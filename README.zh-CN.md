# CustomGameEngine — 类魔兽世界编辑器 · 自定义游戏引擎（C++20 + Lua 5.4）

**简体中文** | [English](README.md)

一套自研的 **C++20 + Lua 5.4.7** 游戏引擎与桌面世界编辑器：从物编数据、脚本沙箱、无头仿真，到四后端渲染、魔兽风 UI 与独立试玩客户端全链路自持。约 12.3 万行 C++ 源码、9 个模块、24 个 CTest 回归测试、4 套 RHI 后端。

**核心架构红线**：三层解耦（Authoring / Data / Runtime）· 逻辑与表现分离（固定 30Hz Tick + Snapshot）· 稳定键与本地化隔离 · 安全沙箱与非阻塞调试优先。

---

## 示例图

| 战斗与统计 | 精英遭遇战 |
| --- | --- |
| ![战斗场景](screenshots/1.png) | ![精英遭遇战](screenshots/2.png) |

| 角色属性 | 专精与天赋 |
| --- | --- |
| ![角色信息](screenshots/3.png) | ![专精天赋](screenshots/4.png) |

| 装备详情与词缀 | 团队遭遇战 |
| --- | --- |
| ![装备详情](screenshots/5.png) | ![团队遭遇战](screenshots/6.png) |

| 声望 / 坐骑 / 雕文 | 任务日志与行囊 |
| --- | --- |
| ![声望与坐骑](screenshots/7.png) | ![任务与行囊](screenshots/8.png) |

| 编辑器 · 天赋树可视化系统 | 编辑器 · 物品与 3D 试穿 |
| --- | --- |
| ![天赋树编辑](screenshots/9.png) | ![物品编辑与试穿](screenshots/10.png) |

![编辑器工作区](screenshots/11.png)

---

## 架构模块

| 层级 | 目录 | 文件 / 行数 | 职责与特性 |
| --- | --- | --- | --- |
| 基础设施层 | `src/CoreBase` | 8 / 1.2K | 纯 C++20 STL：`consteval` 编译期 `StringId`（`"..."_id`）、64 位代际 `EntityHandle`、定点数 `Fixed32_16`、确定性 `Xoshiro256**` PRNG、SHA-256、`.wmap` 归档与 `Vfs`、结构化 `Logger` |
| 物编数据层 | `src/ObjectDB` | 5 / 4.9K | Schema 元数据驱动（`schemas/object_schema.json`）、Base → Delta 多级继承覆写、多等级数组等差/等比批填充、跨表删除引用检查、`StringTable` 本地化隔离、`ModifierStack` 零漂移属性栈、运行时 Flyweight 二进制烘焙、声望体系 |
| 脚本与编译层 | `src/ScriptRuntime` | 8 / 4.6K | Lua 5.4.7 内存/指令双配额沙箱、C++20 Concepts 绑定桥、声明式 `TriggerApiRegistry`（`schemas/trigger_api.json`）、强类型 ECA AST → Lua 转译器与双向 `SourceMap`、协程独立 `EventContext` 快照调度、`LUA_MASKLINE` 非阻塞断点/单步调试器、AI 脚本模板 |
| 无头仿真内核 | `src/SimCore` | 27 / 36.2K | **零渲染/UI 依赖**：EnTT ECS、30Hz 固定步长主循环、二维空间哈希网格（按 `EntityHandle::index` 确定性排序）、地形高度图/悬崖/A* 与流场寻路、区域进出与延迟事件队列、指令帧回放与确定性世界哈希、双缓冲 `RenderSnapshot`、地下城/怪物 AI/战斗/成长/作弊系统 |
| 地图打包工具链 | `src/AssetPacker` | 5 / 4.8K | 地图工程 JSON 存取、物编与地形二进制烘焙、ECA 转译与 Lua 字节码预编译（`lua_dump`）、单文件 `.wmap` SHA-256 校验打包与加载、战役打包、`AssetPackerCli` |
| 渲染表现层 | `src/RenderCore` | 34 / 20.9K | 四后端 RHI（OpenGL 3.3 / D3D11 / D3D12 / Vulkan），HLSL 着色器经 `dxc` 编译（含 SPIR-V）；分块高度图 + 8 层 Splatmap 地形 + 寻路纹理标志 + 腐蚀地表、局部水位水体/熔岩、点光源与辉光、HD 骨骼蒙皮与模块化武器装备挂载、法术 VFX、空间音频、离屏 3D 预览 |
| 魔兽风 UI 层 | `src/WowUi` | 26 / 13.2K | 独立于 ImGui 的自绘 UI 套装：角色面板、天赋树、技能书、背包、任务日志、拍卖/商店、附魔、地城查找器、对话窗、进度窗、Buff 条、RTS 指令面板 |
| 世界编辑器 | `src/WorldEditor` | 11 / 28.5K | Dear ImGui Docking 多工作区：地形/寻路/水面/点光/环境音视口编辑、Gizmo 三轴、物编与可视化系统编辑器（天赋树/物品套装/掉落/成长/ECA 触发器/任务剧情 UI 画布/AI 规则/科技树/战役）、Lua 代码编辑器与调试器、PIE 非阻塞调试、`.wmap` 与战役导出、全局命令撤销栈 |
| 试玩客户端 | `src/GameClient` | 1 / 8.4K | 独立加载 `.wmap` / 战役 / TD 模式运行，完整战斗、背包、天赋、声望、坐骑、统计面板与自动 AI |

## 目录结构

```
src/            9 个引擎模块（见上表）
tests/          24 个 CTest 回归测试套件（约 1.7 万行）
schemas/        物编对象 Schema、内置原型、职业原型、触发器 API、内容包
tools/artgen/   71 个程序化美术生成脚本（GLB / 图标 / 头像 / BGM / .wmap 打包）
tools/          dungeon_shot（离屏截图）、compile_shaders、装备图鉴生成
third_party/    dxc 头文件与许可证（HLSL → DXIL / SPIR-V 编译）
cmake/          FetchContent 依赖声明
screenshots/    README 示例图
assets/         生成的游戏资产（不入库，见下）
```

## 构建

**环境**：Windows 10/11 x64、Visual Studio 2022（MSVC v143）、CMake ≥ 3.24、Git。依赖通过 `FetchContent` 自动拉取：Lua 5.4.7、EnTT 3.14.0、nlohmann/json 3.11.3、GLFW 3.4、Dear ImGui 1.91.8-docking、Vulkan-Headers 1.3.296（后端动态加载 `vulkan-1.dll`，无需安装 Vulkan SDK）。

```powershell
# 1. 配置（首次会自动下载依赖）
cmake -S D:\GameEngine -B D:\GameEngine\build -G "Visual Studio 17 2022" -A x64

# 2. 全量并行编译（Release）
cmake --build D:\GameEngine\build --config Release --parallel

# 3. 运行无头回归测试
ctest --test-dir D:\GameEngine\build -C Release --output-on-failure
```

CMake 选项：`WCE_BUILD_GUI`（默认 ON，关掉只编译无头内核与打包工具）、`WCE_BUILD_TESTS`（默认 ON）、`WCE_ENABLE_LTO`（默认 OFF）。

## 运行

### 1) 从源码构建后运行

执行 `cmake --build ... --config Release` 后，可执行文件位于 `build\` 下：

| 可执行文件 | 说明 |
| --- | --- |
| `build\src\WorldEditor\Release\WorldEditor.exe` | 世界编辑器，自带示例工程与内置 PIE 调试 |
| `build\src\GameClient\Release\GameClient.exe <map.wmap>` | 独立试玩客户端，也支持 `--campaign <file> [章节]`、`--td` |
| `build\src\AssetPacker\Release\AssetPackerCli.exe <src> <schemaDir> <out.wmap>` | 地图打包；`--project-out <dir>` 导出地图工程，`--demo` 生成示例战场 |
| `build\dungeon_shot\Release\dungeon_shot.exe` | 离屏截图（隐藏窗口，不抢焦点） |

常用命令（在仓库根目录执行）：

```powershell
# 高清展示地图 —— 不带地图参数时的默认地图
build\src\GameClient\Release\GameClient.exe

# 塔防示例地图（会重新生成 assets\maps\azeroth_bastion_td.wmap）
build\src\GameClient\Release\GameClient.exe --td

# 任意打包好的地图，相对或绝对路径均可
build\src\GameClient\Release\GameClient.exe assets\maps\azeroth_hd_showcase.wmap

# 战役，章节序号可选（从 0 开始）
build\src\GameClient\Release\GameClient.exe --campaign assets\maps\my_campaign.wcamp 0

# 世界编辑器
build\src\WorldEditor\Release\WorldEditor.exe

# 把地图工程打包成单文件 .wmap
build\src\AssetPacker\Release\AssetPackerCli.exe --demo schemas assets\maps\my_map.wmap --project-out assets\maps\my_map
```

### 2) 从 GitHub Release 下载后运行

[v1.0 release](https://github.com/chennian64/GameEngine/releases/tag/v1.0) 提供预编译的 `WorldEditor.exe`、`GameClient.exe`、两张示例地图，以及高清美术包 `wce_hd_art.wmap`（约 674 MB）。

两个 exe 按**构建时的源码目录**（`D:\GameEngine`）解析 `schemas/` 与 `assets/`，所以下载后请先按下面的结构摆放：

```
D:\GameEngine\
├─ schemas\                          从仓库复制（5 个 JSON 文件）
└─ assets\
   ├─ wce_hd_art.wmap                来自 release
   └─ maps\
      ├─ azeroth_hd_showcase.wmap    来自 release
      └─ azeroth_bastion_td.wmap     来自 release
```

然后在 `D:\GameEngine` 目录下执行：

```powershell
# 启动展示地图
<exe 所在目录>\GameClient.exe assets\maps\azeroth_hd_showcase.wmap

# 启动塔防地图
<exe 所在目录>\GameClient.exe assets\maps\azeroth_bastion_td.wmap

# 启动世界编辑器
<exe 所在目录>\WorldEditor.exe
```

需要可任意搬迁的构建，请从源码构建到目标目录——exe 之外的运行时输入只有 `schemas/` 和 `assets/`。

### 3) 选择渲染后端

传 `--backend gl|d3d11|d3d12|vulkan`，或设置环境变量 `WCE_BACKEND`。默认是 OpenGL 3.3；Vulkan 后端在运行时动态加载 `vulkan-1.dll`，驱动缺失时会给出提示并回退。

## 游戏资产不入库

`assets/` 下 2000+ 个模型、图标、头像、音频与 `.wmap` 全部是**程序化生成产物**，已被 `.gitignore` 排除。从干净克隆开始，按下述流程生成：

```powershell
python tools\artgen\generate_all.py            # 全量生成 GLB / 图标 / 头像 / BGM
python tools\artgen\audit_assets.py            # 资源缺口审计（--json 供脚本消费）
build\src\AssetPacker\Release\AssetPackerCli.exe --demo schemas assets\maps\azeroth_td.wmap --project-out assets\maps\azeroth_td
```

增量流程（避免全量重跑）：`patch_proto_models.py` 补 `model_kind`/`scale` → 对应的 `pack_*.py` 生成并并入 `.wmap` → `audit_assets.py` 校验。

## 测试

`tests/` 下 24 个套件覆盖：CoreBase、ObjectDB、Lua 沙箱与转译、仿真确定性（世界哈希 + 指令回放）、`.wmap` 往返、触发器动作、英雄/怪物/脚本 AI、成长系统、雕文符文、宝石镶嵌、物品词缀与套装、作弊、Buff、PvP 决斗/竞技场/锁步、存档、编辑器后端与缺口功能、音频与资源。全部为无头测试，不依赖渲染与人工交互。

## 许可证

[MIT](LICENSE) © 2026 chennian

# OpenBattlefield2

Licence: MIT (see `LICENSE`).

Goal: a clean-room reimplementation of the Refractor 2 engine
(Battlefield 2, 2005) — an open engine that reads the user's own original
assets.

This is a **one-to-one port**, not a game "inspired by" the original. The
difference is fundamental and drives nearly every rule below: when we do
not know how something is done in the original, we write it down as debt
instead of filling it in with a guess.

## How the work goes

One pass is not "try something and see". It is four steps, and skipping
any of them is expensive:

1. **A measure.** First write down how we will know the task is done: a
   command, a number, a screenshot. "The enemy moves" is not a measure.
   "`--connect` prints a position update for another player's object more
   than once a second" is.
2. **A source.** The answer comes from the binary or from the game's
   data, not from memory (see "Sources of truth" and rule 12).
3. **Notes and code.** What was reversed goes into `docs/` and `src/`
   right away — **whole**, not just the side needed today (rule 3).
4. **Verification.** Run the measure. If it does not match, go back to
   the source rather than tweaking numbers.

A sign the pass went wrong: a third "let's try it this way" without a
single new look at the binary.

## Rules

### 1. Knowledge lives in files, not in the conversation

Never pull whole decompilations into the conversation. The order is:
search (a string, an xref, a table) → take apart **one** function with a
tool → write the notes into `docs/functions/<module>.md` — and do not go
back to the binary after that.

Write the notes **immediately**, while the binary is open. Every note
carries the address it came from; without one it cannot be checked.

### 2. Look whether the tool already exists

The list is below, under "Tools". This is not bureaucracy: the layout of
`readControlObjectState` was picked apart by hand from `objdump` output
even though `tools/linuxded/bitfields.py --blocks` prints it in one line
in 0.1 seconds. The tool was already there.

If the tool is missing — **make it first**, then work. One-off manual
work leaves nothing behind; a script is visible in git, can be re-run,
and shows where the answer came from.

### 3. Take a structure apart whole, not one field at a time

When a function, a format or a structure is open — write down **all** the
fields, **all** the mask bits, **all** the branches. Even the ones that
are not needed today.

This is arithmetic, not pedantry. One trip into a function costs the same
whether you take one field out of it or twenty. But when every next field
means going back, the work stretches over months — which is exactly what
happened to us: we went back into the controlled-object state three times
for one field each, and every time it cost the user a separate trip into
the game.

In practice that means:

* in the notes — a table of every field with sizes and the addresses they
  are read at;
* in the code — a structure with every field, even if part of it is
  unused (with a "not used yet" comment, not silently);
* fields whose purpose is unclear are written down too: size, offset, and
  an honest "purpose not established".

### 4. Do not reinvent what is already done

Before working on a format, check `docs/research/00-prior-art.md`. We use
the game's own data (`*_server.zip`, `*_client.zip`, `python/`,
`.con`/`.tweak`), the Project Dalian specifications (MIT) and BfMeshView.
Reverse engineering is only for what is not available openly.

`reference/` (not in git) holds third-party work for comparison. The
licences there differ: `breadflowerdos` has **none**,
`Refractor-2-BitStream-Emulator` and `OpenBF2` (B2BF's reconstruction of the
whole 1.50 engine, with a `BF2.exe` address on nearly every function) are
**GPL-3.0**; all three are incompatible with our MIT. `OpenBF2` is the fastest
way to find *where* to look: take its address, open it in the binary, check, and
cite the binary. It is a source of **hints**, not of code: everything taken
from there is verified against the binary or the game's data.

There is one exception: `reference/gameswf` is **public domain**. It is
the same library the original plays its Flash menu with
(docs/research/00-prior-art.md), so code may be taken from it directly.

### 5. Nothing is unpacked to disk

The game's archives are read in place through `obf2::FileSystem`, the same
way `fileManager` does it in Refractor 2. The `extract/` directory stays
empty.

### 6. No fudged numbers

Every constant in `src/` comes from one of three sources, and that source
is named in the comment next to it:

* the game's data (`.con`, `MemeFile`, a texture, localisation);
* the binary (an address in `BF2.exe`, `BF2_r.exe` or the Linux server);
* a direct measurement from a frame dump of the original
  (`Ctrl+Shift+D`).

Picking a number so that it "looks about right" is forbidden, even when
the result matches visually. With no source, leave it as it is, write
**"not measured"**, and say so out loud.

An indirect conclusion is fudging too. Example: we took a triple of
numbers in the controlled-object state for a position because it matched
the spawn camera. It is in fact the compression origin, and the soldier
was thrown a metre into the air on every packet.

### 6a. Every comment names the address it came from

Any constant, any field, any layout, any rule of behaviour in the code is
accompanied by **the address in the binary** (or the path to the data
file) it came from. Not "from the client", but `BF2.exe, 0x62d4e0`.

This is not decoration, it is the ability to check. The address lets
anyone open the same place in a minute and see for themselves; without it
the knowledge lives only in the head of whoever found it, and is lost in a
week.

The format is simple and already used throughout the code:

```cpp
// Bit 0 marks position (`BF2.exe`, SoldierNetworkable::setNetUpdate,
// 0x62d4e0). Precision 0.001 — constant 0x3a83126f at the same address.
inline constexpr std::uint32_t kSoldierStatePosition = 0x1;
```

If the source is the game's data, name the file and the line:
`objects/soldiers/common/common.con`, `Vars.Set phy-soldier-jump-factor`.

If there is no address, there is no source: write **"not measured"**
(rule 6) rather than a silent number.

### 7. Behaviour is reversed too, not only numbers

Knowing *what* value a variable has is not enough — we need to know **who
sets it and when**. Every HUD variable assignment refers to its source: a
state from `docs/functions/hud-states.md`, a console command from
`docs/functions/hud-commands.md`, or a place in the binary. Whatever we
set without a source is marked **"source not found"**.

### 8. Clean room

Code in `src/` is written from behaviour notes; decompiler output is
never copied verbatim.

### 9. Check yourself on screen, not in your head

A change to the HUD or the renderer is not done until it is visible in a
screenshot. A numeric proof ("14 position updates") is not the same proof:
it says the data is there and says nothing about whether it is visible.

When it cannot be checked on screen (no second player, an empty server),
say so plainly rather than passing a numeric proof off as a visual one.

### 10. Files are edited with the built-in tools

Code changes go through `Read`, `Edit`, `Write`, not through `python3 -c
"s.replace(...)"`. A blind substitution silently does nothing when the
text differs slightly, and hits the wrong place when the text occurs
twice. Scripts stay where they belong: **pulling data out of the binary or
out of the game's files**.

### 10a. The repository is in English

**Everything the repository carries is in English.** Code comments,
`docs/`, `README.md`, this file, **commit messages**, and every string the
programs print — logs, diagnostics, `--help`, the output of the tools in
`tools/`. If it ends up in a file or on a terminal, it is English.

The conversation with the maintainer is the one exception: it goes in
whatever language suits, and nothing is translated for it.

The comment format does not change: the address in the binary or the path
to the data file is named exactly as before (rule 6a).

`tools/translate_comments.py` moves comments over line by line; it refuses
to write when a line no longer matches, so a stale list fails loudly
instead of scrambling the source.

### 11. One thing per file

`src/app/main.cpp` is the application entry point: argument parsing and mode
selection; a session and its frame loop are `app/game`. Everything else lives in its own module with
its own header and its own test.

The rule was not written out of tidiness: `main.cpp` grew past **6000
lines**, and the network conversation, the spawn screen state, the HUD
state table and geometry assembly all ended up inside it. The consequences
are visible: the same logic was written twice in two places, lambdas read
dead memory, and none of it is covered by a test.

The sign is simple: if it can be checked by a test, it does not belong in
`main.cpp`. The plan for breaking it up is below, in its own section.

### 12. When you do not know, open the binary — do not invent a way around

When behaviour does not match, the answer is looked for **in the binary**.
Not "let's try another number", not "let's add smoothing so it stops
jittering", not "let's take the neighbouring field, it looks about right".

The sign that you are working around instead of reversing: the comment you
are about to write wants to say "looks like", "picked", "so it stops
jittering".

### 13. What the original draws is measured on the original

The game's own data says what **exists** — a node, a texture, a variable. It
does not say what the engine does with it, and the two are not the same
question. So a claim about what is drawn comes from a frame dump of the running
game or from the binary, and from nothing else. Not from the `.con` plus
reasoning, however sound the reasoning.

And the measurement's own limits are part of the measurement. Three wrong
answers in one day came from this and nothing else:

* the sprint icons were called surplus on our side, because the dump's per-quad
  list stopped at sixteen rectangles and a kit row is eighteen;
* the pale band under the horizon was blamed on the terrain we do not draw,
  when it was our own repeating sampler — half of the sky texture's last row
  and half of its first;
* the terrain material's third float was read as a distance in metres until
  `Terrain::load` said it is a tiling.

Every one of them was a short measurement finished off with a plausible story.
Before writing the answer, ask what the tool could not see: a cut-off, a filter,
a default. That is where all three were hiding.

## Sources of truth

### The main rule: we reverse `BF2.exe`, and we do it through Ghidra

**We are building a port of the client.** So the truth is in the original
client `BF2.exe`, not in the Linux server. The server is a reference: it
has symbols and signatures, and they make it easy to **understand** what
something is called and where to look. But the behaviour we reproduce
lives in the client.

**Take it apart through MCP `ghidra`**, not through `objdump` and scripts
over lines of disassembly. Ghidra sees what reading by address cannot:
control flow, function boundaries, types, references. A line-based script
broke on exactly that — it attributed the object's position to the wrong
mask bit, because the blocks in the binary are not laid out in execution
order.

The MCP tools and when to reach for them:

| call | what for |
|---|---|
| `search_strings` | find a foothold: a command name, a message, a file path |
| `list_xrefs` | who refers to this address or string |
| `decompile_function` | **the main one**: pseudocode with branches, not a raw instruction stream |
| `disassemble` | when the instructions themselves matter: constants, offsets, read widths |
| `search_symbols_by_name` | when the name is already known (transplanted from the server) |
| `set_comment`, `rename_function` | leave what was reversed in the project so it is not searched for twice |

Order of work: the game's data → `BF2.exe` through Ghidra → the server, if
the names are not visible in the client.

| source | what it gives | when to reach for it |
|---|---|---|
| **game data** | `.con`, `.tweak`, `MemeFile`, localisation | always first: most "engine constants" live in the data |
| **`BF2.exe`** | the original client — the thing we are porting | **the main source of behaviour** |
| **`BF2_r.exe`** | a checked build: 3111 `Debug` calls with file and line, 387 source files, field names in the text | a dictionary: which file something lives in and what it is called |
| **Linux server 1.5** | 36 076 functions with full C++ signatures | a reference for names and server logic — **not a replacement for the client** |

Files: `Game Files/BF2.exe`, `Game Files/BF2_r.exe`,
`Game Files/OtherFiles/linuxded[-full]/bin/amd-64/bf2`. The server's
exported symbols are in `docs/reference/linuxded-symbols.txt`.

Names from the server are transplanted into the Ghidra project with
`tools/transplant_symbols.py --script` — after that the functions in
`BF2.exe` have human names and `decompile_function` can be called by name.

### REA: one function whole, as evidence

[REA](https://github.com/morluto/rea) (MIT, `reference/rea`) drives the same
Ghidra headless and answers in **Evidence records**: one `function` call gives
the function whole — pseudocode, assembly, callers, callees, every reference in
and out, the strings and names it touches, its basic blocks, its value flow —
together with what Ghidra could not resolve. That is rule 3 in one call, so a
new function is opened through REA first and through `decompile_function` for
the follow-ups.

* **In a session**: the `rea` MCP server (registered for Claude Code by `rea
  setup`). `open_binary` once, then `analyze_function`, `search_strings`,
  `find_xrefs_to_name`, `get_call_graph`, `resolve_native_call_targets` (an
  indirect call — our vtables), `read_bytes`; `close_binary` at the end.
* **From the terminal**: `tools/rea.sh <command> <binary> [args]`. Each call
  imports the binary again (RendDX9.dll: 2.5 minutes), so every answer is kept
  in `ghidra_projects/rea/<binary>.json` and the same question is answered from
  it in seconds.
* **What it is not**: its Ghidra project is temporary — names and comments made
  through it vanish on close. What we name stays in our own project (the
  `ghidra` server above) and in `docs/`.
* **Its skill** (`~/.agents/skills/reverse-engineer-anything`) asks every
  conclusion to keep apart what was observed, what was inferred and what is
  unknown, and to cite the Evidence ID. In `docs/` the address stays the
  citation (rule 6a); an Evidence ID may stand beside it.
* It needs **Ghidra 12.1.4 exactly** (4.1.0 refuses 12.1.3) and a JDK 21; it
  takes our 32-bit PE files (`format: pe, architecture: x86`).
* **What it costs in practice** (the crosshair pass, docs/functions/hud-crosshair.md):
  opening `BF2.exe` took a few minutes once; after that each answer is quick.
  But an `analyze_function` dossier carries the whole value flow — 5 MB for a
  2.7 KB function — and every MCP answer repeats its payload three times
  (result, raw, normalized). Such answers land in a file: keep it under
  `ghidra_projects/rea/dossiers/` and read it with `tools/rea_dossier.py`
  (`--grep` for the lines that matter). For a byte or two, a constant, or a
  scan over every instruction, a local script over the PE is cheaper.
* Its Ghidra project is fresh: no names transplanted from the server, so every
  function is `FUN_…`. The names come from `tools/linuxded/vtable.py` — the
  server's vtable, slot by slot, at the client's offsets.

## Tools

**Binary work goes through MCP `ghidra`** (see "Sources of truth"). The
scripts below stay auxiliary: they are cheap where a **list** or a
constant's value is needed, and no good where control flow is needed.

| command | what it gives | limit |
|---|---|---|
| `tools/transplant_symbols.py --script` | server names into the Ghidra project | run this first on a new project |
| `BF2_PE="Game Files/BF2_r.exe" tools/transplant_symbols.py --source-map` | address → source file and line (3111 checks) | `BF2_r.exe` only |
| `tools/elf_symbol.py <name> --type f32\|f64\|u32` | the value of a global from the server's ELF | one number, no context |
| `tools/linuxded/bitfields.py --blocks <Class::method>` | the `readBits` list and block graph in the server | **does not say which bit a field is under** |
| `tools/linuxded/statefields.py` | a draft "mask bit → field" | **the output cannot be trusted**, see the file |
| `tools/rea.sh <command> <binary> [args]` | REA from the terminal: a function whole as an Evidence record, string and name search, call targets, bytes (see "REA" above) | each new question costs a fresh import (minutes); repeats come from the snapshot |
| `tools/rea_dossier.py <answer.json> [--code] [--grep RE]` | a REA function dossier or batch answer read without pulling megabytes into view: identity, callers, callees, strings, the pseudocode or the lines that match | reads what REA returned, nothing more |
| `tools/linuxded/vtable.py <Class> --msvc` | a class's vtables in the server with every slot named, and the offset the slot has in `BF2.exe` — what `(*obj + 0x50)()` in the client calls | MSVC's layout is derived (4-byte slots, one destructor); a base whose slot order differs between the ABIs would mislead |
| `tools/control_constants.py` | every `c_PI*` constant with its number — the axis index in a `PlayerInput` and its mask bit (the button mask counts from `c_PIFire`) | reads the registration calls at 0x69045d on; a new register form would be skipped |
| `tools/pe_field_users.py <pe> <global> <offset>` | every instruction that reaches `[ptr + offset]` right after loading a global pointer into `ptr` — "who touches field X of the object at global G", which Ghidra's xrefs do not answer | a straight-line follow: a pointer passed on, kept on the stack or copied is lost |
| `tools/pe_address_refs.py <pe> <address> [--words N] [--rtti]` | every literal 32-bit reference to an address in any section, vtables included, with the words around it | literal references only: a computed address is not found |
| `tools/pe_vtable_slots.py <pe> <vtable> [--max N]` | a vtable slot by slot, naming the plain MSVC field accessors (`get float +X`, `get dword +X`) | any other body is printed as `other` |
| `tools/linuxded/vars_defaults.py <start> <stop>` | every `Vars::getInt`/`getFloat` a function registers: the name, the default, the global it lands in | follows only immediates and stack slots; what it cannot follow it prints as `?` |
| `tools/exe_xref.py` | string → who refers to it | Ghidra does this better |
| `tools/linuxded/gen_events.py` | the game event size table | marks an event conditional when its `deSerialize` reads anything but plain bits (a compressed vector, a string) |
| `capture_scan <capture.bin> [--all \| --remote]` | a `--record` capture walked packet by packet; flags a packet whose ghost-header time jumps or whose controlled object is 0, with its events listed and the type the walk broke on; `--remote` lists every remote event (category, number, value) with the packet's ghost flag | finds the event whose length is wrong; it does not say why |
| `tools/hud_variables.py` | HUD variable → object, type and field | takes the decompilation of the registration functions |
| `tools/swf_read.py` | the game's menu: screens, texts, calls into the engine | the `.swf` files in the game are uncompressed |
| `tools/swf_disasm.py` | the menu's byte code itself: branches, function bodies, component parameters | `--tag 26` reads the parameters in `ClipActions` |
| `tools/swiff_bridge.py` | the objects and methods of the menu → game bridge | `SwiffPlayer.dll`, groups in `.rdata` |
| `tools/gameswf_probe.cpp` + `gameswf_macos.patch` | build gameswf and read the menu movie with it | docs/research/10-gameswf-on-arm64.md |
| `swf_probe` (built with the project) | a menu movie played by our own player headless: its tree, its orders, a frame | reads the archives, nothing else |
| `tools/swiff_methods.py`, `tools/swiff_accessors.py` | a bridge object's method table out of `SwiffPlayer.dll`, and one line per method of what it reads | the shapes the accessors take; anything else is printed raw |
| `tools/bmp_crop.py` | cut a piece out of a screenshot and magnify it | screenshots are BMP |
| `tools/translate_comments.py` | move comments over to English line by line | refuses to write on a mismatch |

**Game data:** `tools/hud_audit.py`, `hud_commands.py`, `hud_coverage.py`,
`hud_atlas.py` (names a frame dump's interface calls by the art they sample),
`hud_states.py`, `hud_fields.py`, `con_objects.py`, `meme_read.py`,
`meme_dump.py`, `meme_types.py`, `extract_command_descriptions.py`.

**Our own dumpers** (C++, built with the project): `mesh_info`,
`object_info`, `texture_info`, `ske_info`, `baf_info`, `anim_info`,
`con_dump`, `hud_dump`, `command_audit`.

**Live rig:** `tools/linuxded/` — Docker with the original server,
`capture.py` (record traffic), `pcap_bf2.py` (take a `.pcap` apart),
`rcon.py`, `probe_connect.py`.

## Layout

```
Game Files/     the original BF2 installation (not in git)
extract/        must stay empty (rule 5)
reference/      third-party repositories for comparison (not in git, other licences)
third_party/    vendored single-file libraries: miniz, stb
```

| module | what it does |
|---|---|
| `core` | platform, paths (`normalizeAssetPath`), maths, `parallelFor` for the loading phases |
| `vfs` | the game's archives, mounted the way `fileManager` does |
| `con` | lexer and interpreter for the `.con` language |
| `texture` | `.dds` |
| `mesh` | meshes, skeletons, skinning, collision, simple bodies |
| `anim` | the animation system's trigger tree |
| `font`, `loc` | `.dif`, `.utxt` |
| `game` | the `ObjectTemplate` registry, the scene, control |
| `level` | terrain, water, placement, `GamePlayObjects.con` |
| `gfx` | window and GPU (SDL3 + SDL_GPU) — **the only place with graphics** |
| `hud` | the `hudBuilder` node tree, geometry, transitions |
| `meme` | the `MemeFile` animation graph |
| `net` | BitStream, protocol, events, connection |
| `server` | local server, soldier physics, collision world |
| `engine` | console, settings, key bindings |
| `swf` | the Flash menu: our player over the vendored gameswf (`third_party/gameswf`, public domain — the library `SwiffPlayer.dll` is built on), its rasterizer and the menu ↔ game bridge |
| `video` | the Bink intro movies, through FFmpeg when it is installed |
| `session` | the live link to a server: handshake, the world it keeps, our action stream |
| `app` | the `openbf2` executable and the modules it is assembled from — the command line, the scene, the renderer, the menu, the world on screen (see below) |

### The application, module by module

`main.cpp` went from 6000 lines to 1352, then to about 110: the arguments,
the archives and the mode it is in — and nothing else. A session (the wiring
of the modules below and the frame loop) is `app/game`.

The names are the engine's own, from the source tree its checked build
carries (docs/reference/engine-source-tree.txt). Where a module has a
counterpart there, it is named beside it, because that is what says where
to look when something does not match.

| module | what it holds | the engine's |
|---|---|---|
| `app/command_line` | `Args` and the parsing; every measuring switch | `Game/Main/BF2EngineSetup` |
| `app/game` | one session: the scene, the window, the HUD and the frame loop, for the menu, a level, a hosted round or a live server | `Game/Main/BF2Engine` |
| `app/launch` | what a live connection takes from the command line, the `--probe` mode, the drawability check the session asks for | — |
| `app/scene`, `app/scene_build` | the scene (unique geometry plus placements), the terrain, roads, water, sky and the placed objects | `Scene/Object/ObjectManager` |
| `app/hosted_game` | a single-player game: our server and a client on a loop, with the round's settings from the game's data | `Game/GameServer` |
| `app/render_context` | the window, the renderer, the texture cache and the upload of a scene | `Game/Main/BF2Render` |
| `app/world_view` | other players and the server's objects on screen: looks, animation, the physics carry, the vehicles | `Game/Common/GhostManager` + `BF2FrameInterpolator` |
| `app/main_menu` | the intro, the loading screen and the game's own Flash menu | `Game/SwiffHost` + `Game/MenuLogic` |
| `app/camera`, `app/scripted_input` | where the frame is seen from; `--look-at`, `--move-at`, `--jump-at` | `IO/Input` |
| `app/model_view`, `app/calibrate`, `app/collision_probe` | the modes that are not the game: one mesh posed by its clips, template numbers matched to names, what collides at a point | — |
| `app/scoreboard_players` | who the scoreboard lists, from the session's world or our own server | `Menu/Hud/Scoreboard` (its `update`) |
| `app/live_hud`, `app/kill_feed` | what a live server's round hands the HUD each frame: the tickets, the kill feed, the chat | `Menu/Hud` (`HudInformationLayer`, `BF2HudManager`) |
| `app/crosshair` | our soldier's crosshair: the weapon out, its deviation, the HUD's numbers | `Menu/Hud` + `SoldierDeviationComp` |
| `app/first_person` | our own arms and weapon: the first-person skeleton on the camera, its clips, its camera | `Soldier::updateFirstPersonAnimations` |
| `hud/manager` | the whole interface of a round: the tree, the variables, the state machine, the spawn screen, the animation | `Menu/BF2HudManager` |
| `game/object_mesh` | a template's tree into geometry, and where an object is lost on the way to the screen | `Scene/Object/ObjectUtils` |
| `session/remote_world` | the live link to a server: handshake, the world it keeps, our action stream | `Game/Common/ClientConnection` |

Two rules the split follows, and both were bought with bugs:

* **the interface builds, the application draws.** `hud::Manager` gives
  back `DrawPiece`s and never touches the card, which is the same division
  the engine makes between the manager and the renderer. Uploading lives in
  the session (`app/game`) beside the other uploads;
* **anything the frame loop calls lives at the outer level.** A lambda of
  a setup block captured by reference is dead memory by the time the loop
  runs — it happened again during this split, to the upload helper, and it
  is the first of the rakes below.

What is still in the session (`app/game`) and could leave it: the frame
loop's own body (the order of pump, predict, draw, HUD, screenshot) and the
spawn screen's click plumbing.

## Building

```bash
cmake --preset macos-arm64-debug && cmake --build --preset macos-arm64-debug
ctest --test-dir build/macos-arm64-debug --output-on-failure
```

The main platform is **arm64 macOS**; the Windows preset is kept building.
C++20 without extensions, `-Wall -Wextra -Wpedantic -Werror`, nothing
platform-specific outside `obf2/core/platform.h`, paths only through
`normalizeAssetPath`, graphics only through `obf2::gfx`.

Tests: one file per parsed subject. **No parsed format stays without a
test.**

CI (`.github/workflows/ci.yml`) builds every push to `master` with the
`macos-arm64` preset and `-DOBF2_WERROR=ON`, runs the tests and keeps
`openbf2` as an artifact. The menu (`src/swf`, gameswf vendored) is part of
that build; FFmpeg is not, so **the build has to stand without the video
module**: anything only the movies use goes under `#if OBF2_HAVE_VIDEO`.

## How we check ourselves

```bash
# a screenshot of the spawn screen
openbf2 --level Dalian_plant --width 800 --height 600 --frames 4 --screenshot out.png

# what exactly landed on screen: rectangle, texture, show variable
openbf2 --level Dalian_plant --frames 2 --hud-rects

# every variable the HUD asks for, and which of them nobody fills in
openbf2 --hosted --level strike_at_karkand --frames 10 --hud-vars

# a particular HUD screen
openbf2 --level Dalian_plant --frames 4 --hud-screen Scoreboard

# a synthetic click (DONE on the spawn screen). `--connect` takes no `--level`:
# the server names the level it runs
openbf2 --connect <host> --frames 5000 --click --mouse 727 546

# clicks on a schedule — the menu leads the player through several steps
openbf2 --frames 260 --click-at 20:400:240 --click-at 60:682:531

# matching template numbers to names
openbf2 --level dalian_plant --calibrate tests/data/bf2-world.bin

# the camera beside another soldier: any, one crouching, one with his pistol out
openbf2 --connect <host> --no-hud --frames 1500 --watch-soldier --screenshot-at 800:out.bmp
openbf2 --connect <host> --no-hud --frames 1500 --watch-pose 1 --screenshot-at 800:out.bmp
openbf2 --connect <host> --no-hud --frames 1500 --watch-weapon 2 --screenshot-at 800:out.bmp
openbf2 --connect <host> --no-hud --frames 2800 --watch-ragdoll --screenshot-at 2100:out.bmp
openbf2 --connect <host> --no-hud --frames 2800 --watch-seated --screenshot-at 2100:out.bmp

# a vehicle: walk to it, E held to get in, drive with a little right steer, C for
# the next camera, E again once it has stopped to get out
openbf2 --connect <host> --team 2 --group 2 --frames 5200 --move-at 2000:760:1:0:1 --use-at 2780:30 --move-at 3000:600:1:0.4:0 --camera-at 3400 --use-at 4300:40 --screenshot-at 3300:out.bmp

# the weapon in hand firing: the end-of-run report counts rounds and fire-clip frames
openbf2 --connect <host> --frames 1800 --click-at 1000:728:546 --fire-at 1660:60 --record run.bin

# a reload: the report's `ammunition:` line counts the magazine, the spares, the
# reloads started and the frames the `reload` clip played (DONE is at 1110:833
# when the window is the larger default)
openbf2 --connect <host> --frames 3200 --click-at 600:1110:833 --click-at 1000:1110:833 --fire-at 2200:45 --reload-at 2500 --record run.bin
```

The original for comparison: `tools/bf2_run.sh`, `BF2_LEVEL=dalian_plant`,
`BF2_SERVER=<host>`. `Ctrl+Shift+D` under `mtld3d` dumps a frame — the
only source for renderer measurements.

## Debt: what is not reversed

This is not a wish list. It is a list of places where we knowingly do not
know how the original does it. Each has a measure.

**The protocol (the largest debt).**

| what | state | measure |
|---|---|---|
| delivery and the event stream | **done** (`net::bf2::Link`, docs/functions/network-events.md "Delivery"): numbered data packets, our acknowledgement mask, the server's answers, one event block per packet resent until confirmed, 20 packets a second. DONE to spawn went from ~3 s to 0.1 s. What is left: the pace is a timer of ours, not the engine's transmit tick; the unlock level in `NESelectKit` is 0 | — |
| the round's resets | **done**: `NEReset` is answered, our `NEDatabaseComplete` waits for the server's, the status and `BeginRoundEvent` are read, every branchy event has its skip (docs/functions/network-events.md, "The round's resets"). Nothing on screen says the round's state yet (the HUD's begin-round countdown); the HUD's own remote events (category 2) are logged, not acted on | a coop server restarted with `admin.restartMap`: we spawn, the round resets, we spawn again and move |
| the server repeating our last action | when a player's action buffer is empty the server plays the last action again, mouse included (`FUN_004cc400`); our replay then jumps the look by up to 6°. Half of it is now read: what it repeats is the newest action the buffer **threw away**, saved into its head by `GameServer::clearPlayerActions` (Linux 0x455780, docs/functions/network-events.md). What the original does to keep the buffer from running dry is still not established | a `--look-at` turn gives the same angle on the server |
| the velocity request after a correction | **done**: it travels in the state as the node's friction (0x200, `(surface speed − velocity) × 30`), with the acceleration (0x100), the local linear speed (0x40000) and the ground flag (bit D) — `SoldierNetworkable::updateStateMask` Linux 0x5db130 / `setNetUpdate` 0x5dd769, docs/functions/soldier-physics.md. The replay takes them. What the state does not carry (the surface speed a jump leaves, the jump's timers) comes from our own record of that tick | — |
| who turns sprint on | the sprint itself is reversed (`SprintState`, soldier_sprint.h); the player's sprint state its messages come from is taken as "key and throttle forward" by measurement. The server's side of it is now named: `setSprintState` and `setSprintStateLastTick` are what bit 0x40000 of the player's own state applies (`Player::setNetUpdate`, BF2.exe 0x500570, docs/functions/player-state.md), and `net::bf2::PlayerState::sprint` reads it — **not yet compared** against our "key and throttle forward". The kit's sprint constants, the blocking argument and the jump's recharge delay are not taken | a run where our sprint flag and the server's agree on every tick, and a sprint from a heavy kit draws no correction |
| stopping out of a sprint | a full stop from a sprint decelerates slower on the server than the axes give (5.24, 3.70 m/s against 2.27, 1.36), one correction of 5–8 cm | a stop from a sprint draws no correction |
| the soldier in the air | **done**: the server's tick order (input, node, collision — `GameServer::simulateFrame` 0x45af70), the node whole with its drag (0x6f2130), the jump (0x54fb7a), steering in the air (0x54f0a5), the friction (0x6f3390) and the terrain push-out on the engine's triangles (0x6f5e30, 0x6fbc00) — `tickSoldier`. Contacts with objects are the engine's too (`checkSoldierVsMesh` 0x6f44a0 over `getDistanceToSphere` 0x71a500: faces, edges, corners), on the lod the engine's table answers (a vehicle lod stands in for a missing soldier lod, `CollisionMeshTemplate::load` 0x71f600), with a bundle's child parts (0x574760) and the objects the server spawned (`CollisionLibrary`, `syncMovableCollision`). On the live server, a run strafing into a wall, jumping at it and running along it: 343 of 344 states within 1 mm of our prediction; a 5000-frame run of strafes, jumps and sprints on Strike at Karkand: 5 states over 1 cm of 986, all of them the action buffer's. What is left: the states where the server moves the soldier by two ticks or none for one action (the action buffer rows above), the spawn's first state (0.19 m), the order of the objects whose material the friction takes (the terrain's is its material map, `Level::materialAt`, and an object's its first contact's face material, `checkSoldierVsMesh`: a heavy kit's sprint start on Karkand's tarmac drew corrections of up to 0.91 m with `Grass` standing in, none over 0.13 m with the map), external forces such as an explosion's push (a state with 283 m/s² upward drew a 0.81 m correction), the water half of 0x6f5e30, `solveImpulse`'s re-test loop (`coll-soldier-collision-test-count`), moving objects' own speed at a contact, and soldiers against soldiers (`checkSoldierVsSoldier` 0x6f4150) | a run through a building draws no correction |
| soldier weapon index (0x1000) | **done**: the width is the template's `inventorySize` (`BF2.exe` 0x62dbcc → `SoldierTemplate::getInventorySize`, 10 in every soldier's `.tweak`), the value the `itemIndex` out (Linux 0x5dd58c). On the live server every soldier record is read to its end or stops at the ragdoll branch, none for want of the size | — |
| a dead soldier (0x8000) | **read and drawn**: the ragdoll branch (`RagDoll::readCurrentState` 0x7ea290; 119 of 119 live records end at their length), the four networked particles (`rd_netBoneEnable` 15 in `RagDoll::reset` 0x6bef00: bones 1, 6, 15, 31), and the ragdoll itself — the template from `ragDollInit.con`, Verlet, every constraint, the ground, `applyOnSkeleton` (docs/functions/ragdoll.md, `obf2::anim::Ragdoll`). A body lies on screen, and keeps to its side of a wall: the particles against the objects' faces (`CollisionMesh::getDistance` → `checkFaceAndEdgeCollision`, `CollisionWorld::segmentContact`) and the shins against each other (`capsuleVsCapsuleCollision`) are ported; a body thrown at a wall stops at it (`test_ragdoll`). What is left: the limbs' capsules against objects' edges (`getIntersectionOfCapsAndEdgeNew` 0x726540 not reversed), the object predicate's flags (0x100, 0x10), forces and impacts, water, `updateInstances`' distance order and time budget, who starts the ragdoll on a client (the soldier's +0x4a0 — ours starts at the first ragdoll record) | a limb lying across a wall's edge stays out of it |
| other players on screen | positions read by class, drawn through the four-update track (`ghost_track.h`); the clock is reversed (`FUN_004d5460` → `FUN_004c4400`, docs/functions/network-events.md), and by it the original extrapolates too whenever its actions are answered later than 100 ms. What is left: the answer takes 172 ms on a LAN (the `ping` row below), and until it is shorter nothing is ever interpolated | `frames drawn` report: a moving player drawn interpolated, largest step between frames within his speed × frame time. The step is met (0.33 m at 7 m/s); the interpolation is not |
| a soldier sinking into the ground | **done**: other soldiers are carried by the soldier physics the way `predict` seeds it (`carryRemoteSoldier`, Linux 0x5dc314 / 0x6f1de0 / 0x6f2310, docs/functions/network-events.md) and the frame blends the last two ticks. Frames with a soldier's feet more than 5 cm under the terrain, one 2400-frame run: ~8500 predicted, ~130 drawn. What is left: the forces the physics manager accumulates into the node (+0x38, +0xac) are not read. It costs no frame rate: 0.3% of the main thread in `sample`, and an A/B of the same run with `--draw-predicted` gave 79.2 and 82.1 frames a second carried against 82.5 and 80.3 predicted | no drawn soldier's feet under the terrain |
| a ghost's facing while extrapolated | the engine's extrapolation branch writes an **identity rotation** into the matrix it hands the object (0x5dc2ac), where the interpolation branch builds one from the two updates' yaw and pitch. Whether the facing comes back through `setPredictedState` is not established — the client's copy of it is not read. We keep the newest yaw | the notes say what the original draws a soldier facing while his updates are stale |
| a vehicle's rotation | **read and drawn**: the quaternion (0x1) behind the position and the physical object's velocities (`BF2.exe` 0x6306b0), physical told by the quaternion's length; conjugated — the engine's are row-vector ones — it matches every spawner's yaw on the live server (docs/functions/network-events.md). Vehicles and their collision turn with it. A vehicle is drawn in its moving parts (`WorldView::uploadVehicleParts`): the wheels rolled by the distance covered, the steered parts and turrets on their networked `RotationalBundle` angles (our own seat replayed on its unanswered actions), the engine's `EngineSound` (docs/functions/engine-sound.md). E and F1..F8 enter, leave and change seats; the seat's camera is `WorldView::occupiedCamera` (docs/functions/vehicle-camera-modes.md). On the live server: in the carrier's Wasp gun and in an M1A2, driven, steered and left again. What is left: a remote vehicle's steering where its bundle is not decoded is estimated from its turn (not measured); the wheels' suspension — the springs' records are read and applied, but the server never sends a spring's travel (it resets the wheel to its rest every tick, `PhysicsSpring::updatePhysics` Linux 0x638c30; measured: no spring bit in ~1800 records), so it is the client's own wheel physics, not reversed (network-events.md, "Engine and Spring networkables"); the guns' projectiles and impacts (their rounds' flashes, sprites and lights are drawn: each armed seat's weapon 0 runs its own `WeaponFire` and `WeaponAmmo` on the seat player's firing state — that state as the trigger is inferred — and starts its effects on the gun's turret frame, `WorldView::vehicleGuns`; `--watch-gunner`, `--screenshot-on-gun`); the rotors' downwash; the external camera's obstacle test; the vehicle's interpolation between updates | a turning jeep turns on screen while driven |
| a soldier in a vehicle | `EnterVehicleEvent` → `GameClient` (0x4d6c00, 0x4d6820) → `Soldier::onEnter` (Linux 0x54b2f0) puts him in the seat; his own ghost goes silent there (docs/functions/soldier-model.md). **Drawn in his seat**: an open seat's `seatInformation` on this frame's hull, posed by its `seatAnimationSystem`, without the item in his hands (docs/functions/vehicle-seats.md, "Where he sits"); a closed seat hides him — inferred, the engine's own rule is not read. `--watch-seated` puts the camera on one | a frame of a bot in a passenger seat |
| soldiers as models | other soldiers are drawn as body, kit and weapon and animated from their ghost (docs/functions/soldier-model.md, stages 1 to 3); the sub-geometry and the weapon's part-to-bone binding are read from the engine now. The pose (0x20) and the weapon he has out (0x1000) are read and drawn: a crouching bot aiming his pistol is on screen. `BundlePlayer::update` is reversed (animation-system.md): fades and one-shots play. A bot fires: while his player's firing state (0x40, `setFiringState`) is on, his weapon's system gets message 1 every third tick — the state meaning "firing" and that cadence are inferred, not read (the client's turning of the state into rounds for a ghost is not); numeric proof only (496 messages in a run), no frame of a bot mid-fire. What is left: reloading, zoom, the alt-fire and flare states (0x80, 0x20000) | a frame of a bot mid-fire, and the original's cadence for a ghost |
| the weapon in hand | **drawn on `--connect`** (docs/functions/soldier-model.md, stage 4): the soldier's and the weapon's sub-geometry 0 on `1p_setup.ske`, the parts on bones 0x36 + i up to 16 (`BF2.exe` 0x61f630), driven by the weapon's `animationSystem1P`, the skeleton's `Camerabone` on the camera (Linux 0x5527a0, 0x552b30), through the renderer's second camera — vertical field of view 0.82, near 0.01, far 15 (`RendDX9.dll` 0x1002d277, 0x1002c315). The camera spring sways it with the turn and the movement (0x552d55..0x5530d0, `anim::CameraSpring`). It fires: the trigger and the rate of fire are the weapon's (`GenericFireArm::handleUpdate` `BF2.exe` 0x5e3ed0, `SingleFireComp`, `game::WeaponFire`), a round is message 1 and the `fire` one-shot plays out (`BundlePlayer::update` 0x7fe3c0, `anim::Player`); `--fire-at` holds the button. The ammunition and the reload are the engine's `AmmoComp` (Linux 0x5ea150..0x5ec340, docs/functions/weapon-ammo.md, `game::WeaponAmmo`): the magazines, the states, message 2 and the bottom-right numbers (`PrimaryAmmo`, `PrimaryAmmoString`, `PrimaryClips`, the reload bar); R sends `c_PIReload` (bit 24) and `--reload-at` presses it — on the live server 5 rounds took 30 to 25, and a reload mid-run shows the reload clip and the bar, ending at 30 with a spare magazine less. The zoom is the engine's `DefaultZoomComp` too (docs/functions/weapon-zoom.md, `game::WeaponZoom`): the mouse's second button (`c_PIAltFire`, bit 23, `--zoom-at`) toggles the weapon's levels, the field of view goes to the level's factor (the M24's 0.2 against the soldier camera's 1.1), `zoomOutAfterFire` and a reload zoom out, and the weapon becomes its `zoomLod` (the scope's inside, with the reticle) — on the live server with the sniper kit the view narrows about five times through the reticle and a round zooms it out. The bolt action is the engine's too (`useShiftAnimation`: message 32, no round for `shiftDelay`, `game::WeaponShift`). A bundled mesh's alpha test is `AlphaRef = 0` (`BundledMesh.fx`), not the static shader's 127 — the M24's body had been cut away entirely. The number keys take another item out (`c_PIWeaponSelectN`, bit N + 5, `--select-at`; docs/functions/weapon-select.md): the deploy plays, `delayToUse` holds the first round back (`enableWeapon` Linux 0x5e6640), each weapon keeps its magazines — **which item a key picks is the data's `itemIndex` rule, not read in the engine**. The reload key itself is the engine's message 10 (`requestReload(true)` then `doReload`, 0x5e758c; a weapon with `autoReload` refuses it). What is left: the scope HUD (`altGuiIndex`) and where the mouse's zoom mod applies, the recoil, the fire-rate switch (message 8), the ammunition's colour and icons, the weapon's name, the round itself (projectile; the muzzle flash — its mesh particle, the bundle's sprite systems and its light — is drawn for ours and other soldiers' rounds (`app/fire_effects`, docs/functions/weapon-fire-effects.md), not the shells or the start sound), the idle clips, the pose scaling; and where the original draws the pass and what it does to the depth (`draw1pZOnly`, `RSMT1Person`) — ours clears the depth, not measured | walking into a wall shows the barrel the way the original does |
| a ghost record of kind 3 | **our own soldier: done.** Kind 3 stops an object's ghost (`GhostManager::readData` 0x445820: `disableObject`, `removeActiveDescriptor`); our own soldier gets one when his state moves to the controlled-object state, and erasing him lost his template and kit — no weapon in hand, no crosshair, 1 spawn in 3. He is kept now (`our object N: ghost stopped by the server (kind 3), kept`; 2 of 6 live spawns hit it, the weapon stayed in both). What the engine does to **other** objects on kind 3 — we still erase them, so a player out of scope vanishes from our screen — is not read | an object out of the server's scope behaves on our screen as in the original |
| the eye and the field of view | **on `--connect`, from the binary**: the eye is the template's `poseCameraPosition` from the pivot, turned by the body's yaw — 1.47 over the feet standing (`updateCameraTransformation`, `BF2.exe` 0x5a8630); the world's field of view is the player's `getFov` (0x453270), the soldier camera's `insideFOV` 1.1, fitted to the aspect by the renderer's setter (0x101c2b80). What is left: which call sets the player's fov on foot (the chain is read, that link is not); the eye's 0.5 approach between poses; the spawn screen's and `--hosted`'s field of view (1.05) and `--hosted`'s eye (1.7) — not measured | a frame of the original from the same spot matches ours |
| a sprinter's clip | **found**: a value holder's `values a b c` is min, normal, max (`ValueHolder::makeScript` Linux 0x6d1dca writes +0, +8, +4; `isWithinRange` 0x6cd370 tests +0..+4), so `3p_sprint` is 5.5–100, not 5.5–6.3 — every range had been read wrong (docs/functions/animation-system.md). The first-person `sprint` now plays on the live server; a sprinting bot's third-person clip is **not yet checked on screen**. The earlier reading, kept for its speed analysis: `Soldier::updateAnimationSystems` (Linux 0x5545e0; the client's own copy is 0x61e1a0, read) hands a soldier who cannot fire `getSoldierSpeed(4)` = 7.0 straight ahead — **and "cannot fire" is only the second after a jump** (`getCanFireWeapon` Linux 0x550f20: `fireDelay <= 0 && +0x5b8 <= 0`; it is not about sprinting, an earlier note had it wrong) — otherwise the planar length of the node's velocity less the ground's, the direction normalized in the aim matrix's frame (so the trigger's value is speed × cos of the angle to his aim, which ours takes against the body's yaw only); `stand_sprint` is a `ForwardTrigger` on `3p_sprint` 5.5–6.3; the client's `isWithinRange` (0x7fe720) is `a <= value <= b`. Ruled out by measurement: that displacement speed on our carried soldiers — median 6.64 over 1400 sprinting frames, 27 inside the range. What the original's animation system actually holds for a sprinting remote soldier is not measured, and statics alone will not settle it | a read of the running original's animation system (+0x20 speed, +0x1c forward) for a sprinting bot, and then that bot plays the sprint clip here |
| tickets on `--connect` | **shown**: the score manager's ghost is read (score_state.h) and the HUD takes it through `HudInformationLayer::updateTickets` (0x4646b0, `app/live_hud`): the numbers and the bleed's blinkers. On the live server a suicide took ours from 330 to 329 on screen. What is left: the low-ticket sound (no sound), and a comparison with the original on the same server | the numbers match the original on the same server |
| simple object state mask (19 bits) | all 19 are named in the notes (network-events.md, "A vehicle's update, read whole"); ours reads the head — position, velocity, angular velocity, rotation — and passes the tail by length: the health-like range (0x10) needs a range from the object's interface, the control object's fields (0x800..0x40000) its seats | the tail read and applied: a damaged vehicle's state, its seats' weapons |
| soldier state mask (21 bits) | the layout of all 21 is read (`soldier_state.h`), and on the live server every soldier record now ends exactly at its length; position, velocity, yaw, pitch, pose, weapon index and the ragdoll are named, the rest are "purpose not established" | all 21 named |
| template number → name | the number is creation order, ours differs | `--calibrate` says "matched 21" |
| ping | ours and the original's differ by 5–6× on the same machine. What that is **not**: an action is answered in 186 ms on average, and the reason is the server's own design — it lets a player's action queue stand four deep before dropping (`GameServer::clearPlayerActions`, Linux 0x455780), which is 133 ms, and the answer rides a controlled-object state that comes about thirteen times a second. Its packet pace is 14–16 a second, 1.5 of its ticks apart, as connection type 5 asks. So the number the HUD shows is what is left to explain, not the latency | the number we show and the original's agree on the same server |
| actions the server throws away | the same 0x455780 drops everything past the fourth **without playing it**, keeping only its payload as the buffer's "current" action. Our prediction plays every action it sends, so whatever is dropped is a divergence we then have to be corrected out of. How often it happens on a live server is not measured | a run reports how many of our actions the server never played |

**Physics.** Our own soldier's tick is the engine's (the protocol table's
"the soldier in the air"). The hosted game's local server still runs our older
blend (`moveSoldier`), not the engine's tick. Measure: `--hosted` moves the
soldier through `tickSoldier`.

**HUD.** Regions and speeds now come from `Menu/Ingame` — the graph runs
(`obf2::meme`, docs/formats/hud-meme-graph.md). What is left:

| what | state | measure |
|---|---|---|
| the crosshair | **drawn on `--connect`**, read through REA (docs/functions/hud-crosshair.md): the ticks are the weapon's HUD group under `GuiIndex` (0x78b340), placed by 0x7a5690 from `getDeviation`, `deviationFactor` and `min/maxVisualDeviation`; the deviation is `SoldierDeviationComp::updateDeviation` 0x60ad60, once per input from `Soldier::handlePlayerInput` (0x5af516), its misc flag the jump or the lie-down; the weapon out after a spawn is `pickupKit`'s first slot from 3 up (Linux 0x54dacf). A position variable is the node's coordinate, not an offset (0x7c1d90). The ticks are yellow: a node's colour is a `Bf2ColorEffect` slotted above its subtree (0x79a210, its paint 0x7c21f0), so the group's colour reaches them. The group is the weapon's `getGuiIndex` (Linux 0x822e620): its `altGuiIndex` while zoomed (52, no ticks, for most rifles), none while sprinting or unable to fire. What is left: weapon switching, firing and `postFire`, the jump's vetoes, unlocks; nothing on `--hosted` | the ticks follow a weapon switch |
| `Kit<N>Show`, `CPInterfaceEnabled` | the fields are found (`HudInformationLayer`, docs/functions/hud-variables.md: +0x202+N and +0xa8); **who writes them is not** | the notes name who writes |
| ticket colours (`FriendlyTicketRed` +0x158 and neighbours) | the fields are confirmed in the registry (docs/functions/hud-variables.md); the mechanism exists (`setNodeRGBVariables`), the values are unknown | the ticket numbers are the same colour as in the original |
| `FriendlyTicketBleed` 0x8c | 0x4646b0 writes the neighbouring field 0x88 from `team->+0x90`; whether it is the same is not established | the bar blinks while tickets bleed |
| who turns on `BottomRightDirection` | the machine is reversed (docs/functions/hud-bottom-right.md), only the matching "hide" at 0x7a8280 was found | the notes name who writes the one |
| `BottomRightFadedAlpha` (+0x14) | the formula for the left side exists (end of 0x78b600), the place for the right side was not found | nodes on this variable fade as in the original |
| `VariableColorEffect`, `AlphaFadeEffect` in the graph | not executed | in `Menu/Ingame` they only appear on test squares under `showTest`, so there is no visible debt |
| the control points' owners on `--connect` | the spawn circles are the server's groups now (`getGroupsForPlayer`, docs/functions/spawn.md), and the flags' icons follow each point's `ControlPointNetworkable` team (control_point_state.h, `hud::Manager::controlPointTeams`, live_hud.h). **Not seen on screen**: no capture happened during a check | a captured point shows its new owner's flag on our map |
| the scoreboard | the rows are the engine's (`Scoreboard` 0x7a38d0, docs/functions/hud-scoreboard.md) and on `--connect` their numbers the server's (`Player::setNetUpdate`, docs/functions/player-state.md). The pages are `HudScoreboard::setPage` (OpenBF2): score, our team by squads, manage; the right button gives it the mouse (HUD mode 12) and its tabs, server info and lists take clicks; the server info names the server, address, port and level (docs/functions/hud-squads.md). The manage page's voice mute (`VoipPlayerMuteEvent`, docs/functions/voip-mute.md) and kick vote (`VoteEvent`, docs/functions/radio-commander-votes.md) are sent. Not done, logged as `NOT DONE`: the map vote's list (refused while the server has voting off), favourites; `--hosted` has no score | a frame dump of the original's scoreboard on the same server matches ours |
| the squads | **the squad tab is the engine's `SquadMenuNew`** (`hud::SquadList`, BF2.exe 0x791260.., docs/functions/squad-menu.md): the member list, the commander row (apply, resign), the create panel with its name box (an edit node, typed through the device's text field), the invite list and its apply (invite, uninvite, kick). On the live server: create with the name box's "Alpha" put us in ALPHA as its leader. Not done: the commander's mutiny, the create panel's lock (Retail never sends it), the team half of `TeamTopLabelString`, the voice and kit icons, scrolling | a squad made with a typed name and an invited player |

**Menu.** The menu ↔ game bridge is reversed — seventeen objects, all
forty methods of `Logic` with addresses (docs/functions/menu-bridge.md).
The menu itself is the game's own `mainMenu.swf`, played by our own player
over gameswf (docs/research/12-native-flash.md); the loading screen is the
game's `endOfRound.swf` on the same player, and so is the screen between rounds
on `--connect` (docs/functions/end-of-round.md): the server's summary becomes the
engine's end-of-round record (`setEndOfRoundInfo` 0x4994c0, `app/end_of_round`),
shown after the summary's delay until the map changes — the score list, the
winner, the round results, the top players, the best squads and the awards are
on screen with the server's scores, and the server's settings from its block 0;
the server browser's record (the co-op bot rows) is not kept. Not done: the tables for the other
sixteen objects (the approach is known and mechanical), what `c_GIMenu`
and `c_GIEscape` do in the game, the screens other than singleplayer, and
the chevrons on `PLAY NOW` — the movie never asks for
`images/components/playNow.png` and it is not established why. Measure:
Escape in a battle opens the menu, and it can be used to quit the game.

**477 of the HUD's 676 variables are filled by nobody.** `--hud-vars` prints
the list, longest first. A name nobody writes is a node that never appears, and
it fails silently — which is why the list matters more than the count. The bulk
of it is whole screens we do not model at all: the vehicle HUD (`VehicleBanking`,
`AltitudeString`, `SpeedString`, `TorqueString`), the commander's menu
(`OrderMenuPosX/Y`), the item wheel (`ItemSelectActive`, `GuiIndex` — 88 nodes on
that one alone), the chat, the demo player, the server browser. Measure: the
number falls as each screen is reversed, and nothing on the list is there by
accident.

**There is no reference for the battle HUD.** We have a frame dump of the
original (`docs/research/03-frame-dump.md`) only for the spawn screen —
172 rectangles. There is no such dump for a battle, so for the top bar and
the scoreboard we cannot currently say "matches or not", only "matches the
data". Measure: the same dump, taken in a battle.

## Rakes we have already stepped on

* **A `[&]` lambda called from the frame loop.** The HUD context and the
  spawn screen state each turned out to be local variables of a block:
  after the block exited, the lambda read dead memory. Anything that
  outlives the block is declared at the outer level.
* **Freeing what someone else is still drawing.** The spawn screen's
  rebuild released the combat HUD's meshes — without clearing the vector
  and without rebuilding them. It was invisible whenever a rebuild came
  with `hudDirty` set, because the combat HUD was rebaked straight after;
  a rebuild from a click alone left the frame loop drawing freed handles.
  A rebuild owns its own pieces and nothing else's.
* **A helper layer that shadows the source of truth.** The transition
  animator answered "show" about nodes it did not know. Such a layer must
  be **advisory**: when it does not know, the main condition decides.
* **The same logic in two places.** The team side for map icons existed
  twice; one was fixed and the other stayed swapped.
* **A world sampler in the interface.** `REPEAT` at the edge of a quad
  drags in the opposite edge of the texture.
* **One reader for everything in a row.** An error parsing one ghost
  record killed the whole stream. The right way is the engine's way: the
  main pass goes **by length**, the contents are read by a separate
  reader.
* **A physics step as long as a frame.** The engine counts in 1/30 ticks
  (`WorldPref::mTickTime`); without that the jump differs at 60 and 120
  frames per second.
* **A command buffer per small upload.** The interface is rebuilt whole every
  time a node moves — 274 little meshes — and each one acquired a command
  buffer, a transfer buffer and a submit of its own. That was 13.5 ms of the
  21 ms a rebuild took, a frame and a half, and it looked exactly like a freeze.
  Many small uploads go in one batch (`MeshRenderer::beginUploadBatch`), and
  geometry that is rebuilt rather than loaded keeps its buffers
  (`MeshRenderer::refill`).
* **A quadratic walk of the HUD tree.** A walk enters every node's name as a
  group; `Builder::group` scanned all ~4000 nodes for each, and the cycle guard
  searched a list of every group entered so far. One rebuild cost 120 ms, and the
  HUD is rebuilt on every frame of an animation — a fade looked like a freeze.
  Groups come from an index now, the guard is a hash set, and moving the map no
  longer links the whole tree again by name (`Builder::resolvePositions`). The
  measure is the `hud rebuilds:` line of the end-of-run report.
* **A list searched to keep from visiting twice.** `CollisionWorld::forEachNearby`
  remembered the triangles it had visited in a vector and searched it for each
  one: in a dense cell of a city, thousands of faces, quadratic — carrying one
  bot took the frame, and a 6000-frame run crawled at four frames a second.
  Each query now stamps the triangles it visits with its own number. The same
  rake as the HUD's walk above: a guard against repeats is a set or a stamp,
  never a list.
* **Reading the input twice in a frame.** `InputState::clicked` is an
  edge, and `readInput()` consumes it: the second call in the same frame
  always sees "not pressed". Read it once per frame and share it.

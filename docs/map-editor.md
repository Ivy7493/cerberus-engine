# The map editor

`eng::editor` edits a game's maps: the ground, what stands on it, what's solid, and the light. It lives in the engine; a game hands it its own objects and surfaces. The demo is the whole editor with a few plain shapes.

- [Using it](#using-it) needs no programming.
- [The files](#the-files) is what a map is on disk.
- [In a game](#in-a-game) is for whoever writes the game's code.

## Using it

Start it with `zig build map-editor-demo`. To give it to someone without zig, build `zig build map-editor` (for Windows add `-Dtarget=x86_64-windows-gnu`) and hand them the folder `zig-out/map-editor`: they run `map_editor_demo` in it.

Pick a map, or type a name and press **Create**. The buttons at the top left choose what you're working on. The list at the top right shows the keys for it; F1 hides it.

**Looking around:** W A S D moves, the right mouse button turns, the wheel goes closer. Home shows the whole map.

**Saving:** Ctrl + S. Nothing is written to the map until then. Every half minute a spare copy of unsaved work is kept; if the editor or the computer stops, you're offered it the next time you open the map. Ctrl + Z undoes anything, Ctrl + Y does it again.

| Button | What it does |
|---|---|
| **Ground** | Hold the left button to raise, lower, smooth or flatten the ground. |
| **Paint** | Pick a surface, then hold the button and drag. The first in the list is the bare ground, so it rubs paint out. |
| **Objects** | Pick a thing, then click on the map to put it down, as often as you like. Esc when you're done. |
| **Collision** | Shows everything solid. |
| **Lights** | **New light**, then click. |
| **Sky** | The sun, the colours of the light, fog and mist for the whole map. |

**Objects, blockers and lights** are all handled the same way:

- Click one to choose it, Shift + click for several. Drag to move.
- T / G turns, R / F makes it bigger or smaller, Page Up / Page Down lifts and lowers.
- Ctrl + D makes a copy beside it. Ctrl + C, then Ctrl + V, puts a copy at the cursor. Delete takes it away.
- **Snap to a grid** moves in whole steps and turns 15 degrees at a time.
- Things stand on the ground and go up and down with it when you reshape it. Untick **Moves with the ground** for something that should stay at its height, like a bridge.
- A pink box is an object this version of the game doesn't have. It's kept, and saved as it was.

**Collision:** blue boxes belong to objects, red ones are blockers: walls nobody sees.

- **New blocker**, then click to put one down. Drag one of its dots to move that side.
- Click an object to change what's solid of it. It starts with the usual boxes for its kind; as soon as you change one, this object has boxes of its own. **Back to the usual** undoes that, **Nothing solid** lets people walk through it.

**Lights:** set the colour, how far it reaches and how strong it is. Only the 64 lights nearest to where you're looking shine at once. They don't throw shadows; the sun does. (The demo's lamp is only a lamp: put a light in it.)

**Sky:** drag on the map to move the sun, or use the sliders. Fog hides what's far off, mist fills low places. The distance is measured from the player's camera; the editor counts from the spot you're looking at instead, or you'd see nothing from up there. **Back to the usual** gives the map the game's own light again.

**When a map won't open,** the message names the file and the line. If it says two people's changes met, both changed the same thing: pick one version of that file in git, and open it again.

## The files

A map is a folder of text files. Keep it in git with the game. Every system writes the same bytes; Windows line ends are fine too.

| File | Holds |
|---|---|
| `map.txt` | The size, in chunks of 16 x 16 tiles |
| `chunk_x0_z-1.txt` | One chunk's ground. Missing = flat and bare |
| `objects.txt` | Objects, blockers and lights. Missing = none |
| `sky.txt` | The map's light. Missing = the game's usual |

Any other `.txt` file, or a mistake in one of these, refuses the whole map rather than losing part of it. Files that don't end in `.txt` are left alone. Spare copies are in `.autosave` beside the maps, which git ignores.

**map.txt**

```
eng-map 1
min -2 -2          the first chunk, x and z
size 4 4           how many
base none          the game's own ground under it, if it has one
end
```

**A chunk:** `heights`, 32 rows (north to south) of 32 whole numbers, in 1/64 tile: one every half tile. Then `tags` and `paint`, 16 rows of 16, one number (0 to 255) a tile. What they mean is up to the game: a paint number is a surface's `number`. So is a tag, one of its `tileKinds` (`PaintTool` with `TileLayer::Tag` changes them).

**objects.txt**

```
eng-map-objects 1

object 3b58c6a2ecec          an id: 12 of 0-9 and a-f, random
kind crate                   the game's name for it
at -2 12                     x and z, in tiles
above-ground 0               or "height 3.5": a fixed height
turn 15                      degrees, counter-clockwise from above; at 0 it faces +z
scale 1
boxes 1                      its own collision; "boxes usual" = what the kind has, "boxes 0" = nothing solid
box 0 0.5 0 1 1 1 0          middle x y z, size x y z, turn; before the object's scale and turn

blocker 60ecfcf930d3
at 3.786 4.821
above-ground 0
turn 46.5
size 4 2 0.5

light 1475fc5a3608
at 4.662 -0.072
above-ground 2
color 255 214 150
reach 6
strength 1

end
```

Numbers have three decimals at most, and are read as whole thousandths, so nothing changes by being opened and saved. Things are in the order of their ids. Each always has the same lines, and new ones land somewhere random in the file, so git usually joins two people's work by itself. (In a nearly empty map two new things can land side by side; then git asks.)

**sky.txt** is `own` and one line for each of the Sky panel's settings: `sun-turn`, `sun-height`, `sun-color`, `sun-strength`, `light-above`, `light-below`, `sky`, `fog` (from, to; 0 0 = none), `mist` (its top, how deep; a depth of 0 = none). Or just `usual`.

A change to any of this that older editors can't read raises the number on the file's first line. They then say the map is from a newer editor.

## In a game

`examples/map_editor_demo.cpp` is a complete one; `demoGame()` is all a game has to supply.

```cpp
editor::Game game;
game.kinds.push_back({.name = "rock", .label = "Rock", .category = "Nature",
                      .draw = [mesh](Renderer3D& r, const glm::mat4& where, const DrawParams3D& p) { r.draw(mesh, where, p); },
                      .min = {-0.7f, 0, -0.7f}, .max = {0.7f, 1, 0.7f},       // where a click hits it
                      .boxes = {{{0, 500, 0}, {1200, 1000, 1200}, 0}}});      // thousandths: middle, size, turn
game.surfaces = {{0, "Grass", {0.4f, 0.5f, 0.27f}}, {1, "Path", {0.6f, 0.49f, 0.33f}}};
game.environment = ...;                                                       // the usual light

editor::Editor ed({.mapsFolder = "maps", .game = std::move(game)});
editor::TerrainTool ground;
editor::ItemTool objects(ed.game(), editor::ItemTool::Work::Objects);
ed.addTool(ground);  ed.addTool(objects);
```

The frame is in `Editor.h`. A kind's `name` and a surface's `number` are in the map files: never change or reuse them. Everything else about them can change, and maps follow.

**Playing a map** needs no editor and no graphics (`eng/map/`):

```cpp
map::Map m;
map::MapFolder folder;
map::MapErrors errors;
if (!folder.load("maps/hollow", m, errors)) ...;              // errors[i].text() says what's wrong
float y = m.ground.sampleHeight(x, z);
std::vector<map::SolidBox> solid = map::solidBoxes(m.items, m.ground, kindBoxes);  // worked out once
```

`kindBoxes` gives a kind's usual boxes by name; `Game::kindBoxes()` does with the editor's kinds, a headless server has its own table. Moving against the boxes is the game's job. `editor::drawItems` draws the objects and adds the lights, `editor::withSky` applies the map's light, `editor::TerrainMeshes` draws the ground if the game has no way of its own.

**The same on every machine:** heights, positions, turns and boxes come out bit for bit alike on Linux and Windows, whatever the CPU. They're whole numbers in the files and in memory, `sinCos` is our own, and `src/map` is built with `-ffp-contract=off`. Tests hold the bits; keep it that way when adding to it.

**Ground of the game's own:** `EditorOptions::base` is a function from a point to a height, with a name. The map's heights are then changes on top of it, and the map only opens over that ground.

**A new tool** is a `Tool` (`Tool.h`). It changes the `MapDocument`, tells it so (`groundChanged`, `itemsChanged`, `setSky`), and pushes one step to undo for each thing done.

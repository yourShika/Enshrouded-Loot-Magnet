# Third-party notices

Enshrouded Loot Magnet (`loot_mod.dll`, `loot_layer.dll`, `loot_server.dll`) has a non-commercial
license, Copyright (c) 2026 yourShika (see the licence file: `LICENSE`, in the packages `LICENSE.txt`
or `Enshrouded-Loot-Magnet-LICENSE.txt`). It contains or is based on the following
third-party work.

## AutolootCoop 1.6.0 and Auto Loot Plus

`loot_mod.dll` (`src/loot/*`, `docs/loot-menu.md`) replaces AutolootCoop 1.6.0 by
TakeyaSaito, which is based on Auto Loot Plus by cw. Both are MIT licensed. We
reuse, under that licence:

- **The technique:** the magnet ("area loot") entry hook and the range,
  pull-range and near-take sites in `enshrouded.exe`, and the use of the
  game's own AcceptOfferedInteractionEvent and LootInteractionEvent for
  corpses and wild plants. Our code is our own implementation, written from
  static analysis. No AutolootCoop code is copied.
- **Data tables:** the template GUID tables for enemy corpse containers (95),
  creatures (850) and plants (274, of which 25 are crops, with the crop and
  "pick" flags). They are in `tools/lootdata/alc_tables.tsv` and are generated
  into `src/loot/loot_tables.h` by `tools/gen_loot_tables.py`.

The world-chest allow-list (`tools/lootdata/chest_allowlist.tsv`, 108 templates),
the seven added enemies (`tools/lootdata/extra_creatures.tsv`) and the items of the
wild plants (`tools/lootdata/plant_items.tsv`) are our own research from the game
data. They are not taken from AutolootCoop.

Both notices below are copied verbatim from `AutolootCoop-LICENSE.txt` as
distributed with AutolootCoop 1.6.0. Because the tables are compiled into the
DLLs, this file is part of every release zip.

```
Autoloot & Coop Loot Sharing

MIT License

Copyright (c) 2026 TakeyaSaito

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.


----------------------------------------------------------------------
This mod is based on Auto Loot Plus, which carries the following notice:

MIT License

Copyright (c) 2026 cw

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Shroudtopia (mod interface header)

`include/shroudtopia.h` is the mod interface (`Mod`, `ModContext`, `ModMetaData`) of
the Shroudtopia mod loader (https://github.com/s0t7x/shroudtopia, `include/shroudtopia.h`),
which loads this mod. It is MIT licensed, Copyright (c) 2024 Miguel Oppermann. Its notice:

```
MIT License

Copyright (c) 2024 Miguel Oppermann

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Enshrouded Minimap Plus and Enshrouded Minimap (menu, drawing, Vulkan layer)

Parts of `src/menu`, `src/overlay` and `src/layer` come from Enshrouded Minimap Plus
(https://github.com/yourShika/Enshrouded-Minimap-Plus, commit `0c9796b`, MIT, by the same
author). It is based on Enshrouded Minimap by elxokker
(https://github.com/elxokker/Enshrouded-minimap), MIT licensed, Copyright (c) 2024 Miguel
Oppermann. That is the same copyright line and the same text as in the notice above, which
applies to these parts as well.

## Enshrouded game data

The template GUIDs, item numbers and internal template names in `tools/lootdata/` and
`src/loot/loot_tables.h`, and the code addresses and byte patterns in the sources,
tests and `docs/loot-menu.md`, identify data and code of Enshrouded. Enshrouded and
its game data are the property of Keen Games GmbH. They are used here only so that
the mod can interoperate with the game, and will be removed on request. This project
is not affiliated with or endorsed by Keen Games.

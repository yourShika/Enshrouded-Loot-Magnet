# Limits and finer rules

What the mod leaves alone, and why. The rows are the four switches of the menu, from top to bottom: ground, mined, enemies, chests.

## Exclusion list

- Corpses and chests can only be taken as a whole. If one item in them is on the list, **everything stays in them**. The game rolls
  random loot only when a corpse or chest is opened, so the mod may have to open it first; it then takes nothing. The same source is
  not tried again in this session, even if you change the list later. E works.
- For plants the mod knows what each one gives. Those it doesn't know are left while the list has entries.
- What can't be read counts as excluded while the list has entries.
- An item that is already flying to you when you add it still arrives.
- Until the mod has recognised your player after loading, the game's own pickup is not filtered.
- While you **hold E**, the game also picks up excluded loose items, within its own reach (3.5 m). The mod never fetches them from
  farther away.
- A damaged list never counts as empty: the mod uses the last good copy, or collects nothing.
- If the mod can't read the interact key (never seen), the list no longer holds for the game's own pickup until you restart the game.
  The menu then shows an error on the first two switches.

## Solo, host and servers

- **Solo and hosting:** the game simulates the world on your PC, so the mod works. It only ever acts for your own player.
- **Rights:** plants, corpses and chests need three of the game's player rights (AccessInventories, EditBase, EditWorld). Without them
  nothing is looted there, so the mod never takes what the game wouldn't let you take with E. In **adventures** the game takes these
  rights from everybody.
- **Someone else's world or a dedicated server:** the server decides what is collected, so the switches in the menu do not count there.
  You can still change them for your own world.
- **Your own dedicated server:** the server package (experimental) collects for all players from the start, chests excepted. The
  admin can give single players their own settings or switch them off. The players install nothing. What the mod takes for one player is
  gone for the others, as if that player had taken it by hand. It has its own rules and limits:
  [server.md](server.md), in German.
- **Many players:** if more than 16 players are seen within 10 seconds, the rows pause for 10 minutes, because the players can't be
  told apart.

## Loose items (rows 1 and 2)

- **Row 2 can't see who mined an item.** If another player is within 15 m, mined drops are left. This also holds while row 1 is on.
- Stones and twigs close to a base are not picked up (the game skips them there).
- Thrown torches, taming bait, item stacks with their own inventory and live fish are left to the game.
- **Stacks that fit only partly:** the game takes what fits, and the rest can be lost. The mod prevents that, also while a menu or the
  map is open and with every switch off. The game's rule applies within the game's own reach (3.5 m) while you hold E, until the mod
  has recognised your player after loading, and always to items that the game itself throws to you.

## Plants (row 1)

- **Ripe crops** (25 kinds, such as berry bushes and mushrooms) are harvested only while you hold E, from about half a second on, within
  the radius of row 1. Growing ones stay. The mod can't see whose field it is; the rights you have there count.
- Fruit trees that you have planted (hazelnut, date, banana, coconut, coffee) are left to you.
- If your bag is full, a crop keeps what doesn't fit. The mod doesn't try the same one again in this session; take it with E.
- If the mod can't read the interact key, it harvests no crops.

## Corpses (row 3)

- **One loot event per target.** What doesn't fit into your inventory stays there; take it with E. This holds for plants and chests too.
- If opening a corpse is never confirmed, the mod gives up after three tries and tries again only after you have left its radius.
- It never touches a corpse another player has open, and leaves tamed, farm and pet animals, fish and two kinds of skeleton bones to
  you.

## Chests and containers (row 4)

- Only kinds from an allow-list of 108 templates. Never your own storage, merchants, altars or the tombstone.
- Chests with a key, water, toggle, buff or daytime lock stay closed, and so do those whose lock needs a right you don't have.
- It may take items that you put into a world chest yourself, once per chest and world session.

## Everything else

- If you press E on the same corpse or chest, the mod may empty it first and the loot screen may close.
- **Patches are written once, at game start, before the first world.** If the mod is activated later, restart the game.
- The menu text is German only.
- After a game update, rows whose checks fail switch themselves off: [compatibility.md](compatibility.md).

The reasons behind these rules are in the [design notes](loot-menu.md), mostly in 2.1 to 2.6 and
[9.19](loot-menu.md#919-corpses-loose-items-and-the-exclusion-list-200).

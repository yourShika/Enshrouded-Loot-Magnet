#!/usr/bin/env python3
"""Rebuild and check tools/lootdata from the game's template data. Developer tool, not part of the build.

Usage: python -I rebuild_lootdata.py <enshrouded.kfc> <folder with chunkNN.bin> <tools/lootdata> <output folder>

The chunks are single decompressed zstd chunks of enshrouded.kfc_resources (read_kfc_chunks.js). They must
cover all TemplateResource (0x39768775) and ActorSequenceResource (0x9FD4A561) blobs. The tool says which
ones are missing. It never reads the game folder itself.

It rebuilds chest_allowlist.tsv, chest_components.tsv, pet_templates.txt, bait_templates.txt and plant_items.tsv.
alc_tables.tsv comes from the AutolootCoop DLL and can't be rebuilt from game data: the tool checks every
row of it (GUID, name, facts), and every row of extra_creatures.tsv. No listed chest lock may need more than
the rights the pass needs, and no listed plant or body (except pets) may have a lock.
Exit 1 on any difference. Component ids are FNV-1a32("keen::ecs::<name>").
"""
import bisect
import collections
import os
import re
import struct
import sys

VERSION = '1326332|^/game38/branches/release_1.0|2026-12-15T11:32:45.315061Z'  # Steam build 27410447
TEMPLATE, SEQUENCE, DEFAULT_ITEMS = 0x39768775, 0x9FD4A561, 0x3EB1BC48
# Since build 27054636, templates have RuntimePickupItem. No template has PickupItem any more.
PICKUP, OLD_PICKUP = 'RuntimePickupItem', 'PickupItem'
CHEST_DENY = {'DestroyOnLoot', 'CreateItemLoot', 'TransformToLoot', 'CommerceInventory', 'UpgradeStorage',
              'UpgradeStorageConfig', 'InventoryCraftingStock', 'CraftingInteraction', PICKUP, OLD_PICKUP, 'NpcSetup',
              'ShroudForge', 'FlameAltarAction'}
CHEST_NEED = {'InventorySetup', 'InteractionOfferRuntime', 'RemoveInteractionOnEmptyInventory'}
CHEST_BAD = re.compile(r'(?i)(locked|cheat|deprecated|test|_bad_|_empty$|^base_|donotuse|notfinished)')
# These two give exactly the 850 creatures of alc_tables.tsv on the data of build 26430625.
CREATURE = re.compile(r'^(Base_)?(Enemy_|Animal_Wildlife_)')
CREATURE_NOT = re.compile(r'^(Base_)?Enemy_(Companion_|Weakspots?_|([A-Za-z]+_)?Weapon_)')
# New in build 27054636, reviewed, and left to the player. Any other new creature is an error.
REVIEWED_OUT = {
    '412c148c932e2547ae2a65f8b4d4da8d': 'Enemy_Scavenger_DeepForest_Heavy',
    'b981c7c15079124e896d91eb7f3a9f4c': 'Enemy_Scavenger_DeepForest_Heavy_BossHealthBar',
    'b2cfb12b5ada6947b8ff88c3b9083b28': 'Enemy_Scavenger_Desert_Heavy',
    'c5280c16ef9a0844a58befe01657f8b7': 'Enemy_Scavenger_Desert_Heavy_BossHealthBar',
    'aa3de9df70d4234091c25a2a527b3852': 'Enemy_Scavenger_Desert_Heavy_Harpoon',
    'cf94094c34dae84784423e8f9a5d9479': 'Enemy_Scavenger_Desert_Heavy_Scarecrow_Turret',
    '8bb69d9c3cda514fb851582539b0b4d1': 'Base_Enemy_Scavenger_Desert_Heavy_Turret',
    '505e4880c24b8747bf78c6abbab68b97': 'Enemy_Fogger_FogNestDrone_SPARKSYTEM',
    'bd15bf9c4809db429988d0ee8de944d8': 'Animal_Wildlife_Piglet_01_CozyWinterDLC_AG2',
}
# The rights the pass needs (LootInteract::kPassRights), and InteractionLock.requiredPermission.
PASS_RIGHTS, LOCK_SIZE, LOCK_PERMISSION = 0x0E, 0x100, 0x14
COUNTS = {'corpse': 95, 'creature': 850, 'wild': 249, 'crop': 25, 'chest': 108, 'trigger': 16, 'extra': 7, 'pets': 27,
          'animal_saved': 59, 'pickups': 532, 'baits': 12, 'own_inventory': 6, 'actor_pickups': 28, 'exclude1': 252,
          'exclude0': 147, 'no_override': 133, 'transforms': 105, 'plant_items': 272}

problems = []


def check(ok, text):
    if not ok:
        problems.append(text)
        print('PROBLEM: ' + text)
    return ok


def fnv(text):
    value = 0x811C9DC5
    for char in text.encode() if isinstance(text, str) else text:
        value = ((value ^ char) * 0x01000193) & 0xFFFFFFFF
    return value


class Pack:
    def __init__(self, kfc_path, chunk_dir):
        with open(kfc_path, 'rb') as handle:
            self.kfc = handle.read()
        if self.kfc[:4] != b'KFC4':
            sys.exit('not a KFC4 file')
        self.dir = chunk_dir
        at, size = self.field(0x10)
        self.version = self.kfc[at:at + size].decode()
        at, count = self.field(0x88)
        self.chunks = [struct.unpack_from('<5I', self.kfc, at + 20 * i) for i in range(count)]
        self.starts = [chunk[3] for chunk in self.chunks]
        self.data = {}

    def field(self, at):
        rel, count = struct.unpack_from('<iI', self.kfc, at)
        return at + rel, count

    def resources(self, wanted):
        keys, count = self.field(0x60)
        places, _ = self.field(0x68)
        rows = []
        for i in range(count):
            at = keys + 32 * i
            if struct.unpack_from('<I', self.kfc, at + 16)[0] == wanted:
                rows.append((self.kfc[at:at + 16].hex(),) + struct.unpack_from('<II', self.kfc, places + 8 * i))
        return rows

    def path(self, number):
        return os.path.join(self.dir, 'chunk%02d.bin' % number)

    def find(self, offset):
        return bisect.bisect_right(self.starts, offset) - 1

    def missing(self, rows):
        numbers = {n for _, o, s in rows for n in range(self.find(o), self.find(o + s - 1) + 1)}
        return sorted(n for n in numbers if not os.path.exists(self.path(n)))

    def read(self, offset, size):
        out = b''
        while size:
            n = self.find(offset)
            if n not in self.data:
                with open(self.path(n), 'rb') as handle:
                    self.data[n] = handle.read()
                if len(self.data[n]) != self.chunks[n][4]:
                    sys.exit('chunk %d has the wrong size' % n)
            start = offset - self.starts[n]
            part = self.data[n][start:start + size]
            if not part:
                sys.exit('resource outside the chunks')
            out += part
            offset += len(part)
            size -= len(part)
        return out


def parse_template(blob):
    rel, size = struct.unpack_from('<iI', blob, 0)
    name = blob[rel:rel + size].decode('ascii')
    rel, count = struct.unpack_from('<iI', blob, 0x10)
    out = {}
    for i in range(count):
        at = 0x10 + rel + 12 * i
        key, data, size = struct.unpack_from('<IiI', blob, at)
        start = at + 4 + data
        if key in out or not 0 <= start <= start + size <= len(blob):
            sys.exit('template %s: bad component list' % name)
        out[key] = blob[start:start + size]
    return name, out


TRANSFORM = fnv('keen::actor::TransformToLootEvent')


def transform_count(blob):
    rel, count = struct.unpack_from('<iI', blob, 0x10)
    found = 0
    for k in range(count):
        sub = 0x10 + rel + 0x48 * k
        events, number = struct.unpack_from('<iI', blob, sub)
        found += sum(struct.unpack_from('<I', blob, sub + events + 12 * j)[0] == TRANSFORM for j in range(number))
    return found


def default_items(blob):
    """The item ids of a default inventory: FNV-1a32 of the object id, which stands in front of it."""
    rel, count = struct.unpack_from('<iI', blob, 4)
    if rel != 0x20 or len(blob) != 0x24 + 40 * count:
        sys.exit('bad default inventory')
    items = []
    for i in range(count):
        at = 0x24 + 40 * i
        item, = struct.unpack_from('<I', blob, at + 16)
        check(item == fnv(blob[at:at + 16]), 'item %08X is not the hash of its object id' % item)
        items.append(item)
    return items


def read_lines(folder, name):
    with open(os.path.join(folder, name), encoding='utf-8') as handle:
        return [line.rstrip('\r\n') for line in handle]


def tab_rows(folder, name, columns):
    rows = []
    for number, line in enumerate(read_lines(folder, name), 1):
        if not line.strip() or line.startswith(('#', 'idx\t')):
            continue
        cols = line.split('\t')
        check(len(cols) == columns, '%s line %d: %d columns, expected %d' % (name, number, len(cols), columns))
        if len(cols) == columns:
            rows.append(cols)
    return rows


def write(folder, name, lines):
    with open(os.path.join(folder, name), 'w', encoding='utf-8', newline='\n') as handle:
        handle.write('\n'.join(lines) + '\n')


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    kfc, chunk_dir, data, out_dir = sys.argv[1:5]
    if any('steamapps' in os.path.realpath(folder).lower() for folder in (chunk_dir, out_dir)) or \
            os.path.realpath(data) == os.path.realpath(out_dir):
        sys.exit('refusing this folder')
    pack = Pack(kfc, chunk_dir)
    check(pack.version == VERSION, 'the game data is %s, reviewed was %s' % (pack.version, VERSION))
    template_rows, sequence_rows = pack.resources(TEMPLATE), pack.resources(SEQUENCE)
    inventory_rows = {guid: (offset, size) for guid, offset, size in pack.resources(DEFAULT_ITEMS)}
    missing = pack.missing(template_rows + sequence_rows)
    if missing:
        sys.exit('missing chunks: ' + ' '.join(str(n) for n in missing))
    names, comps, keys = {}, {}, {}
    for guid, offset, size in template_rows:
        names[guid], comps[guid] = parse_template(pack.read(offset, size))
    transforms = {guid: transform_count(pack.read(offset, size)) for guid, offset, size in sequence_rows}
    print('version %s: %d templates, %d sequences' % (pack.version, len(names), len(transforms)))

    def get(guid, name):
        if name not in keys:
            keys[name] = fnv('keen::ecs::' + name)
        return comps[guid].get(keys[name])

    def has(guid, name):
        return get(guid, name) is not None

    def death(guid):
        actor = get(guid, 'Actor')
        return actor[0xE98:0xEA8].hex() if actor and len(actor) == 0xEF8 else ''

    # A renamed or split component must never just make a rule empty.
    for name in sorted(CHEST_NEED | {'RandomLoot', 'RandomLootContainer', 'AnimalSaved', 'FoodBait', 'Actor', 'Inventory',
                                     'InventorySetupOverwrite', 'DestroyOnLoot', 'AreaLootOverride', 'DefaultInventory',
                                     'CommerceInventory', 'UpgradeStorage', 'CreateItemLoot', 'InventoryCraftingStock',
                                     'CraftingInteraction', 'ShroudForge', 'InteractionPause', 'LifeTime',
                                     'InteractionLock', PICKUP}):
        check(any(has(guid, name) for guid in names), 'no template has %s: renamed or split?' % name)
    check(not any(has(guid, OLD_PICKUP) for guid in names), 'templates have PickupItem again')
    have = collections.Counter(transforms=sum(transforms.values()))

    # Chests
    chests, triggers = [], []
    for guid, name in names.items():
        if re.match(r'^(LootChest_|LootContainer_Prop_)', name) and not CHEST_BAD.search(name) and \
                all(has(guid, c) for c in CHEST_NEED) and not any(has(guid, c) for c in CHEST_DENY):
            (triggers if re.search(r'(?i)trigger', name) else chests).append((name, guid))
    out = ['# guid16(raw, as at *(entity+0x28))\tclass\ttemplate\tloot']
    for label, rows in (('chest', chests), ('chest_trigger', triggers)):
        for name, guid in sorted(rows):
            out.append('%s\t%s\t%s\t%s' % (guid, label, name, 'RandomLoot' if has(guid, 'RandomLoot') else 'DefaultInventory'))
    write(out_dir, 'chest_allowlist.tsv', out)
    have['chest'], have['trigger'] = len(chests), len(triggers)
    out = [read_lines(data, 'chest_components.tsv')[0]]
    for name, guid in sorted(chests, key=lambda row: row[1]):
        overwrite = get(guid, 'InventorySetupOverwrite')
        slots = {get(guid, 'InventorySetup')[0x51]} | (set() if overwrite is None else {overwrite[0]})
        check(slots == {8}, '%s has slots %r' % (name, slots))
        lock = get(guid, 'InteractionLock')
        check(lock is None or (len(lock) == LOCK_SIZE and not lock[LOCK_PERMISSION] & ~PASS_RIGHTS),
              '%s: its lock requires other rights than 0x%02X' % (name, PASS_RIGHTS))
        out.append('%s\t%s\t1\t%d\t%d\t%d' % (guid, name, has(guid, 'Inventory'), max(slots), has(guid, 'RandomLootContainer')))
    write(out_dir, 'chest_components.tsv', out)

    # alc_tables.tsv
    table = {}
    for cols in tab_rows(data, 'alc_tables.tsv', 7):
        kind, guid, name = cols[1:4]
        if kind == 'plant':
            kind = 'crop' if cols[5] == '1' else 'wild'
        if names.get(guid) != name:
            check(False, 'alc_tables.tsv: %s %s is now %s' % (guid, name, names.get(guid)))
            continue
        table[guid] = kind
        have[kind] += 1
        if kind in ('wild', 'crop'):
            check(has(guid, PICKUP) == (cols[6] == '1'), '%s: the pick flag is wrong' % name)
            check(not has(guid, PICKUP) or get(guid, 'AreaLootOverride') == b'\x01', '%s: exclude is not 1' % name)

    def of(kind):
        return {guid for guid, value in table.items() if value == kind}

    # What a plant can give, crops too. One with another source of items is left out.
    out = ['# guid16(raw, as at *(entity+0x28))\ttemplate\titem ids']
    for guid in sorted(of('wild') | of('crop'), key=lambda g: names[g]):
        if has(guid, 'Inventory') or has(guid, 'ResourceNodePickupDrops') or has(guid, 'RandomLoot'):
            continue
        inventory, pickup = get(guid, 'DefaultInventory')[:16].hex(), get(guid, PICKUP)
        items = set()
        if inventory != '0' * 32:
            row = [(guid,) + inventory_rows[inventory]]
            if pack.missing(row):
                sys.exit('missing chunks: ' + ' '.join(str(n) for n in pack.missing(row)))
            items |= set(default_items(pack.read(*inventory_rows[inventory])))
        if pickup is not None:
            items.add(struct.unpack_from('<I', pickup)[0])
        if check(1 <= len(items) <= 3 and 0 not in items, '%s gives %r' % (names[guid], items)):
            out.append('%s\t%s\t%s' % (guid, names[guid], ' '.join('%08X' % item for item in sorted(items))))
    write(out_dir, 'plant_items.tsv', out)
    have['plant_items'] = len(out) - 1

    listed = of('creature')
    check(sum(has(g, 'Inventory') for g in of('corpse')) == 92, 'not 92 corpse containers with Inventory')
    check(not any(has(g, PICKUP) for g in of('corpse')), 'a corpse container is a pickup')
    check(sum(not has(g, 'Inventory') for g in of('wild')) == 247, 'not 247 wild plants without Inventory')
    fish = {g for g in listed if has(g, PICKUP)}
    check(len(fish) == 11 and fish == {g for g in listed if has(g, 'InteractionPause')}, 'the 11 fish changed')
    check({g for g, n in names.items() if re.match(r'^(Base_)?LootContainer_Enemy', n)} <= of('corpse'), 'new corpse container')

    # extra_creatures.tsv
    extra = set()
    sequences = {death(guid) for guid in listed}
    for guid, name in tab_rows(data, 'extra_creatures.tsv', 2):
        if guid in table or guid in extra or names.get(guid) != name:
            check(False, 'extra_creatures.tsv: %s %s' % (guid, name))
            continue
        extra.add(guid)
        check(re.match('Enemy_', name) and not CREATURE_NOT.search(name), '%s: name rule' % name)
        check(all(has(guid, c) for c in ('Actor', 'Health', 'RandomLoot', 'RandomLootContainer')), '%s: components' % name)
        check(not any(has(guid, c) for c in ('AnimalSaved', 'Wildlife', 'LifeTime', 'Inventory', 'InventorySetup',
                                             'DefaultInventory', 'DestroyOnLoot', 'InteractionOfferRuntime',
                                             'InteractionPause', 'CommerceInventory', 'ResourceNodePickupDrops', PICKUP)),
              '%s: forbidden component' % name)
        check(transforms.get(death(guid), 0) > 0 and death(guid) in sequences, '%s: death sequence' % name)
    have['extra'] = len(extra)
    by_rule = {g for g, n in names.items() if CREATURE.match(n) and not CREATURE_NOT.search(n)}
    check(listed <= by_rule, 'a listed creature does not match the name rule')
    check(all(names.get(g) == n for g, n in REVIEWED_OUT.items()), 'a reviewed creature changed')
    open_new = (by_rule - listed - extra) ^ set(REVIEWED_OUT)
    check(not open_new, 'creatures without a decision: %s' % sorted(names.get(g, g) for g in open_new))

    # Pets, baits and loose items
    saved = {g for g in names if has(g, 'AnimalSaved')}
    pickups = {g for g in names if has(g, PICKUP)}
    baits = {g for g in names if has(g, 'FoodBait')}
    pets = saved & (set(table) | extra)
    check(pets <= listed, 'a pet is not a listed creature')
    # Plants and bodies get no lock check, only the rights.
    for guid in sorted((set(table) | extra) - pets):
        check(not has(guid, 'InteractionLock'), '%s has a lock' % names[guid])
    check(baits <= pickups and not any(has(g, 'Inventory') or has(g, 'AreaLootOverride') for g in baits), 'the baits changed')
    check(not baits & (set(table) | extra), 'a bait is in the tables')
    have['animal_saved'], have['pets'], have['pickups'], have['baits'] = len(saved), len(pets), len(pickups), len(baits)
    have['own_inventory'] = sum(has(g, 'Inventory') for g in pickups)
    have['actor_pickups'] = sum(has(g, 'Actor') for g in pickups)
    exclude = collections.Counter(get(g, 'AreaLootOverride') for g in pickups)
    have['exclude1'], have['exclude0'], have['no_override'] = exclude[b'\x01'], exclude[b'\x00'], exclude[None]
    check(set(exclude) <= {b'\x00', b'\x01', None}, 'exclude values %r' % exclude)
    for label, guids in (('pet_templates.txt', sorted(pets, key=lambda g: names[g].lower())),
                         ('bait_templates.txt', sorted(baits, key=lambda g: names[g]))):
        head = [line for line in read_lines(data, label) if line.startswith('#')]
        write(out_dir, label, head + ['%s | %s' % (g, names[g]) for g in guids])

    for name in sorted(set(have) | set(COUNTS)):
        check(have[name] == COUNTS.get(name), 'count %s: %d, expected %s' % (name, have[name], COUNTS.get(name)))
    for label in ('chest_allowlist.tsv', 'chest_components.tsv', 'pet_templates.txt', 'bait_templates.txt', 'plant_items.tsv'):
        same = read_lines(data, label) == read_lines(out_dir, label)
        check(same, '%s differs from the game data' % label)
        print('%s: %s' % (label, 'identical' if same else 'DIFFERENT'))
    print('counts: ' + ', '.join('%s %d' % item for item in sorted(have.items())))
    print('problems: %d' % len(problems))
    sys.exit(1 if problems else 0)


if __name__ == '__main__':
    main()

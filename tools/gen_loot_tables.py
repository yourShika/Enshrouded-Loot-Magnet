#!/usr/bin/env python3
"""Generate src/loot/loot_tables.h from the loot allow-list TSVs.

docs/loot-menu.md sections 2.2-2.4 and 2.6. Inputs (tools/lootdata):
  alc_tables.tsv        AutolootCoop 1.6.0 template tables (MIT, see docs/LICENSE-THIRD-PARTY.md):
                        idx, kind (corpse|creature|plant), guid16 (raw memory order), name, items,
                        crop flag, pick flag
  extra_creatures.tsv   enemies that a game update added, own research: guid16, name. The same checks as
                        for the AutolootCoop creatures apply, and none of them may be in alc_tables.tsv.
  chest_allowlist.tsv   world-container research: guid16, class (chest|chest_trigger), template, loot
  chest_components.tsv  what the chest templates carry; the last column (RandomLootContainer) splits them
                        into fixed (kFlagFixedLoot) and random loot. No flag counts as random.
  name_exceptions.txt   GUIDs whose names match a forbidden-name rule but are known false positives,
                        one per line: <guid16> <reason ...>
  pet_templates.txt     creature GUIDs of tameable, farm and pet animals (AnimalSaved component), one per
                        line: <guid16> | <name>. They get kFlagPet and are never touched.
  bait_templates.txt    loose items that are thrown taming bait (FoodBait component), one per line:
                        <guid16> | <name>. They become kThrownBaits; rows 1 and 2 never extend them.
  plant_items.tsv       every item that a wild plant can give: guid16, name, item ids. They become
                        kPlantItems. A plant that is not in it is left alone while the exclusion list has items.

Only class "chest" rows are emitted from the chest list (chest_trigger is excluded in v1).
The output is sorted by GUID bytes and deduplicated. The script fails (exit 1) when:
  - a GUID appears twice with different kinds or names,
  - an extra creature is in alc_tables.tsv, is listed twice or is also a pet, or there are not exactly 7,
  - a name matches a forbidden-name rule and its GUID is not in name_exceptions.txt,
  - an exception is listed that matches no rule (stale exception),
  - a pet GUID is not a creature of the tables,
  - a bait GUID is in the tables (the pass must not know it either),
  - chest_components.tsv does not list exactly the chests, or the split is not 21 fixed and 87 random,
  - a plant with items is not a wild plant of the tables, has none or more than 3, or there are not exactly 247,
  - the counts differ from the expected ones (95 corpse, 857 creature, 249 wild plant,
    25 crop, 108 chest, 12 bait).

Usage: python -I tools/gen_loot_tables.py [repo root]
"""

import os
import re
import sys

ROOT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..'))
DATA = os.path.join(ROOT, 'tools', 'lootdata')
OUT = os.path.join(ROOT, 'src', 'loot', 'loot_tables.h')

# docs/loot-menu.md 2.6 item 4. Case-insensitive.
RULE_ALL = re.compile(r'player|tombstone|storage|npc|merchant|vendor|trader|altar|crafting|workbench|^base_(?!enemy_)', re.I)
RULE_CHEST = re.compile(r'lock|trigger|cheat|test|deprecated', re.I)
RULE_HARVEST = re.compile(r'_harvest|plant_growth', re.I)

EXPECTED = {'corpse': 95, 'creature': 857, 'plant_wild': 249, 'plant_crop': 25, 'chest': 108}
EXPECTED_EXTRA_CREATURES = 7
EXPECTED_BAITS = 12
EXPECTED_FIXED_CHESTS = 21
EXPECTED_PLANT_ITEMS = 247
EXPECTED_RANDOM_CHESTS = 87

KIND_CODE = {'corpse': 1, 'creature': 2, 'plant': 3, 'chest': 4}
FLAG_CROP = 1
FLAG_PICK = 2
FLAG_EXCEPTION = 4
FLAG_PET = 16
FLAG_FIXED_LOOT = 32


def fail(message):
    sys.stderr.write('gen_loot_tables: ERROR: ' + message + '\n')
    sys.exit(1)


def read_lines(path):
    with open(path, 'r', encoding='utf-8') as handle:
        return [line.rstrip('\r\n') for line in handle]


def parse_guid(text, where):
    text = text.strip().lower()
    if not re.fullmatch(r'[0-9a-f]{32}', text):
        fail('bad guid %r at %s' % (text, where))
    return text


def rules_hit(kind, name, crop):
    hits = []
    if RULE_ALL.search(name):
        hits.append('all')
    if kind == 'chest' and RULE_CHEST.search(name):
        hits.append('chest')
    if not (kind == 'plant' and crop) and RULE_HARVEST.search(name):
        hits.append('harvest')
    return hits


def main():
    exceptions = {}
    for number, line in enumerate(read_lines(os.path.join(DATA, 'name_exceptions.txt')), 1):
        stripped = line.strip()
        if not stripped or stripped.startswith('#'):
            continue
        parts = stripped.split(None, 1)
        if len(parts) < 2 or len(parts[1].strip()) < 8:
            fail('name_exceptions.txt line %d: a GUID needs a reason' % number)
        guid = parse_guid(parts[0], 'name_exceptions.txt line %d' % number)
        if guid in exceptions:
            fail('name_exceptions.txt line %d: duplicate GUID %s' % (number, guid))
        exceptions[guid] = parts[1].strip()

    entries = {}  # guid -> (kind, name, flags)

    def add(guid, kind, name, flags, where):
        if guid in entries:
            old = entries[guid]
            if old[0] != kind or old[1] != name:
                fail('GUID %s listed as %s/%s and %s/%s (%s)' % (guid, old[0], old[1], kind, name, where))
            entries[guid] = (kind, name, old[2] | flags)
            return
        entries[guid] = (kind, name, flags)

    alc = read_lines(os.path.join(DATA, 'alc_tables.tsv'))
    if not alc or not alc[0].startswith('idx\tkind\tguid16'):
        fail('alc_tables.tsv: unexpected header')
    for number, line in enumerate(alc[1:], 2):
        if not line.strip():
            continue
        cols = line.split('\t')
        if len(cols) < 7:
            fail('alc_tables.tsv line %d: expected 7 columns' % number)
        kind = cols[1].strip()
        if kind not in ('corpse', 'creature', 'plant'):
            fail('alc_tables.tsv line %d: unknown kind %r' % (number, kind))
        guid = parse_guid(cols[2], 'alc_tables.tsv line %d' % number)
        name = cols[3].strip()
        flags = 0
        if kind == 'plant':
            if cols[5].strip() not in ('0', '1') or cols[6].strip() not in ('0', '1'):
                fail('alc_tables.tsv line %d: plant without crop/pick flags' % number)
            if cols[5].strip() == '1':
                flags |= FLAG_CROP
            if cols[6].strip() == '1':
                flags |= FLAG_PICK
        add(guid, kind, name, flags, 'alc_tables.tsv line %d' % number)

    extra = set()
    for number, line in enumerate(read_lines(os.path.join(DATA, 'extra_creatures.tsv')), 1):
        if not line.strip() or line.startswith('#'):
            continue
        cols = line.split('\t')
        where = 'extra_creatures.tsv line %d' % number
        if len(cols) != 2 or not re.fullmatch(r'Enemy_[A-Za-z0-9_]+', cols[1]):
            fail('%s: expected a GUID and an Enemy_ template name' % where)
        guid = parse_guid(cols[0], where)
        if guid in entries:
            fail('%s: %s is already in the tables' % (where, guid))
        extra.add(guid)
        add(guid, 'creature', cols[1], 0, where)
    if len(extra) != EXPECTED_EXTRA_CREATURES:
        fail('%d extra creatures, expected %d' % (len(extra), EXPECTED_EXTRA_CREATURES))

    for number, line in enumerate(read_lines(os.path.join(DATA, 'chest_allowlist.tsv')), 1):
        if not line.strip() or line.startswith('#'):
            continue
        cols = line.split('\t')
        if len(cols) < 3:
            fail('chest_allowlist.tsv line %d: expected 4 columns' % number)
        if cols[1].strip() != 'chest':
            continue  # chest_trigger: excluded in v1 (docs/loot-menu.md 2.4)
        add(parse_guid(cols[0], 'chest_allowlist.tsv line %d' % number), 'chest', cols[2].strip(), 0,
            'chest_allowlist.tsv line %d' % number)

    used_exceptions = set()
    for guid, (kind, name, flags) in sorted(entries.items()):
        hits = rules_hit(kind, name, (flags & FLAG_CROP) != 0)
        if not hits:
            if guid in exceptions:
                fail('stale exception %s (%s): its name matches no rule' % (guid, name))
            continue
        if guid not in exceptions:
            fail('forbidden name %r (%s, rules %s) - add it to name_exceptions.txt only if it is a false positive'
                 % (name, kind, ','.join(hits)))
        used_exceptions.add(guid)
        entries[guid] = (kind, name, flags | FLAG_EXCEPTION)
        print('gen_loot_tables: exception %s %s %s (rules %s): %s' % (guid, kind, name, ','.join(hits), exceptions[guid]))
    unknown = set(exceptions) - set(entries)
    if unknown:
        fail('exceptions for GUIDs that are in no table: %s' % ', '.join(sorted(unknown)))

    pets = set()
    for number, line in enumerate(read_lines(os.path.join(DATA, 'pet_templates.txt')), 1):
        stripped = line.strip()
        if not stripped or stripped.startswith('#'):
            continue
        guid = parse_guid(stripped.split('|', 1)[0], 'pet_templates.txt line %d' % number)
        if guid in pets:
            fail('pet_templates.txt line %d: duplicate GUID %s' % (number, guid))
        if guid not in entries or entries[guid][0] != 'creature':
            fail('pet_templates.txt line %d: %s is not a creature of the tables' % (number, guid))
        if guid in extra:
            fail('pet_templates.txt line %d: %s is an extra creature' % (number, guid))
        pets.add(guid)
        kind, name, flags = entries[guid]
        entries[guid] = (kind, name, flags | FLAG_PET)

    listed = set()
    fixed = 0
    for number, line in enumerate(read_lines(os.path.join(DATA, 'chest_components.tsv')), 1):
        if not line.strip() or line.startswith('#'):
            continue
        cols = line.split('\t')
        if len(cols) != 6 or cols[5] not in ('0', '1'):
            fail('chest_components.tsv line %d: expected 6 columns, the last 0 or 1' % number)
        guid = parse_guid(cols[0], 'chest_components.tsv line %d' % number)
        if guid in listed or guid not in entries or entries[guid][:2] != ('chest', cols[1]):
            fail('chest_components.tsv line %d: %s %s is listed twice or is not that chest' % (number, guid, cols[1]))
        listed.add(guid)
        if cols[5] == '0':
            fixed += 1
            kind, name, flags = entries[guid]
            entries[guid] = (kind, name, flags | FLAG_FIXED_LOOT)
    if (fixed, len(listed) - fixed) != (EXPECTED_FIXED_CHESTS, EXPECTED_RANDOM_CHESTS):
        fail('%d fixed and %d random chests, expected %d and %d'
             % (fixed, len(listed) - fixed, EXPECTED_FIXED_CHESTS, EXPECTED_RANDOM_CHESTS))

    baits = {}
    for number, line in enumerate(read_lines(os.path.join(DATA, 'bait_templates.txt')), 1):
        stripped = line.strip()
        if not stripped or stripped.startswith('#'):
            continue
        parts = [part.strip() for part in stripped.split('|', 1)]
        guid = parse_guid(parts[0], 'bait_templates.txt line %d' % number)
        if len(parts) != 2 or not re.fullmatch(r'[A-Za-z0-9_]+', parts[1]):
            fail('bait_templates.txt line %d: a GUID needs a template name' % number)
        if guid in baits:
            fail('bait_templates.txt line %d: duplicate GUID %s' % (number, guid))
        if guid in entries:
            fail('bait_templates.txt line %d: %s is in the tables' % (number, guid))
        baits[guid] = parts[1]
    if len(baits) != EXPECTED_BAITS:
        fail('%d baits, expected %d' % (len(baits), EXPECTED_BAITS))

    counts = {'corpse': 0, 'creature': 0, 'plant_wild': 0, 'plant_crop': 0, 'chest': 0}
    pick = 0
    for kind, name, flags in entries.values():
        if kind == 'plant':
            counts['plant_crop' if flags & FLAG_CROP else 'plant_wild'] += 1
            if not (flags & FLAG_CROP) and flags & FLAG_PICK:
                pick += 1
        else:
            counts[kind] += 1
    if counts != EXPECTED:
        fail('counts %r differ from the expected %r' % (counts, EXPECTED))

    plant_items = {}
    for number, line in enumerate(read_lines(os.path.join(DATA, 'plant_items.tsv')), 1):
        if not line.strip() or line.startswith('#'):
            continue
        cols = line.split('\t')
        where = 'plant_items.tsv line %d' % number
        if len(cols) != 3 or not re.fullmatch(r'[0-9A-F]{8}( [0-9A-F]{8}){0,2}', cols[2]):
            fail('%s: expected a GUID, a name and 1 to 3 item ids' % where)
        guid = parse_guid(cols[0], where)
        if guid in plant_items or entries.get(guid, ('', '', 0))[:2] != ('plant', cols[1]) or entries[guid][2] & FLAG_CROP:
            fail('%s: %s is listed twice or is not that wild plant' % (where, guid))
        plant_items[guid] = cols[2].split()
    if len(plant_items) != EXPECTED_PLANT_ITEMS:
        fail('%d plants with items, expected %d' % (len(plant_items), EXPECTED_PLANT_ITEMS))

    ordered = sorted(entries.items(), key=lambda item: bytes.fromhex(item[0]))
    out = []
    out.append('#pragma once')
    out.append('// GENERATED by tools/gen_loot_tables.py from tools/lootdata/*.tsv - do not edit.')
    out.append('// Corpse, creature and plant GUIDs: AutolootCoop 1.6.0 tables (MIT, TakeyaSaito; based on')
    out.append('// Auto Loot Plus by cw, MIT). Chest GUIDs and extra_creatures.tsv: own research. See docs/LICENSE-THIRD-PARTY.md.')
    out.append('// docs/loot-menu.md 2.2-2.4, 2.6. Sorted by the 16 GUID bytes (memcmp order).')
    out.append('#include <cstddef>')
    out.append('#include <cstdint>')
    out.append('')
    out.append('namespace LootTables')
    out.append('{')
    out.append('    enum TemplateKind : std::uint8_t { kKindNone = 0, kKindCorpse = 1, kKindCreature = 2, kKindPlant = 3, kKindChest = 4 };')
    out.append('    // kFlagFixedLoot: chest without RandomLootContainer. A chest without the flag needs a proven roll.')
    out.append('    // kFlagPet: tameable/farm/pet animal (AnimalSaved), never touched.')
    out.append('    enum TemplateFlags : std::uint8_t { kFlagCrop = 1, kFlagPick = 2, kFlagNameException = 4, kFlagPet = 16, kFlagFixedLoot = 32 };')
    out.append('')
    out.append('    struct TemplateEntry')
    out.append('    {')
    out.append('        std::uint8_t guid[16]; // raw memory order, as at *(entity + 0x28)')
    out.append('        std::uint8_t kind;     // TemplateKind')
    out.append('        std::uint8_t flags;    // TemplateFlags')
    out.append('        const char* name;')
    out.append('    };')
    out.append('')
    out.append('    constexpr std::size_t kCorpseCount = %d;' % counts['corpse'])
    out.append('    constexpr std::size_t kCreatureCount = %d;' % counts['creature'])
    out.append('    constexpr std::size_t kWildPlantCount = %d;' % counts['plant_wild'])
    out.append('    constexpr std::size_t kWildPickPlantCount = %d;' % pick)
    out.append('    constexpr std::size_t kCropCount = %d;' % counts['plant_crop'])
    out.append('    constexpr std::size_t kChestCount = %d;' % counts['chest'])
    out.append('    constexpr std::size_t kNameExceptionCount = %d;' % len(used_exceptions))
    out.append('    constexpr std::size_t kFixedChestCount = %d;' % fixed)
    out.append('    constexpr std::size_t kPetCount = %d;' % len(pets))
    out.append('    constexpr std::size_t kTemplateCount = %d;' % len(ordered))
    out.append('    constexpr std::size_t kThrownBaitCount = %d;' % len(baits))
    out.append('    constexpr std::size_t kPlantItemsCount = %d;' % len(plant_items))
    out.append('')
    out.append('    // Thrown taming bait (tools/lootdata/bait_templates.txt): loose items rows 1 and 2 never extend.')
    out.append('    inline constexpr std::uint8_t kThrownBaits[kThrownBaitCount][16] = {')
    for guid, name in sorted(baits.items(), key=lambda item: bytes.fromhex(item[0])):
        out.append('        { %s }, // %s' % (', '.join('0x%02X' % b for b in bytes.fromhex(guid)), name))
    out.append('    };')
    out.append('')
    out.append('    inline constexpr TemplateEntry kTemplates[kTemplateCount] = {')
    for guid, (kind, name, flags) in ordered:
        raw = bytes.fromhex(guid)
        if '"' in name or '\\' in name or any(ord(c) < 32 or ord(c) > 126 for c in name):
            fail('name %r needs escaping' % name)
        out.append('        { { %s }, %d, %d, "%s" },' % (', '.join('0x%02X' % b for b in raw), KIND_CODE[kind], flags, name))
    out.append('    };')
    out.append('')
    out.append('    // Every item that a wild plant can give, 0 = none. Sorted by the index in kTemplates.')
    out.append('    struct PlantItems')
    out.append('    {')
    out.append('        std::uint16_t tmpl;')
    out.append('        std::uint32_t items[3];')
    out.append('    };')
    out.append('    inline constexpr PlantItems kPlantItems[kPlantItemsCount] = {')
    for index, (guid, _) in enumerate(ordered):
        if guid in plant_items:
            items = plant_items[guid] + ['00000000'] * (3 - len(plant_items[guid]))
            out.append('        { %d, { %s } },' % (index, ', '.join('0x' + item for item in items)))
    out.append('    };')
    out.append('}')
    out.append('')
    text = '\n'.join(out)
    with open(OUT, 'w', encoding='ascii', newline='\n') as handle:
        handle.write(text)
    print('gen_loot_tables: wrote %s (%d templates: corpse %d, creature %d, wild plant %d (pick %d), crop %d, chest %d, exceptions %d, '
          'fixed chests %d, pets %d, baits %d)'
          % (os.path.relpath(OUT, ROOT), len(ordered), counts['corpse'], counts['creature'], counts['plant_wild'], pick,
             counts['plant_crop'], counts['chest'], len(used_exceptions), fixed, len(pets), len(baits)))


if __name__ == '__main__':
    main()

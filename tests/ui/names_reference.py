"""Turns names.pkl of the data analysis into a text file for catalog_test.cpp. The pickle is made by
analysis/loot/names4.py with an independent reader of the game files. Not part of the build.

Usage: python names_reference.py <names.pkl> <output file>
One line per item: id, stack, German, English, internal name, separated by tabs (UTF-8).
"""
import pickle
import re
import struct
import sys

ENGLISH, GERMAN = 1, 3


def fnv(data):
    value = 0x811C9DC5
    for byte in data:
        value = ((value ^ byte) * 0x01000193) & 0xFFFFFFFF
    return value


def clean(text):
    """The game's markup goes, the text stays on one line."""
    return re.sub(r'[\x00-\x1f]', ' ', re.sub(r'<[^>]*>', '', text or '')).strip(' ')


with open(sys.argv[1], 'rb') as handle:
    items, texts = pickle.load(handle)
with open(sys.argv[2], 'w', encoding='utf-8', newline='\n') as out:
    for item_id, (_, stack, name, key, _) in sorted(items.items()):
        tag = fnv(bytes.fromhex(name))
        out.write('%08X\t%d\t%s\t%s\t%s\n' % (item_id, stack, clean(texts[GERMAN].get(tag)), clean(texts[ENGLISH].get(tag)), clean(key)))
print(len(items), 'reference items')

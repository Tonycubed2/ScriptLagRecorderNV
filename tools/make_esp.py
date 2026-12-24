# Writes ScriptLagRecorder.esp (Fallout New Vegas): one Aid item, "Lag Recorder" (ALCH 0x800), that opens the window
# when used; the plugin stops the game from using it up. Its one effect is Restore Health with
# magnitude 0 and duration 0 (the game's Aid items all have at least one effect): it does nothing.
# Record layout as in FalloutNV.esm's own Aid items (Stimpak 0x15169).
import struct, sys

def sub(tag, data):
    return tag.encode() + struct.pack('<H', len(data)) + data

def z(text):
    return text.encode('cp1252') + b'\0'

def record(tag, flags, formid, body):
    # type, size, flags, form id, version control (4), form version 15, unknown
    return tag.encode() + struct.pack('<IIIIHH', len(body), flags, formid, 0, 15, 0) + body

def group(label, records):
    body = b''.join(records)
    return b'GRUP' + struct.pack('<I', 24 + len(body)) + label.encode() + struct.pack('<iI', 0, 0) + struct.pack('<HH', 0, 0) + body

RESTORE_HEALTH = 0x0000014E  # FalloutNV.esm MGEF used by the Stimpak
item = b''.join([
    sub('EDID', z('SLR_LagRecorder')),
    sub('OBND', struct.pack('<6h', -4, -1, -9, 4, 1, 9)),
    sub('FULL', z('Lag Recorder')),
    sub('MODL', z('Clutter\\Health\\Stimpak01.NIF')),
    sub('ICON', z('Interface\\Icons\\PipboyImages\\Items\\items_stimpack.dds')),
    sub('MICO', z('Interface\\Icons\\PipboyImages_small\\Items_small\\glow_items_stimpack.dds')),
    sub('ETYP', struct.pack('<i', 0x0B)),                      # as the Stimpak
    sub('DATA', struct.pack('<f', 0.0)),                       # weight 0
    sub('ENIT', struct.pack('<IB3sIfI', 0, 0x01, b'\0\0\0', 0, 0.0, 0)),  # value 0, no auto-calc, no withdrawal, no addiction, no sound
    sub('EFID', struct.pack('<I', RESTORE_HEALTH)),
    sub('EFIT', struct.pack('<IIIIi', 0, 0, 0, 0, 0x10)),      # magnitude 0, area 0, duration 0, self, health
])
items = [record('ALCH', 0, 0x01000800, item)]

header = b''.join([
    sub('HEDR', struct.pack('<fII', 1.34, len(items), 0x801)),
    sub('CNAM', z('tonycubed2')),
    sub('SNAM', z('Script and DLL Lag Recorder: the Lag Recorder item (Aid) opens its window.')),
    sub('MAST', z('FalloutNV.esm')),
    sub('DATA', struct.pack('<Q', 0)),
])
out = record('TES4', 0, 0, header) + group('ALCH', items)
open(sys.argv[1], 'wb').write(out)
print(len(out), 'bytes')

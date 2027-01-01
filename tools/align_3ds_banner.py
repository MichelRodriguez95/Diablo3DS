#!/usr/bin/env python3
"""Move the sound of a HOME Menu banner to a 32-byte boundary. bannertool only aligns it to 16."""
import struct
import sys

path = sys.argv[1]
with open(path, 'rb') as file:
    data = file.read()
sound = struct.unpack_from('<I', data, 0x84)[0]
if data[:4] != b'CBMD' or data[sound:sound + 4] != b'CWAV':
    sys.exit(f'{path}: not a banner with sound')
padding = -sound % 32
if padding:
    data = bytearray(data[:sound] + bytes(padding) + data[sound:])
    struct.pack_into('<I', data, 0x84, sound + padding)
    with open(path, 'wb') as file:
        file.write(data)

#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Kerem Kilic (Ellic Studio)
# Portions Copyright (C) 2026 Charles Vestal (LZMA, every SRAM load image)
# From Melodee (github.com/keremimo/melodee, tools/boot_audio.py), under MPL-2.0 here with permission; fm1-base's
# sections (.ram_text, .data: device/main_fm1.c fm1_cstart) and names, the rest as Melodee has it.
"""Pack the SRAM load images for boot and verify their decoder's XIP closure."""
import binascii
import lzma
import os
import re
import struct
import subprocess

UPKR_MAGIC = 0x32504B55  # UKP2: device/boot_upkr.h BOOT_UPKR_MAGIC
MAGIC = 0x31414D4C  # LMA1: device/boot_lzma.h BOOT_LZMA_MAGIC
# Raw LZMA1, as boot_lzma.h decodes it: lc 1, lp 1, pb 1 (instructions are
# halfword aligned), with the end marker. The dictionary is the whole image.
FILTERS = [{'id': lzma.FILTER_LZMA1, 'preset': 9 | lzma.PRESET_EXTREME,
            'lc': 1, 'lp': 1, 'pb': 1, 'dict_size': 1 << 20}]
# The sections fm1_cstart unpacks, in their load order from _rt_load (device/app.ld, device/main_fm1.c)
SECTIONS = ('ramtext.bin', 'data.bin')


def pack_upkr(raw):
    """UPKR 0.2.3 byte stream with even/odd literal contexts. No call filter."""
    exe = os.environ.get('UPKR', 'upkr')
    try:
        data = subprocess.run([exe, '-9', '-p', '2', '-', '-'], input=raw,
                              stdout=subprocess.PIPE, check=True).stdout
        decoded = subprocess.run([exe, '-d', '-p', '2', '-', '-'], input=data,
                                 stdout=subprocess.PIPE, check=True).stdout
    except (OSError, subprocess.CalledProcessError) as e:
        raise SystemExit(f'boot_pack: UPKR failed ({e}). Install upkr 0.2.3 or set UPKR to its path.') from e
    if decoded != raw:
        raise ValueError('UPKR boot image compression round trip failed')
    return data


def pack(raw, upkr=False):
    """[magic, packed bytes, raw bytes, CRC16 or 0], stream, padding to a word"""
    if upkr:
        data = pack_upkr(raw)
        header = struct.pack('<4I', UPKR_MAGIC, len(data), len(raw), binascii.crc_hqx(raw, 0))
        return header + data + bytes(-len(data) % 4)
    data = lzma.compress(raw, format=lzma.FORMAT_RAW, filters=FILTERS)
    if lzma.decompress(data, format=lzma.FORMAT_RAW, filters=FILTERS) != raw:
        raise ValueError('boot image compression round trip failed')
    return struct.pack('<4I', MAGIC, len(data), len(raw), 0) + data + b'\0' * (-len(data) % 4)


def pack_images(blobs, upkr=False):
    """every section's load image, one after another (an empty section still has its record)"""
    return b''.join(pack(blob, upkr) for blob in blobs)


def unpack_images(image, count, upkr=False):
    """the packager's records read back (the tests): [(raw size, stream)]"""
    out, at = [], 0
    for _ in range(count):
        magic, n, size, check = struct.unpack_from('<4I', image, at)
        if magic != (UPKR_MAGIC if upkr else MAGIC) or check > (0xffff if upkr else 0):
            raise ValueError(f'no load image record at {at}')
        out.append((size, image[at + 16:at + 16 + n]))
        at += 16 + n + (-n % 4)
    return out


def check_decoder(syms, dis, xip_start, xip_end, upkr=False):
    decoder = 'boot_upkr' if upkr else 'boot_lzma'
    addresses = {}
    for line in syms.splitlines():
        fields = line.split()
        if len(fields) >= 3 and re.fullmatch('[0-9a-f]+', fields[0]):
            addresses[fields[-1]] = int(fields[0], 16)
    functions = {}
    current = None
    for line in dis.splitlines():
        label = re.fullmatch(r'([\w.]+):', line)
        if label:
            current = label[1]
            functions[current] = []
        elif current:
            functions[current].append(line)
    errors, seen, pending = [], set(), [decoder]
    while pending:
        name = pending.pop()
        if name in seen:
            continue
        seen.add(name)
        if name not in functions or not xip_start <= addresses.get(name, 0) < xip_end:
            errors.append(f'boot decoder dependency {name} must execute from XIP')
            continue
        for line in functions[name]:
            call = re.search(r'\bcall\b', line)
            target = re.search(r'(?:\bcall|\bgoto) -?\d+ <([\w.]+)(?:\+[^ :]+)? :', line)
            if call and not target:
                errors.append(f'boot decoder {name} has an unresolved indirect call: {line.strip()}')
            if target and target[1] != name:
                pending.append(target[1])
    # Constant tables must also be available before executable SRAM is copied.
    for name, address in addresses.items():
        if name.startswith(decoder + '.') and not xip_start <= address < xip_end:
            errors.append(f'boot decoder table {name} must be in XIP')
    return errors

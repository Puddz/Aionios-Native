# SPDX-License-Identifier: GPL-3.0-or-later
"""Per-game configuration of Xenoblade Chronicles 3 - Nintendo Switch 2 Edition (Program 1, 040074F013262001, 3.0.0).

Measured from the retail 3.0.0 ExeFS (NUP v1, display version 3.0.0, title version v786432):
  * sdk, subsdk0..3 and rtld are byte-identical to the XC2 Switch 2 Edition 3.0.1 modules (same NSO build ids), so
    their lifts, sites and runtime glue carry over unchanged. Only `main` is new.
  * main is 14.27 MB of NSO0 (flags 0x3f, LZ4), text 0x1494790, rodata 0x57e9ac, data 0xf49b8.
    .eh_frame_hdr is intact with 85,634 FDEs, but .dynsym is stripped to 540 entries (27 sized FUNC): unlike XC2,
    function discovery here rests on the FDEs, and naming game functions needs analysis.
  * main.npdm: "Application", main thread stack 0x100000, priority 44, core 0, SystemResourceSize 0x6000000 (96 MiB),
    so the SDK takes the VAMM address-region path (XC2 takes the heap path with 0).
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
from nxrecomp.config import GameConfig, ModuleSpec          # noqa: E402


class Config(GameConfig):
    name = 'xc3ns2'
    title_id = '040074F013262001'
    version = 'NS2 Edition 3.0.0 (v786432)'
    build_id = 'D93B70BCB9347C11C815F29B6F18BDA0C4ACBEF1'      # main
    build_ids = {
        'main': 'D93B70BCB9347C11C815F29B6F18BDA0C4ACBEF1',
        # identical to xc2ns2 3.0.1:
        'sdk': '41D4DE4A3B78214AD20C896960DF0E5EA0ED595F',
        'subsdk0': '593524E167FECD3C7A42A184C9DA3963B207F7C4',
        'subsdk1': 'E07DB55579B1943E3CD867967ED9A05A309BF2CD',
        'subsdk2': '9A28F421C8E4E9FDA325FDCD963C93F9AA05E12B',
        'subsdk3': '07E685D1C23A77A389FD205288AE904C34E059A0',
        'rtld': 'D7A368B573CE3DEF3C8EF1ADEBE16D91DC45608F',
    }
    # Same loader layout as xc2ns2, so the shared modules lift to the same addresses.
    modules = [
        ModuleSpec('main', 0x7100000000, 'main'),
        ModuleSpec('sdk', 0x7500000000, 'sdk'),
        ModuleSpec('subsdk0', 0x7600000000, 'subsdk0'),
        ModuleSpec('rtld', 0x7700000000, 'rtld'),
        ModuleSpec('subsdk1', 0x7640000000, 'subsdk1'),
        ModuleSpec('subsdk2', 0x7680000000, 'subsdk2'),
        ModuleSpec('subsdk3', 0x76C0000000, 'subsdk3'),
    ]
    overrides = {}
    extra_entries = {'rtld': [0x0, 0x1470]}
    patches = None

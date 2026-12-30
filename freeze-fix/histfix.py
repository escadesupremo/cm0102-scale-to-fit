"""
histfix - stop CM 01/02 freezing when a season's player stats are archived (27 Aug etc.)

Why it freezes
  At season end the game runs PLAYER_STATS::archive (0x7C1350): for every player of every club
  in the nation group whose season just closed it appends his season lines to
  "player stats history.tmp" through FILE_LLIST::add_node / get_nodes. Those reopen the file
  for every single record (fopen "r+b"/"rb" ... fclose). Windows Defender makes each reopen of
  a just-written file wait ~13 ms, so thousands of records = minutes of "Processing".

What the patch does
  * The one call to the archive loop (0x5D5E74) goes through a wrapper that switches a
    "keep open" flag on for the duration of the loop and closes the file once afterwards.
  * The fopen/fclose calls inside FILE_LLIST (0x58E2A0-0x58F460) go through two hooks. While
    the flag is on, an "r+b"/"rb" open of the same file returns the already-open handle
    rewound to the start (as a fresh open would be), an "ab" open returns it positioned at
    the end (add_node seeks to the end before writing anyway), and fclose only flushes it. Any other
    mode or file first closes the kept-open handle. With the flag off both hooks jump
    straight to the original CRT functions, so the game behaves exactly as before.
  * Where the hook code and its variables go depends on the exe (the code itself is the same):
      patcher  = 3.9.68 patched with the CM0102 Patcher: code and data in unused space at the
                 end of the .nick section the Patcher adds (0xFE0000).
      vanilla  = 3.9.68 as released (the free download; no .nick): code in the free space at
                 the end of .text (0x966680, a gap no CM0102 Patcher option writes to), data in
                 the unused zero-filled tail of .data (0xDE4800, needs no file bytes). The PE
                 header's VirtualSize of .text and .data grows to the page end, the same values
                 the CM0102 Patcher sets, so Windows maps the code. On removal those two go back
                 only while nothing else has code in that free space (e.g. the Patcher ran later).
  Everything else in these exes is byte for byte the same at the places the patch touches.
  Same bytes are written in the same order; only the thousands of reopen/close calls go.

The installer (package/scale.ps1) applies the same bytes from package/freeze-fix.json, which
this script writes:

  python histfix.py json   OUT.json  the patch table for the installer
  python histfix.py status [EXE]
  python histfix.py apply  [EXE]     (only if every place holds the expected bytes; backs it up
                                     to EXE.histfix-backup)
  python histfix.py revert [EXE]

Needs the keystone assembler:  python -m pip install keystone-engine
"""
import hashlib
import json
import os
import shutil
import struct
import sys

DEFAULT_EXE = r"C:\Program Files (x86)\Championship Manager 01-02\cm0102.exe"

# game / CRT addresses: the same in 3.9.68 as released and after the CM0102 Patcher
FOPEN, FCLOSE, FSEEK = 0x945B00, 0x945A09, 0x946A22
ARCHIVE_LOOP, ARCHIVE_CALL = 0x7C1350, 0x5D5E74
FOPEN_SITES = [0x58E377, 0x58E4CC, 0x58E5C7, 0x58EA09, 0x58EB80, 0x58ECBF, 0x58F224]
FCLOSE_SITES = [0x58E96F, 0x58E98C, 0x58EADB, 0x58EC79, 0x58F0FB, 0x58F375, 0x58F41A]

MARKER_TEXT = b"CM0102 HISTFIX v2\0"
DATA_NAMES = ("FLAG", "CACHE_FP", "SAVED_RET", "HITS", "WINDOWS", "REAL_OPENS", "ORIGIN")  # dwords
CACHE_NAME_OFF = 0x20             # 260 bytes after the dwords; data needs 0x124 bytes, all zero at start


class Variant:
    """Where one kind of exe gets the code (file-backed, executable) and the data (writable)."""
    def __init__(self, key, name, data, block, block_end, marker, rplusb, code, header=(), keep_if_used=None):
        self.key, self.name = key, name
        self.data, self.block, self.block_end = data, block, block_end
        self.marker, self.rplusb, self.code = marker, rplusb, code
        self.header = header              # [(va, old dword, new dword, what)]
        self.keep_if_used = keep_if_used  # (lo, hi): header entries are reverted only if all zero
        self.addr = {n: data + 4 * i for i, n in enumerate(DATA_NAMES)}
        self.addr["CACHE_NAME"] = data + CACHE_NAME_OFF


VARIANTS = [
    # .nick is RWX, 0xDE7000-0xFE7000, unused past 0xDE818F; one 1 KB block holds data and code
    Variant("patcher", "3.9.68 patched with the CM0102 Patcher",
            data=0xFE0000, block=0xFE0000, block_end=0xFE0400,
            marker=0xFE0180, rplusb=0xFE0130, code=0xFE0200),
    # .text free space 0x9660E5-0x967000; CM0102 Patcher options use 0x9660E8-0x96648B,
    # 0x966A00-0x966B02 and 0x966F00-0x967000, so the block sits in the gap between
    Variant("vanilla", "3.9.68 as released",
            data=0xDE4800, block=0x966680, block_end=0x966880,
            marker=0x966680, rplusb=0x9666A0, code=0x9666C0,
            header=[(0x4001F8, 0x5650E5, 0x566000, ".text VirtualSize in the PE header"),
                    (0x400248, 0x45D63C, 0x45E000, ".data VirtualSize in the PE header")],
            keep_if_used=(0x9660E5, 0x967000)),
]

BLOCKS = [  # (name, asm) - each routine assembled at its own 16-byte aligned address, in this order
    ("close_cache", """
    mov eax, dword ptr [{CACHE_FP:#x}]
    test eax, eax
    jz cc_done
    mov dword ptr [{CACHE_FP:#x}], 0
    push eax
    call {FCLOSE:#x}
    add esp, 4
cc_done:
    ret
"""),
    ("hook_fopen", """
    cmp dword ptr [{FLAG:#x}], 0
    je fo_orig
    mov eax, dword ptr [esp+8]
    mov eax, dword ptr [eax]
    and eax, 0x00ffffff
    xor edx, edx
    cmp eax, 0x00622b72
    je fo_cacheable
    cmp eax, 0x00006272
    je fo_cacheable
    mov edx, 2
    cmp eax, 0x00006261
    je fo_cacheable
    call {close_cache:#x}
fo_orig:
    jmp {FOPEN:#x}
fo_cacheable:
    mov dword ptr [{ORIGIN:#x}], edx
    mov eax, dword ptr [{CACHE_FP:#x}]
    test eax, eax
    jz fo_open
    push esi
    push edi
    mov esi, dword ptr [esp+12]
    mov edi, {CACHE_NAME:#x}
fo_cmp:
    mov al, byte ptr [esi]
    cmp al, byte ptr [edi]
    jne fo_diff
    inc esi
    inc edi
    test al, al
    jnz fo_cmp
    pop edi
    pop esi
    inc dword ptr [{HITS:#x}]
fo_position:
    push dword ptr [{ORIGIN:#x}]
    push 0
    push dword ptr [{CACHE_FP:#x}]
    call {FSEEK:#x}
    add esp, 12
    mov eax, dword ptr [{CACHE_FP:#x}]
    ret
fo_diff:
    pop edi
    pop esi
    call {close_cache:#x}
fo_open:
    push {RPLUSB:#x}
    push dword ptr [esp+8]
    call {FOPEN:#x}
    add esp, 8
    test eax, eax
    jz fo_orig
    mov dword ptr [{CACHE_FP:#x}], eax
    inc dword ptr [{REAL_OPENS:#x}]
    push esi
    push edi
    mov esi, dword ptr [esp+12]
    mov edi, {CACHE_NAME:#x}
    mov ecx, 259
fo_cpy:
    mov dl, byte ptr [esi]
    mov byte ptr [edi], dl
    test dl, dl
    jz fo_cpydone
    inc esi
    inc edi
    dec ecx
    jnz fo_cpy
    mov byte ptr [edi], 0
fo_cpydone:
    pop edi
    pop esi
    jmp fo_position
"""),
    ("hook_fclose", """
    cmp dword ptr [{FLAG:#x}], 0
    je fc_orig
    mov eax, dword ptr [esp+4]
    test eax, eax
    jz fc_orig
    cmp eax, dword ptr [{CACHE_FP:#x}]
    jne fc_orig
    push 1
    push 0
    push eax
    call {FSEEK:#x}
    add esp, 12
    xor eax, eax
    ret
fc_orig:
    jmp {FCLOSE:#x}
"""),
    ("wrap_archive", """
    pop dword ptr [{SAVED_RET:#x}]
    mov dword ptr [{FLAG:#x}], 1
    inc dword ptr [{WINDOWS:#x}]
    call {ARCHIVE_LOOP:#x}
    push eax
    push edx
    mov dword ptr [{FLAG:#x}], 0
    call {close_cache:#x}
    pop edx
    pop eax
    jmp dword ptr [{SAVED_RET:#x}]
"""),
]


def assemble(v):
    """-> (code bytes starting at v.code, {routine name: address})"""
    from keystone import Ks, KS_ARCH_X86, KS_MODE_32
    ks = Ks(KS_ARCH_X86, KS_MODE_32)
    names = dict(v.addr, RPLUSB=v.rplusb, FOPEN=FOPEN, FCLOSE=FCLOSE, FSEEK=FSEEK, ARCHIVE_LOOP=ARCHIVE_LOOP)
    code, labels, addr = bytearray(), {}, v.code
    for name, src in BLOCKS:
        text = src.format(**names) if "{" in src else src
        enc, _ = ks.asm(text, addr)
        labels[name] = names[name] = addr
        code += bytes(enc)
        pad = (-len(code)) % 16
        code += b"\xCC" * pad
        addr = v.code + len(code)
    return bytes(code), labels


# ------------------------------------------------------------------ PE helpers

class PE:
    def __init__(self, data):
        self.d = data
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        nsec = struct.unpack_from("<H", data, pe + 6)[0]
        optsz = struct.unpack_from("<H", data, pe + 20)[0]
        self.base = struct.unpack_from("<I", data, pe + 24 + 28)[0]
        self.headers = struct.unpack_from("<I", data, pe + 24 + 60)[0]   # SizeOfHeaders
        self.secs = []
        for i in range(nsec):
            o = pe + 24 + optsz + 40 * i
            name = data[o:o + 8].rstrip(b"\0")
            vsize, va, rsize, rptr = struct.unpack_from("<4I", data, o + 8)
            self.secs.append((name, self.base + va, vsize, rsize, rptr))

    def off(self, va, n=1):
        if self.base <= va and va + n <= self.base + self.headers:      # the PE header itself
            return va - self.base
        for name, sva, vsize, rsize, rptr in self.secs:
            if sva <= va and va + n <= sva + rsize:
                return rptr + va - sva
        raise ValueError(f"VA {va:#x} not backed by file data")


def call_bytes(site, target):
    return b"\xE8" + struct.pack("<i", target - (site + 5))


def plan(v):
    """[(va, original_bytes, patched_bytes, what, keep_if_used or None)] for variant v"""
    code, labels = assemble(v)
    p = [(ARCHIVE_CALL, call_bytes(ARCHIVE_CALL, ARCHIVE_LOOP), call_bytes(ARCHIVE_CALL, labels["wrap_archive"]),
          "archive loop call -> wrapper", None)]
    for s in FOPEN_SITES:
        p.append((s, call_bytes(s, FOPEN), call_bytes(s, labels["hook_fopen"]), "FILE_LLIST fopen -> hook", None))
    for s in FCLOSE_SITES:
        p.append((s, call_bytes(s, FCLOSE), call_bytes(s, labels["hook_fclose"]), "FILE_LLIST fclose -> hook", None))
    blk = bytearray(v.block_end - v.block)
    for va, b in ((v.rplusb, b"r+b\0"), (v.marker, MARKER_TEXT), (v.code, code)):
        assert v.block <= va and va + len(b) <= v.block_end
        blk[va - v.block:va - v.block + len(b)] = b
    data_end = v.data + CACHE_NAME_OFF + 260
    if v.block <= v.data < v.block_end:       # data inside the block: must stay clear of the rest
        assert data_end <= min(v.rplusb, v.marker, v.code)
    p.append((v.block, bytes(len(blk)), bytes(blk),
              "hook code + data in .nick" if v.key == "patcher" else "hook code in the free end of .text", None))
    for va, old, new, what in v.header:
        p.append((va, struct.pack("<I", old), struct.pack("<I", new), what, v.keep_if_used))
    return p


def variant_state(pe, p):
    """'original', 'patched', 'mixed' or 'foreign' (entries with keep_if_used may be either way)"""
    orig = patched = 0
    for va, old, new, what, keep in p:
        try:
            o = pe.off(va, len(old))
        except ValueError:
            return "foreign"
        cur = pe.d[o:o + len(old)]
        if cur == old:
            orig += keep is None
        elif cur == new:
            patched += keep is None
        else:
            return "foreign"
    return "original" if patched == 0 else "patched" if orig == 0 else "mixed"


def state(pe):
    """-> (state, variant, plan): a patched variant first, then a mixed one, then the first that fits"""
    found = [(variant_state(pe, p), v, p) for v, p in ((v, plan(v)) for v in VARIANTS)]
    for want in ("patched", "mixed", "original"):
        for st, v, p in found:
            if st == want:
                return st, v, p
    return "foreign", None, None


def write_json(path):
    table = {"marker": MARKER_TEXT.rstrip(b"\0").decode(), "variants": []}
    for v in VARIANTS:
        p = plan(v)
        entries = []
        for va, old, new, what, keep in p:
            e = {"va": va, "old": old.hex(), "new": new.hex(), "what": what}
            if keep:
                e["keep_if_used"] = list(keep)
            entries.append(e)
        table["variants"].append({"key": v.key, "name": v.name, "patches": entries})
        print(f"{v.key}: {len(p)} patch places, {sum(len(e[1]) for e in p)} bytes")
    with open(path, "w", newline="\n") as f:
        json.dump(table, f, indent=1)
        f.write("\n")
    return 0


def write(exe, data):
    tmp = exe + ".histfix-tmp"
    open(tmp, "wb").write(data)
    os.replace(tmp, exe)


def main(argv):
    cmd = argv[0] if argv else "status"
    if cmd == "json":
        return write_json(argv[1])
    exe = argv[1] if len(argv) > 1 else DEFAULT_EXE
    data = bytearray(open(exe, "rb").read())
    pe = PE(bytes(data))
    st, v, p = state(pe)
    print(f"{exe}\n  sha256 {hashlib.sha256(data).hexdigest()[:16]}...  state: {st}"
          + (f" ({v.name})" if v else ""))
    if cmd == "status":
        if v:
            code, labels = assemble(v)
            for k in ("hook_fopen", "hook_fclose", "close_cache", "wrap_archive"):
                print(f"  {k:13s} {labels[k]:#x}")
            print(f"  code {len(code)} bytes at {v.code:#x}, data at {v.data:#x}")
        return 0
    if cmd == "apply":
        if st == "patched":
            print("  already patched - nothing to do")
            return 0
        if st != "original":
            print("  refusing: not every place holds the bytes this patch expects")
            return 1
        bak = exe + ".histfix-backup"
        if not os.path.exists(bak):
            shutil.copy2(exe, bak)
            print(f"  backup -> {bak}")
        for va, old, new, what, keep in p:
            o = pe.off(va, len(new))
            data[o:o + len(new)] = new
        write(exe, data)
        print(f"  patched {len(p)} places; state now: {state(PE(bytes(data)))[0]}")
        return 0
    if cmd == "revert":
        if st == "original":
            print("  already original - nothing to do")
            return 0
        if st != "patched":
            print("  refusing: unexpected bytes, restore from the .histfix-backup copy instead")
            return 1
        for va, old, new, what, keep in p:
            if keep is None:
                o = pe.off(va, len(old))
                data[o:o + len(old)] = old
        for va, old, new, what, keep in p:
            if keep is not None:
                lo = pe.off(keep[0], keep[1] - keep[0])
                if any(data[lo:lo + keep[1] - keep[0]]):
                    print(f"  kept {what}: other code uses that free space")
                else:
                    o = pe.off(va, len(old))
                    data[o:o + len(old)] = old
        write(exe, data)
        print(f"  reverted; sha256 {hashlib.sha256(data).hexdigest()[:16]}...")
        return 0
    print(__doc__)
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

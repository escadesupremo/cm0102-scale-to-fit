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
  * Code and data live in unused space at the end of the .nick section (0xFE0000).
  Same bytes are written in the same order; only the thousands of reopen/close calls go.

The installer (package/scale.ps1) applies the same bytes from package/freeze-fix.json, which
this script writes:

  python histfix.py json   OUT.json  the patch table for the installer
  python histfix.py status [EXE]
  python histfix.py apply  [EXE]     (only the exact exe below; backs it up to EXE.histfix-backup)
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
ORIGINAL_SHA256 = "2ab68af2b049583f05ed2280854b0652681c96e37c5e9fa08aaff31230a72101"

# game / CRT addresses (exe 3.9.68 + patcher, sha256 above)
FOPEN, FCLOSE, FSEEK = 0x945B00, 0x945A09, 0x946A22
ARCHIVE_LOOP, ARCHIVE_CALL = 0x7C1350, 0x5D5E74
FOPEN_SITES = [0x58E377, 0x58E4CC, 0x58E5C7, 0x58EA09, 0x58EB80, 0x58ECBF, 0x58F224]
FCLOSE_SITES = [0x58E96F, 0x58E98C, 0x58EADB, 0x58EC79, 0x58F0FB, 0x58F375, 0x58F41A]

# cave layout (.nick is RWX, 0xDE7000-0xFE7000, unused past 0xDE818F)
CAVE = 0xFE0000
FLAG, CACHE_FP, SAVED_RET, HITS, WINDOWS, REAL_OPENS, ORIGIN = (CAVE + 4 * i for i in range(7))
CACHE_NAME = CAVE + 0x20          # 260 bytes
RPLUSB = CAVE + 0x130             # "r+b"
MARKER = CAVE + 0x180
MARKER_TEXT = b"CM0102 HISTFIX v2\0"
CODE = CAVE + 0x200
CAVE_END = CAVE + 0x400

BLOCKS = [  # (name, asm) - each routine assembled at its own 16-byte aligned address, in this order
    ("close_cache", f"""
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


def assemble():
    """-> (code bytes starting at CODE, {routine name: address})"""
    from keystone import Ks, KS_ARCH_X86, KS_MODE_32
    ks = Ks(KS_ARCH_X86, KS_MODE_32)
    names = dict(FLAG=FLAG, CACHE_FP=CACHE_FP, SAVED_RET=SAVED_RET, HITS=HITS, WINDOWS=WINDOWS,
                 REAL_OPENS=REAL_OPENS, CACHE_NAME=CACHE_NAME, RPLUSB=RPLUSB, FOPEN=FOPEN, FCLOSE=FCLOSE,
                 FSEEK=FSEEK, ARCHIVE_LOOP=ARCHIVE_LOOP, ORIGIN=ORIGIN)
    code, labels, addr = bytearray(), {}, CODE
    for name, src in BLOCKS:
        text = src.format(**names) if "{" in src else src
        enc, _ = ks.asm(text, addr)
        labels[name] = names[name] = addr
        code += bytes(enc)
        pad = (-len(code)) % 16
        code += b"\xCC" * pad
        addr = CODE + len(code)
    return bytes(code), labels


# ------------------------------------------------------------------ PE helpers

class PE:
    def __init__(self, data):
        self.d = data
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        nsec = struct.unpack_from("<H", data, pe + 6)[0]
        optsz = struct.unpack_from("<H", data, pe + 20)[0]
        self.base = struct.unpack_from("<I", data, pe + 24 + 28)[0]
        self.secs = []
        for i in range(nsec):
            o = pe + 24 + optsz + 40 * i
            name = data[o:o + 8].rstrip(b"\0")
            vsize, va, rsize, rptr = struct.unpack_from("<4I", data, o + 8)
            self.secs.append((name, self.base + va, vsize, rsize, rptr))

    def off(self, va, n=1):
        for name, sva, vsize, rsize, rptr in self.secs:
            if sva <= va and va + n <= sva + rsize:
                return rptr + va - sva
        raise ValueError(f"VA {va:#x} not backed by file data")


def call_bytes(site, target):
    return b"\xE8" + struct.pack("<i", target - (site + 5))


def plan(code, labels):
    """[(va, original_bytes, patched_bytes, what)]"""
    p = [(ARCHIVE_CALL, call_bytes(ARCHIVE_CALL, ARCHIVE_LOOP), call_bytes(ARCHIVE_CALL, labels["wrap_archive"]),
          "archive loop call -> wrapper")]
    for s in FOPEN_SITES:
        p.append((s, call_bytes(s, FOPEN), call_bytes(s, labels["hook_fopen"]), "FILE_LLIST fopen -> hook"))
    for s in FCLOSE_SITES:
        p.append((s, call_bytes(s, FCLOSE), call_bytes(s, labels["hook_fclose"]), "FILE_LLIST fclose -> hook"))
    cave = bytearray(CAVE_END - CAVE)
    cave[RPLUSB - CAVE:RPLUSB - CAVE + 4] = b"r+b\0"
    cave[MARKER - CAVE:MARKER - CAVE + len(MARKER_TEXT)] = MARKER_TEXT
    cave[CODE - CAVE:CODE - CAVE + len(code)] = code
    assert CODE + len(code) <= CAVE_END
    p.append((CAVE, bytes(CAVE_END - CAVE), bytes(cave), "hook code + data in .nick"))
    return p


def state(pe, p):
    """'original', 'patched' or 'mixed:...'"""
    orig = patched = 0
    bad = []
    for va, old, new, what in p:
        o = pe.off(va, len(old))
        cur = pe.d[o:o + len(old)]
        if cur == old:
            orig += 1
        elif cur == new:
            patched += 1
        else:
            bad.append(f"{va:#x} ({what})")
    if bad:
        return "unknown bytes at " + ", ".join(bad)
    if patched == 0:
        return "original"
    if orig == 0:
        return "patched"
    return f"mixed ({patched} of {len(p)} sites patched)"


def write_json(path):
    code, labels = assemble()
    p = plan(code, labels)
    table = {"marker": MARKER_TEXT.rstrip(b"\0").decode(), "patches": [
        {"va": va, "old": old.hex(), "new": new.hex(), "what": what} for va, old, new, what in p]}
    with open(path, "w", newline="\n") as f:
        json.dump(table, f, indent=1)
        f.write("\n")
    print(f"{path}: {len(p)} patch places, {sum(len(e[1]) for e in p)} bytes")
    return 0


def main(argv):
    cmd = argv[0] if argv else "status"
    if cmd == "json":
        return write_json(argv[1])
    exe = argv[1] if len(argv) > 1 else DEFAULT_EXE
    data = bytearray(open(exe, "rb").read())
    sha = hashlib.sha256(data).hexdigest()
    code, labels = assemble()
    pe = PE(bytes(data))
    p = plan(code, labels)
    st = state(pe, p)
    print(f"{exe}\n  sha256 {sha[:16]}...  state: {st}")
    if cmd == "status":
        for k in ("hook_fopen", "hook_fclose", "close_cache", "wrap_archive"):
            print(f"  {k:13s} {labels[k]:#x}")
        print(f"  code {len(code)} bytes at {CODE:#x}")
        return 0
    if cmd == "apply":
        if st == "patched":
            print("  already patched - nothing to do")
            return 0
        if st != "original" or sha != ORIGINAL_SHA256:
            print("  refusing: this is not the exact exe the patch was built for")
            return 1
        bak = exe + ".histfix-backup"
        if not os.path.exists(bak):
            shutil.copy2(exe, bak)
            print(f"  backup -> {bak}")
        for va, old, new, what in p:
            o = pe.off(va, len(new))
            data[o:o + len(new)] = new
        tmp = exe + ".histfix-tmp"
        open(tmp, "wb").write(data)
        os.replace(tmp, exe)
        print(f"  patched {len(p)} places; state now: {state(PE(bytes(data)), p)}")
        return 0
    if cmd == "revert":
        if st == "original":
            print("  already original - nothing to do")
            return 0
        if st != "patched":
            print("  refusing: unexpected bytes, restore from the .histfix-backup copy instead")
            return 1
        for va, old, new, what in p:
            o = pe.off(va, len(old))
            data[o:o + len(old)] = old
        tmp = exe + ".histfix-tmp"
        open(tmp, "wb").write(data)
        os.replace(tmp, exe)
        sha2 = hashlib.sha256(data).hexdigest()
        print(f"  reverted; sha256 {'matches the original' if sha2 == ORIGINAL_SHA256 else 'DIFFERS: ' + sha2}")
        return 0
    print(__doc__)
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

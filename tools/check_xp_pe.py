#!/usr/bin/env python3
"""Conservative XP PE audit. Run with --help; Python 3.8+, no packages needed."""
import argparse
import struct
import sys
from pathlib import Path

# Direct dependencies allowed in the standalone XP build. New DLLs must be
# reviewed, not silently accepted because they exist on the CI runner.
XP_BUILD_DLLS = {name + '.dll' for name in """
    advapi32 comctl32 comdlg32 gdi32 gdiplus imm32 kernel32 msimg32 ole32
    oleaut32 shell32 shlwapi user32 uxtheme version winmm ws2_32
""".split()}
POST_XP = {
    'user32.dll': {'GetDpiForWindow', 'GetDpiForSystem', 'SetProcessDPIAware',
                   'SetProcessDpiAwarenessContext', 'ChangeWindowMessageFilterEx'},
    'kernel32.dll': {'InitializeCriticalSectionEx', 'GetTickCount64', 'GetFileInformationByHandleEx',
                     'GetFinalPathNameByHandleW', 'GetSystemTimePreciseAsFileTime', 'InitOnceExecuteOnce',
                     'AcquireSRWLockExclusive', 'InitializeConditionVariable', 'GetLocaleInfoEx'},
    'shell32.dll': {'SHGetKnownFolderPath', 'SHCreateItemFromParsingName'},
}

class PEError(Exception):
    pass

class PE:
    def __init__(self, path):
        self.path = path
        self.data = path.read_bytes()
        if self.data[:2] != b'MZ': raise PEError('missing MZ signature')
        pe = self.u32(0x3c)
        if self.data[pe:pe+4] != b'PE\0\0': raise PEError('missing PE signature')
        self.machine = self.u16(pe+4)
        self.is_dll = bool(self.u16(pe+22) & 0x2000)
        nsec, optsize = self.u16(pe+6), self.u16(pe+20)
        opt = pe+24
        magic = self.u16(opt)
        if magic not in (0x10b, 0x20b): raise PEError('unsupported optional header')
        self.bits = 32 if magic == 0x10b else 64
        need = 96 if self.bits == 32 else 112
        if optsize < need: raise PEError('truncated optional header')
        self.imagebase = self.u32(opt+28) if self.bits == 32 else self.u64(opt+24)
        self.osver = (self.u16(opt+40), self.u16(opt+42))
        self.subver = (self.u16(opt+48), self.u16(opt+50))
        self.subsystem = self.u16(opt+68)
        self.hdrsize = self.u32(opt+60)
        count = self.u32(opt+(92 if self.bits == 32 else 108))
        if count > (optsize-need)//8: raise PEError('invalid data directory count')
        self.dirs = [(self.u32(opt+need+i*8), self.u32(opt+need+i*8+4)) for i in range(count)]
        self.sections = []
        for i in range(nsec):
            s = opt+optsize+i*40
            self.require(s, 40)
            self.sections.append((self.u32(s+12), self.u32(s+8), self.u32(s+20), self.u32(s+16)))
    def require(self, off, size):
        if off < 0 or size < 0 or off+size > len(self.data): raise PEError('truncated or invalid offset')
    def unpack(self, fmt, off):
        self.require(off, struct.calcsize(fmt)); return struct.unpack_from(fmt, self.data, off)[0]
    def u16(self, off): return self.unpack('<H', off)
    def u32(self, off): return self.unpack('<I', off)
    def u64(self, off): return self.unpack('<Q', off)
    def rva(self, rva, size=1):
        if rva < self.hdrsize:
            self.require(rva, size); return rva
        for va, vs, raw, rs in self.sections:
            delta = rva-va
            if delta >= 0 and delta+size <= rs and delta+size <= max(vs, rs):
                self.require(raw+delta, size); return raw+delta
        raise PEError('unmapped RVA 0x%x' % rva)
    def string(self, rva):
        off = self.rva(rva)
        # Keep strings within the same raw section, not merely within the file.
        end = off
        while end-off < 4096:
            self.rva(rva+end-off)
            if self.data[end] == 0:
                return self.data[off:end].decode('ascii', 'strict')
            end += 1
        raise PEError('unterminated string')
    def directory(self, i): return self.dirs[i] if i < len(self.dirs) else (0, 0)
    def imports(self):
        result = []
        for idx, width in ((1, 20), (13, 32)):
            rva, size = self.directory(idx)
            if not rva and not size: continue
            if not rva or size < width: raise PEError('invalid import directory')
            terminated = False
            for offset in range(0, size-width+1, width):
                p = self.rva(rva+offset, width)
                fields = struct.unpack_from('<'+'I'*(width//4), self.data, p)
                if not any(fields): terminated = True; break
                if idx == 1:
                    orig, _, _, name, first = fields
                    thunk = orig or first
                else:
                    attr, name, _, iat, thunk, _, _, _ = fields
                    if attr & ~1: raise PEError('unknown delay import attributes')
                    if not (attr & 1):
                        def convert(v):
                            if not v: return 0
                            if v < self.imagebase: raise PEError('bad delay import VA')
                            return v-self.imagebase
                        name, thunk, iat = convert(name), convert(thunk), convert(iat)
                    thunk = thunk or iat
                if not name or not thunk: raise PEError('invalid import descriptor')
                dll = self.string(name)
                step = self.bits//8
                symbols = []
                for j in range(len(self.data)//step+1):
                    v = self.u32(self.rva(thunk+j*step, step)) if step == 4 else self.u64(self.rva(thunk+j*step, step))
                    if not v: break
                    if v & (1 << (self.bits-1)):
                        symbols.append(v & 0xffff)
                    else:
                        symbols.append(self.string(v+2))
                else: raise PEError('unterminated import table')
                result.append((dll, symbols, idx == 13))
            if not terminated: raise PEError('unterminated import descriptors')
        return result
    def exports(self):
        if hasattr(self, '_exports'): return self._exports
        rva, size = self.directory(0)
        if not rva: return {}
        p = self.rva(rva, 40)
        base, nf, nn, funcs, names, ords = struct.unpack_from('<IIIIII', self.data, p+16)
        if nf > len(self.data)//4 or nn > len(self.data)//4: raise PEError('invalid export count')
        out = {}
        for i in range(nf):
            v = self.u32(self.rva(funcs+i*4, 4))
            if v: out[base+i] = self.string(v) if rva <= v < rva+size else None
        for i in range(nn):
            name = self.string(self.u32(self.rva(names+i*4, 4)))
            index = self.u16(self.rva(ords+i*2, 2))
            if index >= nf: raise PEError('invalid export ordinal')
            if base+index in out: out[name] = out[base+index]
        self._exports = out
        return out

def main():
    ap = argparse.ArgumentParser(description='Statically audit PE files for 32-bit Windows XP SP3. No build or execution. Exit: 0=selected check passed, 1=blocker, 2=incomplete/error.')
    ap.add_argument('files', nargs='+', type=Path, help='EXE/DLL files to inspect')
    ap.add_argument('--system-dir', type=Path, help='directory containing DLLs from the exact 32-bit XP installation/SP being targeted (never the host System32)')
    ap.add_argument('--dep-dir', action='append', type=Path, default=[], help='additional application DLL directory; may be repeated')
    ap.add_argument('--build-only', action='store_true', help='check standalone GUI build policy only; does not verify XP exports')
    args = ap.parse_args()
    if args.build_only and (args.system_dir or args.dep_dir):
        ap.error('--build-only cannot be used with DLL references')
    errors, unknown = [], []
    cache = {}
    indexes = {}
    def load(path):
        path = path.resolve()
        if path not in cache: cache[path] = PE(path)
        return cache[path]
    def index(folder):
        folder = folder.resolve()
        if folder in indexes: return indexes[folder]
        if not folder.is_dir(): raise PEError('not a directory: %s' % folder)
        d = {}
        for p in folder.iterdir():
            if p.is_file():
                k = p.name.lower()
                if k in d: raise PEError('ambiguous case-insensitive filename: %s' % p)
                d[k] = p
        indexes[folder] = d
        return d
    try:
        system = index(args.system_dir) if args.system_dir else {}
        deps = [index(d) for d in args.dep_dir]
        if args.system_dir:
            for required in ('kernel32.dll', 'user32.dll'):
                if required not in system: raise PEError('XP reference is missing '+required)
                ref = load(system[required])
                if ref.machine != 0x14c or ref.bits != 32 or ref.osver > (5, 1):
                    raise PEError('reference is not XP x86: '+str(system[required]))
            if 'GetDpiForWindow' in load(system['user32.dll']).exports():
                raise PEError('reference user32.dll is newer than XP')
        if not args.build_only and not args.system_dir: unknown.append('No XP system DLL reference provided; system imports cannot be verified.')
        seen = set()
        def resolve(dll, origin):
            k = dll.lower()
            if '/' in k or '\\' in k or ':' in k: raise PEError('unsafe DLL name: '+dll)
            # System-first is an explicit model, not a claim about Windows loader ordering.
            if k in system: return system[k], True
            for d in [index(origin.parent)] + deps:
                if k in d: return d[k], False
            return None, False
        def find_export(dll, sym, origin, chain=()):
            key = (dll.lower(), sym)
            if key in chain: raise PEError('export forwarder cycle: %s!%s' % key)
            if len(chain) >= 32: raise PEError('export forwarder chain too long')
            target, is_system = resolve(dll, origin)
            if target is None:
                unknown.append('Missing reference/dependency: %s (needed by %s)' % (dll, origin)); return
            pe = load(target)
            if pe.machine != 0x14c or pe.bits != 32:
                errors.append('%s has wrong architecture for XP x86' % target); return
            exports = pe.exports()
            if sym not in exports:
                errors.append('%s does not export %s (needed by %s)' % (target, sym, origin)); return
            forward = exports[sym]
            if forward:
                if '.' not in forward: raise PEError('invalid forwarder: '+forward)
                name, symbol = forward.rsplit('.', 1)
                if not name.lower().endswith('.dll'): name += '.dll'
                try: symbol = int(symbol[1:]) if symbol.startswith('#') else symbol
                except ValueError: raise PEError('invalid forwarder ordinal: '+forward)
                find_export(name, symbol, target, chain+(key,))
            if not is_system: visit(target)
        def visit(path):
            path = path.resolve()
            if path in seen: return
            seen.add(path)
            pe = load(path)
            print('\n%s: machine=0x%04x PE%d OS=%d.%d subsystem=%d.%d type=%d' % (path, pe.machine, pe.bits, *pe.osver, *pe.subver, pe.subsystem))
            if pe.machine != 0x14c or pe.bits != 32: errors.append('%s: not x86 PE32' % path)
            if pe.osver > (5, 1): errors.append('%s: OS version exceeds 5.1' % path)
            if pe.subver > (5, 1): errors.append('%s: subsystem version exceeds 5.1' % path)
            if pe.subsystem not in (2, 3): errors.append('%s: unsupported subsystem %s' % (path, pe.subsystem))
            imports = pe.imports()
            if args.build_only:
                if pe.is_dll or pe.subsystem != 2 or pe.subver != (5, 1) or not imports:
                    errors.append('%s: expected a GUI executable with subsystem 5.01 and imports' % path)
            for dll, symbols, delay in imports:
                print('  %s%s: %d imports' % ('delay ' if delay else '', dll, len(symbols)))
                if args.build_only and dll.lower() not in XP_BUILD_DLLS:
                    errors.append('%s: unexpected standalone dependency %s' % (path, dll))
                for sym in symbols:
                    if sym in POST_XP.get(dll.lower(), ()):
                        msg = '%s imports post-XP API %s!%s' % (path, dll, sym)
                        (unknown if delay else errors).append(msg)
                if delay: unknown.append('%s delay-loads %s: actual runtime availability depends on code path and error handling' % (path, dll))
                if not symbols: unknown.append('%s has an empty import descriptor for %s' % (path, dll))
                if not args.build_only:
                    for sym in symbols: find_export(dll, sym, path)
        for path in args.files: visit(path)
    except (OSError, PEError, UnicodeError, struct.error, ValueError) as exc:
        unknown.append('Audit could not finish: %s' % exc)
    for label, items in (('BLOCKER', errors), ('UNKNOWN', unknown)):
        for item in sorted(set(items)): print('%s: %s' % (label, item))
    print('\nStatic analysis only: dynamic LoadLibrary/GetProcAddress, manifests, SxS, CPU instructions, CRT behavior, loader search order and runtime behavior are not proven.')
    if errors: print('RESULT: FAIL'); return 1
    if unknown: print('RESULT: INCOMPLETE'); return 2
    if args.build_only:
        print('RESULT: BUILD POLICY ONLY (XP DLL exports and runtime NOT tested)'); return 0
    print('RESULT: NO STATIC BLOCKERS FOUND (not a compatibility guarantee)'); return 0

if __name__ == '__main__': sys.exit(main())

#!/usr/bin/env python3
import functools
import gzip
import hashlib
import io
import json
import mmap
import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys
import tarfile

IDENT = re.compile(r"^[A-Za-z_]\w*$")
SOURCE_SUFFIXES = (".o", ".obj", ".cpp", ".cc", ".cxx", ".c++", ".c", ".S", ".s")


def load_compile_commands(binary_dir: Path, source_dir: Path):
    for cand in (binary_dir / "compile_commands.json", source_dir / "build" / "compile_commands.json"):
        if cand.is_file():
            return json.loads(cand.read_text(encoding="utf-8"))
    raise SystemExit(f"component_as_lib: compile_commands.json not found under {binary_dir}")


def strip_io(args):
    out, skip = [], False
    for arg in args:
        if skip:
            skip = False
            continue
        if arg in ("-o", "-c"):
            skip = arg == "-o"
            continue
        if arg.endswith(SOURCE_SUFFIXES) and not arg.startswith("-"):
            continue
        out.append(arg)
    return out


def donor(cc, source_dir: Path, suffix: str):
    main = str(source_dir / "src" / "main.cpp")
    for entry in cc:
        if suffix == ".cpp" and entry.get("file", "") == main:
            return entry
    for entry in cc:
        file = entry.get("file", "")
        if file.endswith(suffix) and "/src/esphome/" in file.replace("\\", "/"):
            return entry
    for entry in cc:
        if entry.get("file", "").endswith(suffix):
            return entry
    return None


def command(entry):
    if "arguments" in entry:
        return list(entry["arguments"])
    return shlex.split(entry["command"])


def expand_responses(args):
    out = []
    for arg in args:
        path = Path(arg[1:]) if arg.startswith("@") else None
        if path is not None and path.is_file():
            out += shlex.split(path.read_text(encoding="utf-8"))
        else:
            out.append(arg)
    return out


sdkconfig_stamp = ""


def up_to_date(cmd, obj: Path, cwd) -> bool:
    stamp = obj.with_suffix(".cmd")
    deps = obj.with_suffix(".d")
    if not obj.is_file() or not stamp.is_file() or not deps.is_file():
        return False
    if stamp.read_text(encoding="utf-8") != "\0".join(cmd):
        return False
    built = obj.stat().st_mtime
    text = deps.read_text(encoding="utf-8").replace("\\\n", " ")
    for path in shlex.split(text.split(":", 1)[1] if ":" in text else ""):
        dep = Path(cwd or ".") / path
        try:
            if dep.stat().st_mtime > built:
                return False
            pch = dep.with_name(dep.name + ".gch")
            if dep.name.endswith(".hxx") and pch.is_file() and pch.stat().st_mtime > built:
                return False
        except OSError:
            return False
    return True


def compile_groups(groups):
    from concurrent.futures import ThreadPoolExecutor
    import shutil

    launcher = [ccache] if (ccache := shutil.which("ccache")) else []
    pending = []
    counts = {}
    for obj_dir, jobs in groups:
        waiting = 0
        for cmd, cwd, source, obj in jobs:
            full = [*cmd, f"-DCOMPONENT_AS_LIB_SDKCONFIG={sdkconfig_stamp}", "-MMD", "-MF", str(obj.with_suffix(".d"))]
            if not up_to_date(full, obj, cwd):
                pending.append((full, cwd, source, obj, obj_dir))
                waiting += 1
        if waiting:
            print(f"component_as_lib: {obj_dir.name}: compiling {waiting} of {len(jobs)} files", flush=True)
            counts[obj_dir] = [0, waiting, max(1, waiting // 4)]
    if not pending:
        return

    def run(job):
        full, cwd, source, obj, obj_dir = job
        result = subprocess.run([*launcher, *full], capture_output=True, text=True, cwd=cwd)
        if result.returncode != 0:
            return obj_dir, f"component_as_lib: compile {source} failed:\n{failure(obj_dir, source, result.stderr)}"
        obj.with_suffix(".cmd").write_text("\0".join(full), encoding="utf-8")
        return obj_dir, None

    with ThreadPoolExecutor(max_workers=os.cpu_count() or 1) as pool:
        for obj_dir, error in pool.map(run, pending):
            if error is not None:
                raise SystemExit(error)
            count = counts[obj_dir]
            count[0] += 1
            if count[0] % count[2] == 0 and count[0] < count[1]:
                print(f"component_as_lib: {obj_dir.name}: {count[0]} of {count[1]} compiled", flush=True)


def compile_all(jobs, obj_dir: Path):
    compile_groups([(obj_dir, jobs)])


STAMP_DATED = "dated:"


def link_all(links):
    from concurrent.futures import ThreadPoolExecutor

    def run(job):
        link, so, obj_dir, inputs = job
        command_text = "\0".join(link).encode("utf-8")
        dated = hashlib.sha256(command_text)
        for path in inputs:
            found = os.stat(path)
            dated.update(f"\0{path}\0{found.st_size}\0{found.st_mtime_ns}".encode("utf-8"))
        dated_text = STAMP_DATED + dated.hexdigest()
        stamp = so.with_suffix(".stamp")
        current = stamp.read_text(encoding="utf-8") if so.is_file() and stamp.is_file() else None
        if current == dated_text:
            return None
        if current is not None and not current.startswith(STAMP_DATED):
            digest = hashlib.sha256(command_text)
            for path in inputs:
                digest.update(Path(path).read_bytes())
            if current == digest.hexdigest():
                stamp.write_text(dated_text, encoding="utf-8")
                return None
        result = subprocess.run(link, capture_output=True, text=True)
        if result.returncode != 0:
            return f"component_as_lib: link {so.name} failed:\n{failure(obj_dir, so, result.stderr)}"
        stamp.write_text(dated_text, encoding="utf-8")
        return None

    if not links:
        return
    print(f"component_as_lib: linking {len(links)} packages", flush=True)
    step = max(1, len(links) // 4)
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 1) as pool:
        for done, error in enumerate(pool.map(run, links), 1):
            if error is not None:
                raise SystemExit(error)
            if done % step == 0 and done < len(links):
                print(f"component_as_lib: {done} of {len(links)} linked", flush=True)


def tool(compiler: str, name: str) -> str:
    base = Path(compiler).name
    if "-" not in base:
        return name
    return str(Path(compiler).with_name(base.rsplit("-", 1)[0] + "-" + name))


SHT_SYMTAB = 2
SHT_RELA = 4
SHT_REL = 9
SHT_DYNSYM = 11
SHF_WRITE = 1
SHF_ALLOC = 2
SHF_TLS = 0x400
SHT_NOBITS = 8
STT_TLS = 6
STB_WEAK = 2
TPREL_RELOCATIONS = (29, 30, 31, 32)
TLS_GOT_RELOCATION = 21
TLS_DESCRIPTOR_RELOCATION = 62
TLS_PIC_RELOCATIONS = (TLS_GOT_RELOCATION, 22, TLS_DESCRIPTOR_RELOCATION)
DYNAMIC_TLS_RELOCATIONS = range(6, 13)
TLS_MODULE_RELOCATION = 6
ELF_MAGIC = b"\x7fELF\x01\x01"
AR_MAGIC = b"!<arch>\n"


def mapped(path: Path):
    with open(path, "rb") as file:
        return mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ)


def archive_members(data):
    at, names = len(AR_MAGIC), b""
    while at + 60 <= len(data):
        raw = data[at : at + 16].rstrip()
        size = int(data[at + 48 : at + 58])
        start = at + 60
        if raw == b"//":
            names = data[start : start + size]
        elif raw not in (b"/", b"/SYM64/"):
            if raw.startswith(b"/"):
                offset = int(raw[1:])
                raw = names[offset : names.index(b"/\n", offset)]
            yield raw.rstrip(b"/").decode("utf-8", "replace"), start
        at = start + size + (size & 1)


def elf_sections(data, base: int):
    if data[base : base + len(ELF_MAGIC)] != ELF_MAGIC:
        return []
    shoff = struct.unpack_from("<I", data, base + 32)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, base + 46)
    if not shoff:
        return []
    table = base + shoff
    first = struct.unpack_from("<10I", data, table)
    shnum = shnum or first[5]
    if shstrndx == 0xFFFF:
        shstrndx = first[6]
    headers = [struct.unpack_from("<10I", data, table + index * shentsize) for index in range(shnum)]
    names = base + headers[shstrndx][4]
    return [
        (data[names + header[0] : data.find(b"\0", names + header[0])].decode("latin-1"), header[1], base + header[4],
         header[5], header[6], header[2], header[8])
        for header in headers
    ]


def object_has_state(obj: Path) -> bool:
    with mapped(obj) as data:
        return any(size and flags & SHF_WRITE and flags & SHF_ALLOC and not name.startswith(".data.rel.ro")
                   for name, _kind, _offset, size, _link, flags, *_rest in elf_sections(data, 0))


def object_thread_relative(data, base: int, extra=()) -> bool:
    for _name, kind, offset, size, *_rest in elf_sections(data, base):
        if kind in (SHT_RELA, SHT_REL):
            kinds = data[offset + 4 : offset + size : 12 if kind == SHT_RELA else 8]
            if any(relocation in kinds for relocation in (*TPREL_RELOCATIONS, *extra)):
                return True
    return False


def object_pinned(data, base: int) -> bool:
    if any(name.startswith(FIRMWARE_SECTIONS) for name, *_rest in elf_sections(data, base)):
        return True
    return object_thread_relative(data, base)


def object_thread_local(data, base: int, names: set) -> None:
    sections = elf_sections(data, base)
    for _name, kind, offset, size, link, *_rest in sections:
        if kind not in (SHT_SYMTAB, SHT_DYNSYM):
            continue
        strings = sections[link][2]
        for index, info in enumerate(data[offset + 12 : offset + size : 16]):
            if info & 0xF != STT_TLS:
                continue
            start = strings + struct.unpack_from("<I", data, offset + index * 16)[0]
            name = data[start : data.find(b"\0", start)].decode("latin-1").split("@", 1)[0]
            if name:
                names.add(name)


def object_uses_thread_local(obj: Path) -> bool:
    names = set()
    with mapped(obj) as data:
        object_thread_local(data, 0, names)
        return bool(names) or object_thread_relative(data, 0, TLS_PIC_RELOCATIONS)


def thread_local_symbols(elf: Path):
    names = set()
    with mapped(elf) as data:
        if data[: len(AR_MAGIC)] == AR_MAGIC:
            for _member, base in archive_members(data):
                object_thread_local(data, base, names)
        else:
            object_thread_local(data, 0, names)
    return names


_GLOBAL_SYMBOLS: dict[tuple, list] = {}


def global_symbols(nm: str, elf: Path, absolute: bool = True):
    try:
        stat = os.stat(elf)
        key = (nm, str(elf), absolute, stat.st_size, stat.st_mtime_ns)
    except OSError:
        key = None
    if key in _GLOBAL_SYMBOLS:
        return list(_GLOBAL_SYMBOLS[key])
    result = subprocess.run([nm, "-g", "--defined-only", str(elf)], capture_output=True, text=True)
    thread_local = thread_local_symbols(elf)
    kinds = "TDBRWVGSA" if absolute else "TDBRWVGS"
    names = set()
    for line in result.stdout.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in kinds and IDENT.match(parts[2]) and parts[2] not in thread_local:
            names.add(parts[2])
    if key is not None:
        _GLOBAL_SYMBOLS[key] = sorted(names)
    return sorted(names)


def undefined_symbols(nm: str, so: Path):
    result = subprocess.run([nm, "-u", str(so)], capture_output=True, text=True)
    return sorted({line.split()[-1] for line in result.stdout.splitlines() if line.strip()})


def objects_symbols(nm: str, objects, undefined: bool) -> set:
    files = [str(obj) for obj in objects if Path(obj).is_file()]
    if not files:
        return set()
    args = [nm, "-u", *files] if undefined else [nm, "-g", "--defined-only", *files]
    result = subprocess.run(args, capture_output=True, text=True)
    names = set()
    for line in result.stdout.splitlines():
        parts = line.split()
        if undefined and len(parts) == 2 and parts[0] == "U":
            names.add(parts[1])
        elif not undefined and len(parts) == 3 and parts[1] in "TDBRWVGS" and IDENT.match(parts[2]):
            names.add(parts[2])
    return names


def objects_needs(nm: str, objects) -> set:
    return objects_symbols(nm, objects, True) - objects_symbols(nm, objects, False)


def needed_objects(nm: str, objects, needs: set) -> list[Path]:
    defined = {obj: objects_symbols(nm, [obj], False) for obj in objects}
    found, wanted, moved = [], set(needs), True
    while moved:
        moved = False
        for obj, names in defined.items():
            if obj not in found and names & wanted:
                found.append(obj)
                wanted |= objects_symbols(nm, [obj], True)
                moved = True
    return found


EMULATED_TLS_FLAG = "-ftls-model=global-dynamic"
EMULATED_TLS_ADDRESS = "__emutls_get_address"
THREAD_EXIT_CALL = "__cxa_thread_atexit"


def thread_local_names(objects) -> set:
    names = set()
    for obj in objects:
        names |= thread_local_symbols(Path(obj))
    return names


def thread_local_block(objects):
    sections = []
    for obj in objects:
        with mapped(Path(obj)) as data:
            sections += [(size, align, kind) for _name, kind, _offset, size, _link, flags, align in elf_sections(data, 0)
                         if flags & SHF_TLS and size]
    align = max((entry[1] for entry in sections), default=1)
    preset = any(kind != SHT_NOBITS for _size, _align, kind in sections)
    return sum((size + align - 1) // align * align for size, _align, _kind in sections), align, preset


def thread_local_refused(nm: str, objects, names) -> list[str]:
    needs = objects_needs(nm, objects)
    left = sorted(needs & names) + sorted(needs & {THREAD_EXIT_CALL})
    left += [f"preset values in {Path(obj).stem}" for obj in objects if thread_local_block([obj])[2]]
    for obj in objects:
        with mapped(Path(obj)) as data:
            if object_thread_relative(data, 0, (TLS_GOT_RELOCATION, TLS_DESCRIPTOR_RELOCATION)):
                left.append(f"fixed offsets in {Path(obj).stem}")
    return left


def write_if_changed(path: Path, text: str) -> bool:
    if path.is_file() and path.read_text(encoding="utf-8") == text:
        return False
    path.write_text(text, encoding="utf-8")
    return True


def symbol_table(source_dir: Path, names, weak=frozenset()):
    lines = [
        "#include <stddef.h>",
        "#include <stdint.h>",
        "#pragma GCC diagnostic push",
        '#pragma GCC diagnostic ignored "-Wbuiltin-declaration-mismatch"',
    ]
    lines += [f"extern int {name}{' __attribute__((weak))' if name in weak else ''};" for name in names]
    lines += [
        "#pragma GCC diagnostic pop",
        "typedef struct { const char *name; uintptr_t addr; } cal_sym_t;",
        "static const cal_sym_t cal_symbols[] = {",
    ]
    lines += [f'    {{"{name}", (uintptr_t) &{name}}},' for name in names]
    lines += [
        "};",
        "uintptr_t component_as_lib_find_symbol(const char *name) {",
        "    size_t low = 0;",
        "    size_t high = sizeof(cal_symbols) / sizeof(cal_symbols[0]);",
        "    while (low < high) {",
        "        size_t mid = (low + high) / 2;",
        "        int order = __builtin_strcmp(cal_symbols[mid].name, name);",
        "        if (order == 0)",
        "            return cal_symbols[mid].addr;",
        "        if (order < 0)",
        "            low = mid + 1;",
        "        else",
        "            high = mid;",
        "    }",
        "    return 0;",
        "}",
        "",
    ]
    out = source_dir / "component_libs" / "component_as_lib_symbols.c"
    out.parent.mkdir(parents=True, exist_ok=True)
    write_if_changed(out, "\n".join(lines))
    print(f"component_as_lib: symbol table {len(names)} symbols the packages need ({len(weak)} weak) -> {out}")


def failure(obj_dir: Path, source: Path, stderr: str) -> str:
    log = obj_dir / f"{Path(source).stem}.log"
    log.write_text(stderr, encoding="utf-8")
    errors = [line for line in stderr.splitlines() if "error:" in line or "undefined reference" in line]
    return "\n".join(errors[:60]) + f"\n({len(errors)} errors, full output {log})"


DATA_WINDOW = 0x00800000
DATA_BEHIND_CODE = True
DATA_PLACE = ". = ALIGN(0x80);" if DATA_BEHIND_CODE else f". = {DATA_WINDOW:#x};"


@functools.cache
def default_linker_script(cxx: str) -> str:
    result = subprocess.run([cxx, "-shared", "-nostdlib", "-Wl,--verbose", "-o", os.devnull],
                            capture_output=True, text=True)
    parts = result.stdout.split("=" * 50)
    if len(parts) < 3:
        raise SystemExit("component_as_lib: no default linker script from the toolchain")
    return parts[1]


SURROUND_ENTRY = re.compile(r"^\s*(\S+)\s*->.*\bSURROUND\(\s*(\w+)\s*\)", re.M)
FRAGMENT_HEADER = re.compile(r"^\[(\w+):([^\]\s]+)\]$")


def fragment_sections(text: str) -> dict[str, list[str]]:
    groups, name, entries = {}, None, False
    for raw in text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        header = FRAGMENT_HEADER.match(line)
        if header:
            name = header.group(2) if header.group(1) == "sections" else None
            entries = False
        elif name is not None and line == "entries:":
            entries = True
        elif name is not None and entries and not line.endswith(":"):
            groups.setdefault(name, []).extend(line.split())
    return groups


def section_patterns(entry: str) -> list[str]:
    if entry.endswith("+"):
        return [entry[:-1], entry[:-1] + ".*"]
    return [entry]


def fragment_bounds(root: Path) -> list[tuple[str, str]]:
    texts = [fragment.read_text(encoding="utf-8", errors="replace") for fragment in sorted(root.rglob("*.lf"))]
    groups = {}
    for text in texts:
        for group, entries in fragment_sections(text).items():
            groups.setdefault(group, []).extend(entries)
    found = set()
    for text in texts:
        for group, name in SURROUND_ENTRY.findall(text):
            patterns = [pattern for entry in groups.get(group, [group]) for pattern in section_patterns(entry)]
            found.add((" ".join(dict.fromkeys(patterns)), name))
    return sorted(found)


def window_script(cxx: str, obj_dir: Path, iram_as_code: bool = False, bounds=()) -> Path:
    script = default_linker_script(cxx)
    if iram_as_code:
        script = script.replace("*(.text.unlikely", "*(.iram1 .iram1.*)\n    *(.text.unlikely", 1)
        script = script.replace("*(.data .data.*", "*(.dram1 .dram1.*)\n    *(.data .data.*", 1)
    if bounds:
        placed = "".join(f"  {name} : {{ HIDDEN(_{name}_start = .); KEEP(*({section})) HIDDEN(_{name}_end = .); }}\n"
                         for section, name in bounds)
        script = re.sub(r"\n(  \.data\s+:)", lambda m: "\n" + placed + m.group(1), script, count=1)
    script = re.sub(r"\.\s*=\s*DATA_SEGMENT_ALIGN\s*\([^;]*\);", DATA_PLACE, script)
    script = re.sub(r"\.\s*=\s*DATA_SEGMENT_RELRO_END\s*\([^;]*\);", "", script)
    script = re.sub(r"\.\s*=\s*DATA_SEGMENT_END\s*\(\s*\.\s*\);", "", script)
    rela = re.search(r"\n  \.rela\.dyn\s*:\s*\n\s*\{.*?\n    \}\n", script, re.S)
    plt = re.search(r"\n  \.rela\.plt\s*:\s*\n\s*\{.*?\n    \}\n", script, re.S)
    window = DATA_PLACE
    if rela is not None and window in script:
        script = script.replace(rela.group(0), "\n", 1)
        moved = rela.group(0).strip("\n")
        if plt is not None:
            script = script.replace(plt.group(0), "\n", 1)
            moved += "\n" + plt.group(0).strip("\n")
        script = script.replace(window, moved + "\n  " + window, 1)
    out = obj_dir / "package.ld"
    write_if_changed(out, script)
    return out


PAGE = 0x1000


def layout(so: Path):
    data = so.read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise SystemExit(f"component_as_lib: {so.name} is not a 32-bit little-endian ELF")
    phoff, shoff = struct.unpack_from("<II", data, 28)
    phentsize, phnum, shentsize, shnum, shstrndx = struct.unpack_from("<HHHHH", data, 42)
    if struct.unpack_from("<H", data, 16)[0] == 2:
        code, low, high = 0, None, 0
        for i in range(phnum):
            p_type, p_offset, p_vaddr, _paddr, p_filesz, p_memsz, p_flags, _align = struct.unpack_from(
                "<IIIIIIII", data, phoff + i * phentsize
            )
            if p_type != 1:
                continue
            if p_flags & 1:
                code = max(code, p_offset + p_filesz)
            else:
                low = p_vaddr if low is None else min(low, p_vaddr)
                high = max(high, p_vaddr + p_memsz)
        psram = (code + PAGE - 1) // PAGE * PAGE + (high - low if low is not None else 0)
        return (len(data) + PAGE - 1) // PAGE * PAGE, psram, 0
    data_start, data_end, code_end = None, 0, 0
    for i in range(phnum):
        p_type, p_offset, p_vaddr, _paddr, p_filesz, p_memsz, p_flags, _align = struct.unpack_from(
            "<IIIIIIII", data, phoff + i * phentsize
        )
        if p_type == 2:
            for j in range(p_offset, p_offset + p_filesz, 8):
                tag, value = struct.unpack_from("<iI", data, j)
                if tag == 22 or (tag == 30 and value & 4):
                    raise SystemExit(f"component_as_lib: {so.name} needs relocations in its code")
                if tag == 0:
                    break
        if p_type != 1:
            continue
        if p_flags & 2:
            data_start = p_vaddr if data_start is None else min(data_start, p_vaddr)
            data_end = max(data_end, p_vaddr + p_memsz)
        elif p_offset != p_vaddr or p_memsz != p_filesz:
            raise SystemExit(f"component_as_lib: {so.name} code segment at {p_vaddr:#x} is not its file image")
        else:
            code_end = max(code_end, p_offset + p_filesz)
    if data_start is None:
        data_start = data_end = DATA_WINDOW
    internal = 0
    if shoff and shnum:
        names = struct.unpack_from("<IIIIIIIIII", data, shoff + shstrndx * shentsize)[4]
        for i in range(shnum):
            name, _type, _flags, _addr, _offset, size = struct.unpack_from("<IIIIII", data, shoff + i * shentsize)
            end = data.index(b"\0", names + name)
            if data[names + name : end].startswith((b".iram", b".dram")):
                internal += size
    flash = (max(len(data), data_end - data_start) + PAGE - 1) // PAGE * PAGE
    return flash, (code_end + PAGE - 1) // PAGE * PAGE + data_end - data_start, internal


DT_PLTRELSZ = 2
DT_RELA = 7
DT_RELASZ = 8
DT_JMPREL = 23
DT_RELR = 36
DT_RELACOUNT = 0x6FFFFFF9


def encode_relr(addresses):
    words, i = [], 0
    while i < len(addresses):
        start = addresses[i]
        words.append(start)
        where = start + 4
        i += 1
        while i < len(addresses):
            bitmap = 0
            while i < len(addresses) and addresses[i] - where < 31 * 4:
                bitmap |= 1 << ((addresses[i] - where) // 4 + 1)
                i += 1
            if bitmap == 0:
                break
            words.append(bitmap | 1)
            where += 31 * 4
    return words


def compact_image(src: Path, dst: Path) -> None:
    data = src.read_bytes()
    if struct.unpack_from("<H", data, 16)[0] != 3:
        dst.write_bytes(data)
        return
    phoff = struct.unpack_from("<I", data, 28)[0]
    phentsize, phnum = struct.unpack_from("<HH", data, 42)
    phdrs = [list(struct.unpack_from("<8I", data, phoff + i * phentsize)) for i in range(phnum)]
    code = [p for p in phdrs if p[0] == 1 and not p[6] & 2]
    segments = [p for p in phdrs if p[0] == 1 and p[6] & 2]
    if len(code) != 1 or code[0][1] != 0 or code[0][2] != 0 or len(segments) > 1 or phoff + phnum * phentsize > code[0][4]:
        dst.write_bytes(data)
        return
    code = code[0]
    text = bytearray(data[: code[4]])
    segment = segments[0] if segments else None
    blob = bytearray(data[segment[1] : segment[1] + segment[4]]) if segment else bytearray()
    dynamic = next((p for p in phdrs if p[0] == 2), None)
    if dynamic is not None and segment is not None and segment[2] <= dynamic[2] < segment[2] + segment[4]:
        start = dynamic[2] - segment[2]
        entries, index = [], 0
        while start + 8 * index + 8 <= len(blob):
            entries.append(list(struct.unpack_from("<iI", blob, start + 8 * index)))
            index += 1
            if entries[-1][0] == 0:
                break
        tags = {entry[0]: entry for entry in entries}
        if DT_RELA in tags and DT_RELASZ in tags and DT_RELACOUNT in tags:
            rela, size = tags[DT_RELA][1], tags[DT_RELASZ][1]
            if rela + size == len(text):
                keep, relative = [], []
                for k in range(size // 12):
                    offset, info, addend = struct.unpack_from("<IIi", text, rela + 12 * k)
                    place = offset - segment[2]
                    if info & 0xFF == 3 and offset % 4 == 0 and 0 <= place and place + 4 <= len(blob):
                        struct.pack_into("<I", blob, place, addend & 0xFFFFFFFF)
                        target = addend & 0xFFFFFFFF
                        if target < code[5] or segment[2] <= target < segment[2] + segment[5]:
                            relative.append(offset)
                    elif info & 0xFF in DYNAMIC_TLS_RELOCATIONS:
                        # The lib's own __tls_get_addr does not read the module id
                        if info != TLS_MODULE_RELOCATION:
                            raise SystemExit(f"component_as_lib: {src.name} has thread-local storage the device's "
                                             f"package loader cannot place (relocation {info & 0xFF})")
                    else:
                        keep.append((offset, info, addend))
                words = encode_relr(sorted(set(relative)))
                text = text[:rela] + b"".join(struct.pack("<IIi", *entry) for entry in keep)
                tags[DT_RELASZ][1] = len(keep) * 12
                if DT_JMPREL in tags and DT_PLTRELSZ in tags and rela <= tags[DT_JMPREL][1] < rela + size:
                    tags[DT_PLTRELSZ][1] = 0
                tags[DT_RELACOUNT][0] = DT_RELR
                tags[DT_RELACOUNT][1] = len(text)
                text += struct.pack("<I", len(words)) + b"".join(struct.pack("<I", w) for w in words)
                for index, entry in enumerate(entries):
                    struct.pack_into("<iI", blob, start + 8 * index, *entry)
    if segment is not None and segment[2] < DATA_WINDOW and len(text) > segment[2]:
        raise SystemExit(f"component_as_lib: {src.name}: the compacted code reaches into its data")
    data_offset = (len(text) + 3) // 4 * 4
    for p in phdrs:
        if p is code:
            p[4] = p[5] = len(text)
        elif p is segment:
            p[1] = data_offset
        elif p is dynamic and segment is not None:
            p[1] = data_offset + (dynamic[2] - segment[2])
        else:
            p[1] = 0
            p[4] = 0
    for i, p in enumerate(phdrs):
        struct.pack_into("<8I", text, phoff + i * phentsize, *p)
    struct.pack_into("<I", text, 32, 0)
    struct.pack_into("<HH", text, 48, 0, 0)
    dst.write_bytes(bytes(text) + b"\0" * (data_offset - len(text)) + bytes(blob))


def source_roots(source_dir: Path):
    return [source_dir / "components-src", *sorted((source_dir / "component_libs").glob("*/pass/components-src")),
            source_dir / "managed_components", source_dir / "components"]


@functools.cache
def component_dirs(source_dir: Path) -> dict:
    description = json.loads((source_dir / "build" / "project_description.json").read_text(encoding="utf-8"))
    return {name: Path(info["dir"]).resolve() for name, info in description["build_component_info"].items()
            if info.get("dir")}


def item_roots(item, source_dir: Path) -> list[Path]:
    if not item.get("declared"):
        return [lib_dir(item, source_dir)]
    dirs = component_dirs(source_dir)
    return [dirs[name] for name in (part.replace("/", "__") for part in (item["lib"], *item.get("with", ())))
            if name in dirs]


def item_entries(item, source_dir: Path, cc):
    if not item.get("declared"):
        return lib_entries(cc, lib_dir(item, source_dir))
    main = component_dirs(source_dir).get(item["lib"].replace("/", "__"))
    listed = item.get("sources", item.get("exclude", ()))
    found = {}
    for root in item_roots(item, source_dir):
        for index, entry, source in lib_entries(cc, root):
            if root == main:
                resolved = source.resolve()
                base = root if resolved.is_relative_to(root) else lib_build_dir(cc, root)
                inner = resolved.relative_to(base).as_posix()
                hit = any(inner == name or inner.startswith(name + "/") for name in listed)
                if hit != ("sources" in item):
                    continue
            found[index] = (index, entry, source)
    return [found[index] for index in sorted(found)]


def lib_dir(item, source_dir: Path):
    if item.get("declared"):
        found = component_dirs(source_dir).get(item["lib"].replace("/", "__"))
        if found is None:
            raise SystemExit(f"component_as_lib: lib {item['lib']} of {item['package']} is no component of this build")
        return found
    if item.get("override_path") and Path(item["override_path"]).is_dir():
        return Path(item["override_path"]).resolve()
    name = item["lib"].replace("/", "__")
    for root in source_roots(source_dir):
        if (root / name).is_dir():
            return (root / name).resolve()
    raise SystemExit(f"component_as_lib: lib {item['lib']} not found under {source_dir}")


LIB_GLUE = "\n".join([
    '__attribute__((visibility("hidden"))) void *__dso_handle = &__dso_handle;',
    "MODULE_EXPORT uint32_t module_init(const module_host_api_t *host) {",
    "  return host != NULL && host->abi_version == ESPHOME_MODULE_ABI_VERSION ? ESPHOME_MODULE_ABI_VERSION : 0;",
    "}",
    "MODULE_EXPORT uint32_t module_stop(void) { return 1; }",
    "MODULE_EXPORT void module_deinit(void) {}",
    "",
])


def lib_glue(abi_header: Path) -> str:
    return f'#include "{abi_header.as_posix()}"\n' + LIB_GLUE


# The object is libgcc's __emutls_object, 0x800 the RISC-V psABI's offset bias
TLS_GLUE = """#include <stddef.h>
void *__emutls_get_address(void *object);
static struct {{ size_t size, align, slot; const void *preset; }} storage = {{{size}, {align}, 0, NULL}};
__attribute__((visibility("hidden"))) void *__tls_get_addr(const size_t *index) {{
  return (char *) __emutls_get_address(&storage) + index[1] + 0x800;
}}
/* IDF's pthread_once does not wait: the key is made before two tasks can ask at once */
__attribute__((constructor)) static void tls_ready(void) {{ __emutls_get_address(&storage); }}
"""


CACHE_SAFE_OPTIONS = {
    "espressif/esp_video": (
        "CAM_CTLR_MIPI_CSI_ISR_CACHE_SAFE",
        "CAM_CTLR_ISP_DVP_ISR_CACHE_SAFE",
        "CAM_CTLR_DVP_CAM_ISR_CACHE_SAFE",
    ),
    "espressif/usb": (),
}


COMPONENT_CACHE_SAFE_OPTIONS = {
    "i2s_audio": ("I2S_ISR_IRAM_SAFE",),
}


def iram_as_code(item, binary_dir: Path) -> bool:
    return True


PIC_LIBS_FILE = "lib_pic.txt"
PIC_BLOCKED_FILE = "lib_pic_blocked.txt"
PACKAGED_LIBS_FILE = "lib_packaged.txt"
PIC_FLAG = "-fPIC"
PIC_OPTIONS = (PIC_FLAG, "-fpic", "-fPIE", "-fpie", "-fno-pic", "-fno-PIC", "-fno-pie", "-fno-PIE")
_CC_SOURCES: dict[int, tuple] = {}


def cc_sources(cc):
    found = _CC_SOURCES.get(id(cc))
    if found is None:
        sources = []
        for entry in cc:
            source = Path(entry.get("file", ""))
            if not source.is_absolute():
                source = Path(entry.get("directory", "")) / source
            sources.append((source, source.resolve()))
        found = _CC_SOURCES[id(cc)] = (cc, sources)
    return found[1]


def lib_build_dir(cc, root: Path) -> Path:
    return Path(cc[0].get("directory", "")).resolve() / "esp-idf" / root.name


def lib_entries(cc, root: Path):
    # A component may compile sources it staged in its build folder
    folders = (f"{root}{os.sep}", f"{lib_build_dir(cc, root)}{os.sep}")
    return [(index, cc[index], source) for index, (source, resolved) in enumerate(cc_sources(cc))
            if str(resolved).startswith(folders)]


def pic_command(args) -> bool:
    last = None
    for arg in args:
        if arg in PIC_OPTIONS:
            last = arg
    return last == PIC_FLAG


def pic_lib_names(libs: Path) -> list[str]:
    path = libs / PIC_LIBS_FILE
    return path.read_text(encoding="utf-8").split() if path.is_file() else []


def lib_is_pic(source_dir: Path, root: Path, entries) -> bool:
    if root.name not in pic_lib_names(source_dir / "component_libs"):
        return False
    return any(pic_command(command(entry)) for _index, entry, _source in entries)


def firmware_pic_objects(source_dir: Path, root: Path, entries):
    if root.name not in pic_lib_names(source_dir / "component_libs"):
        return None
    found = {}
    for index, entry, _source in entries:
        obj = object_path(entry)
        if not pic_command(command(entry)) or obj is None or not obj.is_file():
            return None
        found[index] = obj
    return found or None


def blocked_pic_libs(libs: Path) -> set[str]:
    path = libs / PIC_BLOCKED_FILE
    return set(path.read_text(encoding="utf-8").split()) if path.is_file() else set()


def unlist_pic_libs(source_dir: Path, names) -> None:
    libs = source_dir / "component_libs"
    gone = set(names)
    kept = [name for name in pic_lib_names(libs) if name not in gone]
    write_if_changed(libs / PIC_LIBS_FILE, "".join(f"{name}\n" for name in kept))
    write_if_changed(libs / PIC_BLOCKED_FILE, "".join(f"{name}\n" for name in sorted(blocked_pic_libs(libs) | gone)))


def pic_components(cc, binary_dir: Path, names) -> list[str]:
    wanted = set(names)
    found = set()
    if not wanted:
        return []
    idf = (binary_dir / "esp-idf").resolve()
    for entry in cc:
        if PIC_FLAG not in entry.get("command", "") and PIC_FLAG not in entry.get("arguments", ()):
            continue
        obj = object_path(entry)
        if obj is None or not obj.is_relative_to(idf):
            continue
        name = obj.relative_to(idf).parts[0]
        if name in wanted and pic_command(command(entry)):
            found.add(name)
    return sorted(found)


def drop_pic_libs(source_dir: Path, names, reason: str) -> None:
    unlist_pic_libs(source_dir, names)
    raise SystemExit(
        f"component_as_lib: {', '.join(sorted(set(names)))}: {reason}. The firmware build compiled it position "
        f"independent for its library package ({PIC_LIBS_FILE}); it is taken out of that list now and kept out "
        f"({PIC_BLOCKED_FILE}), the next build compiles it for the firmware again. Start the build again."
    )


def map_names_component(text: str, name: str) -> bool:
    needle = f"esp-idf/{name}/"
    at = text.find(needle)
    while at >= 0:
        if not text.startswith("LOAD ", text.rfind("\n", 0, at) + 1):
            return True
        at = text.find(needle, at + len(needle))
    return False


def map_image_text(map_file: Path) -> str:
    text = map_file.read_text(encoding="utf-8", errors="replace")
    start = text.find("Discarded input sections")
    end = text.find("Memory Configuration")
    return text[:start] + text[end:] if 0 <= start < end else text


def prepare_lib(item, source_dir: Path, binary_dir: Path, cc):
    if item.get("may_be_empty") and not item_entries(item, source_dir, cc):
        return "empty"
    root = lib_dir(item, source_dir)
    roots = item_roots(item, source_dir)
    if prebuilt_archives(roots, binary_dir):
        return {"refused": []}
    built = binary_dir / "esp-idf" / root.name / f"lib{root.name}.a"
    entries = item_entries(item, source_dir, cc)
    listed = lib_is_pic(source_dir, root, entries)
    obj_dir = source_dir / "component_libs" / f"{item['package']}.obj"
    obj_dir.mkdir(parents=True, exist_ok=True)
    objects = []
    jobs = []
    sources = {}
    cxx = None
    built_pic = firmware_pic_objects(source_dir, root, entries)
    for index, entry, source in entries:
        args = command(entry)
        if cxx is None and Path(args[0]).name.endswith("g++"):
            cxx = args[0]
        obj = obj_dir / f"{index:04d}_{source.stem}.o"
        cmd = [args[0], *strip_io(args[1:]), "-fPIC", "-c", str(source), "-o", str(obj)]
        job = (cmd, entry.get("directory") or None, source, obj)
        if built_pic is not None:
            obj = built_pic[index]
        else:
            jobs.append(job)
        objects.append(str(obj))
        sources[str(obj)] = job
    if not objects:
        if not built.is_file() and not item.get("declared"):
            return "empty"
        raise SystemExit(f"component_as_lib: lib {item['lib']} has no sources in compile_commands.json")
    flags_entry = donor(cc, source_dir, ".c") or donor(cc, source_dir, ".cpp")
    gcc = tool(command(flags_entry)[0], "gcc")
    abi_header = source_dir / "src" / "esphome" / "components" / "package_manager" / "module_abi.h"
    glue = source_dir / "component_libs" / f"{item['package']}.glue.c"
    write_if_changed(glue, lib_glue(abi_header))
    glue_obj = obj_dir / "glue.o"
    jobs.append(([gcc, *strip_io(command(flags_entry)[1:]), "-fPIC", "-c", str(glue), "-o", str(glue_obj)], None, glue,
                 glue_obj))
    objects.append(str(glue_obj))
    if cxx is None:
        cxx = tool(command(donor(cc, source_dir, ".cpp"))[0], "g++")
    return {"item": item, "obj_dir": obj_dir, "jobs": jobs, "objects": objects, "cxx": cxx,
            "iram_as_code": iram_as_code(item, binary_dir),
            "bounds": sorted({bound for base in roots for bound in fragment_bounds(base)}),
            "root": root, "sources": sources, "listed": root.name if listed else None}


def job_variant(job, obj_dir: Path, suffix: str, flag: str):
    cmd, cwd, source, obj = job
    target = obj_dir / f"{obj.stem}{suffix}.o"
    return [*cmd[:-4], flag, *cmd[-4:-1], str(target)], cwd, source, target


def emulate_thread_local(libs: Path, builds) -> None:
    groups = []
    for build in builds:
        used = [obj for obj in build["sources"] if Path(obj).is_file() and object_uses_thread_local(Path(obj))]
        build["emulated"] = {obj: job_variant(build["sources"][obj], build["obj_dir"], ".tls", EMULATED_TLS_FLAG)
                             for obj in used}
        if not used:
            continue
        size, align, _preset = thread_local_block(used)
        source = libs / f"{build['item']['package']}.tls.c"
        write_if_changed(source, TLS_GLUE.format(size=size, align=align))
        build["tls_glue"] = build["obj_dir"] / "tls_glue.o"
        glue = [*build["jobs"][-1][0][:-4], "-c", str(source), "-o", str(build["tls_glue"])]
        hidden = "".join(f"    {name};\n" for name in sorted(thread_local_names(used)))
        build["tls_map"] = build["obj_dir"] / "tls.map"
        write_if_changed(build["tls_map"], "{\n  global: *;\n  local:\n" + hidden + "};\n")
        groups.append((build["obj_dir"], [*build["emulated"].values(), (glue, None, source, build["tls_glue"])]))
    compile_groups(groups)


def copy_shared_sources(nm: str, builds) -> None:
    # CMake builds a source two libraries bring only once, in one of them
    inner = {}
    for build in builds:
        paths = {obj: job[2].resolve() for obj, job in build["sources"].items()}
        inner[build["root"]] = inner.get(build["root"], {}) | {
            obj: str(path.relative_to(build["root"])) for obj, path in paths.items() if path.is_relative_to(build["root"])}
    copies = []
    for build in builds:
        jobs = []
        for other in builds:
            if other["root"] == build["root"]:
                continue
            same = {obj for obj, name in inner[other["root"]].items()
                    if os.path.isfile(twin := f"{build['root']}{os.sep}{name}")
                    and Path(twin).read_bytes() == (other["root"] / name).read_bytes()}
            if not same & other["sources"].keys():
                continue
            found = needed_objects(nm, [Path(obj) for obj in other["sources"]], objects_needs(nm, build["objects"]))
            if found and all(str(obj) in same and not object_has_state(obj) for obj in found):
                jobs += [job_variant(other["sources"][str(obj)], build["obj_dir"], ".own", "-fvisibility=hidden")
                         for obj in found]
                print(f"component_as_lib: lib {build['item']['lib']} takes its own copy of code without state it "
                      f"shares with {other['item']['lib']} ({', '.join(obj.stem for obj in found)})")
        copies.append((build, jobs))
    compile_groups([(build["obj_dir"], jobs) for build, jobs in copies])
    for build, jobs in copies:
        build["objects"] += [str(job[3]) for job in jobs]


def lib_link(build, source_dir: Path):
    obj_dir, objects, cxx = build["obj_dir"], build["objects"], build["cxx"]
    so = source_dir / "component_libs" / f"{build['item']['package']}.so"
    script = window_script(cxx, obj_dir, build["iram_as_code"], build.get("bounds", ()))
    link = [cxx, "-shared", "-fPIC", "-nostdlib", "-nostartfiles", "-Wl,-Bsymbolic", f"-Wl,-T,{script}",
            "-Wl,-z,max-page-size=16", "-Wl,-z,common-page-size=16", *LIB_NOTED_WRAPS,
            *build["item"].get("link_options", ()), "-o", str(so), *objects]
    inputs = [*objects, script]
    if build["emulated"]:
        link.insert(1, f"-Wl,--version-script={build['tls_map']}")
        inputs.append(build["tls_map"])
    return link, so, obj_dir, inputs


MODULE_SYMBOLS = ("module_init", "module_loop", "module_ready", "module_stop", "module_deinit", "module_add",
                  "module_ctor_ran", "module_option")
NOTED_WRAPS = ("-Wl,--wrap=lv_obj_add_event_cb", "-Wl,--wrap=lv_display_add_event_cb")
LIB_NOTED_WRAPS = ("-Wl,--wrap=esp_vfs_register_fs_with_id", "-Wl,--wrap=esp_vfs_register_with_id",
                   "-Wl,--wrap=pthread_key_create", "-Wl,--wrap=pthread_key_delete")


def version_script(obj_dir: Path, exports) -> Path:
    path = obj_dir / "exports.map"
    names = sorted(set(exports))
    body = "".join(f"    {name};\n" for name in names)
    write_if_changed(path, "{\n" + ("  global:\n" + body if names else "") + "  local: *;\n};\n")
    return path


def managed_include_flags(source_dir: Path) -> list[str]:
    path = source_dir / "build" / "project_description.json"
    if not path.is_file():
        return []
    info = json.loads(path.read_text(encoding="utf-8")).get("build_component_info", {})
    flags = []
    for component in info.values():
        directory = component.get("dir", "")
        if "managed_components" in directory:
            flags += ["-I" + str(Path(directory) / include) for include in component.get("include_dirs", [])]
    return flags


DEFINE_LINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+(\w+).*$", re.M)
ABSOLUTE_INCLUDE = re.compile(r'^#include "(/[^"]+)"', re.M)


PACKAGE_ONLY_DEFINES: dict = {}


def report_package_only_defines(source_dir: Path) -> None:
    src = (source_dir / "src").resolve()
    for macro, (packages, headers) in sorted(PACKAGE_ONLY_DEFINES.items()):
        names = sorted(header.relative_to(src).as_posix() for header in headers)
        print(f"component_as_lib: WARNING: {macro} is defined only for the package(s) {', '.join(sorted(packages))}; "
              f"the core compiles {len(names)} header(s) that test it without it ({', '.join(names[:4])}"
              f"{', ...' if len(names) > 4 else ''}): what these headers hold under {macro} is in no image. "
              f"Its component names it in PACKAGE_CORE_DEFINES, or the tested part leaves the core's headers")


def defines_chain(defines: Path, seen=None) -> list[Path]:
    seen = [] if seen is None else seen
    resolved = defines.resolve()
    if resolved in seen or not resolved.is_file():
        return seen
    seen.append(resolved)
    for included in ABSOLUTE_INCLUDE.findall(resolved.read_text(encoding="utf-8")):
        defines_chain(Path(included), seen)
    return seen


@functools.lru_cache(maxsize=None)
def core_header_tests(source_root: Path) -> dict:
    tests = {}
    for header in sorted(source_root.rglob("*")):
        if header.suffix not in (".h", ".hpp", ".tcc") or not header.is_file():
            continue
        for line in header.read_text(encoding="utf-8", errors="replace").splitlines():
            condition = line.lstrip()
            if not condition.startswith("#"):
                continue
            condition = condition[1:].lstrip()
            if condition.startswith(("if", "elif")):
                for macro in re.findall(r"[A-Za-z_]\w*", condition):
                    tests.setdefault(macro, set()).add(header)
    return tests


def core_first_header(item, defines: Path, source_dir: Path):
    target = Path(item["include"]) / "package_core_first.h"
    core_defines = (source_dir / "src" / "esphome" / "core" / "defines.h").resolve()
    extra = {}
    if core_defines.is_file():
        core = set(DEFINE_LINE.findall(core_defines.read_text(encoding="utf-8")))
        for path in defines_chain(defines):
            if path == core_defines:
                continue
            for found in DEFINE_LINE.finditer(path.read_text(encoding="utf-8")):
                if found.group(1) not in core:
                    extra[found.group(1)] = found.group(0).strip()
    tests = core_header_tests((source_dir / "src").resolve()) if extra else {}
    tested = sorted(macro for macro in extra if macro in tests)
    for macro in tested:
        packages, headers = PACKAGE_ONLY_DEFINES.setdefault(macro, (set(), set()))
        packages.add(item["package"])
        headers.update(tests[macro])
    if not tested:
        if target.is_file():
            target.unlink()
        return None
    headers = sorted({header for macro in tested for header in tests[macro]})
    write_if_changed(
        target,
        "\n".join(
            [
                "#pragma once",
                f'#include "{defines.resolve().as_posix()}"',
                *(f"#undef {macro}" for macro in tested),
                *(f'#include "{header.as_posix()}"' for header in headers),
                *(extra[macro] for macro in tested),
                "",
            ]
        ),
    )
    return target


def prepare_package(item, source_dir: Path, cc):
    cpp_entry = donor(cc, source_dir, ".cpp")
    if cpp_entry is None:
        raise SystemExit("component_as_lib: no C++ compile command to take the flags from")
    cxx_args = command(cpp_entry)
    cxx = cxx_args[0]
    managed = managed_include_flags(source_dir)
    cxx_flags = ["-I" + item["include"], *strip_io(cxx_args[1:]), *managed]
    c_entry = donor(cc, source_dir, ".c")
    c_flags = ["-I" + item["include"], *strip_io(command(c_entry)[1:]), *managed] if c_entry else None
    gcc = tool(cxx, "gcc")
    sources = []
    source_root = Path(item.get("sources", source_dir / "src"))
    if "sources" in item:
        cxx_flags.insert(1, "-I" + str(source_root))
        if c_flags is not None:
            c_flags.insert(1, "-I" + str(source_root))
    for component in [*item["components"], *(["package_manager"] if item.get("manager_api") else [])]:
        directory = source_root / "esphome" / "components" / component
        if directory.is_dir():
            sources += sorted(p for p in directory.rglob("*") if p.suffix in (".cpp", ".c"))
    sources.append(Path(item["glue"]))
    obj_dir = source_dir / "component_libs" / f"{item['package']}.obj"
    obj_dir.mkdir(parents=True, exist_ok=True)
    objects = []
    jobs = []
    defines = Path(item["include"]) / "esphome" / "core" / "defines.h"
    defines_time = 0.0
    if defines.is_file():
        core_first = core_first_header(item, defines, source_dir)
        cxx_flags += ["-include", str(core_first or defines)]
        if c_flags is not None:
            c_flags += ["-include", str(defines)]
        chain = [defines]
        walked = 0
        while walked < len(chain):
            for included in re.findall(r'^#include "(/[^"]+)"', chain[walked].read_text(encoding="utf-8"), re.M):
                if Path(included).is_file() and Path(included) not in chain:
                    chain.append(Path(included))
            walked += 1
        if core_first is not None:
            chain.append(core_first)
        defines_time = max(path.stat().st_mtime for path in chain)
        digest = hashlib.sha256()
        for path in chain:
            digest.update(path.read_bytes())
        defines_flag = f"-DCOMPONENT_AS_LIB_DEFINES=0x{digest.hexdigest()[:16]}"
        cxx_flags += [defines_flag]
        if c_flags is not None:
            c_flags += [defines_flag]
    for index, source in enumerate(sources):
        obj = obj_dir / f"{index:03d}_{source.stem}.o"
        if obj.is_file() and obj.stat().st_mtime < defines_time:
            obj.unlink()
        if source.suffix == ".c":
            if c_flags is None:
                raise SystemExit(f"component_as_lib: no C compile command for {source}")
            cmd = [gcc, *c_flags, "-fPIC", "-c", str(source), "-o", str(obj)]
        else:
            cmd = [cxx, *cxx_flags, "-fPIC", "-c", str(source), "-o", str(obj)]
        jobs.append((cmd, None, source, obj))
        objects.append(str(obj))
    return {"item": item, "obj_dir": obj_dir, "jobs": jobs, "objects": objects, "cxx": cxx}


def package_link(build, source_dir: Path, exports=None):
    obj_dir, objects, cxx = build["obj_dir"], build["objects"], build["cxx"]
    package = build["item"]["package"]
    so = source_dir / "component_libs" / (f"{package}.so" if exports is not None else f"{package}.first.so")
    script = window_script(cxx, obj_dir, build.get("iram_as_code", False))
    link = [cxx, "-shared", "-fPIC", "-nostdlib", "-nostartfiles", "-Wl,--gc-sections", f"-Wl,-T,{script}",
            "-Wl,-z,max-page-size=16", "-Wl,-z,common-page-size=16", *NOTED_WRAPS, "-o", str(so), *objects]
    inputs = [*objects, script]
    if exports is not None:
        version = version_script(obj_dir, exports)
        link.insert(-len(objects) - 2, f"-Wl,--version-script={version}")
        inputs.append(version)
    return link, so, obj_dir, inputs


def tar_gz(members):
    buf = io.BytesIO()
    with gzip.GzipFile(fileobj=buf, mode="wb", mtime=0) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as tar:
            for name, data in members:
                info = tarfile.TarInfo(name)
                info.size = len(data)
                info.mode = 0o644
                tar.addfile(info, io.BytesIO(data))
    return buf.getvalue()


def ar(members):
    out = bytearray(b"!<arch>\n")
    for name, data in members:
        out += f"{name + '/':<16}{0:<12}{0:<6}{0:<6}{100644:<8}{len(data):<10}`\n".encode("ascii")
        out += data
        if len(data) % 2:
            out += b"\n"
    return bytes(out)


def idf_target(binary_dir: Path) -> str:
    sdkconfig = binary_dir / "config" / "sdkconfig.json"
    return json.loads(sdkconfig.read_text(encoding="utf-8"))["IDF_TARGET"]


def store_field_max(source_dir: Path, field: str) -> int:
    header = source_dir / "src" / "esphome" / "components" / "package_manager" / "package_store.h"
    found = re.search(rf"\bchar\s+{field}\[(\d+)\]\s*;", header.read_text(encoding="utf-8"))
    if found is None:
        raise SystemExit(f"component_as_lib: {header} names no size of StoreEntry::{field}")
    return int(found.group(1)) - 1


def manager_size(source_dir: Path, pattern: str, what: str) -> int:
    header = source_dir / "src" / "esphome" / "components" / "package_manager" / "package_manager.h"
    found = re.search(pattern, header.read_text(encoding="utf-8"))
    if found is None:
        raise SystemExit(f"component_as_lib: {header} names no size of {what}")
    return int(found.group(1)) - 1


def check_control(item, control: bytes, line_limit: int, control_limit: int) -> None:
    if len(control) > control_limit:
        raise SystemExit(f"component_as_lib: package {item['package']}: its control file has {len(control)} bytes, the "
                         f"device reads {control_limit} (PackageUnpack::control in package_manager.h)")
    for line in control.split(b"\n"):
        if len(line) > line_limit:
            raise SystemExit(f"component_as_lib: package {item['package']}: a control line has {len(line)} bytes, the "
                             f"device's index reader keeps {line_limit} (INDEX_LINE_SIZE in package_manager.h): "
                             f"{line[:80].decode('ascii', 'replace')}")


def check_depends(item, limit: int, name_limit: int) -> None:
    tokens = [dep.replace("-", "_") for dep in item.get("depends", [])]
    for name in [item["package"].replace("-", "_"), *(alt for token in tokens for alt in token.split("|"))]:
        if len(name) > name_limit:
            raise SystemExit(f"component_as_lib: package name {name} has {len(name)} characters, the device's package "
                             f"store entry holds {name_limit} (StoreEntry::name in package_store.h)")
    extra = [dep.replace("-", "_") for dep in item.get("soft", [])]
    for feature in filter(None, item.get("features", "").split(";")):
        for token in filter(None, feature.split("=")[3].split(",")):
            if token not in tokens and token not in extra:
                extra.append(token)
    text = ",".join(tokens) + (";" + ",".join(extra) if extra else "")
    if len(text) > limit:
        raise SystemExit(f"component_as_lib: package {item['package']}: its dependencies with all features need "
                         f"{len(text)} characters, the device's package store entry holds {limit} "
                         f"(StoreEntry::depends in package_store.h): {text}")


def depend_closure(names, by_package, alternatives: bool):
    seen, todo = set(), list(names)
    while todo:
        name = todo.pop()
        if name in seen:
            continue
        seen.add(name)
        for token in by_package.get(name, {}).get("depends", []):
            if "|" not in token or alternatives:
                todo += token.replace("-", "_").split("|")
    return seen


def optional_symbols(item, needs, exported, by_package):
    optional = set(item.get("optional", []))
    if not optional:
        return set()
    certain = {token.replace("-", "_") for token in item.get("depends", []) if "|" not in token} - optional
    hard = set().union(*(exported.get(name, set()) for name in depend_closure(certain, by_package, False)))
    soft = set().union(*(exported.get(name, set()) for name in depend_closure(optional, by_package, True)))
    return {name for name in needs if name in soft and name not in hard}


def weaken_symbols(path: Path, names) -> None:
    if not names:
        return
    data = bytearray(path.read_bytes())
    sections = elf_sections(data, 0)
    for _name, kind, offset, size, link, *_rest in sections:
        if kind != SHT_DYNSYM:
            continue
        strings = sections[link][2]
        for at in range(offset, offset + size, 16):
            name, _value, _size, info, _other, shndx = struct.unpack_from("<IIIBBH", data, at)
            start = strings + name
            if shndx == 0 and data[start : data.find(b"\0", start)].decode("latin-1") in names:
                data[at + 12] = (STB_WEAK << 4) | (info & 0xF)
    path.write_bytes(bytes(data))


def write_ipk(item, so: Path, needs, arch: str, out_dir: Path, internal=None, limits=None) -> Path:
    name = item["package"]
    package = name.replace("_", "-").lower()
    data = so.read_bytes()
    flash, psram, iram = layout(so)
    if internal is not None:
        iram = internal
    file_name = f"{name}.so"
    control = (
        f"Package: {package}\n"
        f"Version: {item['version']}\n"
        f"Architecture: {arch}\n"
        f"Installed-Size: {len(data)}\n"
        f"Description: {item.get('title') or 'ESPHome package ' + name}\n"
        f"Section: {item.get('section') or ('Libraries' if name.startswith(('lib_', 'comp_')) else 'Apps')}\n"
        f"ESPHome-ABI: {item['abi']}\n"
        f"ESPHome-Flash: {flash}\n"
        f"ESPHome-PSRAM: {psram}\n"
        f"ESPHome-IRAM: {iram}\n"
        + (f"Depends: {', '.join(item.get('depends', []))}"
           f"{'; ' + ', '.join(item['soft']) if item.get('soft') else ''}\n"
           if item.get("depends") or item.get("soft") else "")
        + (f"ESPHome-Features: {item['features']}\n" if item.get("features") else "")
        + ("ESPHome-Load: on-demand\n" if item.get("on_demand") else "")
        + ("ESPHome-Safe: yes\n" if item.get("safe") else "")
        + ("ESPHome-Keep: yes\n" if item.get("keep") else "")
        + ("ESPHome-Core: yes\n" if item.get("core") else "ESPHome-Core: board\n" if item.get("board") else "")
        + (f"ESPHome-Icon: {ord(item['icon']):X}\n" if item.get("icon") else "")
        + (f"ESPHome-Tile: {item['tile']}\n" if item.get("tile") else "")
        + (f"ESPHome-Settings: {item['settings_page']}\n" if item.get("settings_page") else "")
        + (f"ESPHome-Credits: {item['credits']}\n" if item.get("credits") else "")
    ).encode("ascii")
    if limits is not None:
        check_control(item, control, *limits)
    sums = f"{hashlib.sha256(data).hexdigest()}  ./{file_name}\n".encode("ascii")
    optional_ids = set(item.get("optional_ids", []))
    ids = [entry for entry in item["ids"] if entry.split(" ")[0] not in optional_ids]
    picture = [("./tile.jpg", Path(item["tile_image"]).read_bytes())] if item.get("tile_image") else []
    control_tar = tar_gz(
        [
            ("./control", control),
            ("./sha256sums", sums),
            ("./needs", ("\n".join(needs) + "\n").encode("ascii")),
            ("./ids", ("\n".join(ids) + "\n").encode("ascii")),
            ("./options", ("\n".join(item.get("options", [])) + "\n").encode("utf-8")),
            *picture,
        ]
    )
    data_tar = tar_gz([(f"./{file_name}", data)])
    ipk = out_dir / f"{package}_{item['version']}_{arch}.ipk"
    ipk.write_bytes(ar([("debian-binary", b"2.0\n"), ("control.tar.gz", control_tar), ("data.tar.gz", data_tar)]))
    return ipk


def object_path(entry):
    out = entry.get("output")
    if not out:
        args = command(entry)
        out = args[args.index("-o") + 1] if "-o" in args[:-1] else None
    if not out:
        return None
    path = Path(out)
    if not path.is_absolute():
        path = Path(entry.get("directory", "")) / path
    return path.resolve()


NINJA_SPLIT = re.compile(r"(?<!\$)[\s|]+")


@functools.cache
def linked_archives(binary_dir: Path) -> frozenset:
    listed = set()
    with (binary_dir / "build.ninja").open(encoding="utf-8") as ninja:
        for line in ninja:
            if ".a" in line:
                listed.update(token for token in NINJA_SPLIT.split(line) if token.endswith(".a"))
    paths = (Path(re.sub(r"\$(.)", r"\1", token)) for token in listed)
    return frozenset(path.resolve() for path in paths if path.is_absolute())


def prebuilt_archives(roots, binary_dir: Path) -> list[Path]:
    # Only the build knows a component's variant for this chip revision and IDF
    roots = [root.resolve() for root in roots]
    return sorted(path for path in linked_archives(binary_dir) if any(path.is_relative_to(root) for root in roots))


def archive_index(nm: str, binary_dir: Path, cc, source_dir: Path):
    by_name = {}
    for index, entry in enumerate(cc):
        obj = object_path(entry)
        if obj is not None:
            by_name.setdefault(obj.name, []).append((obj, index))
    defs, undefined = {}, {}
    line_re = re.compile(r"^(.*)\[(.*)\]: (\S+) (\S)")
    built = sorted((binary_dir / "esp-idf").rglob("*.a"))
    prebuilt = set(prebuilt_archives(source_roots(source_dir), binary_dir))
    for archive in [*built, *sorted(prebuilt)]:
        root = archive.parent.resolve()
        result = subprocess.run([nm, "-A", "-P", str(archive)], capture_output=True, text=True)
        for line in result.stdout.splitlines():
            match = line_re.match(line)
            if match is None:
                continue
            member, name, kind = match.group(2), match.group(3), match.group(4)
            key = (str(archive), member)
            if kind in "Uwv":
                undefined.setdefault(key, set()).add(name)
                continue
            if not kind.isupper() or not IDENT.match(name):
                continue
            if name in defs and defs[name][3] not in "WV":
                continue
            sources = [i for obj, i in by_name.get(member, []) if obj.is_relative_to(root)]
            source = sources[0] if len(sources) == 1 and archive not in prebuilt else None
            defs[name] = (str(archive), member, source, kind, archive in prebuilt)
    return defs, undefined


CORE_ONLY_ARCHIVES = ("libesp_eth.a",)


def packageable(found) -> bool:
    return (found is not None and (found[2] is not None or found[4])
            and not Path(found[0]).name.startswith(CORE_ONLY_ARCHIVES))


def core_members(defs, core_syms):
    return {(found[0], found[1]) for name, found in defs.items() if name in core_syms}


def internal_placements(binary_dir: Path):
    sections = binary_dir / "esp-idf" / "esp_system" / "ld" / "sections.ld"
    found = []
    if not sections.is_file():
        return found
    internal = False
    for line in sections.read_text(encoding="utf-8", errors="replace").splitlines():
        head = re.match(r"^  (\.\S+)\s*(\(NOLOAD\))?\s*:", line)
        if head is not None:
            internal = not head.group(1).startswith(".flash")
            continue
        if internal:
            found += re.findall(r"\*(lib[\w.+-]*\.a):([\w.+-]*)", line)
    return found


def pin_check(binary_dir: Path):
    placements = internal_placements(binary_dir)
    cache = {}

    def sections_of(archive):
        if archive not in cache:
            with mapped(archive) as data:
                cache[archive] = {member for member, base in archive_members(data) if object_pinned(data, base)}
        return cache[archive]

    def pinned(archive, member):
        name = Path(archive).name
        if any(lib == name and member.startswith(obj) for lib, obj in placements):
            return True
        return member in sections_of(archive)

    return pinned


def flash_only(defs, undefined, pinned, root, core_syms=frozenset()):
    seen, queue = set(), [root]
    while queue:
        name = queue.pop()
        if name in core_syms:
            continue
        found = defs.get(name)
        if found is None:
            continue
        if not packageable(found):
            return False
        key = (found[0], found[1])
        if key in seen:
            continue
        if pinned(*key):
            return False
        seen.add(key)
        queue += undefined.get(key, ())
    return True


def core_elf(binary_dir: Path) -> Path:
    description = json.loads((binary_dir / "project_description.json").read_text(encoding="utf-8"))
    return binary_dir / description["app_elf"]


def merged_groups(groups, edges):
    order, low, stack, on_stack, result = {}, {}, [], set(), []

    def visit(node):
        order[node] = low[node] = len(order)
        stack.append(node)
        on_stack.add(node)
        for other in edges.get(node, ()):
            if other not in order:
                visit(other)
                low[node] = min(low[node], low[other])
            elif other in on_stack:
                low[node] = min(low[node], order[other])
        if low[node] == order[node]:
            component = []
            while True:
                top = stack.pop()
                on_stack.discard(top)
                component.append(top)
                if top == node:
                    break
            result.append(sorted(component))

    for node in sorted(groups):
        if node not in order:
            visit(node)
    return result


WINDOW_BASE = 0x4A000000
CORE_WINDOW_BASE = 0x4A800000
WINDOW_LIMIT = 0x4B000000
MMU_PAGE = 0x10000


def window_linker_script(window: int) -> str:
    return "\n".join([
        "ENTRY(package_window)",
        "PHDRS { code PT_LOAD FILEHDR PHDRS FLAGS(5); data PT_LOAD FLAGS(6); }",
        "SECTIONS {",
        f"  . = {window:#x} + SIZEOF_HEADERS;",
        "  .text : { KEEP(*(.window_descriptor)) *(.text .text.* .literal .literal.*) } :code",
        "  .rodata : { *(.rodata .rodata.* .srodata .srodata.* .sdata2 .sdata2.*) } :code",
        "  .init_array : { __window_init_start = .; KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array))"
        " __window_init_end = .; } :code",
        "  .fini_array : { __window_fini_start = .; KEEP(*(SORT(.fini_array.*))) KEEP(*(.fini_array))"
        " __window_fini_end = .; } :code",
        "  . = ALIGN(0x10000);",
        "  .data : { *(.data .data.* .sdata .sdata.*) } :data",
        "  .bss : { *(.bss .bss.* .sbss .sbss.* COMMON) } :data",
        "  /DISCARD/ : { *(.eh_frame .eh_frame_hdr .comment .note .note.* .riscv.attributes .debug*) }",
        "}",
        "",
    ])


def window_glue(abi_header: Path, window_header: Path, exports) -> str:
    lines = [
        f'#include "{abi_header.as_posix()}"',
        f'#include "{window_header.as_posix()}"',
        '__attribute__((visibility("hidden"))) void *__dso_handle = &__dso_handle;',
        "extern void (*const __window_init_start[])(void);",
        "extern void (*const __window_init_end[])(void);",
        "extern void (*const __window_fini_start[])(void);",
        "extern void (*const __window_fini_end[])(void);",
    ]
    lines += [f'extern char window_export_{i}[] __asm__("{name}");' for i, name in enumerate(exports)]
    lines.append("static const package_window_export_t window_exports[] = {")
    lines += [f'  {{"{name}", window_export_{i}}},' for i, name in enumerate(exports)] or ["  {0, 0},"]
    lines += [
        "};",
        "static uint32_t window_init(const void *host) {",
        "  const module_host_api_t *api = (const module_host_api_t *) host;",
        "  return api != 0 && api->abi_version == ESPHOME_MODULE_ABI_VERSION ? ESPHOME_MODULE_ABI_VERSION : 0;",
        "}",
        "static uint32_t window_stop(void) { return 1; }",
        "static void window_deinit(void) {",
        "  for (void (*const *fn)(void) = __window_fini_end; fn != __window_fini_start;)",
        "    (*--fn)();",
        "}",
        '__attribute__((used, section(".window_descriptor"))) const package_window_t package_window = {',
        "  PACKAGE_WINDOW_MAGIC, ESPHOME_MODULE_ABI_VERSION, window_init, window_stop, window_deinit,",
        f"  __window_init_start, __window_init_end, window_exports, {len(exports)}u,",
        "};",
        "",
    ]
    return "\n".join(lines)


def segments_end(path: Path) -> int:
    data = path.read_bytes()
    phoff = struct.unpack_from("<I", data, 28)[0]
    phentsize, phnum = struct.unpack_from("<HH", data, 42)
    end = 0
    for i in range(phnum):
        p_type, _offset, p_vaddr, _paddr, _filesz, p_memsz = struct.unpack_from("<IIIIII", data, phoff + i * phentsize)
        if p_type == 1:
            end = max(end, p_vaddr + p_memsz)
    return end


def build_windows(source_dir: Path, binary_dir: Path, cc, nm: str, core: Path, defs, undefined, groups, source_of,
                  missing_of, wanted, owner, abi, taken):
    if not groups:
        return []
    libs = source_dir / "component_libs"
    cpp_entry = donor(cc, source_dir, ".cpp")
    c_entry = donor(cc, source_dir, ".c")
    cxx = command(cpp_entry)[0]
    gcc = tool(cxx, "gcc")
    ar_tool = tool(cxx, "ar")
    c_flags = strip_io(command(c_entry)[1:]) if c_entry else strip_io(command(cpp_entry)[1:])
    headers = source_dir / "src" / "esphome" / "components" / "package_manager"
    needed = set()
    for names in missing_of.values():
        needed |= set(names)
    for key in wanted:
        needed |= set(undefined.get(key, ()))
    window = WINDOW_BASE
    built = []
    for group in groups:
        members = set(group)
        stems = sorted({Path(archive).stem.removeprefix("lib") for archive, _member in group})
        name = free_package_name("_".join(stems), taken)
        obj_dir = libs / f"{name}.obj"
        obj_dir.mkdir(parents=True, exist_ok=True)
        objects, digest = [], hashlib.sha256()
        for archive, member in group:
            digest.update(f"{archive}:{member}\n".encode())
            if (archive, member) in source_of:
                objects.append(str(object_path(cc[source_of[(archive, member)]])))
                continue
            target = obj_dir / Path(archive).stem
            target.mkdir(exist_ok=True)
            result = subprocess.run([ar_tool, "x", archive, member], cwd=target, capture_output=True, text=True)
            if result.returncode != 0:
                raise SystemExit(f"component_as_lib: extracting {member} from {archive} failed:\n{result.stderr}")
            objects.append(str(target / member))
        exports = sorted(n for n in needed if n in defs and (defs[n][0], defs[n][1]) in members)
        glue = libs / f"{name}.window.c"
        write_if_changed(glue, window_glue(headers / "module_abi.h", headers / "package_window.h", exports))
        glue_obj = obj_dir / "window.o"
        compile_all([([gcc, *c_flags, "-c", str(glue), "-o", str(glue_obj)], None, glue, glue_obj)], obj_dir)
        script = obj_dir / "window.ld"
        write_if_changed(script, window_linker_script(window))
        so = libs / f"{name}.so"
        arch = [flag for flag in expand_responses(c_flags)
                if flag.startswith(("-march", "-mabi", "-mcmodel", "-specs", "--specs"))]
        link = [cxx, *arch, "-nostdlib", "-nostartfiles", "-static", "-Wl,--gc-sections", "-Wl,--no-relax",
                "-Wl,--allow-multiple-definition", "-T", str(script), f"-Wl,--just-symbols={core}", "-o", str(so),
                *objects, str(glue_obj),
                "-Wl,--start-group", "-lstdc++", "-lm", "-lc", "-lgcc", "-Wl,--end-group"]
        result = subprocess.run(link, capture_output=True, text=True)
        if result.returncode != 0:
            raise SystemExit(f"component_as_lib: link window {so.name} failed:\n{failure(obj_dir, so, result.stderr)}")
        end = (segments_end(so) + MMU_PAGE - 1) // MMU_PAGE * MMU_PAGE
        if end > CORE_WINDOW_BASE:
            raise SystemExit(f"component_as_lib: package windows exceed {WINDOW_BASE:#x}-{CORE_WINDOW_BASE:#x}")
        print(f"component_as_lib: window package {name} at {window:#x}-{end:#x} ({len(group)} members, "
              f"{len(exports)} exports)")
        window = end
        write_if_changed(libs / f"{name}.needs", "\n")
        for symbol in exports:
            owner.setdefault(symbol, name)
        built.append({
            "package": name,
            "version": "0+" + digest.hexdigest()[:8],
            "title": "Library " + ", ".join(stems),
            "ids": [],
            "options": [],
            "abi": abi,
            "depends": [],
        })
    return built


def write_file_ipk(item, files, arch: str, out_dir: Path, psram: int) -> Path:
    package = item["package"].replace("_", "-").lower()
    control = (
        f"Package: {package}\n"
        f"Version: {item['version']}\n"
        f"Architecture: {arch}\n"
        f"Installed-Size: {sum(len(data) for _name, data in files)}\n"
        f"Description: {item.get('title') or package}\n"
        f"Section: {item.get('section', 'Apps')}\n"
        f"ESPHome-ABI: {item['abi']}\n"
        f"ESPHome-Install: file\n"
        f"ESPHome-PSRAM: {psram}\n"
        + (f"Depends: {', '.join(item['depends'])}\n" if item.get("depends") else "")
    ).encode("ascii")
    sums = "".join(f"{hashlib.sha256(data).hexdigest()}  ./{name}\n" for name, data in files).encode("ascii")
    control_tar = tar_gz([
        ("./control", control),
        ("./sha256sums", sums),
        ("./needs", b"\n"),
        ("./ids", b"\n"),
        ("./options", b"\n"),
    ])
    data_tar = tar_gz([(f"./{name}", data) for name, data in files])
    ipk = out_dir / f"{package}_{item['version']}_{arch}.ipk"
    ipk.write_bytes(ar([("debian-binary", b"2.0\n"), ("control.tar.gz", control_tar), ("data.tar.gz", data_tar)]))
    return ipk


def build_core_files(source_dir: Path, binary_dir: Path, cc, files, core: Path, arch: str, out_dir: Path):
    if not files:
        return
    libs = source_dir / "component_libs"
    c_entry = donor(cc, source_dir, ".c") or donor(cc, source_dir, ".cpp")
    c_flags = strip_io(command(c_entry)[1:])
    gcc = tool(command(c_entry)[0], "gcc")
    cxx = tool(command(c_entry)[0], "g++")
    strip = tool(command(c_entry)[0], "strip")
    arch_flags = [flag for flag in expand_responses(c_flags)
                  if flag.startswith(("-march", "-mabi", "-mcmodel", "-specs", "--specs"))]
    archives = [str(path) for path in sorted((binary_dir / "esp-idf").rglob("*.a"))]
    headers = source_dir / "src" / "esphome" / "components" / "package_manager"
    window = CORE_WINDOW_BASE
    for item in files:
        if "core" not in item:
            continue
        name = item["package"]
        split = json.loads((libs / f"{name}.core.json").read_text(encoding="utf-8"))
        obj_dir = libs / f"{name}.obj"
        obj_dir.mkdir(parents=True, exist_ok=True)
        export = item["core"]["export"]
        glue = libs / f"{name}.window.c"
        write_if_changed(glue, window_glue(headers / "module_abi.h", headers / "package_window.h",
                                           [export, *item["core"].get("hooks", [])]))
        glue_obj = obj_dir / "window.o"
        compile_all([([gcc, *c_flags, "-c", str(glue), "-o", str(glue_obj)], None, glue, glue_obj)], obj_dir)
        script = obj_dir / "window.ld"
        write_if_changed(script, window_linker_script(window))
        so = libs / f"{name}.so"
        link = [cxx, *arch_flags, "-nostdlib", "-nostartfiles", "-static", "-Wl,--gc-sections", "-Wl,--no-relax",
                "-Wl,--allow-multiple-definition", "-T", str(script), f"-Wl,--just-symbols={core}", "-o", str(so),
                *split["code"], str(glue_obj), "-Wl,--start-group", *archives, "-lstdc++", "-lm", "-lc", "-lgcc",
                "-Wl,--end-group"]
        result = subprocess.run(link, capture_output=True, text=True)
        if result.returncode != 0:
            raise SystemExit(f"component_as_lib: link core {so.name} failed:\n{failure(obj_dir, so, result.stderr)}")
        end = (segments_end(so) + MMU_PAGE - 1) // MMU_PAGE * MMU_PAGE
        if end > WINDOW_LIMIT:
            raise SystemExit(f"component_as_lib: core windows exceed {CORE_WINDOW_BASE:#x}-{WINDOW_LIMIT:#x}")
        stripped = libs / f"{name}.stripped.so"
        result = subprocess.run([strip, "--strip-all", "-o", str(stripped), str(so)], capture_output=True, text=True)
        if result.returncode != 0:
            raise SystemExit(f"component_as_lib: strip {so.name} failed:\n{result.stderr[-2000:]}")
        image = stripped.read_bytes()
        _flash, psram, _iram = layout(stripped)
        item["version"] = "0+" + hashlib.sha256(image).hexdigest()[:8]
        payload = [(item["core"]["file"], image)]
        payload += [(file_name, Path(path).read_bytes()) for file_name, path in sorted(item.get("files", {}).items())]
        ipk = write_file_ipk(item, payload, arch, out_dir, psram)
        print(f"component_as_lib: core {name} {item['version']} at {window:#x}-{end:#x} "
              f"({len(split['code'])} objects, {len(split['internal'])} kept in the firmware, file {len(image)} B, "
              f"PSRAM {psram}) -> {ipk}")
        window = end


def build_lib_packages(source_dir: Path, binary_dir: Path, cc, nm: str, items, provided, abi, taken):
    libs = source_dir / "component_libs"
    core = core_elf(binary_dir)
    core_syms = set(global_symbols(nm, core))
    defs, undefined = archive_index(nm, binary_dir, cc, source_dir)
    in_core = core_members(defs, core_syms)

    def packaged(name):
        found = defs.get(name)
        return (name not in core_syms and name not in provided and packageable(found)
                and (found[0], found[1]) not in in_core)

    def key_of(name):
        return defs[name][0], defs[name][1]

    members = {}
    links = {}
    queue = []
    missing_of = {}
    for item in items:
        needs_file = libs / f"{item['package']}.needs"
        needs = needs_file.read_text(encoding="utf-8").split() if needs_file.is_file() else []
        missing_of[item["package"]] = sorted(name for name in needs if packaged(name))
        queue += missing_of[item["package"]]
    while queue:
        key = key_of(queue.pop())
        if key in members:
            continue
        members[key] = True
        for name in undefined.get(key, ()):
            if packaged(name):
                other = key_of(name)
                links.setdefault(key, set()).add(other)
                links.setdefault(other, set()).add(key)
                queue.append(name)
    if not members:
        return []
    prebuilt_keys = {(found[0], found[1]) for found in defs.values() if found[4]}
    prebuilt_members = {key for key in members if key in prebuilt_keys}
    window_groups, seen = [], set()
    for start in sorted(prebuilt_members):
        if start in seen:
            continue
        group, todo = set(), [start]
        while todo:
            key = todo.pop()
            if key in group:
                continue
            group.add(key)
            todo += list(links.get(key, ()))
        seen |= group
        window_groups.append(sorted(group))
    windowed = set().union(*window_groups) if window_groups else set()
    source_of = {}
    for found in defs.values():
        if found[2] is not None:
            source_of[(found[0], found[1])] = found[2]
    wanted = {key: source_of[key] for key in members if key not in windowed}
    owner = {}
    built = build_windows(source_dir, binary_dir, cc, nm, core, defs, undefined, window_groups, source_of,
                          missing_of, wanted, owner, abi, taken)
    if not wanted:
        for item in items:
            extra = {owner[n].replace("_", "-") for n in missing_of.get(item["package"], []) if n in owner}
            item["depends"] = [*item.get("depends", []), *sorted(extra - set(item.get("depends", [])))]
        return built
    archives = {}
    for archive, member in wanted:
        archives.setdefault(archive, []).append(member)
    edges = {}
    for (archive, member) in wanted:
        for name in undefined.get((archive, member), ()):
            if packaged(name) and defs[name][0] != archive:
                edges.setdefault(archive, set()).add(defs[name][0])
    cpp_entry = donor(cc, source_dir, ".cpp")
    c_entry = donor(cc, source_dir, ".c")
    cxx = command(cpp_entry)[0]
    gcc = tool(cxx, "gcc")
    c_flags = strip_io(command(c_entry)[1:]) if c_entry else strip_io(command(cpp_entry)[1:])
    abi_header = source_dir / "src" / "esphome" / "components" / "package_manager" / "module_abi.h"
    demanded = set()
    for names in missing_of.values():
        demanded |= set(names)
    groups = list(merged_groups(archives, edges))
    group_of = {(archive, member): index for index, group in enumerate(groups) for archive in group
                for member in archives[archive]}
    for key in wanted:
        demanded |= {name for name in undefined.get(key, ()) if name in defs and key_of(name) in group_of
                     and group_of[key_of(name)] != group_of[key]}
    for group in groups:
        group_keys = {(archive, member) for archive in group for member in archives[archive]}
        lib_exports = {n for n in demanded if n in defs and key_of(n) in group_keys} | set(MODULE_SYMBOLS)
        stems = [Path(archive).stem.removeprefix("lib") for archive in group]
        name = free_package_name("_".join(stems), taken)
        obj_dir = libs / f"{name}.obj"
        obj_dir.mkdir(parents=True, exist_ok=True)
        jobs, objects, digest = [], [], hashlib.sha256()
        for archive in group:
            for member in sorted(archives[archive]):
                entry = cc[wanted[(archive, member)]]
                args = command(entry)
                source = Path(entry["file"])
                if not source.is_absolute():
                    source = Path(entry.get("directory", "")) / source
                obj = obj_dir / f"{len(objects):04d}_{member}"
                jobs.append(([args[0], *strip_io(args[1:]), "-fPIC", "-c", str(source), "-o", str(obj)],
                             entry.get("directory") or None, source, obj))
                objects.append(str(obj))
                digest.update(f"{archive}:{member}\n".encode())
        glue = libs / f"{name}.glue.c"
        write_if_changed(glue, lib_glue(abi_header))
        digest.update(LIB_GLUE.encode())
        glue_obj = obj_dir / "glue.o"
        jobs.append(([gcc, *c_flags, "-fPIC", "-c", str(glue), "-o", str(glue_obj)], None, glue, glue_obj))
        objects.append(str(glue_obj))
        compile_all(jobs, obj_dir)
        so = libs / f"{name}.so"
        script = window_script(cxx, obj_dir)
        link = [cxx, "-shared", "-fPIC", "-nostdlib", "-nostartfiles", "-Wl,--gc-sections", f"-Wl,-T,{script}",
                "-Wl,-z,max-page-size=16", "-Wl,-z,common-page-size=16", *LIB_NOTED_WRAPS,
                f"-Wl,--version-script={version_script(obj_dir, lib_exports)}",
                "-o", str(so), *objects]
        result = subprocess.run(link, capture_output=True, text=True)
        if result.returncode != 0:
            raise SystemExit(f"component_as_lib: link {so.name} failed:\n{failure(obj_dir, so, result.stderr)}")
        needs = [n for n in undefined_symbols(nm, so) if IDENT.match(n)]
        write_if_changed(libs / f"{name}.needs", "\n".join(needs) + "\n")
        for symbol in global_symbols(nm, so):
            owner.setdefault(symbol, name)
        built.append({
            "package": name,
            "version": "0+" + digest.hexdigest()[:8],
            "title": "Library " + ", ".join(stems),
            "ids": [],
            "options": [],
            "abi": abi,
            "needs_list": needs,
        })
    for lib in built:
        lib["depends"] = sorted({owner[n].replace("_", "-") for n in lib.pop("needs_list", []) if n in owner} -
                                {lib["package"].replace("_", "-")})
    for item in items:
        extra = {owner[n].replace("_", "-") for n in missing_of.get(item["package"], []) if n in owner}
        item["depends"] = [*item.get("depends", []), *sorted(extra - set(item.get("depends", [])))]
    return built


def lib_package_name(stem: str) -> str:
    return "lib_" + re.sub(r"\W", "_", stem)[:19]


def free_package_name(stem: str, taken: set) -> str:
    base = name = lib_package_name(stem)
    number = 2
    while name in taken:
        name = f"{base[:21]}_{number}"
        number += 1
    taken.add(name)
    return name


def in_base(libs: Path):
    path = libs / "libs_in_base.json"
    return set(json.loads(path.read_text(encoding="utf-8"))) if path.is_file() else set()


INTERNAL_SECTIONS = (".spm", ".iram", ".dram", ".tcm", ".rtc")
FIRMWARE_SECTIONS = (*INTERNAL_SECTIONS, ".tbss", ".tdata")


def core_objects(item, cc):
    sources = item["core"]["sources"]
    found = []
    for entry in cc:
        file = Path(entry.get("file", ""))
        if not file.is_absolute():
            file = Path(entry.get("directory", "")) / file
        path = str(file.resolve())
        if any(path == source or path.startswith(source.rstrip("/\\") + os.sep) for source in sources):
            obj = object_path(entry)
            if obj is not None and obj.is_file():
                found.append(obj)
    return sorted(set(found))


def internal_object(obj: Path) -> bool:
    with mapped(obj) as data:
        return object_pinned(data, 0)


def core_split(item, cc, nm: str, libs: Path):
    objects = core_objects(item, cc)
    internal = [obj for obj in objects if internal_object(obj)]
    code = [obj for obj in objects if obj not in internal]
    defined = set()
    for obj in code:
        defined |= set(global_symbols(nm, obj))
    needs = set()
    for obj in code:
        needs |= {name for name in undefined_symbols(nm, obj) if IDENT.match(name)}
    needs -= defined
    kept = set()
    for obj in internal:
        kept |= set(global_symbols(nm, obj))
    write_if_changed(libs / f"{item['package']}.core.json",
                     json.dumps({"code": [str(obj) for obj in code], "internal": [str(obj) for obj in internal]}))
    return needs & kept


def generated_core_names(cc, nm: str, source_dir: Path) -> set:
    main = (source_dir / "src" / "main.cpp").resolve()
    saved = source_dir / "component_libs" / "generated_names.json"
    obj = None
    for entry in cc:
        file = Path(entry.get("file", ""))
        if not file.is_absolute():
            file = Path(entry.get("directory", "")) / file
        if file.resolve() == main:
            obj = object_path(entry)
            break
    if obj is not None and obj.is_file() and obj.stat().st_mtime >= main.stat().st_mtime:
        names = set(global_symbols(nm, obj, absolute=False))
        write_if_changed(saved, json.dumps(sorted(names)))
        return names
    if saved.is_file():
        return set(json.loads(saved.read_text(encoding="utf-8")))
    if obj is not None and obj.is_file():
        return set(global_symbols(nm, obj, absolute=False))
    print(f"component_as_lib: WARNING: no built {main.name} object and no saved list: the core's generated names "
          "are taken at the table step", flush=True)
    return set()


def refuse_in_base(item, reason: str) -> None:
    if item.get("declared"):
        raise SystemExit(f"component_as_lib: {item['package']} ({item['lib']}) is declared as a library package "
                         f"(PACKAGE_LIBS), but {reason}")


def image_members(map_file: Path) -> set:
    text = map_file.read_text(encoding="utf-8", errors="replace")
    text = text[max(text.find("Linker script and memory map"), 0):]
    return {(found.group(3), found.group(4)) for found in IMAGE_MEMBER.finditer(text)
            if int(found.group(1), 16) and int(found.group(2), 16)}


IMAGE_MEMBER = re.compile(r"0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)/lib[^/\s()]+\.a\(([^)\s]+)\)")


def check_declared(source_dir: Path, binary_dir: Path, cc, items) -> None:
    declared = [item for item in items if item.get("declared")]
    map_file = core_elf(binary_dir).with_suffix(".map")
    if not declared or not map_file.is_file():
        return
    linked = image_members(map_file)
    problems = []
    for item in declared:
        objects = [object_path(entry) for _index, entry, _source in item_entries(item, source_dir, cc)]
        keys = {(obj.relative_to(binary_dir).as_posix().split("/CMakeFiles/")[0], obj.name) for obj in objects
                if obj is not None and obj.is_relative_to(binary_dir)}
        double = sorted(name for _folder, name in keys & linked)
        if double:
            problems.append(f"{item['package']}: {', '.join(double[:6])}{', ...' if len(double) > 6 else ''}")
    if problems:
        raise SystemExit("component_as_lib: the firmware image holds a second copy of library packages: "
                         + "; ".join(problems))


def prelink(source_dir: Path, binary_dir: Path, items):
    cc = load_compile_commands(binary_dir, source_dir)
    nm = tool(command(cc[0])[0], "nm")
    generated = generated_core_names(cc, nm, source_dir)
    libs = source_dir / "component_libs"
    provided, thread_local, needed = set(), set(), set()
    for item in items:
        if item.get("kind") == "file" and "core" in item:
            needed |= core_split(item, cc, nm, libs)
    items = [item for item in items if item.get("kind") != "file"]
    kept_in_base = []
    pic_in_base = []
    builds = []
    kept_needs = set()
    for item in items:
        if "lib" in item:
            build = prepare_lib(item, source_dir, binary_dir, cc)
            if build == "empty":
                kept_in_base.append(item["package"])
                print(f"component_as_lib: lib {item['lib']} compiles no sources here (an empty IDF component): "
                      "nothing to package")
                continue
            if "refused" in build:
                refuse_in_base(item, "it has prebuilt archives")
                kept_in_base.append(item["package"])
                kept_needs |= objects_needs(nm, build["refused"])
                root = lib_dir(item, source_dir)
                if lib_is_pic(source_dir, root, lib_entries(cc, root)):
                    pic_in_base.append(root.name)
                print(f"component_as_lib: lib {item['lib']} is not position independent (prebuilt archives): kept in "
                      "base until the installer relocates package code")
                continue
        else:
            build = prepare_package(item, source_dir, cc)
            build["iram_as_code"] = iram_as_code(item, binary_dir)
        builds.append(build)
    report_package_only_defines(source_dir)
    compile_groups([(build["obj_dir"], build["jobs"]) for build in builds])
    lib_builds = [build for build in builds if "lib" in build["item"]]
    emulate_thread_local(libs, lib_builds)
    for build in [build for build in lib_builds if build["emulated"]]:
        objects = [Path(obj) for obj in build["objects"]]
        emulated = {obj: str(job[3]) for obj, job in build["emulated"].items()}
        if left := thread_local_refused(nm, list(emulated.values()), thread_local_names(emulated)):
            reason = f"its thread-local storage cannot be emulated ({', '.join(left)})"
            refuse_in_base(build["item"], reason)
            builds.remove(build)
            kept_in_base.append(build["item"]["package"])
            if build["listed"]:
                pic_in_base.append(build["listed"])
            kept_needs |= objects_needs(nm, objects)
            print(f"component_as_lib: lib {build['item']['lib']} is kept in base: {reason}")
            continue
        build["objects"] = [*(emulated.get(obj, obj) for obj in build["objects"]), str(build["tls_glue"])]
        build["sources"] = {emulated.get(obj, obj): job for obj, job in build["sources"].items()}
        print(f"component_as_lib: lib {build['item']['lib']}: its thread-local storage is emulated in the package "
              f"({len(emulated)} of {len(build['sources'])} files)")
    moved = True
    shared_code = set()
    while moved and kept_needs:
        moved = False
        for build in [build for build in builds if "lib" in build["item"]]:
            objects = [Path(obj) for obj in build["objects"]]
            sources = [obj for obj in objects if obj.is_file() and obj.name != "glue.o"]
            if objects_symbols(nm, sources, False) & kept_needs:
                shared = needed_objects(nm, sources, kept_needs)
                if not any(object_has_state(obj) for obj in shared):
                    more = objects_needs(nm, [*shared, build["obj_dir"] / "glue.o"]) - kept_needs
                    moved = moved or bool(more)
                    kept_needs |= more
                    if build["item"]["package"] not in shared_code:
                        shared_code.add(build["item"]["package"])
                        print(f"component_as_lib: lib {build['item']['lib']} stays a package: a lib kept in base needs "
                              f"only its code without state ({', '.join(obj.stem for obj in shared)})")
                    continue
                refuse_in_base(build["item"], "a library kept in the firmware needs it")
                builds.remove(build)
                kept_in_base.append(build["item"]["package"])
                if build["listed"]:
                    pic_in_base.append(build["listed"])
                kept_needs |= objects_needs(nm, objects)
                moved = True
                print(f"component_as_lib: lib {build['item']['lib']} is needed by a lib kept in base: kept in base "
                      "too (one copy of its code and state)")
    copy_shared_sources(nm, [build for build in builds if "lib" in build["item"]])
    packaged_file = libs / PACKAGED_LIBS_FILE
    before = set(packaged_file.read_text(encoding="utf-8").split()) if packaged_file.is_file() else set()
    packaged = {lib_dir(build["item"], source_dir).name for build in builds
                if "lib" in build["item"] and not build["item"].get("declared")}
    declared = {root.name for item in items if item.get("declared") for root in item_roots(item, source_dir)}
    write_if_changed(packaged_file, "".join(f"{name}\n" for name in sorted(packaged)))
    if pic_in_base:
        drop_pic_libs(source_dir, pic_in_base, "is kept in the firmware")
    returned = sorted(before - packaged - declared)
    if returned:
        raise SystemExit(
            f"component_as_lib: {', '.join(returned)}: no library package any more, but this firmware link was set up "
            f"without its forced symbols (-u, {PACKAGED_LIBS_FILE}). The list is updated, the next build links them "
            "into the firmware again. Start the build again."
        )

    links =[lib_link(build, source_dir) if "lib" in build["item"] else package_link(build, source_dir)
             for build in builds]
    try:
        link_all(links)
    except SystemExit as error:
        failed = [build["listed"] for build in builds
                  if build.get("listed") and f"link {build['item']['package']}.so failed" in str(error)]
        if failed:
            unlist_pic_libs(source_dir, failed)
        raise
    first = {}
    for build, (_link, so, _obj_dir, _inputs) in zip(builds, links):
        first[build["item"]["package"]] = (build, so, set(undefined_symbols(nm, so)), set(global_symbols(nm, so)))
    final = []
    for package, (build, so, needs_first, defined) in first.items():
        if "lib" not in build["item"]:
            others = set()
            for other, entry in first.items():
                if other != package:
                    others |= entry[2]
            final.append(package_link(build, source_dir,
                                      ((defined & others) - generated) | (defined & set(MODULE_SYMBOLS))))
    link_all(final)
    by_lib, by_package = set(), set()
    for build, *_rest in first.values():
        item = build["item"]
        so = libs / f"{item['package']}.so"
        needs = [name for name in undefined_symbols(nm, so) if IDENT.match(name)]
        write_if_changed(libs / f"{item['package']}.needs", "\n".join(needs) + "\n")
        provided |= set(global_symbols(nm, so, absolute=False))
        thread_local |= thread_local_symbols(so)
        needed |= set(needs)
        (by_lib if "lib" in item else by_package).update(needs)
    write_if_changed(libs / "libs_in_base.json", json.dumps(kept_in_base))
    names = sorted(needed - (provided - generated) - thread_local)
    write_if_changed(libs / "table_names.json", json.dumps(names))
    write_if_changed(libs / "lib_only_names.json", json.dumps(sorted(set(names) & (by_lib - by_package))))
    symbol_table(source_dir, names)


def toolchain_library(compiler: str, cc, library: str) -> str:
    arch = [flag for flag in command(cc[0])[1:] if flag.startswith(("-march=", "-mabi="))]
    located = subprocess.run([compiler, *arch, f"-print-file-name={library}"], capture_output=True, text=True)
    return located.stdout.strip()


def emulated_tls_threads(compiler: str, nm: str, cc) -> set:
    listed = subprocess.run([nm, "-A", "-P", toolchain_library(compiler, cc, "libgcc.a")], capture_output=True, text=True)
    members = {}
    for match in re.finditer(r"^.*\[(.*)\]: (\S+) (\S)", listed.stdout, re.M):
        members.setdefault(match.group(1), {})[match.group(2)] = match.group(3)
    for symbols in members.values():
        if symbols.get(EMULATED_TLS_ADDRESS) == "T":
            if threads := {name for name, kind in symbols.items() if kind == "w"}:
                return threads
    raise SystemExit("component_as_lib: a library package has thread-local storage, but this toolchain's "
                     f"{EMULATED_TLS_ADDRESS} knows no threads: all tasks would share one copy")


def toolchain_symbols(compiler: str, nm: str, cc) -> set:
    found = set()
    for library in ("libc.a", "libm.a", "libgcc.a", "libstdc++.a"):
        path = toolchain_library(compiler, cc, library)
        if not Path(path).is_file():
            continue
        listed = subprocess.run([nm, "-g", "--defined-only", path], capture_output=True, text=True)
        for line in listed.stdout.splitlines():
            fields = line.split()
            if len(fields) >= 2 and len(fields[-2]) == 1:
                found.add(fields[-1])
    return found


def table(source_dir: Path, binary_dir: Path):
    libs = source_dir / "component_libs"
    names_file = libs / "table_names.json"
    if not names_file.is_file():
        return
    names = json.loads(names_file.read_text(encoding="utf-8"))
    cc = load_compile_commands(binary_dir, source_dir)
    compiler = command(cc[0])[0]
    nm = tool(compiler, "nm")
    generated = generated_core_names(cc, nm, source_dir)
    needed = set()
    for needs_file in libs.glob("*.needs"):
        needed |= set(needs_file.read_text(encoding="utf-8").split())
    # Weak in libgcc: without them every task gets the same thread-local copy
    threads = emulated_tls_threads(compiler, nm, cc) if EMULATED_TLS_ADDRESS in names else set()
    names = sorted(set(names) | (needed & generated) | threads)
    defs, undefined = archive_index(nm, binary_dir, cc, source_dir)
    pinned = pin_check(binary_dir)
    replace_table(source_dir, binary_dir, cc, compiler, names, set(names))
    pic = pic_components(cc, binary_dir, pic_lib_names(libs))
    probe, problem = probe_core(binary_dir, libs, bool(pic))
    if pic and probe is None:
        blamed = [name for name in pic if f"esp-idf/{name}/" in problem]
        if blamed:
            drop_pic_libs(source_dir, blamed, "the firmware does not link with it")
    if pic and probe is not None and (libs / PROBE_MAP).is_file():
        text = map_image_text(libs / PROBE_MAP)
        linked_pic = [name for name in pic if map_names_component(text, name)]
        if linked_pic:
            drop_pic_libs(source_dir, linked_pic, "has code in the firmware image")
    core_syms = set(global_symbols(nm, probe)) if probe is not None else set()
    provided = (script_provides(binary_dir) | toolchain_symbols(compiler, nm, cc)) - set(defs)
    in_core = core_members(defs, core_syms)
    requested = set(names)
    thread_local = {}
    while True:
        todo = [n for n in requested if n not in core_syms and packageable(defs.get(n))
                and (defs[n][0], defs[n][1]) not in in_core]
        seen, extra = set(), set()
        while todo:
            found = defs[todo.pop()]
            key = (found[0], found[1])
            if key in seen:
                continue
            seen.add(key)
            for name in undefined.get(key, ()):
                other = defs.get(name)
                if other is None:
                    if name in core_syms or name in provided:
                        extra.add(name)
                    continue
                if (other[0], other[1]) in in_core:
                    extra.add(name)
                elif packageable(other):
                    todo.append(name)
        for archive in sorted({defs[name][0] for name in extra if name in defs}):
            if archive not in thread_local:
                thread_local[archive] = thread_local_symbols(Path(archive))
            extra -= thread_local[archive]
        names = sorted(requested | extra)
        weak = {
            name
            for name in names
            if name in core_syms
            or (packageable(defs.get(name)) and (defs[name][0], defs[name][1]) not in in_core
                and flash_only(defs, undefined, pinned, name, core_syms))
        } - threads
        linked = set()
        pulled = [(defs[name][0], defs[name][1]) for name in names if name not in weak and name in defs]
        while pulled:
            key = pulled.pop()
            if key in linked or key in in_core:
                continue
            linked.add(key)
            for name in undefined.get(key, ()):
                other = defs.get(name)
                if other is not None:
                    pulled.append((other[0], other[1]))
        pulled_pic = sorted({name for archive, _member in linked for name in pic if f"/esp-idf/{name}/" in archive})
        if pulled_pic:
            drop_pic_libs(source_dir, pulled_pic, "the core symbol table pulls it into the firmware")
        if not linked:
            break
        in_core |= linked
    lib_only_file = libs / "lib_only_names.json"
    lib_only = set(json.loads(lib_only_file.read_text(encoding="utf-8"))) if lib_only_file.is_file() else set()
    dangling = sorted(name for name in lib_only if name not in defs and name not in core_syms and name not in provided)
    wrapped = [flag.split("=", 1)[1] for flag in LIB_NOTED_WRAPS]
    names = sorted((set(names) - set(dangling)) | {"__wrap_" + name for name in wrapped if name in names})
    write_if_changed(libs / "lib_dangling.json", json.dumps(dangling))
    if dangling:
        print(f"component_as_lib: {len(dangling)} symbols of a library's unused code are defined nowhere, left out of "
              "the table and weak in the library (bound to 0): " + ", ".join(dangling))
    replace_table(source_dir, binary_dir, cc, compiler, names, weak)


def core_link(binary_dir: Path):
    cwd, link = core_link_command(binary_dir)
    return cwd, (list(link) if link is not None else None)


@functools.cache
def core_link_command(binary_dir: Path):
    cache = (binary_dir / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
    found = re.search(r"^CMAKE_MAKE_PROGRAM:[A-Z]+=(.+)$", cache, re.M)
    if found is None:
        return None, None
    elf = core_elf(binary_dir)
    result = subprocess.run([found.group(1).strip(), "-C", str(binary_dir), "-t", "commands", "-s", elf.name],
                            capture_output=True, text=True)
    lines = result.stdout.strip().splitlines()
    if result.returncode != 0 or not lines:
        return None, None
    parts = lines[-1].split(" && ")
    for index, part in enumerate(parts):
        args = shlex.split(part)
        if "-o" in args and args[args.index("-o") + 1] == elf.name:
            previous = shlex.split(parts[index - 1]) if index > 0 else []
            cwd = previous[1] if len(previous) == 2 and previous[0] == "cd" else str(binary_dir)
            return cwd, args
    return None, None


PROBE_MAP = "core_probe.map"
PROVIDE_LINE = re.compile(r"\bPROVIDE(?:_HIDDEN)?\s*\(\s*([A-Za-z_][\w.$]*)\s*=")


def script_provides(binary_dir: Path) -> set:
    cwd, link = core_link(binary_dir)
    if link is None:
        return set()
    args = expand_responses([f"@{Path(cwd) / arg[1:]}" if arg.startswith("@") else arg for arg in link])
    dirs = [Path(cwd)]
    scripts = []
    for index, arg in enumerate(args):
        if arg.startswith("-L") and len(arg) > 2:
            dirs.append(Path(cwd) / arg[2:])
        elif arg == "-L" and index + 1 < len(args):
            dirs.append(Path(cwd) / args[index + 1])
        elif arg == "-T" and index + 1 < len(args):
            scripts.append(args[index + 1])
        elif arg.startswith("-T") and len(arg) > 2:
            scripts.append(arg[2:])
        elif arg.startswith("-Wl,-T,"):
            scripts.append(arg[len("-Wl,-T,"):])
    provided = set()
    for name in scripts:
        path = next((d / name for d in dirs if (d / name).is_file()), None)
        if path is not None:
            provided |= set(PROVIDE_LINE.findall(path.read_text(encoding="utf-8", errors="replace")))
    return provided


def probe_core(binary_dir: Path, libs: Path, with_map: bool = False):
    cwd, link = core_link(binary_dir)
    if link is None:
        return None, ""
    probe = libs / "core_probe.elf"
    link[link.index("-o") + 1] = str(probe)
    fast = [link[0], "-Wl,--strip-debug", "-Wl,--no-relax",
            *(arg for arg in link[1:] if arg != "-Wl,--cref" and not arg.startswith("-Wl,--Map="))]
    if with_map:
        fast.append(f"-Wl,--Map={libs / PROBE_MAP}")
    result = subprocess.run(fast, cwd=cwd, capture_output=True, text=True)
    if result.returncode != 0:
        link = [f"-Wl,--Map={libs / PROBE_MAP}" if arg.startswith("-Wl,--Map=") else arg for arg in link]
        result = subprocess.run(link, cwd=cwd, capture_output=True, text=True)
    if result.returncode != 0:
        print(f"component_as_lib: core probe link failed, the table keeps strong entries:\n{result.stderr[-1500:]}")
        return None, result.stderr
    return probe, ""


def replace_table(source_dir: Path, binary_dir: Path, cc, compiler: str, names, weak):
    libs = source_dir / "component_libs"
    symbol_table(source_dir, names, weak)
    source = (libs / "component_as_lib_symbols.c").resolve()
    entry = None
    for candidate in cc:
        file = Path(candidate.get("file", ""))
        if not file.is_absolute():
            file = Path(candidate.get("directory", "")) / file
        if file.resolve() == source:
            entry = candidate
            break
    if entry is None:
        raise SystemExit("component_as_lib: no compile command for component_as_lib_symbols.c")
    obj = object_path(entry)
    result = subprocess.run(command(entry), cwd=entry.get("directory") or None, capture_output=True, text=True)
    if result.returncode != 0:
        raise SystemExit(f"component_as_lib: compile {source.name} failed:\n{result.stderr[-2000:]}")
    archives = sorted((binary_dir / "esp-idf").rglob("libpackage_manager_lib_builder.a"))
    if len(archives) != 1:
        raise SystemExit("component_as_lib: the lib builder archive was not found")
    result = subprocess.run([tool(compiler, "ar"), "rs", str(archives[0]), str(obj)], capture_output=True, text=True)
    if result.returncode != 0:
        raise SystemExit(f"component_as_lib: updating {archives[0].name} failed:\n{result.stderr[-2000:]}")


def write_pic_libs(source_dir: Path, binary_dir: Path, cc, items, base_libs) -> None:
    libs = source_dir / "component_libs"
    map_file = core_elf(binary_dir).with_suffix(".map")
    if not map_file.is_file():
        write_if_changed(libs / PIC_LIBS_FILE, "")
        return
    text = map_image_text(map_file)
    idf = (binary_dir / "esp-idf").resolve()
    blocked = blocked_pic_libs(libs)
    names = []
    linked = []
    for item in items:
        if item.get("declared"):
            continue
        root = lib_dir(item, source_dir)
        entries = lib_entries(cc, root)
        if not entries:
            continue
        objects = [object_path(entry) for _index, entry, _source in entries]
        known = all(obj is not None and obj.is_relative_to(idf) for obj in objects)
        dirs = {obj.relative_to(idf).parts[0] for obj in objects} if known else set()
        if not known or any(map_names_component(text, name) for name in dirs):
            if lib_is_pic(source_dir, root, entries):
                linked.append(root.name)
            continue
        if item["package"].replace("_", "-") in base_libs or root.name in blocked:
            continue
        own = (root.name, "CMakeFiles", f"__idf_{root.name}.dir")
        if any(obj.relative_to(idf).parts[:3] != own for obj in objects):
            continue
        archive = idf / root.name / f"lib{root.name}.a"
        if not archive.is_file():
            continue
        with mapped(archive) as data:
            if any(object_thread_relative(data, base, TLS_PIC_RELOCATIONS) for _member, base in archive_members(data)):
                continue
        names.append(root.name)
    write_if_changed(libs / PIC_LIBS_FILE, "".join(f"{name}\n" for name in sorted(set(names))))
    if linked:
        drop_pic_libs(source_dir, linked, "has code in the firmware image")


def write_install_order(out_dir: Path, items: list) -> None:
    def norm(name: str) -> str:
        return name.strip().replace("-", "_")

    hard = {}
    feature_deps = {}
    features = {}
    for item in items:
        if item.get("core"):
            continue
        name = norm(item["package"])
        hard[name] ={norm(alt) for token in item.get("depends", []) for alt in token.split("|") if alt.strip()}
        ids = []
        deps = set()
        for entry in str(item.get("features") or "").split(";"):
            fields = entry.split("=")
            if not fields[0]:
                continue
            ids.append(fields[0])
            if len(fields) > 3:
                deps |= {norm(dep) for dep in re.split(r"[,|]", fields[3]) if dep.strip()}
        feature_deps[name] = deps
        if ids:
            features[name] = ids

    def closure(name: str, full: bool) -> set:
        seen = set()
        stack = [name]
        while stack:
            current = stack.pop()
            for dep in hard.get(current, set()) | (feature_deps.get(current, set()) if full else set()):
                if dep not in seen:
                    seen.add(dep)
                    stack.append(dep)
        return seen

    names = sorted(hard)
    needed = set().union(*(closure(name, False) for name in names)) if names else set()
    roots = sorted((name for name in names if name not in needed), key=lambda name: (-len(closure(name, True)), name))
    order = []

    def emit(name: str, path: tuple = ()) -> None:
        if name in order or name in path or name not in hard:
            return
        for part in [name, *sorted(closure(name, False))]:
            for dep in sorted(feature_deps.get(part, set())):
                emit(dep, (*path, name))
        for part in sorted(closure(name, False)):
            if part in features and part not in order:
                order.append(part)
        order.append(name)

    for name in roots:
        emit(name)
    for name in names:
        emit(name)
    data = {
        "order": order,
        "features": features,
        "depends": {name: sorted(deps) for name, deps in hard.items()},
        "feature_depends": {name: sorted(deps) for name, deps in feature_deps.items() if deps},
    }
    (out_dir / "install_order.json").write_text(json.dumps(data, indent=1) + "\n", encoding="utf-8")
    print(f"component_as_lib: install order of {len(order)} packages -> {out_dir / 'install_order.json'}")


START_GROUPS = ("driver", "service", "api", "ui")


def write_start_tree(out_dir: Path, items: list) -> None:
    def norm(name: str) -> str:
        return name.strip().replace("-", "_")

    def group_text(token: str) -> str:
        return "|".join(norm(alt) for alt in token.split("|") if alt.strip())

    packages = {norm(item["package"]): item for item in items}
    hard = {}
    soft = {}
    deps = {}
    for name, item in packages.items():
        hard[name] = [text for text in (group_text(token) for token in item.get("depends", [])) if text]
        found = []
        for entry in str(item.get("features") or "").split(";"):
            fields = entry.split("=")
            if len(fields) > 3:
                found += [text for text in (group_text(token) for token in fields[3].split(",")) if text]
        soft[name] = [text for i, text in enumerate(found) if text not in found[:i] and text not in hard[name]]
        deps[name] = sorted({alt for text in hard[name] + soft[name] for alt in text.split("|")
                             if alt in packages and alt != name})
    users = {name: [user for user, found in deps.items() if name in found] for name in packages}
    last = len(START_GROUPS)
    group = {
        name: START_GROUPS.index(item["start"]) if item.get("start") in START_GROUPS else last
        for name, item in packages.items()
    }
    changed = True
    while changed:
        changed = False
        for name in packages:
            earliest = min([group[name], *(group[user] for user in users[name])])
            if earliest < group[name]:
                group[name] = earliest
                changed = True
    for name in packages:
        if group[name] == last:
            group[name] = START_GROUPS.index("service")
    order = []
    left = set(packages)
    while left:
        ready = [name for name in left if all(dep not in left for dep in deps[name])] or sorted(left)
        name = min(ready, key=lambda n: (group[n], -len(users[n]), n))
        order.append(name)
        left.discard(name)
    text = "".join(
        f"{name}\t{','.join(hard[name])}{';' + ','.join(soft[name]) if soft[name] else ''}\n" for name in order)
    (out_dir / "packages.tree").write_text(text, encoding="utf-8")
    print(f"component_as_lib: dependency tree of {len(order)} packages ({len(text)} bytes) -> {out_dir / 'packages.tree'}")


def main():
    if sys.argv[1] == "table":
        table(Path(sys.argv[2]).resolve(), Path(sys.argv[3]).resolve())
        return
    prelink_mode = sys.argv[1] == "prelink"
    args = sys.argv[2:] if prelink_mode else sys.argv[1:]
    source_dir = Path(args[0]).resolve()
    binary_dir = Path(args[1]).resolve()
    global sdkconfig_stamp
    sdkconfig_stamp = hashlib.sha256((binary_dir / "config" / "sdkconfig.h").read_bytes()).hexdigest()[:16]
    libs = source_dir / "component_libs"
    manifest = libs / "manifest.json"
    items = json.loads(manifest.read_text(encoding="utf-8")) if manifest.is_file() else []
    if prelink_mode:
        prelink(source_dir, binary_dir, items)
        return
    if not items:
        return
    out_dir = binary_dir / "packages"
    out_dir.mkdir(exist_ok=True)
    arch = idf_target(binary_dir)
    cc = load_compile_commands(binary_dir, source_dir)
    strip = tool(command(cc[0])[0], "strip")
    nm = tool(command(cc[0])[0], "nm")
    base_libs = {name.replace("_", "-") for name in in_base(libs)}
    files = [item for item in items if item.get("kind") == "file"]
    items = [item for item in items if item.get("kind") != "file"]
    lib_items = [item for item in items if "lib" in item]
    check_declared(source_dir, binary_dir, cc, lib_items)
    provided = set()
    exported = {}
    for item in items:
        so = libs / f"{item['package']}.so"
        if so.is_file() and not ("lib" in item and item["package"].replace("_", "-") in base_libs):
            exported[item["package"]] = set(global_symbols(nm, so, absolute=False))
            provided |= exported[item["package"]]
    used = set()
    for item in items:
        needs_file = libs / f"{item['package']}.needs"
        if needs_file.is_file():
            used |= set(needs_file.read_text(encoding="utf-8").split()) - exported.get(item["package"], set())
    for item in items:
        if "lib" in item and item["package"] in exported and not exported[item["package"]] & used:
            print(f"component_as_lib: lib {item['lib']}: no package uses it, not packaged")
            base_libs.add(item["package"].replace("_", "-"))
    depends_max = store_field_max(source_dir, "depends")
    name_max = store_field_max(source_dir, "name")
    control_limits = (manager_size(source_dir, r"\bINDEX_LINE_SIZE\s*=\s*(\d+)", "INDEX_LINE_SIZE"),
                      manager_size(source_dir, r"\bchar\s+control\[(\d+)\]\s*;", "PackageUnpack::control"))
    for item in files:
        check_depends(item, depends_max, name_max)
    build_core_files(source_dir, binary_dir, cc, files, core_elf(binary_dir), arch, out_dir)
    users = [item for item in items if "lib" not in item or item["package"].replace("_", "-") not in base_libs]
    if items:
        built = build_lib_packages(source_dir, binary_dir, cc, nm, users, provided, items[0]["abi"],
                                   {item["package"] for item in items})
        for item in built:
            so = libs / f"{item['package']}.so"
            if so.is_file():
                exported[item["package"]] = set(global_symbols(nm, so, absolute=False))
        items = [*built, *items]
    library_packages = {item["package"] for item in items if "lib" in item}
    by_package = {item["package"]: item for item in items}
    items = [item for item in items if item["package"].replace("_", "-") not in base_libs]
    owners = {}
    for other, symbols in exported.items():
        for name in symbols:
            owners.setdefault(name, set()).add(other)
    for item in items:
        item["depends"] = [dep for dep in item.get("depends", []) if dep not in base_libs]
        wanted = set((libs / f"{item['package']}.needs").read_text(encoding="utf-8").split())
        optional = set(item.get("optional", []))
        item["depends"] += sorted(
            other.replace("_", "-")
            for other, symbols in exported.items()
            if other != item["package"] and other in library_packages and other not in optional
            and other.replace("_", "-") not in base_libs and other.replace("_", "-") not in item["depends"]
            and wanted & symbols
        )
        item["soft"] = sorted(other.replace("_", "-") for other in optional
                              if item["package"].startswith("comp_") and wanted & exported.get(other, set()))
        if item["package"].startswith("comp_"):
            sole = {next(iter(owners[name])) for name in wanted if len(owners.get(name, ())) == 1}
            item["depends"] += sorted(
                other.replace("_", "-")
                for other in sole
                if other != item["package"] and other.startswith("comp_") and other not in optional
                and other.replace("_", "-") not in item["depends"]
                and item["package"] not in depend_closure([other], by_package, False)
            )
    for item in items:
        for token in [token for token in item.get("depends", []) if "|" not in token]:
            before = item["depends"]
            item["depends"] = [other for other in before if other != token]
            if token.replace("-", "_") not in depend_closure([item["package"]], by_package, False):
                item["depends"] = before
        check_depends(item, depends_max, name_max)
    for item in [item for item in items if item.get("core")]:
        for entry in str(item.get("features") or "").split(";"):
            fields = entry.split("=")
            for dep in re.split(r"[,|]", fields[3]) if len(fields) > 3 else []:
                if dep.strip().replace("-", "_") in by_package:
                    by_package[dep.strip().replace("-", "_")]["core"] = True
    for name in depend_closure([item["package"] for item in items if item.get("keep")], by_package, True):
        if name in by_package:
            by_package[name]["safe"] = True
    verified = {}
    for item in items:
        so = libs / f"{item['package']}.so"
        needs = (libs / f"{item['package']}.needs").read_text(encoding="utf-8").split()
        soft_needs = optional_symbols(item, needs, exported, by_package)
        if "lib" in item and (libs / "lib_dangling.json").is_file():
            soft_needs |= set(needs) & set(json.loads((libs / "lib_dangling.json").read_text(encoding="utf-8")))
        needs = [name for name in needs if name not in soft_needs]
        verified[item["package"]] = {
            "version": item["version"],
            "depends": item["depends"],
            "needs": needs,
            "soft_needs": len(soft_needs),
            "ids": len(item["ids"]),
        }
        (out_dir / so.name).write_bytes(so.read_bytes())
        stripped = libs / f"{item['package']}.stripped.so"
        result = subprocess.run([strip, "--strip-all", "-o", str(stripped), str(so)], capture_output=True, text=True)
        if result.returncode != 0:
            raise SystemExit(f"component_as_lib: strip {so.name} failed:\n{result.stderr[-2000:]}")
        _flash, _psram, internal = layout(stripped)
        if internal:
            raise SystemExit(f"component_as_lib: package {item['package']} has {internal} bytes in internal RAM sections, "
                             "the device refuses to install it")
        weaken_symbols(stripped, soft_needs)
        image = libs / f"{item['package']}.image.so"
        compact_image(stripped, image)
        ipk = write_ipk(item, image, needs, arch, out_dir, internal, control_limits)
        flash, psram, iram = layout(image)
        iram = internal
        print(f"component_as_lib: package {item['package']} {item['version']} ({len(needs)} core symbols, "
              f"{len(item['ids'])} core ids, flash {flash}, PSRAM {psram}, IRAM {iram}) -> {ipk}")
    write_install_order(out_dir, [*items, *files])
    write_start_tree(out_dir, [*items, *files])
    elf = core_elf(binary_dir)
    if verified and elf.is_file():
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import package_verify

        result = package_verify.check(libs, global_symbols(nm, elf), verified, exported)
        package_verify.write(libs, result)
        for line in package_verify.lines(result):
            print(f"component_as_lib: verify: {line}")
        print(f"component_as_lib: verify: {'PASS' if result['ok'] else 'FAIL'}, {len(verified)} packages, "
              f"{len(result['findings'])} findings -> {libs / package_verify.RESULT}")
    write_pic_libs(source_dir, binary_dir, cc, lib_items, base_libs)


if __name__ == "__main__":
    main()

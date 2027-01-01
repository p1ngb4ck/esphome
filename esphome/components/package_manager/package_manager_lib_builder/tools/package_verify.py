import json
from pathlib import Path
import re
import sys

RESULT = "verify.json"
STRONG = re.compile(r"^extern int (\w+);", re.M)
WEAK = re.compile(r"^extern int (\w+) __attribute__\(\(weak\)\);", re.M)
RULES = {
    "F1": "a symbol the package needs is in neither the core's symbol table nor a built package",
    "F2": "a core table entry is weak and no built package exports it",
    "F3": "a symbol the package needs is exported only by packages it does not depend on",
}


def dependency_names(entry) -> set:
    return {alt.strip().replace("-", "_") for token in entry.get("depends", []) for alt in token.split("|") if alt.strip()}


def closure(packages, name) -> set:
    seen, todo = set(), list(dependency_names(packages.get(name, {})))
    while todo:
        dep = todo.pop()
        if dep in seen:
            continue
        seen.add(dep)
        todo.extend(dependency_names(packages.get(dep, {})))
    return seen


def table_entries(libs: Path):
    path = libs / "component_as_lib_symbols.c"
    text = path.read_text(encoding="utf-8") if path.is_file() else ""
    return set(STRONG.findall(text)), set(WEAK.findall(text))


def check(libs: Path, core_symbols, packages, exported) -> dict:
    strong, weak = table_entries(libs)
    core = set(core_symbols)
    provided = set().union(*exported.values()) if exported else set()
    dangling_file = libs / "lib_dangling.json"
    dangling = set(json.loads(dangling_file.read_text(encoding="utf-8"))) if dangling_file.is_file() else set()
    available = strong | (weak & core) | provided | dangling
    in_core = strong | (weak & core) | dangling
    exporters = {}
    for owner, names in (exported or {}).items():
        for name in names:
            exporters.setdefault(name, set()).add(owner.replace("-", "_"))
    findings = []
    for name in sorted(weak - core - provided - dangling):
        findings.append({"rule": "F2", "package": "", "symbol": name})
    report = {}
    for package in sorted(packages):
        entry = packages[package]
        missing = sorted(set(entry["needs"]) - available)
        for name in missing:
            findings.append({"rule": "F1", "package": package, "symbol": name})
        reach = closure(packages, package) | {package.replace("-", "_")}
        unreached = sorted(name for name in set(entry["needs"]) - in_core
                           if exporters.get(name) and not exporters[name] & reach)
        for name in unreached:
            findings.append({"rule": "F3", "package": package,
                             "symbol": f"{name} (in {', '.join(sorted(exporters[name]))})"})
        report[package] = {
            "version": entry.get("version", ""),
            "depends": entry.get("depends", []),
            "needs": len(entry["needs"]),
            "soft_needs": entry.get("soft_needs", 0),
            "ids": entry.get("ids", 0),
            "missing": missing,
        }
    return {
        "ok": not findings,
        "table": {"strong": len(strong), "weak": len(weak)},
        "findings": findings,
        "packages": report,
    }


def lines(result: dict) -> list[str]:
    out = []
    for finding in result["findings"]:
        where = f"package {finding['package']}: " if finding["package"] else ""
        out.append(f"{finding['rule']} {where}{finding['symbol']}: {RULES[finding['rule']]}")
    return out


def write(libs: Path, result: dict) -> None:
    (libs / RESULT).write_text(json.dumps(result, indent=1) + "\n", encoding="utf-8")


def load(build_dir: Path) -> dict:
    path = build_dir / "component_libs" / RESULT
    if not path.is_file():
        raise SystemExit(f"package_verify: {path} is missing: this build has not run the verify step")
    return json.loads(path.read_text(encoding="utf-8"))


def main(args: list[str]) -> int:
    if len(args) < 2 or args[0] not in ("verify", "why") or (args[0] == "why" and len(args) != 3):
        print("usage: package_verify.py verify BUILD_DIR | why BUILD_DIR PACKAGE", file=sys.stderr)
        return 2
    result = load(Path(args[1]))
    if args[0] == "verify":
        found = lines(result)
        for line in found:
            print(line)
        print(f"{'PASS' if result['ok'] else 'FAIL'}: {len(result['packages'])} packages, {len(found)} findings, "
              f"table {result['table']['strong']} strong / {result['table']['weak']} weak")
        if not result["ok"]:
            print("next: package_verify.py why BUILD_DIR PACKAGE for a package named above")
        return 0 if result["ok"] else 1
    name = args[2].replace("-", "_")
    entry = result["packages"].get(name)
    if entry is None:
        print(f"{name}: not among the packages of this build: {', '.join(sorted(result['packages']))}")
        return 2
    print(f"{name} {entry['version']}: {entry['needs']} core symbols, {entry['soft_needs']} optional symbols, "
          f"{entry['ids']} core ids")
    print("depends: " + (", ".join(entry["depends"]) or "nothing"))
    if not entry["missing"]:
        print("PASS: every symbol it needs is in the core's table or a built package")
        return 0
    for symbol in entry["missing"]:
        print(f"F1 {symbol}: {RULES['F1']}")
    print("FAIL: the device would refuse the install with 'the core lacks what the package needs'")
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

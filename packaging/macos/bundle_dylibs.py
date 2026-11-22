#!/usr/bin/env python3
"""Bundle non-system dylibs (Homebrew FFmpeg and all transitive deps) into a .app.

  bundle_dylibs.py bundle <App.app>   copy deps into Contents/Frameworks and rewrite load commands
  bundle_dylibs.py minos <App.app>    print the highest minimum macOS version required by any bundled binary
  bundle_dylibs.py verify <App.app>   recursively check that every load command is system / @-relative and resolvable

Everything outside /usr/lib, /System and the app itself is copied. Qt frameworks laid down by macdeployqt are
left alone (they are already @rpath relative).
"""
import os, re, shutil, subprocess, sys

SYSTEM_PREFIXES = ("/usr/lib/", "/System/", "/Library/Apple/")
SEARCH_DIRS = ["/opt/homebrew/lib", "/opt/homebrew/opt/ffmpeg-full/lib", "/usr/local/lib"]

def run(*a, check=True):
    return subprocess.run(a, check=check, capture_output=True, text=True).stdout

def is_macho(path):
    if os.path.islink(path) or not os.path.isfile(path):
        return False
    try:
        with open(path, "rb") as f:
            m = f.read(4)
    except OSError:
        return False
    return m in (b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca")

def own_id(path):
    out = run("otool", "-D", path).splitlines()
    return out[1].strip() if len(out) > 1 else None

def deps(path):
    """Load-command dependencies of a Mach-O file (excluding its own install name)."""
    out = run("otool", "-L", path).splitlines()[1:]
    me = own_id(path)
    res = []
    for l in out:
        m = re.match(r"\s+(\S.*?) \(compatibility", l)
        if m and m.group(1) != me:
            res.append(m.group(1))
    return res

def rpaths(path):
    out = run("otool", "-l", path).splitlines()
    rp = []
    for i, l in enumerate(out):
        if l.strip() == "cmd LC_RPATH":
            m = re.match(r"\s+path (.*) \(offset", out[i + 2])
            if m:
                rp.append(m.group(1))
    return rp

def resolve(ref, origin_file):
    """Return real path for a dependency reference, or None for system/unresolvable."""
    if ref.startswith(SYSTEM_PREFIXES):
        return None
    if ref.startswith("@rpath/"):
        name = ref[len("@rpath/"):]
        cands = []
        for rp in rpaths(origin_file):
            rp = rp.replace("@loader_path", os.path.dirname(origin_file)).replace("@executable_path", os.path.dirname(origin_file))
            cands.append(os.path.join(rp, name))
        cands += [os.path.join(d, name) for d in SEARCH_DIRS]
        for c in cands:
            if os.path.exists(c):
                return os.path.realpath(c)
        return None
    if ref.startswith("@loader_path/"):
        c = os.path.join(os.path.dirname(origin_file), ref[len("@loader_path/"):])
        return os.path.realpath(c) if os.path.exists(c) else None
    if ref.startswith("@executable_path/"):
        return None
    if os.path.exists(ref):
        return os.path.realpath(ref)
    base = os.path.basename(ref)
    for d in SEARCH_DIRS:
        if os.path.exists(os.path.join(d, base)):
            return os.path.realpath(os.path.join(d, base))
    return None

def all_machos(app):
    for root, _, files in os.walk(app):
        for f in files:
            p = os.path.join(root, f)
            if is_macho(p):
                yield p

def prune_plugins(app):
    """Drop Qt plugins whose Qt framework dependencies were not deployed (e.g. svg/pdf/virtualkeyboard)."""
    fw = os.path.join(app, "Contents", "Frameworks")
    for f in list(all_machos(app)):
        if "/PlugIns/" not in f:
            continue
        for ref in deps(f):
            m = re.match(r"@rpath/(Qt\w+)\.framework/", ref)
            if m and not os.path.isdir(os.path.join(fw, m.group(1) + ".framework")):
                print(f"pruning plugin {os.path.relpath(f, app)} (needs missing {m.group(1)})")
                os.remove(f)
                break

def fix_framework_ids(app):
    for f in all_machos(app):
        m = re.search(r"/([^/]+)\.framework/Versions/([^/]+)/([^/]+)$", f)
        if m:
            i = own_id(f)
            want = f"@rpath/{m.group(1)}.framework/Versions/{m.group(2)}/{m.group(3)}"
            if i and i != want:
                run("install_name_tool", "-id", want, f)

def bundle(app):
    fw = os.path.join(app, "Contents", "Frameworks")
    os.makedirs(fw, exist_ok=True)
    prune_plugins(app)
    fix_framework_ids(app)
    copied = {}      # real source path -> bundled path
    names = {}       # basename -> real source path (collision detection)
    queue = list(all_machos(app))
    seen = set(queue)
    while queue:
        f = queue.pop()
        for ref in deps(f):
            if ref.startswith("@rpath/") and "Qt" in ref and ".framework/" in ref:
                continue   # handled by macdeployqt
            if ref.startswith("@executable_path/") or ref.startswith(SYSTEM_PREFIXES):
                continue
            real = resolve(ref, f)
            if real is None:
                # already bundled? (@rpath/libfoo.dylib that now lives in Frameworks)
                if ref.startswith("@rpath/") and os.path.exists(os.path.join(fw, os.path.basename(ref))):
                    continue
                print(f"WARNING: cannot resolve {ref} (from {os.path.relpath(f, app)})", file=sys.stderr)
                continue
            if real.startswith(os.path.realpath(app)):
                continue
            base = os.path.basename(ref)
            if real not in copied:
                if base in names and names[base] != real:
                    print(f"WARNING: name collision {base}: {names[base]} vs {real}", file=sys.stderr)
                names[base] = real
                dst = os.path.join(fw, base)
                shutil.copy2(real, dst)
                os.chmod(dst, 0o755)
                copied[real] = dst
                if dst not in seen:
                    seen.add(dst); queue.append(dst)
    # rewrite load commands
    for f in sorted(all_machos(app)):
        in_fw = os.path.dirname(f) == fw
        cmds = []
        if in_fw:
            cmds += ["-id", "@loader_path/" + os.path.basename(f)]
        for ref in deps(f):
            if ref.startswith(SYSTEM_PREFIXES) or ref.startswith("@executable_path/") or ref.startswith("@loader_path/"):
                continue
            if ref.startswith("@rpath/") and ".framework/" in ref:
                continue
            base = os.path.basename(ref)
            if os.path.exists(os.path.join(fw, base)):
                if in_fw:
                    new = "@loader_path/" + base
                else:
                    new = "@executable_path/../Frameworks/" + base
                if new != ref:
                    cmds += ["-change", ref, new]
        # drop Homebrew rpaths
        for rp in rpaths(f):
            if rp.startswith(("/opt/homebrew", "/usr/local")):
                cmds += ["-delete_rpath", rp]
        if cmds:
            r = subprocess.run(["install_name_tool", *cmds, f], capture_output=True, text=True)
            if r.returncode != 0:
                print(f"install_name_tool failed on {f}: {r.stderr.strip()}", file=sys.stderr)
                sys.exit(1)
    print(f"bundled {len(copied)} dylibs into {os.path.relpath(fw, os.path.dirname(app))}")

def verify(app):
    bad = []
    n = 0
    appr = os.path.realpath(app)
    for f in all_machos(app):
        n += 1
        for ref in deps(f):
            if ref.startswith(SYSTEM_PREFIXES):
                continue
            if "/opt/homebrew" in ref or ref.startswith("/usr/local") or ref.startswith("/Users/"):
                bad.append((f, ref)); continue
            # check it resolves inside the bundle
            if ref.startswith("@executable_path/"):
                tgt = os.path.normpath(os.path.join(app, "Contents", "MacOS", ref[len("@executable_path/"):]))
            elif ref.startswith("@loader_path/"):
                tgt = os.path.normpath(os.path.join(os.path.dirname(f), ref[len("@loader_path/"):]))
            elif ref.startswith("@rpath/"):
                name = ref[len("@rpath/"):]
                tgt = None
                for rp in rpaths(f):
                    c = rp.replace("@loader_path", os.path.dirname(f)).replace("@executable_path", os.path.join(app, "Contents", "MacOS"))
                    c = os.path.normpath(os.path.join(c, name))
                    if os.path.exists(c):
                        tgt = c; break
                if tgt is None:
                    bad.append((f, ref + "  (unresolvable @rpath)")); continue
            else:
                bad.append((f, ref + "  (absolute non-system path)")); continue
            if not os.path.exists(tgt):
                bad.append((f, ref + f"  (missing: {tgt})"))
        for rp in rpaths(f):
            if rp.startswith(("/opt/homebrew", "/usr/local", "/Users/")):
                bad.append((f, "LC_RPATH " + rp))
    for f, r in bad:
        print(f"BAD: {os.path.relpath(f, app)} -> {r}")
    print(f"verified {n} Mach-O files, {len(bad)} problems")
    return 1 if bad else 0

def minos(app):
    """Highest LC_BUILD_VERSION minos over all Mach-O files: the real minimum macOS of the bundle."""
    best = (0, 0, 0)
    for f in all_machos(app):
        for m in re.finditer(r"minos (\d+)\.(\d+)(?:\.(\d+))?", run("otool", "-l", f)):
            best = max(best, (int(m.group(1)), int(m.group(2)), int(m.group(3) or 0)))
    print(".".join(map(str, best[:2] if best[2] == 0 else best)))

if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] not in ("bundle", "verify", "minos"):
        sys.exit(__doc__)
    app = sys.argv[2].rstrip("/")
    if sys.argv[1] == "minos":
        minos(app)
    elif sys.argv[1] == "bundle":
        bundle(app)
    else:
        sys.exit(verify(app))

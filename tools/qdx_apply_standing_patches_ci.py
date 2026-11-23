#!/usr/bin/env python3
"""Restore only upstream-listed, pinned QMX standing IDF/managed component patches.

Run AFTER ESP-IDF component-manager reconfigure and BEFORE build.
Reads the authoritative upstream tools/check_patches.py PATCHES manifest and
reapplies named upstream PowerShell scripts in dependency order. Idempotent
and fail-closed: this never edits main/, CAT, audio, CMake or QDX sources.

CI/Linux needs PowerShell 7+ provided as --pwsh. On Windows use pwsh/powershell.
An individual script may reject an upstream-version mismatch. If so, STOP;
do not auto-replace signatures or bypass the mandatory patch audit.

The patch COUNT comes from check_patches.py itself (the authority), not from a
number here: upstream v2.0.2 dropped apply_helix_hot_buffers_psram.ps1 (29 ->
28) and a hard-coded 29 refused the first build after the merge (2026-11-19).
Fail-closed is kept: every listed contract must be present after restore.

Originally copied from origin/checkpoint/qdx-20m-ft8-working-20261115.
"""
from pathlib import Path
import argparse
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile


def run(*cmd, cwd=None, fail=True):
    p = subprocess.run(cmd, cwd=cwd, text=True,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if p.stdout:
        print(p.stdout[-8000:], flush=True)
    if fail and p.returncode:
        raise RuntimeError(f"Command failed ({p.returncode}): {cmd}")
    return p.returncode


def load_rows(root):
    path=root/"tools/check_patches.py"
    spec=importlib.util.spec_from_file_location("_upstream_standing_patches",path)
    if spec is None or spec.loader is None: raise RuntimeError("Missing upstream patch audit")
    module=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    rows=module.PATCHES
    if len(rows)<20: raise RuntimeError(f"Implausibly few patch contracts ({len(rows)}) - manifest not read?")
    if any(len(row)!=5 for row in rows): raise RuntimeError("Unexpected standing patch schema")
    return rows


def powershell_shim(pwsh):
    """Upstream scripts may call `powershell` by name (v2.0.2's
    apply_esp_hosted_sdio_recovery.ps1 re-runs the other sdio patches that
    way). Linux CI only has pwsh, so put a `powershell` link to it first on
    PATH. Not done by editing upstream's script: that would conflict at every
    later merge."""
    if os.name == "nt" or shutil.which("powershell"):
        return
    target = shutil.which(pwsh) or pwsh
    d = tempfile.mkdtemp(prefix="pwsh_shim_")
    os.symlink(os.path.abspath(target), os.path.join(d, "powershell"))
    os.environ["PATH"] = d + os.pathsep + os.environ.get("PATH", "")
    print("powershell -> " + target + " (shim for upstream scripts)", flush=True)


def pending(root,idf,rows):
    tasks={}
    for script,location,rel,marker,_why in rows:
        if location not in ("repo","idf") or not script.startswith("apply_") or not script.endswith(".ps1"):
            raise RuntimeError("Untrusted standing patch spec")
        target=(root if location=="repo" else idf)/rel
        if not target.is_file():
            raise RuntimeError("Missing managed/IDF dependency after reconfigure: "+str(target))
        # Match the authoritative tools/check_patches.py marker_present() contract:
        # whitespace in #defines is normalized, so tabs vs spaces do not
        # trigger needless (or endless) repeated patch attempts.
        source_text = target.read_text(encoding="utf-8", errors="replace")
        normalized_source = " ".join(source_text.split())
        normalized_marker = " ".join(marker.split())
        if normalized_marker not in normalized_source:
            tasks[script] = True
    return list(tasks)


def main():
    a=argparse.ArgumentParser()
    a.add_argument("--pwsh",default="pwsh")
    a.add_argument("--root",type=Path,default=Path.cwd())
    args=a.parse_args()
    root=args.root.resolve()
    idf=Path(os.environ.get("IDF_PATH","")).resolve()
    if not os.environ.get("IDF_PATH") or not (idf/"components").is_dir():
        raise RuntimeError("No valid IDF_PATH; activate pinned ESP-IDF 5.4.4 first")
    rows=load_rows(root)
    powershell_shim(args.pwsh)
    if not (root/"tools/patches").is_dir():
        raise RuntimeError("Upstream patch scripts missing")
    print(f"Standing patches: {len(rows)}, project: {root}, IDF: {idf}",flush=True)
    for iteration in range(3):
        todo=pending(root,idf,rows)
        if not todo:
            print(f"All {len(rows)} standing patches present.",flush=True)
            run(sys.executable,"tools/check_patches.py",cwd=root)
            return
        # Upstream's task-stack script explicitly requires the assert
        # tolerance replacement FIRST: it rewrites os_wrapper.c wholesale.
        # The check_patches manifest lists markers, not a dependency DAG.
        # Preserve this prerequisite even if the assert marker already exists.
        if "apply_esp_hosted_task_stacks.ps1" in todo:
            prereq = "apply_esp_hosted_assert_tolerant.ps1"
            todo = [prereq] + [x for x in todo if x != prereq]
        print(f"Patch pass {iteration+1}; scripts needed: {len(todo)}",flush=True)
        for name in todo:
            ps=root/"tools/patches"/name
            if not ps.is_file():raise RuntimeError("Missing upstream patch application script: "+name)
            print("Apply",name,flush=True)
            run(args.pwsh,"-NoLogo","-NoProfile","-File",str(ps),cwd=root)
    still=pending(root,idf,rows)
    if still:
        raise RuntimeError(f"{len(rows)}-patch audit still missing markers after restore: "+", ".join(still))
    run(sys.executable,"tools/check_patches.py",cwd=root)


if __name__=="__main__":
    try:main()
    except Exception as e:
        print("FAILED CLOSED: upstream standing patch restoration:",e,file=sys.stderr)
        sys.exit(1)

#!/usr/bin/env python3
# Copyright 2006-2026 The QElectroTech Team
# This file is part of QElectroTech, GPL-2.0-or-later.
"""Integration test of the add-on system against a built QElectroTech.

Starts the real program (offscreen platform) with a project and
four test add-ons from tests/addons/addons (developer folder, consent
given in a throw-away settings folder):

  itest-main     service: API calls, undo/redo, transactions, rollback,
                 atomic batches, bad requests, raw protocol errors, events,
                 UI requests, settings, capabilities and API 1 compatibility,
                 a second project
  itest-reader   service: reads in a loop at the same time, and is refused
                 a write (it has project.read only)
  itest-crasher  service: opens a transaction, writes, dies; must be rolled
                 back and restarted three times, then left stopped
  itest-action   action: started by QElectroTech for one command
                 (QET_ADDONS_RUN_AT_START, the same path as its menu entry)

and, at the same time, the MCP server's live channel (LiveServer) runs a
script, to show both channels work side by side.

Usage: run_integration.py <path to qelectrotech binary>
Exit code 0 when every check passed.
"""
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
ADDONS = pathlib.Path(__file__).resolve().parent / "addons"
sys.path.insert(0, str(ROOT / "misc/qet-mcp"))
sys.path.insert(0, str(ROOT / "misc/qet-addon-sdk"))


def digest(manifest):
    """AddonManifest::consentDigest(), the same bytes."""
    m = json.loads(manifest.read_text())
    perms = ",".join(sorted(set(m.get("permissions", []))))
    entry = m["runtime"]["entry"]
    if isinstance(entry, dict):
        entry = entry.get("linux", "")
    h = hashlib.sha256()
    h.update(m["id"].encode() + b"\n" + perms.encode() + b"\n" + m["runtime"]["type"].encode() + entry.encode())
    return h.hexdigest()


def main():
    binary = pathlib.Path(sys.argv[1]).resolve()
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="qet-addon-itest-"))
    home = tmp / "home"
    out = tmp / "out"
    for d in (home / ".config/QElectroTech", home / ".local/share", home / ".cache", out):
        d.mkdir(parents=True)
    project1 = tmp / "first.qet"
    project2 = tmp / "second.qet"
    shutil.copy(ROOT / "examples/industrial.qet", project1)
    shutil.copy(ROOT / "examples/industrial.qet", project2)

    # no start-up question (backup copy) in front of the test
    lines = ["[General]", "", "[projects]", "ask_backup_on_open=false", "", "[scripting]", "enabled=true", "live_assistant=true",
             "live_skip_warning=true", "live_ask_first=false", "", "[addons]", "enabled=true"]
    # the C++ reference add-on, built by the tests (QET_ITEST_CPP_ADDON):
    # its manifest and program in a developer folder of their own
    dev_paths = [str(ADDONS)]
    autorun = ["org.qet.itest.action/count", "org.qet.itest.venv/check"]
    cpp = os.environ.get("QET_ITEST_CPP_ADDON")
    manifests = sorted(ADDONS.glob("*/qet-addon.json"))
    if cpp:
        cpp_dir = tmp / "cpp-addons" / "hello-cpp"
        cpp_dir.mkdir(parents=True)
        shutil.copy(ROOT / "misc/qet-addon-sdk-cpp/examples/hello-cpp/qet-addon.json", cpp_dir)
        shutil.copy(cpp, cpp_dir / pathlib.Path(cpp).name)
        dev_paths.append(str(cpp_dir.parent))
        autorun.append("org.qelectrotech.hellocpp/hello")
        manifests.append(cpp_dir / "qet-addon.json")
    for manifest in manifests:
        aid = json.loads(manifest.read_text())["id"]
        lines += [f"{aid}\\enabled=true", f"{aid}\\consent=@ByteArray({digest(manifest)})"]
        req = manifest.parent / "requirements.txt"
        if req.exists():   # agreed to install exactly this file
            lines.append(f"{aid}\\dependency_consent=@ByteArray({hashlib.sha256(req.read_bytes()).hexdigest()})")
    (home / ".config/QElectroTech/QElectroTech.conf").write_text("\n".join(lines) + "\n")

    env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / ".config"),
               XDG_DATA_HOME=str(home / ".local/share"), XDG_CACHE_HOME=str(home / ".cache"),
               QET_ADDONS_DEV_PATH=os.pathsep.join(dev_paths), QET_ITEST_OUT=str(out), QET_ITEST_SECOND=str(project2),
               QET_ADDON_SDK=str(ROOT / "misc/qet-addon-sdk"), QT_QPA_PLATFORM="offscreen",
               QET_ADDONS_RUN_AT_START=",".join(autorun), QET_ITEST_ROOT=str(ROOT))
    log = open(tmp / "qet.log", "w")
    # no project on the command line: QElectroTech would ask whether to
    # make a backup copy first (a modal dialog nobody answers here);
    # opened through the live channel instead, as an assistant does
    qet = subprocess.Popen([str(binary)], env=env, stdout=log, stderr=subprocess.STDOUT)
    results = {}
    skipped = {}
    try:
        import qet_mcp
        end = time.monotonic() + 90
        opened = None
        while time.monotonic() < end and opened is None:
            for path in (home / ".local/share").rglob("qet-assistant.json"):
                os.environ["QET_MCP_INFO_FILE"] = str(path)
                try:
                    r = qet_mcp._live_call({"cmd": "open_project", "path": str(project1)})
                    opened = r
                except Exception as e:
                    opened = None
                    last = repr(e)
            if opened is None:
                time.sleep(0.5)
        results["live.open_project"] = [bool(opened) and opened.get("ok", True) is not False, opened]
        # the MCP server's live channel, while the add-ons run
        def mcp():
            os.environ["QET_MCP_INFO_FILE"] = str(home / ".local/share/QElectroTech/QElectroTech/qet-assistant.json")
            import qet_mcp
            end = time.monotonic() + 90
            while time.monotonic() < end and not (out / "go-mcp").exists():
                time.sleep(0.2)
            for path in (home / ".local/share").rglob("qet-assistant.json"):
                os.environ["QET_MCP_INFO_FILE"] = str(path)
            try:
                status = qet_mcp._live_call({"cmd": "status"})
                # while an add-on holds a transaction, the live channel
                # answers "busy" (LiveServer): a client tries again
                # (not while the main add-on holds its transaction on
                # purpose for the next step: then this is tried after it)
                def run_parallel(stop_at_go):
                    busy, until = 0, time.monotonic() + 60
                    while True:
                        run = qet_mcp._live_call({"cmd": "run_script", "name": "itest",
                                                  "source": "qet.log('folios ' + qet.folioCount());"})
                        if run.get("ok") or not str(run.get("error", "")).startswith("busy:") \
                                or time.monotonic() > until or (stop_at_go and (out / "go-mcp-tx").exists()):
                            return run, busy
                        busy += 1
                        time.sleep(0.3)
                run, busy = run_parallel(True)
                results["mcp.parallel"] = [bool(status.get("ok", True)) and run.get("ok") is True,
                                           json.dumps({"run": run, "busy_replies": busy, "status": status})[:600]]
            except Exception as e:
                results["mcp.parallel"] = [False, repr(e)]
            # while the main add-on holds a transaction: a write is refused
            end = time.monotonic() + 120
            while time.monotonic() < end and not (out / "go-mcp-tx").exists():
                time.sleep(0.2)
            try:
                tx = qet_mcp._live_call({"cmd": "run_script", "name": "itest-tx",
                                         "source": "qet.addText(0, 'MCP-TX', 50, 50);"})
            except Exception as e:
                tx = {"ok": False, "exception": repr(e)}
            (out / "mcp-tx.json").write_text(json.dumps(tx))
            if not results.get("mcp.parallel", [False])[0]:
                try:
                    run, busy = run_parallel(False)
                    results["mcp.parallel"] = [run.get("ok") is True,
                                               json.dumps({"run": run, "busy_replies": busy, "after": "the held transaction"})[:600]]
                except Exception as e:
                    results["mcp.parallel"] = [False, repr(e)]
        t = threading.Thread(target=mcp, daemon=True)
        t.start()

        # the action add-on: started through the same path as its menu
        # entry (AddonUi::trigger), by QET_ADDONS_RUN_AT_START
        end = time.monotonic() + 90
        while time.monotonic() < end and not (out / "action.json").exists():
            time.sleep(0.2)
        if (out / "action.json").exists():
            act = json.loads((out / "action.json").read_text())
            results["action.started_by_qet"] = [act["folios"] > 0 and "project" in act["context"], act]
        else:
            results["action.started_by_qet"] = [False, "the action add-on did not run"]

        # the native add-on (C++ SDK): started like the others, its
        # answers through the same channel
        if cpp:
            end = time.monotonic() + 60
            while time.monotonic() < end and not (out / "hello-cpp.json").exists():
                time.sleep(0.2)
            if (out / "hello-cpp.json").exists():
                h = json.loads((out / "hello-cpp.json").read_text())
                results["cpp.addon"] = [h.get("folios", 0) > 0 and h.get("elements", 0) > 0
                                        and h.get("api") == "2.0" and h.get("hasFolioCount") is True, h]
            else:
                results["cpp.addon"] = [False, "the C++ add-on did not run"]

        # an add-on with requirements: QElectroTech made its environment.
        # Needs a Python that can make environments (venv with ensurepip,
        # on Debian and Ubuntu the package python3-venv): without one the
        # check is skipped and said so, not passed
        py = shutil.which("python3") or shutil.which("python")
        venv_ok = bool(py) and subprocess.run([py, "-c", "import ensurepip, venv"],
                                              capture_output=True).returncode == 0
        if not venv_ok:
            skipped["python.environment"] = f"{py or 'no python3'} cannot make environments (venv, ensurepip)"
        end = time.monotonic() + (180 if venv_ok else 0)
        while time.monotonic() < end and not (out / "venv.json").exists():
            time.sleep(0.5)
        if (out / "venv.json").exists():
            v = json.loads((out / "venv.json").read_text())
            results["python.environment"] = [v["segno"] == "1.6.6" and "python-environments/org.qet.itest.venv" in v["prefix"]
                                             and v["prefix"] != v["base"], v]
        elif venv_ok:
            results["python.environment"] = [False, "the add-on with requirements did not run"]

        end = time.monotonic() + 240
        while time.monotonic() < end and not (out / "main.json").exists():
            if qet.poll() is not None:
                break
            time.sleep(0.5)
        t.join(30)
        if (out / "main.json").exists():
            results.update(json.loads((out / "main.json").read_text()))
        else:
            results["main"] = [False, "main.json not written"]
        # more test add-ons of an edition (tests/addons/addons/*):
        # each writes result-<name>.json the same way
        for extra in sorted(ADDONS.glob("*/qet-addon.json")):
            name = extra.parent.name
            expected = json.loads(extra.read_text()).get("x-itest-result")
            if not expected:
                continue
            end = time.monotonic() + 120
            while time.monotonic() < end and not (out / expected).exists():
                time.sleep(0.5)
            if (out / expected).exists():
                results.update(json.loads((out / expected).read_text()))
            else:
                results[name] = [False, f"{expected} not written"]
        results["qet.alive"] = [qet.poll() is None, f"exit {qet.poll()}"]
    finally:
        qet.terminate()
        try:
            qet.wait(10)
        except subprocess.TimeoutExpired:
            qet.kill()
        log.close()

    failed = {k: v for k, v in results.items() if not v[0]}
    for k in sorted(results):
        print(("PASS " if results[k][0] else "FAIL ") + k + ("" if results[k][0] else "  " + results[k][1]))
    for k, why in sorted(skipped.items()):
        print(f"SKIP {k}  {why}")
    print(f"\n{len(results) - len(failed)} passed, {len(failed)} failed, {len(skipped)} skipped  (logs: {tmp})")
    logs = home / ".local/share"
    for f in sorted(logs.rglob("addon-logs/*.log")):
        print(f"--- {f.name}: {sum(1 for _ in open(f))} lines")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

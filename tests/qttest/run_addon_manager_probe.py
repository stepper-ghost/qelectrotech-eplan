#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Link the add-on manager probe using an existing Ninja app build.

Packs the reference add-ons of misc/addons with tools/addons/make_index.py
into a local repository, then opens the add-on manager offscreen with
settings of its own. Report and pictures stay in build/addon-manager/.
"""
import argparse
import os
import pathlib
import subprocess
import sys

import ninja_probe

parser = argparse.ArgumentParser()
parser.add_argument('--build', required=True)
parser.add_argument('--binary', required=True)
parser.add_argument('--source', required=True)
args = parser.parse_args()
build = pathlib.Path(args.build).resolve()
binary = pathlib.Path(args.binary).resolve()
source = pathlib.Path(args.source).resolve()
root = source.parents[2]
output = build / 'addon-manager'
repo = output / 'repo'
repo.mkdir(parents=True, exist_ok=True)
tool = root / 'tools' / 'addons' / 'make_index.py'
zips = []
# every reference add-on of this edition (misc/addons/*/qet-addon.json)
for manifest in sorted((root / 'misc' / 'addons').glob('*/qet-addon.json')):
    out = subprocess.run([sys.executable, str(tool), 'pack', str(manifest.parent), str(repo)],
                         check=True, capture_output=True, text=True).stdout.strip()
    zips.append(out)
index = subprocess.run([sys.executable, str(tool), 'index'] + zips, check=True, capture_output=True, text=True).stdout
(repo / 'index.json').write_text(index, encoding='utf-8')

probe_binary = ninja_probe.build_probe(build, binary, source, 'addon-manager-probe.ninja')
report = output / 'results.txt'
command = [str(probe_binary), str(report), str(output / 'pictures'), str(root / 'misc' / 'addons'),
           str(repo / 'index.json')]
env = dict(os.environ, QT_QPA_PLATFORM=os.environ.get('QT_QPA_PLATFORM', 'offscreen'))
result = subprocess.run(command, timeout=ninja_probe.timeout(180), env=env)
if report.exists():
    print(report.read_text(encoding='utf-8', errors='replace'))
sys.exit(result.returncode)

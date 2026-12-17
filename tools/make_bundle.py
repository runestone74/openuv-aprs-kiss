#!/usr/bin/env python3
"""Writes an app builder bundle (.app.txt): every source in aprs_kiss/manifest.json, then the
manifest itself, each after a "//@file NAME" line, separated by blank lines.
Usage: python3 tools/make_bundle.py OUT.app.txt"""
import json, os, sys

d = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'aprs_kiss')


def read(n):
    with open(os.path.join(d, n), encoding='utf-8') as f:
        t = f.read().replace('\r', '')
    return t if t.endswith('\n') else t + '\n'


def bundle():
    m = json.loads(read('manifest.json'))
    return '\n'.join('//@file ' + n + '\n' + read(n) for n in m['sources'] + ['manifest.json']) + '\n'


if __name__ == '__main__':
    with open(sys.argv[1], 'w', encoding='utf-8') as f:
        f.write(bundle())

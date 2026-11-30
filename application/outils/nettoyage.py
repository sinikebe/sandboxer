#!/usr/bin/env python3
"""Supprime les releases des branches supprimées et applique la limite de
versions sur main et dev (10 par défaut). Utilisé par la CI après chaque
publication, à la suppression d'une branche et chaque jour.

  nettoyage.py [--limite 10] [--simulation]
"""
import json, os, re, subprocess, sys

sys.path.insert(0, os.path.dirname(__file__))
from publication import identifiant  # noqa: E402

TAG = re.compile(r"^branche/([a-z0-9.-]+)/build-(\d+)$")
PROTEGEES = ("main", "dev")


def gh(*args):
    return subprocess.run(["gh", *args], check=True, capture_output=True, text=True).stdout


def pages(chemin):
    page, tout = 1, []
    while True:
        lot = json.loads(gh("api", f"{chemin}{'&' if '?' in chemin else '?'}per_page=100&page={page}"))
        tout += lot
        if len(lot) < 100:
            return tout
        page += 1


def main():
    limite = int(sys.argv[sys.argv.index("--limite") + 1]) if "--limite" in sys.argv else 10
    simulation = "--simulation" in sys.argv
    depot = os.environ["GITHUB_REPOSITORY"]
    existantes = {identifiant(b["name"]) for b in pages(f"repos/{depot}/branches")}
    par_branche = {}
    for r in pages(f"repos/{depot}/releases"):
        m = TAG.match(r.get("tag_name", ""))
        if m:
            par_branche.setdefault(m.group(1), []).append((int(m.group(2)), r))
    a_supprimer = []
    for ident, rs in par_branche.items():
        rs.sort(key=lambda x: -x[0])
        if ident not in existantes:
            a_supprimer += [r for _, r in rs]
        elif ident in PROTEGEES:
            publiees = [r for _, r in rs if not r.get("draft")]
            a_supprimer += publiees[limite:]
    for r in a_supprimer:
        print(f"suppression : {r['tag_name']}")
        if not simulation:
            gh("api", "-X", "DELETE", f"repos/{depot}/releases/{r['id']}")
            subprocess.run(["gh", "api", "-X", "DELETE", f"repos/{depot}/git/refs/tags/{r['tag_name']}"],
                           capture_output=True)
    print(f"{len(a_supprimer)} release(s) supprimée(s)")


if __name__ == "__main__":
    main()

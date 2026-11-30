#!/usr/bin/env python3
"""Outils de publication de l'application de test (utilisés par la CI).

  identifiant <branche>                      identifiant de branche pour tags et chemins
  historique <branche> <build> <sortie.json> <notes.md>
      historique.json : commits menant à HEAD, avec leur note et le premier
      build publié de la branche qui les inclut ; notes.md : notes des commits
      depuis la dernière release publiée de la branche.
  manifeste <sortie.json> <branche> <build> <commit> <fichier>...
"""
import hashlib, json, re, subprocess, sys, unicodedata

REMORQUES = re.compile(r"^(Co-Authored-By|Claude-Session|Signed-off-by|Change-Id):", re.I)


def identifiant(branche: str) -> str:
    t = unicodedata.normalize("NFKD", branche).encode("ascii", "ignore").decode().lower()
    t = re.sub(r"[^a-z0-9.-]+", "-", t).strip("-.")
    return t or "branche"


def git(*args: str) -> str:
    return subprocess.run(["git", *args], check=True, capture_output=True, text=True).stdout


def tags_publies(ident: str):
    """Tags branche/<ident>/build-<n> présents dans le dépôt, triés par numéro."""
    sortie = git("tag", "--list", f"branche/{ident}/build-*")
    tags = []
    for t in sortie.split():
        m = re.fullmatch(rf"branche/{re.escape(ident)}/build-(\d+)", t)
        if m:
            tags.append((int(m.group(1)), t))
    return sorted(tags)


def lire_commits(plage: str, limite: int = 200):
    sep, fin = "\x1f", "\x1e"
    sortie = git("log", f"--max-count={limite}", f"--format=%H{sep}%h{sep}%aI{sep}%an{sep}%B{fin}", plage)
    commits = []
    for bloc in sortie.split(fin):
        bloc = bloc.strip("\n")
        if not bloc:
            continue
        h, court, date, auteur, message = bloc.split(sep, 4)
        lignes = message.strip().splitlines()
        titre = lignes[0] if lignes else ""
        corps = [l for l in lignes[1:] if not REMORQUES.match(l)]
        note = "\n".join(corps).strip()
        commits.append({"hash": h, "court": court, "date": date, "auteur": auteur, "titre": titre, "note": note})
    return commits


def historique(branche: str, build: str, sortie_json: str, sortie_notes: str):
    ident = identifiant(branche)
    tags = [(n, t) for n, t in tags_publies(ident) if str(n) != build]
    # Premier build publié de la branche qui inclut chaque commit : on parcourt
    # les tags du plus ancien au plus récent ; les commits non couverts
    # appartiendront au build en cours.
    premier = {}
    precedent = None
    for n, t in tags:
        plage = t if precedent is None else f"{precedent}..{t}"
        for c in git("rev-list", plage).split():
            premier.setdefault(c, n)
        precedent = t
    commits = lire_commits("HEAD")
    for c in commits:
        c["build"] = premier.get(c["hash"], int(build) if build.isdigit() else build)
    with open(sortie_json, "w", encoding="utf-8") as f:
        json.dump({"branche": branche, "identifiant": ident, "build": build, "commits": commits}, f, ensure_ascii=False, indent=1)
    nouveaux = lire_commits(f"{tags[-1][1]}..HEAD" if tags else "HEAD", 50)
    with open(sortie_notes, "w", encoding="utf-8") as f:
        f.write(f"**{branche} · {build}**\n\n")
        if tags:
            f.write(f"Depuis {branche} · {tags[-1][0]} :\n\n")
        for c in nouveaux:
            f.write(f"### {c['titre']} ({c['court']})\n\n")
            f.write((c["note"] or "_Pas de note._") + "\n\n")


def historique_texte(entree_json: str, sortie: str):
    """Version texte de historique.json intégrée au binaire : une ligne par
    commit, champs séparés par des tabulations, retours à la ligne de la note
    remplacés par \\n."""
    with open(entree_json, encoding="utf-8") as f:
        h = json.load(f)
    with open(sortie, "w", encoding="utf-8") as f:
        f.write(f"{h['branche']}\t{h['identifiant']}\t{h['build']}\n")
        for c in h["commits"]:
            champs = [str(c["build"]), c["hash"], c["date"][:10], c["auteur"], c["titre"], c["note"]]
            f.write("\t".join(x.replace("\t", " ").replace("\n", "\\n") for x in champs) + "\n")


def manifeste(sortie: str, branche: str, build: str, commit: str, fichiers):
    import os
    entrees = []
    for chemin in fichiers:
        with open(chemin, "rb") as f:
            entrees.append({"nom": os.path.basename(chemin), "taille": os.path.getsize(chemin),
                            "sha256": hashlib.sha256(f.read()).hexdigest()})
    with open(sortie, "w", encoding="utf-8") as f:
        json.dump({"branche": branche, "identifiant": identifiant(branche), "build": int(build), "commit": commit,
                   "lanceur": version_lanceur(), "fichiers": entrees}, f, ensure_ascii=False, indent=1)


def version_lanceur() -> int:
    """Version du lanceur, lue dans sa source : le lanceur se met à jour quand elle augmente."""
    import os, re
    source = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "lanceur", "lanceur.cpp")
    with open(source, encoding="utf-8") as f:
        return int(re.search(r"VERSION_LANCEUR\s*=\s*(\d+)", f.read()).group(1))


if __name__ == "__main__":
    cmd, args = sys.argv[1], sys.argv[2:]
    if cmd == "identifiant":
        print(identifiant(args[0]))
    elif cmd == "historique":
        historique(*args[:4])
    elif cmd == "historique-texte":
        historique_texte(args[0], args[1])
    elif cmd == "manifeste":
        manifeste(args[0], args[1], args[2], args[3], args[4:])
    else:
        sys.exit(f"commande inconnue : {cmd}")

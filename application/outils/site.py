#!/usr/bin/env python3
"""Construit le site GitHub Pages à partir des releases publiées.

  site.py <dossier_sortie>

Lit les releases avec `gh api`, télécharge le sandboxer-web.zip de chacune et
range le site ainsi :
  /<identifiant>/<build>/   une version précise
  /<identifiant>/           redirige vers la dernière version de la branche
  /                         redirige vers main, sinon dev, sinon la branche par défaut
  /versions/                sélecteur de version (web/versions.html), lit /versions.json
  /versions.json            branches et versions, pour le sélecteur web
Le site est reconstruit en entier à chaque fois : une release supprimée
disparaît au déploiement suivant.
"""
import io, json, os, re, subprocess, sys, zipfile

TAG = re.compile(r"^branche/([a-z0-9.-]+)/build-(\d+)$")
LIMITE_OCTETS = 900 * 1024 * 1024  # marge sous la limite de 1 Go de GitHub Pages


def gh(*args):
    return subprocess.run(["gh", *args], check=True, capture_output=True).stdout


def releases():
    page, toutes = 1, []
    while True:
        lot = json.loads(gh("api", f"repos/{os.environ['GITHUB_REPOSITORY']}/releases?per_page=100&page={page}"))
        toutes += lot
        if len(lot) < 100:
            return toutes
        page += 1


def redirection(cible):
    return (f'<!doctype html><meta charset="utf-8"><title>Sandboxer</title>'
            f'<meta http-equiv="refresh" content="0; url={cible}"><a href="{cible}">Sandboxer</a>\n')


def main(sortie):
    os.makedirs(sortie, exist_ok=True)
    versions = {}
    for r in releases():
        m = TAG.match(r.get("tag_name", ""))
        if not m or r.get("draft"):
            continue
        ident, build = m.group(1), int(m.group(2))
        actif = next((a for a in r.get("assets", []) if a["name"] == "sandboxer-web.zip"), None)
        manifeste = next((a for a in r.get("assets", []) if a["name"] == "manifeste.json"), None)
        versions.setdefault(ident, []).append({"build": build, "titre": r.get("name", ""), "commit": "",
                                               "branche": ident, "date": r.get("published_at"),
                                               "release": r.get("html_url"), "web": actif, "manifeste": manifeste})
    taille = 0
    protegees = {"main", "dev"}
    # Les branches protégées d'abord, puis les versions les plus récentes.
    ordre = sorted(((i, v) for i, vs in versions.items() for v in vs),
                   key=lambda iv: (iv[0] not in protegees, -iv[1]["build"]))
    for ident, v in ordre:
        actif = v.pop("web")
        man = v.pop("manifeste")
        if man:
            info = json.loads(gh("api", "-H", "Accept: application/octet-stream", man["url"]))
            v["commit"] = info.get("commit", "")
            v["branche"] = info.get("branche", ident)
        v["chemin"] = None
        if not actif or taille + actif["size"] > LIMITE_OCTETS:
            continue
        donnees = gh("api", "-H", "Accept: application/octet-stream", actif["url"])
        dossier = os.path.join(sortie, ident, str(v["build"]))
        zipfile.ZipFile(io.BytesIO(donnees)).extractall(dossier)
        taille += actif["size"]
        v["chemin"] = f"{ident}/{v['build']}/"
    for ident, vs in versions.items():
        vs.sort(key=lambda v: -v["build"])
        derniere = next((v for v in vs if v["chemin"]), None)
        if derniere:
            os.makedirs(os.path.join(sortie, ident), exist_ok=True)
            with open(os.path.join(sortie, ident, "index.html"), "w") as f:
                f.write(redirection(f"{derniere['build']}/"))
    defaut = os.environ.get("BRANCHE_PAR_DEFAUT", "conception")
    racine = next((b for b in ("main", "dev", defaut) if any(v["chemin"] for v in versions.get(b, []))), None)
    with open(os.path.join(sortie, "index.html"), "w") as f:
        f.write(redirection(f"{racine}/") if racine else "<!doctype html><meta charset='utf-8'><p>Aucune version publiée.</p>\n")
    with open(os.path.join(sortie, "versions.json"), "w", encoding="utf-8") as f:
        json.dump({"branches": versions}, f, ensure_ascii=False, indent=1)
    os.makedirs(os.path.join(sortie, "versions"), exist_ok=True)
    source = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "web", "versions.html")
    with open(source, encoding="utf-8") as e, open(os.path.join(sortie, "versions", "index.html"), "w", encoding="utf-8") as f:
        f.write(e.read())
    open(os.path.join(sortie, ".nojekyll"), "w").close()


if __name__ == "__main__":
    main(sys.argv[1])

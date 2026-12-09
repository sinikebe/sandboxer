"""Vérifie le rapport copié par le bouton Mesurer dans une session X11 isolée."""
import csv
import itertools
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from interactions_interface import verifier_interactions


def couples_attendus(banc):
    dimensions = {}
    for ligne in subprocess.check_output([banc, "--liste"], text=True).splitlines():
        champs = ligne.split()
        if champs[0] == "modele":
            dimensions[champs[1]] = []
        elif champs[0] == "reglage":
            _, moteur, reglage, _, *valeurs = champs
            dimensions[moteur].append([f"{reglage}={v}" for v in valeurs])
    assert set(dimensions) == {"principal"}, dimensions
    return {
        (" ".join((moteur, *valeurs)), "confluence", mode)
        for moteur, axes in dimensions.items()
        for valeurs in itertools.product(*axes)
        for mode in ("temoin", "absorption", "empreintes", "absorption+empreintes")
    }


def lignes(rapport):
    table = next(bloc for bloc in rapport.split("\n\n") if bloc.startswith("moteur\t"))
    return list(csv.DictReader(table.splitlines(), delimiter="\t"))


def empreintes(rapport, attendus):
    resultat = {}
    for ligne in lignes(rapport):
        couple = (ligne["réglages"], ligne["scène"], ligne["interactions"])
        assert couple not in resultat, f"Ligne en double {couple}"
        assert re.fullmatch(r"[0-9a-f]{8}", ligne["empreinte"]), ligne
        debut, fin = (int(ligne[f"eau retenue {moment}"]) for moment in ("début", "fin"))
        assert int(ligne["eau libre début"]) + debut == int(ligne["eau libre fin"]) + fin, ligne
        actives = ligne["interactions"].split("+")
        assert (fin > debut) == ("absorption" in actives), ligne
        assert (int(ligne["segments d’appui"]) > 0) == ("empreintes" in actives), ligne
        travail = float(ligne["travail des appuis"])
        assert math.isfinite(travail) and ("empreintes" in actives or travail == 0), ligne
        if "empreintes" in actives and travail == 0:
            assert "travail net nul" in ligne["remarque"], ligne
        energies = [float(ligne[f"Δ {forme}"]) for forme in ("pesanteur", "cinétique", "surface", "thermique")]
        assert all(math.isfinite(e) for e in energies), ligne
        assert (energies[2] < 0) == ("absorption" in ligne["interactions"]), ligne
        resultat[couple] = (ligne["moteur"], ligne["empreinte"], ligne["eau retenue fin"], ligne["segments d’appui"])
    assert resultat.keys() == attendus, f"Couples manquants ou inattendus {resultat.keys() ^ attendus}"
    return resultat


def attendre_fichier(application, dossier, motif, delai=90):
    fin = time.monotonic() + delai
    while not any(dossier.glob(motif)):
        if application.poll() is not None:
            raise RuntimeError(f"L’application a quitté avec le code {application.returncode}")
        if time.monotonic() >= fin:
            raise TimeoutError(f"Le fichier {motif} n’est pas apparu")
        time.sleep(0.1)


def lire_presse_papiers(application, fichier):
    # SDL peut avoir enregistré le fichier avant que le serveur X11 ait reçu
    # son changement de propriétaire de la sélection. Lire la vraie sélection.
    fin = time.monotonic() + 10
    probleme = "le presse-papiers est vide"
    while (restant := fin - time.monotonic()) > 0:
        if application.poll() is not None:
            raise RuntimeError(f"L’application a quitté avec le code {application.returncode}")
        try:
            lecture = subprocess.run(
                ["xclip", "-selection", "clipboard", "-target", "UTF8_STRING", "-out"],
                capture_output=True, timeout=min(2, restant),
            )
        except subprocess.TimeoutExpired:
            probleme = "le serveur X11 ne répond pas"
        else:
            if lecture.returncode == 0 and lecture.stdout and lecture.stdout == fichier.read_bytes():
                return lecture.stdout.decode("utf-8")
            probleme = lecture.stderr.decode(errors="replace").strip() or "le contenu diffère du rapport enregistré"
        time.sleep(0.1)
    raise TimeoutError(f"Lecture du rapport complet dans le presse-papiers impossible ({probleme})")


def rapport_bouton(executable, dossier):
    application = subprocess.Popen(
        [executable, "--taille", "320X180", "--fils", "1", "--moteur",
         "principal", "--scene", "personnages",
         "--donnees", dossier, "--temoin", dossier / "pret"],
        env=dict(os.environ, SDL_VIDEODRIVER="x11", SDL_RENDER_DRIVER="software"),
        stdout=subprocess.DEVNULL,
    )
    try:
        attendre_fichier(application, dossier, "pret")
        fenetre = subprocess.check_output(
            ["xdotool", "search", "--onlyvisible", "--name", "^Sandboxer$"], text=True
        ).strip()
        verifier_interactions(fenetre)
        # Centre du bouton Mesurer dans la fenêtre initiale de 1280 × 760.
        subprocess.run(["xdotool", "mousemove", "--window", fenetre, "695", "22", "click", "1"], check=True)
        # La mesure porte sur Confluence, même quand la scène Personnages est affichée.
        attendre_fichier(application, dossier, "rapports/banc-*.txt", delai=1800)
        fichier, = (dossier / "rapports").glob("banc-*.txt")
        return lire_presse_papiers(application, fichier)
    finally:
        application.terminate()
        application.wait(timeout=10)


def verifier(build):
    executable = build / "sandboxer"
    for options, scene in (([], "confluence"), (["--scene", "besoin"], "besoin")):
        fumee = subprocess.check_output(
            [executable, "--smoke-test", "--taille", "320X180", "--fils", "1", *options],
            env=dict(os.environ, SDL_VIDEODRIVER="dummy"), text=True,
        )
        assert f"scène {scene}," in fumee, fumee

    banc = build / "sandboxer-banc"
    protocole = ["--largeur", "320", "--hauteur", "180", "--fils", "1", "--graine", "1",
                 "--echauffement", "100", "--mesures", "300"]
    attendus = couples_attendus(banc)
    cli = subprocess.check_output([banc, *protocole], text=True)
    reference = empreintes(cli, attendus)
    for options in (["--matrice"], ["--moteurs", "principal"]):
        rapport = subprocess.check_output([banc, *options, *protocole], text=True)
        assert empreintes(rapport, attendus) == reference
    with tempfile.TemporaryDirectory() as dossier:
        copie = rapport_bouton(executable, Path(dossier))
    assert reference == empreintes(copie, attendus), "Les empreintes du bouton et de la CLI diffèrent"
    print(f"{len(attendus)} couples distincts et les mêmes empreintes dans le presse-papiers et la CLI")

    # Le tube en roche, sans sable, permet de distinguer un flux nul d’un bilan absent.
    repos = subprocess.check_output(
        [banc, "--scenes", "u-ferme", "--interactions", "absorption", *protocole,
         "--largeur", "96", "--hauteur", "54"], text=True
    )
    ligne_repos, = lignes(repos)
    assert ligne_repos["eau retenue début"] == ligne_repos["eau retenue fin"]
    assert "Aucune variation de mouillage" in ligne_repos["remarque"], ligne_repos

    scenes = ["chute", "nuage", "confluence-temoin"]
    choix = subprocess.check_output([banc, "--moteurs", "principal", "--interactions", "temoin", "--scenes", ",".join(scenes), *protocole], text=True)
    assert [ligne["scène"] for ligne in lignes(choix)] == scenes

    for options in (["--matrice", "--moteurs", "principal"], ["--matrice", "--scenes", ","]):
        essai = subprocess.run([banc, *options, *protocole], capture_output=True)
        assert essai.returncode == 2, options
    for moteur in ("inconnu", "cpp-pixels"):
        inconnu = subprocess.run([banc, "--moteurs", moteur, *protocole], capture_output=True, text=True)
        assert inconnu.returncode == 1
        erreurs = lignes(inconnu.stdout)
        assert {(r["scène"], r["interactions"]) for r in erreurs} == {(s, m) for _, s, m in attendus}
        assert all("CONFIGURATION INCONNUE" in r["remarque"] for r in erreurs), erreurs


if __name__ == "__main__":
    verifier(Path(sys.argv[1]).resolve())
